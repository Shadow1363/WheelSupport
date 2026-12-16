/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WheelPad: makes a Logitech G29 show up as a DualSense, for the whole console.
 *
 * Reads the wheel over USB with exclusive access (the route wheelprobe-usb confirmed on 13.60) and feeds a
 * virtual DualSense registered through /dev/hid. It touches no game, no system process and not libScePad.
 *
 * The /dev/hid interface (ioctls, descriptor, report layout) was found by FGG-XSense and is used here as
 * AnyController (GPL-3.0, tested by its author on 13.60) documents it.
 *
 * Files in /data/wheelprobe/: wheelpad.txt (log), wheelpad.conf (settings, re-read while running).
 * To stop it: create /data/wheelprobe/stop. Sending the payload again replaces the running copy. */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>
#include <dev/usb/usbdi.h>

#include "probe_common.h"
#include "wheelpad_map.h"

#define PID_FILE PROBE_DIR "/wheelpad.pid"
#define CONF_FILE PROBE_DIR "/wheelpad.conf"
#define STOP_FILE PROBE_DIR "/stop"

#define RESEND_MS 8         /* the wheel only reports changes; a DualSense reports all the time */
#define SCAN_MS 1000        /* between looks for a wheel */
#define RETRY_MS 15000      /* after a failed open: each one resets the wheel, which may recalibrate */
#define KEEP_PAD_MS 10000   /* a wheel unplugged for less than this keeps its virtual pad */
#define HOUSEKEEPING_MS 500 /* stop file and settings checks */
#define MAX_ERRORS 50       /* in a row */

static volatile sig_atomic_t g_quit;

static void on_signal(int sig)
{
    (void)sig;
    g_quit = 1;
}

/* ---------------------------------------------------------------- virtual DualSense */

#define HID_ADD_DEVICE 0xC018482AUL
#define HID_INSERT_DATA 0x8018482CUL
#define HID_DEL_DEVICE 0x80104850UL
#define HID_CMD_ADD 3
#define HID_CMD_DEL 5
#define VDEV_USER 1 /* what AnyController registers under; the console then asks who is using it */

typedef struct {
    uint32_t cmd; /* HID_CMD_ADD, or the handle for an insert */
    uint32_t reserved;
    void *data; /* device descriptor, or vpad_report */
    void *out;  /* int32_t handle (add) */
} hid_request;

typedef struct {
    uint8_t cmd;
    uint8_t reserved[7];
    uint32_t handle;
    uint32_t reserved2;
} hid_del_request;

typedef struct {
    uint8_t reserved0[0x0c];
    uint32_t buttons; /* 0x0c */
    uint8_t lx, ly, rx, ry, l2, r2;
    uint8_t reserved1;
    uint8_t active; /* 0x17 */
    uint8_t reserved2[0x60];
    float orientation[4]; /* 0x78: x, y, z, w */
    uint8_t reserved3[0x18];
} vpad_report;

_Static_assert(sizeof(hid_request) == 24 && sizeof(hid_del_request) == 16, "ioctl sizes");
_Static_assert(sizeof(vpad_report) == 0xa0 && offsetof(vpad_report, active) == 0x17 &&
                   offsetof(vpad_report, orientation) == 0x78, "the kernel reads a 0xa0-byte report");

static int g_hid = -1;
static int32_t g_pad = -1;

static int vpad_add(void)
{
    uint8_t desc[168];
    memset(desc, 0, sizeof(desc));
    desc[0x00] = 3; /* DualSense */
    desc[0x1c] = VDEV_USER;
    desc[0x20] = 1; /* class: pad */
    int32_t handle = -1;
    hid_request q = {HID_CMD_ADD, 0, desc, &handle};
    if (ioctl(g_hid, HID_ADD_DEVICE, &q) != 0) {
        probe_log("pad: HID_ADD_DEVICE error %d\n", errno);
        return -1;
    }
    if (handle < 0) {
        probe_log("pad: HID_ADD_DEVICE gave handle %d\n", handle);
        return -1;
    }
    g_pad = handle;
    probe_log("pad: virtual DualSense added, handle %d\n", handle);
    return 0;
}

static int vpad_send(const pad_state *s)
{
    vpad_report r;
    memset(&r, 0, sizeof(r));
    r.buttons = s->buttons;
    r.lx = s->lx;
    r.ly = s->ly;
    r.rx = s->rx;
    r.ry = s->ry;
    r.l2 = s->l2;
    r.r2 = s->r2;
    r.active = 1;
    r.orientation[3] = 1.0f;
    hid_request q = {(uint32_t)g_pad, 0, &r, NULL};
    return ioctl(g_hid, HID_INSERT_DATA, &q) == 0 ? 0 : -errno;
}

