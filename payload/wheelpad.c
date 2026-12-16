/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WheelPad: makes a Logitech G29 show up as a DualSense, for the whole console.
 *
 * Reads the wheel over USB with exclusive access (the route wheelprobe-usb confirmed on 13.60) and feeds a
 * virtual DualSense registered through /dev/hid. It touches no game, no system process and not libScePad.
 * The only thing it looks at outside itself is which game is running (process list + sceKernelGetAppInfo,
 * read-only, as padscan does), to pick a preset.
 *
 * The /dev/hid interface (ioctls, descriptor, report layout) was found by FGG-XSense and is used here as
 * AnyController (GPL-3.0, tested by its author on 13.60) documents it.
 *
 * Files in /data/wheelprobe/:
 *   wheelpad.txt       log, with timing figures every 10 s while the wheel is connected
 *   wheelpad.conf      which preset (auto = by the running game) and how often the pad is updated
 *   presets/NAME.conf  one file per preset; edits apply within a second
 * The WheelPad app manages these through a control service on 127.0.0.1:WHEELPAD_CTL_PORT (loopback only; see
 * wheelpad_ctl.h).
 * To stop it: create /data/wheelprobe/stop. Sending the payload again replaces the running copy. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <time.h>
#include <unistd.h>

#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>
#include <dev/usb/usbdi.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "probe_common.h"
#include "wheelpad_ctl.h"
#include "wheelpad_map.h"

#define PID_FILE PROBE_DIR "/wheelpad.pid"
#define CONF_FILE PROBE_DIR "/wheelpad.conf"
#define PRESET_DIR PROBE_DIR "/presets"
#define STOP_FILE PROBE_DIR "/stop"

#define SCAN_MS 1000        /* between looks for a wheel */
#define RETRY_MS 15000      /* after a failed open: each one resets the wheel, which may recalibrate */
#define KEEP_PAD_MS 10000   /* a wheel unplugged for less than this keeps its virtual pad */
#define HOUSEKEEPING_MS 500 /* stop file, settings, presets and game checks */
#define STATS_MS 10000      /* timing line in the log */
#define TITLE_MS 2000       /* between looks at which game is running */
#define MAX_ERRORS 50       /* in a row */
#define MAX_PRESETS 16

static volatile sig_atomic_t g_quit;

static void on_signal(int sig)
{
    (void)sig;
    g_quit = 1;
}

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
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

/* ---------------------------------------------------------------- which game is running */

/* sceKernelGetAppInfo layout (as used by PoorDS4 and padscan) */
typedef struct {
    uint32_t app_id;
    uint64_t unknown1;
    char title_id[14];
    char unknown2[0x3c];
} app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

static pthread_mutex_t g_title_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_title[16]; /* "" while no game runs */

/* Any "ABCD12345" title ID except system apps (NPXS...), as padscan does. */
static int looks_like_game(const char *t)
{
    if (!strncmp(t, "NPXS", 4))
        return 0;
    for (int i = 0; i < 9; i++)
        if (i < 4 ? (t[i] < 'A' || t[i] > 'Z') : (t[i] < '0' || t[i] > '9'))
            return 0;
    return 1;
}

static void find_game(char *out, size_t cap)
{
    out[0] = 0;
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t len = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || !len)
        return;
    len += len / 4;
    uint8_t *b = malloc(len);
    if (!b || sysctl(mib, 4, b, &len, NULL, 0) != 0) {
        free(b);
        return;
    }
    for (size_t off = 0; off + sizeof(int) <= len;) {
        const struct kinfo_proc *p = (const struct kinfo_proc *)(b + off);
        if (p->ki_structsize <= 0)
            break;
        off += (size_t)p->ki_structsize;
        if (p->ki_pid <= 1 || p->ki_pid == getpid())
            continue;
        app_info_t info;
        memset(&info, 0, sizeof(info));
        if (sceKernelGetAppInfo(p->ki_pid, &info) != 0)
            continue;
        info.title_id[sizeof(info.title_id) - 1] = 0;
        if (looks_like_game(info.title_id)) {
            snprintf(out, cap, "%s", info.title_id);
            break;
        }
    }
    free(b);
}