/* A virtual pad outlives its payload, so this has to run on every way out. */
static void vpad_remove(void)
{
    if (g_pad < 0)
        return;
    const pad_state neutral = PAD_NEUTRAL;
    (void)vpad_send(&neutral);
    hid_del_request q;
    memset(&q, 0, sizeof(q));
    q.cmd = HID_CMD_DEL;
    q.handle = (uint32_t)g_pad;
    if (ioctl(g_hid, HID_DEL_DEVICE, &q) != 0)
        probe_log("pad: HID_DEL_DEVICE error %d (a restart clears the pad)\n", errno);
    else
        probe_log("pad: virtual DualSense removed\n");
    g_pad = -1;
}

/* ---------------------------------------------------------------- the wheel over USB */

/* G29 in PS4 mode, as measured with wheelprobe-usb */
#define G29_VID 0x046d
#define G29_PID 0xc260
#define G29_IFACE 0
#define G29_EP_IN 0x84

static int g_usb = -1;
static int g_usb_errors;
static struct usb_fs_endpoint g_ep[1];
static uint8_t g_rx[G29_REPORT_LEN];
static void *g_frame[1] = {g_rx};
static uint32_t g_rx_len[1];

static int wheel_find(void)
{
    for (int bus = 0; bus <= 5; bus++)
        for (int addr = 1; addr <= 20; addr++) {
            char path[24];
            snprintf(path, sizeof(path), "/dev/ugen%d.%d", bus, addr);
            const int fd = open(path, O_RDWR | O_NONBLOCK);
            if (fd < 0)
                continue;
            struct usb_device_descriptor dd;
            memset(&dd, 0, sizeof(dd));
            if (ioctl(fd, USB_GET_DEVICE_DESC, &dd) == 0 && UGETW(dd.idVendor) == G29_VID &&
                UGETW(dd.idProduct) == G29_PID) {
                probe_log("wheel: G29 at %s\n", path);
                return fd;
            }
            close(fd);
        }
    return -1;
}

static int wheel_start_read(void)
{
    g_rx_len[0] = sizeof(g_rx);
    g_ep[0].status = -1;
    struct usb_fs_start s;
    memset(&s, 0, sizeof(s));
    return ioctl(g_usb, USB_FS_START, &s) == 0 ? 0 : -errno;
}

/* Lets go of the wheel. give_back: re-enumerate it, so the console's own driver takes it again. */
static void wheel_close(int give_back)
{
    if (g_usb < 0)
        return;
    struct usb_fs_close c;
    memset(&c, 0, sizeof(c));
    (void)ioctl(g_usb, USB_FS_CLOSE, &c);
    struct usb_fs_uninit u;
    memset(&u, 0, sizeof(u));
    (void)ioctl(g_usb, USB_FS_UNINIT, &u);
    int zero = 0;
    if (give_back && ioctl(g_usb, USB_DEVICEENUMERATE, &zero) != 0)
        probe_log("wheel: give back error %d - unplug and replug the wheel\n", errno);
    close(g_usb);
    g_usb = -1;
}

/* 0: the wheel is ours and being read. 1: no wheel there. < 0: a wheel we could not take. */
static int wheel_open(void)
{
    g_usb = wheel_find();
    if (g_usb < 0)
        return 1;
    int iface = G29_IFACE;
    if (ioctl(g_usb, USB_IFACE_DRIVER_ACTIVE, &iface) == 0) {
        iface = G29_IFACE;
        if (ioctl(g_usb, USB_IFACE_DRIVER_DETACH, &iface) != 0) {
            const int e = errno;
            probe_log("wheel: driver detach error %d\n", e);
            close(g_usb);
            g_usb = -1;
            return -e;
        }
        probe_log("wheel: taken from the console's driver\n");
    }
    memset(g_ep, 0, sizeof(g_ep));
    struct usb_fs_init init;
    memset(&init, 0, sizeof(init));
    init.pEndpoints = g_ep;
    init.ep_index_max = 1;
    struct usb_fs_open o;
    memset(&o, 0, sizeof(o));
    o.max_bufsize = sizeof(g_rx);
    o.max_frames = 1;
    o.ep_no = G29_EP_IN;
    int rc = ioctl(g_usb, USB_FS_INIT, &init) == 0 && ioctl(g_usb, USB_FS_OPEN, &o) == 0 ? 0 : -errno;
    if (rc == 0) {
        g_ep[0].ppBuffer = g_frame;
        g_ep[0].pLength = g_rx_len;
        g_ep[0].nFrames = 1;
        g_ep[0].flags = USB_FS_FLAG_SINGLE_SHORT_OK;
        g_ep[0].timeout = USB_FS_TIMEOUT_NONE; /* one read stays pending: no report can fall in a gap */
        rc = wheel_start_read();
    }
    if (rc != 0) {
        probe_log("wheel: cannot read endpoint %#x, error %d\n", G29_EP_IN, -rc);
        wheel_close(1);
        return rc;
    }
    g_usb_errors = 0;
    return 0;
}

/* Next report into out: its length, 0 if there is none yet, < 0 if the wheel is gone. */
static int wheel_read(uint8_t *out)
{
    struct usb_fs_complete c;
    memset(&c, 0, sizeof(c));
    if (ioctl(g_usb, USB_FS_COMPLETE, &c) != 0)
        return errno == EBUSY || errno == EINTR ? 0 : -errno;
    const int status = g_ep[0].status;
    int n = 0;
    if (status == 0) {
        n = (int)(g_rx_len[0] < sizeof(g_rx) ? g_rx_len[0] : sizeof(g_rx));
        memcpy(out, g_rx, (size_t)n);
        g_usb_errors = 0;
    } else if (++g_usb_errors >= MAX_ERRORS) {
        return -1000 - status;
    }
    g_ep[0].flags = USB_FS_FLAG_SINGLE_SHORT_OK | (status ? USB_FS_FLAG_CLEAR_STALL : 0);
    const int rc = wheel_start_read();
    return rc < 0 ? rc : n;
}

/* ---------------------------------------------------------------- settings */

static const char DEFAULT_CONF[] =
    "# WheelPad settings. Save the file and they apply within a second, no restart needed.\n"
    "\n"
    "# Degrees of wheel rotation, lock to lock, for full left to full right stick (90-900). Lower = quicker.\n"
    "steer_range = 360\n"
    "# Degrees ignored on each side of centre (0-20).\n"
    "steer_dead = 2\n"
    "# Percent the stick jumps to as soon as you steer (0-50). Raise it if a game ignores small turns.\n"
    "min_stick = 0\n"
    "# Percent of pedal travel that counts as fully pressed (10-100).\n"
    "gas_full = 100\n"
    "brake_full = 100\n";

/* Re-reads the settings when the file has changed; writes the defaults if there is none. */
static void load_settings(wheel_config *cfg)
{
    static time_t seen_time;
    static off_t seen_size = -1;
    struct stat st;
    if (stat(CONF_FILE, &st) != 0) {
        FILE *f = fopen(CONF_FILE, "w");
        if (f) {
            fputs(DEFAULT_CONF, f);
            fclose(f);
        }
        if (stat(CONF_FILE, &st) != 0)
            return;
    }
    if (st.st_mtime == seen_time && st.st_size == seen_size)
        return;
    char text[4096];
    FILE *f = fopen(CONF_FILE, "r");
    if (!f)
        return;
    const size_t n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = 0;
    seen_time = st.st_mtime;
    seen_size = st.st_size;
    pad_settings s = PAD_SETTINGS_DEFAULT;
    const int bad = pad_settings_parse(text, &s);
    *cfg = pad_settings_config(&s);
    probe_log("settings: steer_range %d, steer_dead %d, min_stick %d, gas_full %d, brake_full %d\n", s.steer_range,
              s.steer_dead, s.min_stick, s.gas_full, s.brake_full);
    if (bad)
        probe_notify("WheelPad: %d line(s) in wheelpad.conf not understood, skipped", bad);
}

/* ---------------------------------------------------------------- one copy at a time */

/* Asks a running copy to stop through the stop file, so it can remove its pad and hand the wheel back. */
static void replace_running_copy(void)
{
    int old = 0;
    FILE *f = fopen(PID_FILE, "r");
    if (f) {
        if (fscanf(f, "%d", &old) != 1)
            old = 0;
        fclose(f);
    }
    if (old > 0 && old != getpid() && kill(old, 0) == 0) {
        const int fd = open(STOP_FILE, O_WRONLY | O_CREAT, 0666);
        if (fd >= 0)
            close(fd);
        for (int i = 0; i < 40 && access(PID_FILE, F_OK) == 0; i++) /* it deletes its pid file last */
            usleep(100000);
    }
    unlink(STOP_FILE);
    f = fopen(PID_FILE, "w");
    if (f) {
        fprintf(f, "%d\n", getpid());
        fclose(f);
    }
}