/* Its own thread, so the process walk never holds up the wheel. */
static void *title_thread(void *arg)
{
    (void)arg;
    while (!g_quit) {
        char t[16];
        find_game(t, sizeof(t));
        pthread_mutex_lock(&g_title_lock);
        memcpy(g_title, t, sizeof(g_title));
        pthread_mutex_unlock(&g_title_lock);
        for (int i = 0; i < TITLE_MS / 100 && !g_quit; i++)
            usleep(100000);
    }
    return NULL;
}

static void current_title(char *out)
{
    pthread_mutex_lock(&g_title_lock);
    memcpy(out, g_title, sizeof(g_title));
    pthread_mutex_unlock(&g_title_lock);
}

/* ---------------------------------------------------------------- settings and presets */

static const char DEFAULT_CONF[] = "# WheelPad. Save the file and changes apply within a second.\n"
                                   "\n"
                                   "# Which preset from presets/: auto picks it by the running game\n"
                                   "# (the title = lines in each preset), else default.\n"
                                   "preset = auto\n"
                                   "\n"
                                   "# Virtual DualSense updates a second, 30-250. If steering lags, try 60 or 250\n"
                                   "# and say which felt better.\n"
                                   "send_hz = 125\n";

static int read_file(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    const size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = 0;
    return (int)n;
}

/* -1: no file. 0: empty, or too long to read whole (an upload cut short, or not a settings file), so it must
 * not be applied. 1: the whole text is in buf. */
static int read_settings(const char *path, char *buf, size_t cap)
{
    const int n = read_file(path, buf, cap);
    if (n < 0)
        return -1;
    return n > 0 && (size_t)n < cap - 1;
}

#define UNUSABLE_FILE "the file is empty or too long"

/* Writes a temporary file and renames it over path, so a reader never sees half a file. */
static int write_file(const char *path, const char *text)
{
    char tmp[200];
    snprintf(tmp, sizeof(tmp), "%s.saving", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    const size_t n = strlen(text);
    const int ok = fwrite(text, 1, n, f) == n;
    if (fclose(f) != 0 || !ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* Size + mtime of a file, to notice edits. 0 if it is missing. */
static uint64_t file_stamp(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return 0;
    return (uint64_t)st.st_mtime * 1000003u + (uint64_t)st.st_size + 1;
}

/* First run of this version: writes the built-in presets that aren't there yet, and moves a wheelpad.conf
 * from the version before presets out of the way. */
static void install_files(void)
{
    mkdir(PRESET_DIR, 0777);
    for (size_t i = 0; i < BUILTIN_PRESET_COUNT; i++) {
        char path[128];
        snprintf(path, sizeof(path), PRESET_DIR "/%s.conf", BUILTIN_PRESETS[i].name);
        static char old[8192];
        if (!file_stamp(path))
            write_file(path, BUILTIN_PRESETS[i].text);
        else if (read_settings(path, old, sizeof(old)) > 0 && preset_is_retired(BUILTIN_PRESETS[i].name, old)) {
            write_file(path, BUILTIN_PRESETS[i].text);
            probe_log("settings: %s.conf updated to this version's built-in preset\n", BUILTIN_PRESETS[i].name);
        }
    }
    char text[4096];
    if (read_file(CONF_FILE, text, sizeof(text)) >= 0 && !strstr(text, "preset")) {
        rename(CONF_FILE, CONF_FILE ".old");
        probe_log("settings: old wheelpad.conf kept as wheelpad.conf.old; steering settings now live in presets/\n");
    }
    if (!file_stamp(CONF_FILE))
        write_file(CONF_FILE, DEFAULT_CONF);
}

static wheel_preset g_presets[MAX_PRESETS];
static int g_npresets;

static uint64_t presets_stamp(void)
{
    uint64_t sum = 0;
    DIR *d = opendir(PRESET_DIR);
    if (!d)
        return 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (strstr(e->d_name, ".saving"))
            continue;
        char path[160];
        snprintf(path, sizeof(path), PRESET_DIR "/%s", e->d_name);
        sum = sum * 31 + file_stamp(path) + (uint64_t)e->d_namlen;
    }
    closedir(d);
    return sum;
}

static const wheel_preset *find_preset(const wheel_preset *list, int n, const char *name)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(list[i].name, name))
            return &list[i];
    return NULL;
}