/* ---------------------------------------------------------------- main loop */

static int run(void)
{
    wheel_config cfg = WHEEL_DEFAULTS;
    pad_state state = PAD_NEUTRAL;
    dial_state dial;
    memset(&dial, 0, sizeof(dial));
    uint64_t next_scan = 0, next_check = 0, last_send = 0, lost_at = 0;
    unsigned reports = 0;
    int told_waiting = 0, told_failed = 0, send_errors = 0;
    uint32_t last_buttons = 0;

    while (!g_quit) {
        const uint64_t now = probe_ms();
        if (now >= next_check) {
            next_check = now + HOUSEKEEPING_MS;
            if (probe_stop_requested())
                break;
            load_settings(&cfg);
        }

        if (g_usb < 0 && now >= next_scan) {
            next_scan = now + SCAN_MS;
            const int rc = wheel_open();
            if (rc < 0)
                next_scan = now + RETRY_MS;
            if (rc > 0 && !told_waiting) {
                told_waiting = 1;
                probe_notify("WheelPad: waiting for the G29. Switch on PS4, power and USB connected");
            } else if (rc < 0 && !told_failed) {
                told_failed = 1;
                probe_notify("WheelPad: found the G29 but cannot read it (error %d). Retrying", -rc);
            } else if (rc == 0) {
                if (g_pad < 0 && vpad_add() != 0) {
                    probe_notify("WheelPad: the console refused the virtual DualSense. See wheelpad.txt");
                    return 1;
                }
                told_waiting = told_failed = 0;
                lost_at = 0;
                probe_notify("WheelPad: G29 connected as a DualSense. Press X on the wheel and pick your user");
            }
        }

        if (g_usb >= 0) {
            uint8_t r[G29_REPORT_LEN];
            int n = 0;
            for (int i = 0; i < 16 && (n = wheel_read(r)) > 0; i++)
                if (g29_to_dualsense(r, (size_t)n, &cfg, &state)) {
                    if (!reports++)
                        probe_log("wheel: first report received\n");
                    dial_report(&dial, r);
                    last_send = 0; /* something changed: send now */
                    if (state.buttons & ~last_buttons) {
                        /* a press must reach the pad even if its release is already in the queue */
                        pad_state s = state;
                        s.buttons |= dial_buttons(&dial, now);
                        (void)vpad_send(&s);
                    }
                    last_buttons = state.buttons;
                }
            if (n < 0) {
                probe_log("wheel: lost (error %d) after %u reports\n", n, reports);
                wheel_close(0);
                state = PAD_NEUTRAL; /* never leave the gas or a button held */
                memset(&dial, 0, sizeof(dial));
                last_buttons = 0;
                last_send = 0;
                lost_at = now;
                next_scan = now + SCAN_MS;
            }
        }

        if (g_pad >= 0 && lost_at && now - lost_at > KEEP_PAD_MS) {
            vpad_remove();
            lost_at = 0;
            probe_notify("WheelPad: G29 disconnected. Plug it back in to carry on");
        }

        if (g_pad >= 0 && now - last_send >= RESEND_MS) {
            pad_state s = state;
            s.buttons |= dial_buttons(&dial, now);
            const int rc = vpad_send(&s);
            last_send = now;
            if (rc == 0) {
                send_errors = 0;
            } else if (++send_errors == 1) {
                probe_log("pad: HID_INSERT_DATA error %d\n", -rc);
            } else if (send_errors >= MAX_ERRORS) {
                probe_notify("WheelPad: the console stopped accepting input (error %d). Send the payload again", -rc);
                return 1;
            }
        }
        usleep(g_usb >= 0 ? 1000 : 10000);
    }
    probe_log("done: %u wheel reports\n", reports);
    return 0;
}

int main(void)
{
    mkdir(PROBE_DIR, 0777);
    replace_running_copy();
    probe_log_open("wheelpad.txt");
    probe_log("WheelPad starting (pid %d)\n", getpid());
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    signal(SIGPIPE, SIG_IGN);
    probe_raise_rights();

    int rc = 1;
    g_hid = open("/dev/hid", O_RDWR);
    if (g_hid < 0)
        probe_notify("WheelPad: cannot open /dev/hid (error %d)", errno);
    else
        rc = run();

    vpad_remove();
    wheel_close(1);
    if (g_hid >= 0)
        close(g_hid);
    probe_notify("WheelPad: stopped%s", rc ? " after an error. Log: /data/wheelprobe/wheelpad.txt" : ", wheel handed back");
    unlink(STOP_FILE);
    unlink(PID_FILE);
    return rc;
}