/* default.conf first: the other presets start from it, so a change there applies to all of them.
 * A file with a line that isn't understood (a typo, or an upload cut short) is not applied: the preset keeps
 * what it had before, so a bad edit never leaves the wheel half-mapped. */
static void load_presets(void)
{
    static char text[8192];
    static wheel_preset old[MAX_PRESETS];
    char bad[200];
    const int nold = g_npresets;
    memcpy(old, g_presets, sizeof(old));

    wheel_preset base;
    preset_defaults(&base, "default");
    const int got = read_settings(PRESET_DIR "/default.conf", text, sizeof(text));
    if (got >= 0) {
        const int n = got ? preset_parse(text, &base, bad, sizeof(bad)) : 1;
        if (!got)
            snprintf(bad, sizeof(bad), UNUSABLE_FILE);
        if (n) {
            const wheel_preset *keep = find_preset(old, nold, "default");
            probe_notify("WheelPad: default.conf not applied, %d line(s) not understood: %s", n, bad);
            if (keep)
                base = *keep;
            else
                preset_defaults(&base, "default");
        }
    }
    g_presets[0] = base;
    g_npresets = 1;
    base.ntitles = 0;
    memset(base.titles, 0, sizeof(base.titles));

    DIR *d = opendir(PRESET_DIR);
    for (struct dirent *e; d && (e = readdir(d)) && g_npresets < MAX_PRESETS;) {
        const size_t len = strlen(e->d_name);
        if (len < 6 || len - 5 >= PRESET_NAME_LEN || strcmp(e->d_name + len - 5, ".conf") ||
            !strcmp(e->d_name, "default.conf"))
            continue;
        char path[160];
        snprintf(path, sizeof(path), PRESET_DIR "/%s", e->d_name);
        const int got = read_settings(path, text, sizeof(text));
        if (got < 0)
            continue;
        wheel_preset *p = &g_presets[g_npresets];
        *p = base;
        snprintf(p->name, sizeof(p->name), "%.*s", (int)(len - 5), e->d_name);
        const int n = got ? preset_parse(text, p, bad, sizeof(bad)) : 1;
        if (!got)
            snprintf(bad, sizeof(bad), UNUSABLE_FILE);
        if (n) {
            const wheel_preset *keep = find_preset(old, nold, p->name);
            probe_notify("WheelPad: %s not applied, %d line(s) not understood: %s%s", e->d_name, n, bad,
                         keep ? ". Keeping the previous version" : "");
            if (!keep)
                continue;
            *p = *keep;
        }
        g_npresets++;
    }
    if (d)
        closedir(d);
    for (int i = 0; i < g_npresets; i++) {
        const wheel_preset *p = &g_presets[i];
        probe_log("preset %s: %d title(s)%s%s, steer_range %d, steer_dead %d, min_stick %d, steer_curve %d\n",
                  p->name, p->ntitles, p->ntitles ? " first " : "", p->ntitles ? p->titles[0] : "", p->steer_range,
                  p->steer_dead, p->min_stick, p->steer_curve);
    }
}

/* Like the presets: a file with a line that isn't understood leaves the settings as they were. */
static wheelpad_conf load_conf(const wheelpad_conf *previous)
{
    wheelpad_conf c = WHEELPAD_CONF_DEFAULT;
    char text[4096];
    const int got = read_settings(CONF_FILE, text, sizeof(text));
    if (got >= 0) {
        const int bad = got ? wheelpad_conf_parse(text, &c) : 1;
        if (bad) {
            if (got)
                probe_notify("WheelPad: wheelpad.conf not applied, %d line(s) not understood", bad);
            else
                probe_notify("WheelPad: wheelpad.conf not applied, " UNUSABLE_FILE);
            c = previous ? *previous : (wheelpad_conf)WHEELPAD_CONF_DEFAULT;
        }
    }
    probe_log("settings: preset %s, send_hz %d\n", c.preset, c.send_hz);
    return c;
}

/* The preset to use now: the one wheelpad.conf names, else the one for the running game. */
static int choose_preset(const wheelpad_conf *c, const char *title)
{
    static char warned[PRESET_NAME_LEN];
    if (strcmp(c->preset, "auto")) {
        for (int i = 0; i < g_npresets; i++)
            if (!strcmp(g_presets[i].name, c->preset))
                return i;
        if (strcmp(warned, c->preset)) {
            snprintf(warned, sizeof(warned), "%s", c->preset);
            probe_notify("WheelPad: no preset called %s in presets/, picking by game instead", c->preset);
        }
    }
    return preset_for_title(g_presets, g_npresets, title);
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

/* ---------------------------------------------------------------- timing figures */

typedef struct {
    uint64_t since;
    unsigned reports, sends, send_errors, wakes, idle_wakes;
    uint64_t lag_sum, lag_max;  /* wheel change -> sent to the pad, us */
    unsigned lag_n;
    uint64_t ioctl_max, late_max; /* HID_INSERT_DATA time; how late a send was against its slot, us */
    unsigned late_4ms;            /* sends more than 4 ms late */
} timing;

static void timing_log(timing *t, uint64_t now, int use_poll, int hz)
{
    const double secs = (now - t->since) / 1e6;
    if (secs > 0)
        probe_log("timing: %.0f wheel reports/s, %.0f pad updates/s (%d asked), wheel->pad lag avg %.1f ms max %.1f "
                  "ms, pad call max %.2f ms, late max %.2f ms (%u over 4 ms), %s wake (%u wakes, %u empty), %u send errors\n",
                  t->reports / secs, t->sends / secs, hz, t->lag_n ? t->lag_sum / 1000.0 / t->lag_n : 0.0,
                  t->lag_max / 1000.0, t->ioctl_max / 1000.0, t->late_max / 1000.0, t->late_4ms, use_poll ? "poll" : "timer",
                  t->wakes, t->idle_wakes, t->send_errors);
    memset(t, 0, sizeof(*t));
    t->since = now;
}

/* ---------------------------------------------------------------- main loop */

/* ---------------------------------------------------------------- control service (the WheelPad app) */

static pthread_mutex_t g_snap_lock = PTHREAD_MUTEX_INITIALIZER;
static wheelpad_status g_snap;         /* what STATUS and INPUT report; the main loop keeps it current */
static volatile sig_atomic_t g_ctl_changed; /* the app changed files: apply them now */

static int ctl_path(const char *file, char *path, size_t cap)
{
    /* wheelpad_ctl only ever names these two shapes, with checked preset names; refuse anything else */
    if (strcmp(file, "wheelpad.conf") && (strncmp(file, "presets/", 8) || strchr(file + 8, '/') || strstr(file, "..")))
        return -1;
    return snprintf(path, cap, PROBE_DIR "/%s", file) < (int)cap ? 0 : -1;
}

static int ctl_read(void *ctx, const char *file, char *buf, size_t cap)
{
    (void)ctx;
    char path[200];
    return ctl_path(file, path, sizeof(path)) ? -1 : read_file(path, buf, cap);
}

static int ctl_write(void *ctx, const char *file, const char *text)
{
    (void)ctx;
    char path[200];
    if (ctl_path(file, path, sizeof(path)))
        return -1;
    mkdir(PRESET_DIR, 0777);
    return write_file(path, text);
}

static int ctl_remove(void *ctx, const char *file)
{
    (void)ctx;
    char path[200];
    return ctl_path(file, path, sizeof(path)) ? -1 : unlink(path);
}

static int ctl_list(void *ctx, char names[][PRESET_NAME_LEN], int max)
{
    (void)ctx;
    int n = 0;
    DIR *d = opendir(PRESET_DIR);
    for (struct dirent *e; d && (e = readdir(d)) && n < max;) {
        const size_t len = strlen(e->d_name);
        if (len >= 6 && len - 5 < PRESET_NAME_LEN && !strcmp(e->d_name + len - 5, ".conf"))
            snprintf(names[n++], PRESET_NAME_LEN, "%.*s", (int)(len - 5), e->d_name);
    }
    if (d)
        closedir(d);
    return n;
}

static void ctl_status(void *ctx, wheelpad_status *st)
{
    (void)ctx;
    pthread_mutex_lock(&g_snap_lock);
    *st = g_snap;
    pthread_mutex_unlock(&g_snap_lock);
}

static void ctl_stop(void *ctx)
{
    (void)ctx;
    g_quit = 1;
}

static void ctl_changed(void *ctx)
{
    (void)ctx;
    g_ctl_changed = 1;
}

static const ctl_store CTL_STORE = {NULL,       ctl_read,   ctl_write, ctl_remove, ctl_list,
                                    ctl_status, ctl_stop,   ctl_changed};

static int ctl_listen(void)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    const int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_len = sizeof(a);
    a.sin_family = AF_INET;
    a.sin_port = htons(WHEELPAD_CTL_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); /* the console itself only */
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(fd, 4) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void ctl_serve(int c)
{
    static char req[WHEELPAD_CTL_MAX_REQUEST + 1], out[32768];
    struct timeval tv = {2, 0};
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    const int on = 1;
    setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
    size_t len = 0;
    for (;;) { /* the app sends its request and then shuts down its side */
        const ssize_t n = recv(c, req + len, sizeof(req) - len, 0);
        if (n <= 0)
            break;
        len += (size_t)n;
        if (len == sizeof(req))
            break;
    }
    const size_t n = wheelpad_ctl_handle(&CTL_STORE, req, len, out, sizeof(out));
    for (size_t sent = 0; sent < n;) {
        const ssize_t w = send(c, out + sent, n - sent, 0);
        if (w <= 0)
            break;
        sent += (size_t)w;
    }
}

static void *ctl_thread(void *arg)
{
    (void)arg;
    int fd = -1, told = 0;
    while (!g_quit) {
        if (fd < 0 && (fd = ctl_listen()) < 0) {
            if (!told++)
                probe_log("app: cannot listen on 127.0.0.1:%d (error %d); retrying\n", WHEELPAD_CTL_PORT, errno);
            sleep(2);
            continue;
        }
        if (told) {
            probe_log("app: listening on 127.0.0.1:%d\n", WHEELPAD_CTL_PORT);
            told = 0;
        }
        struct pollfd pfd = {fd, POLLIN, 0};
        if (poll(&pfd, 1, 500) <= 0)
            continue;
        const int c = accept(fd, NULL, NULL);
        if (c >= 0) {
            ctl_serve(c);
            close(c);
        }
    }
    if (fd >= 0)
        close(fd);
    return NULL;
}

static int run(void)
{
    wheelpad_conf conf = load_conf(NULL);
    uint64_t conf_stamp = file_stamp(CONF_FILE), dir_stamp = presets_stamp();
    uint64_t conf_seen = conf_stamp, dir_seen = dir_stamp, conf_seen_at = 0, dir_seen_at = 0;
    load_presets();
    int active = -1;
    char title[16] = "", shown_title[16] = "-";

    wheel_input in;
    memset(&in, 0, sizeof(in));
    in.steer = 32768;
    int have_input = 0;
    uint32_t latched = 0; /* buttons pressed since the last pad update, so a quick tap is never lost */
    uint64_t changed_at = 0; /* first wheel change not yet sent to the pad */
    dial_state dial;
    memset(&dial, 0, sizeof(dial));
    steer_motion motion;
    memset(&motion, 0, sizeof(motion));

    uint64_t now = now_us();
    uint64_t next_scan = 0, next_check = 0, next_send = now, lost_at = 0;
    uint64_t period = 1000000u / (unsigned)conf.send_hz;
    unsigned reports = 0, rate_reports = 0;
    uint64_t rate_since = now;
    int rate = 0;
    int told_waiting = 0, told_failed = 0, send_errors = 0, use_poll = 1, empty_in_row = 0;
    timing tm;
    memset(&tm, 0, sizeof(tm));
    tm.since = now;

    while (!g_quit) {
        now = now_us();

        if (now >= next_check || g_ctl_changed) {
            next_check = now + HOUSEKEEPING_MS * 1000u;
            if (probe_stop_requested())
                break;
            const uint64_t cs = file_stamp(CONF_FILE), ds = presets_stamp();
            if (g_ctl_changed) {
                /* The app saved these whole (write + rename): apply them now, and mark them seen so the
                 * file watcher below doesn't apply them a second time. */
                g_ctl_changed = 0;
                conf_stamp = conf_seen = cs;
                dir_stamp = dir_seen = ds;
                conf = load_conf(&conf);
                period = 1000000u / (unsigned)conf.send_hz;
                load_presets();
                active = -1;
            }
            /* An edited file is read once it has stopped changing for a second, so an FTP upload in
             * progress is never applied half-written. */
            if (cs != conf_seen) {
                conf_seen = cs;
                conf_seen_at = now;
            }
            if (ds != dir_seen) {
                dir_seen = ds;
                dir_seen_at = now;
            }
            if (cs != conf_stamp && now - conf_seen_at >= 1000000u) {
                conf_stamp = cs;
                conf = load_conf(&conf);
                period = 1000000u / (unsigned)conf.send_hz;
                active = -1;
            }
            if (ds != dir_stamp && now - dir_seen_at >= 1000000u) {
                dir_stamp = ds;
                load_presets();
                active = -1;
            }
            current_title(title);
            const int want = choose_preset(&conf, title);
            if (want != active || strcmp(title, shown_title)) {
                if (want != active)
                    probe_notify("WheelPad: %s preset%s%s", g_presets[want].name, title[0] ? " for " : "", title);
                probe_log("game: %s, preset %s\n", title[0] ? title : "none", g_presets[want].name);
                active = want;
                memcpy(shown_title, title, sizeof(shown_title));
            }
            if (now - rate_since >= 1000000u) {
                rate = (int)((uint64_t)(reports - rate_reports) * 1000000u / (now - rate_since));
                rate_reports = reports;
                rate_since = now;
            }
            pthread_mutex_lock(&g_snap_lock);
            g_snap.wheel = g_usb >= 0;
            memcpy(g_snap.title, title, sizeof(g_snap.title));
            snprintf(g_snap.active, sizeof(g_snap.active), "%s", g_presets[active].name);
            snprintf(g_snap.mode, sizeof(g_snap.mode), "%s", conf.preset);
            g_snap.reports_per_s = g_usb >= 0 ? rate : 0;
            if (g_usb < 0) {
                memset(&g_snap.in, 0, sizeof(g_snap.in));
                g_snap.in.steer = 32768;
                g_snap.pad = PAD_NEUTRAL;
            }
            pthread_mutex_unlock(&g_snap_lock);
            if (g_usb >= 0 && now - tm.since >= STATS_MS * 1000u)
                timing_log(&tm, now, use_poll, conf.send_hz);
        }

        if (g_usb < 0 && now >= next_scan) {
            next_scan = now + SCAN_MS * 1000u;
            const int rc = wheel_open();
            if (rc < 0)
                next_scan = now + RETRY_MS * 1000u;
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
                memset(&tm, 0, sizeof(tm));
                tm.since = now;
                probe_notify("WheelPad: G29 connected as a DualSense. Press X on the wheel and pick your user");
            }
        }

        if (g_usb >= 0) {
            uint8_t r[G29_REPORT_LEN];
            int n = 0, got = 0;
            for (int i = 0; i < 16 && (n = wheel_read(r)) > 0; i++) {
                wheel_input w;
                if (!g29_read(r, (size_t)n, &w))
                    continue;
                if (!reports++)
                    probe_log("wheel: first report received\n");
                tm.reports++;
                got = 1;
                dial_report(&dial, &w);
                latched |= w.held;
                if (!have_input || memcmp(&w, &in, sizeof(w)))
                    changed_at = changed_at ? changed_at : now;
                in = w;
                have_input = 1;
            }
            if (use_poll) {
                /* poll() said "ready" but nothing came: if that keeps happening it isn't a real wake-up */
                empty_in_row = got || n < 0 ? 0 : empty_in_row + 1;
                if (empty_in_row > 2000) {
                    use_poll = 0;
                    probe_log("wheel: poll() keeps waking with no report; using the timer instead\n");
                }
            }
            if (n < 0) {
                probe_log("wheel: lost (error %d) after %u reports\n", n, reports);
                wheel_close(0);
                memset(&in, 0, sizeof(in)); /* never leave the gas or a button held */
                in.steer = 32768;
                have_input = 0;
                latched = 0;
                changed_at = 0;
                memset(&dial, 0, sizeof(dial));
                memset(&motion, 0, sizeof(motion));
                lost_at = now;
                next_scan = now + SCAN_MS * 1000u;
            }
        }

        if (g_pad >= 0 && lost_at && now - lost_at > KEEP_PAD_MS * 1000u) {
            vpad_remove();
            lost_at = 0;
            probe_notify("WheelPad: G29 disconnected. Plug it back in to carry on");
        }

        /* A steady update rate, always the newest wheel state. */
        if (g_pad >= 0 && now >= next_send) {
            if (now - next_send > tm.late_max)
                tm.late_max = now - next_send;
            tm.late_4ms += now - next_send > 4000;
            next_send = now - next_send < period ? next_send + period : now + period;
            wheel_input w = in;
            w.held = (w.held | latched) & ~(SRC_BIT(SRC_DIAL_CW) | SRC_BIT(SRC_DIAL_CCW));
            w.held |= dial_held(&dial, now / 1000);
            latched = 0;
            steer_motion_update(&motion, &w, now);
            pad_state s;
            wheel_map(&w, &g_presets[active], &s);
            const uint64_t t0 = now_us();
            const int rc = vpad_send(&s);
            pthread_mutex_lock(&g_snap_lock);
            g_snap.in = w;
            g_snap.pad = s;
            pthread_mutex_unlock(&g_snap_lock);
            const uint64_t t1 = now_us();
            if (t1 - t0 > tm.ioctl_max)
                tm.ioctl_max = t1 - t0;
            tm.sends++;
            if (changed_at) {
                tm.lag_sum += t1 - changed_at;
                tm.lag_n++;
                if (t1 - changed_at > tm.lag_max)
                    tm.lag_max = t1 - changed_at;
                changed_at = 0;
            }
            if (rc == 0) {
                send_errors = 0;
            } else {
                tm.send_errors++;
                if (++send_errors == 1)
                    probe_log("pad: HID_INSERT_DATA error %d\n", -rc);
                else if (send_errors >= MAX_ERRORS) {
                    probe_notify("WheelPad: the console stopped accepting input (error %d). Send the payload again",
                                 -rc);
                    return 1;
                }
            }
        }

        /* Sleep until the next update is due, waking at once if the wheel sends a report first. */
        now = now_us();
        uint64_t wait = g_pad >= 0 ? (next_send > now ? next_send - now : 0) : 10000;
        if (g_usb < 0 && wait > 10000)
            wait = 10000;
        if (wait > 50000)
            wait = 50000;
        if (!wait)
            continue;
        struct timespec ts = {0, (long)wait * 1000};
        if (g_usb >= 0 && use_poll) {
            struct pollfd pfd = {g_usb, POLLIN | POLLRDNORM, 0};
            const int pr = ppoll(&pfd, 1, &ts, NULL);
            tm.wakes++;
            if (pr == 0)
                tm.idle_wakes++;
            if (pr < 0 && errno != EINTR) {
                use_poll = 0;
                probe_log("wheel: poll() error %d; using the timer instead\n", errno);
            }
        } else {
            nanosleep(&ts, NULL);
            tm.wakes++;
        }
    }
    probe_log("done: %u wheel reports\n", reports);
    return 0;
}

int main(void)
{
    mkdir(PROBE_DIR, 0777);
    replace_running_copy();
    probe_log_open("wheelpad.txt");
    probe_log("WheelPad %s starting (pid %d)\n", WHEELPAD_VERSION, getpid());
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    signal(SIGPIPE, SIG_IGN);
    probe_raise_rights();
    install_files();

    pthread_t tid, ctl_tid;
    const int have_thread = pthread_create(&tid, NULL, title_thread, NULL) == 0;
    const int have_ctl = pthread_create(&ctl_tid, NULL, ctl_thread, NULL) == 0;
    if (!have_ctl)
        probe_log("app: cannot start the control service; the WheelPad app won't reach this copy\n");
    if (!have_thread)
        probe_log("game: cannot start the game watcher; presets go by wheelpad.conf only\n");

    int rc = 1;
    g_hid = open("/dev/hid", O_RDWR);
    if (g_hid < 0)
        probe_notify("WheelPad: cannot open /dev/hid (error %d)", errno);
    else
        rc = run();

    g_quit = 1;
    vpad_remove();
    wheel_close(1);
    if (g_hid >= 0)
        close(g_hid);
    if (have_thread)
        pthread_join(tid, NULL);
    if (have_ctl)
        pthread_join(ctl_tid, NULL);
    probe_notify("WheelPad: stopped%s", rc ? " after an error. Log: /data/wheelprobe/wheelpad.txt" : ", wheel handed back");
    unlink(STOP_FILE);
    unlink(PID_FILE);
    return rc;
}
