/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WheelProbe (USB): finds a Logitech wheel on the PS5's USB bus, dumps its
 * descriptors, then reads its raw HID input reports straight off the interrupt IN
 * endpoint (FreeBSD usbfs, the same route VIVR and OmniPad-PS5 use on 13.60 for
 * the OUT endpoint) while on-screen prompts walk you through every control.
 *
 * Output (fetch over FTP):
 *   /data/wheelprobe/usb.txt      - full log: devices, descriptors, every step
 *   /data/wheelprobe/summary.txt  - control -> report byte/bit map
 *   /data/wheelprobe/raw.txt      - free-play phase: every changed report, hex
 *
 * libScePad is never touched: VIVR found that starting it from a standalone
 * payload on 13.60 hung or killed the payload. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>
#include <dev/usb/usbdi.h>
#include <dev/usb/usbhid.h>

#include "g29_layout.h"
#include "probe_common.h"

#define LOGITECH_VID 0x046d
#define READ_TIMEOUT_MS 50
#define REPORT_MAX 64

/* A racing wheel, not just any Logitech device (a Logitech keyboard or mouse must not be picked). */
static int is_wheel(unsigned vid, unsigned pid, const char *product)
{
    if (vid == LOGITECH_VID && (pid == 0xc260 || pid == 0xc24f || pid == 0xc266 || pid == 0xc267 || pid == 0xc262 ||
                                pid == 0xc294 || pid == 0xc29b))
        return 1;
    /* any brand: "wheel" or "racing" in the product name */
    for (const char *s = product; *s; s++)
        if (!strncasecmp(s, "wheel", 5) || !strncasecmp(s, "racing", 6))
            return 1;
    return 0;
}

static const char *known_name(unsigned pid)
{
    switch (pid) {
    case 0xc260: return "G29 (PS4/PS5 mode)";
    case 0xc24f: return "G29 (PS3 mode)";
    case 0xc266: return "G923 PlayStation (PS mode)";
    case 0xc267: return "G923 PlayStation (PC mode)";
    case 0xc262: return "G920";
    case 0xc294: return "Driving Force / G27-family (compat mode)";
    case 0xc29b: return "G27";
    default: return "unknown Logitech device";
    }
}

/* ---------------------------------------------------------------- USB discovery */

static void usb_string(int fd, uint8_t idx, char *o, size_t cap)
{
    o[0] = 0;
    if (!idx)
        return;
    uint8_t buf[256];
    memset(buf, 0, sizeof(buf));
    struct usb_gen_descriptor g;
    memset(&g, 0, sizeof(g));
    g.ugd_data = buf;
    g.ugd_lang_id = 0x0409;
    g.ugd_maxlen = sizeof(buf);
    g.ugd_string_index = idx;
    if (ioctl(fd, USB_GET_STRING_DESC, &g) != 0)
        return;
    size_t k = 0;
    for (size_t i = 2; i + 1 < buf[0] && i + 1 < sizeof(buf) && k + 1 < cap; i += 2)
        o[k++] = (buf[i] >= 0x20 && buf[i] < 0x7f && !buf[i + 1]) ? (char)buf[i] : '?';
    o[k] = 0;
}

typedef struct {
    int fd;
    char path[24];
    unsigned vid, pid;
    int iface;      /* HID interface number */
    int ep_in;      /* its interrupt IN endpoint address */
    int ep_in_size; /* wMaxPacketSize */
    /* usbfs state */
    struct usb_fs_endpoint ep[1];
    void *frame[1];
    uint32_t len[1];
    uint8_t rx[REPORT_MAX];
    int fs_ok;
} wheel_t;

/* Logs every USB device, returns the first Logitech one (opened read-write). */
static int find_wheel(wheel_t *w)
{
    int found = 0, opened = 0, last_err = 0;
    for (int bus = 0; bus <= 5; bus++)
        for (int addr = 1; addr <= 20; addr++) {
            char path[24];
            snprintf(path, sizeof(path), "/dev/ugen%d.%d", bus, addr);
            const int fd = open(path, O_RDWR | O_NONBLOCK);
            if (fd < 0) {
                if (errno != ENOENT)
                    last_err = errno;
                continue;
            }
            opened++;
            struct usb_device_descriptor dd;
            memset(&dd, 0, sizeof(dd));
            if (ioctl(fd, USB_GET_DEVICE_DESC, &dd) != 0) {
                probe_log("usb: %s device descriptor error %d\n", path, errno);
                close(fd);
                continue;
            }
            const unsigned vid = UGETW(dd.idVendor), pid = UGETW(dd.idProduct);
            char maker[64], product[64];
            usb_string(fd, dd.iManufacturer, maker, sizeof(maker));
            usb_string(fd, dd.iProduct, product, sizeof(product));
            probe_log("usb: %s %04x:%04x class %u \"%s\" \"%s\"\n", path, vid, pid, dd.bDeviceClass, maker, product);
            if (!found && is_wheel(vid, pid, product)) {
                found = 1;
                w->fd = fd;
                w->vid = vid;
                w->pid = pid;
                snprintf(w->path, sizeof(w->path), "%s", path);
                char hex[64];
                probe_hex(hex, sizeof(hex), (const uint8_t *)&dd, sizeof(dd));
                probe_log("wheel: %s = %s, device descriptor %s\n", path, known_name(pid), hex);
                continue;
            }
            close(fd);
        }
    if (!found)
        probe_log("usb: no racing wheel (%d nodes opened, last open error %d)\n", opened, last_err);
    return found ? 0 : -1;
}

/* Dumps the configuration and HID report descriptors; picks the HID interrupt IN endpoint. */
static void describe_wheel(wheel_t *w)
{
    static uint8_t cfg[1024], rep[1024];
    char hex[3 * 128 + 8];
    w->iface = w->ep_in = -1;
    struct usb_gen_descriptor g;
    memset(&g, 0, sizeof(g));
    g.ugd_data = cfg;
    g.ugd_maxlen = sizeof(cfg);
    g.ugd_config_index = USB_UNCONFIG_INDEX; /* the active configuration */
    if (ioctl(w->fd, USB_GET_FULL_DESC, &g) != 0) {
        probe_log("wheel: configuration descriptor error %d\n", errno);
        return;
    }
    int n = cfg[2] | cfg[3] << 8;
    if (n > (int)sizeof(cfg))
        n = sizeof(cfg);
    for (int off = 0; off < n; off += 64) {
        probe_hex(hex, sizeof(hex), cfg + off, (size_t)(n - off < 64 ? n - off : 64));
        probe_log("config[%3d]: %s\n", off, hex);
    }
    int iface = -1, is_hid = 0, is_boot = 0;
    for (int i = 0; i + 2 <= n && cfg[i] >= 2; i += cfg[i]) {
        const uint8_t *d = cfg + i;
        if (d[1] == UDESC_INTERFACE && d[0] >= 9) {
            iface = d[2];
            is_hid = d[5] == UICLASS_HID;
            is_boot = d[6] == 1 && (d[7] == 1 || d[7] == 2); /* boot keyboard / mouse */
            probe_log("interface %d: class %u subclass %u protocol %u, %u endpoints\n", iface, d[5], d[6], d[7], d[4]);
        } else if (d[1] == UDESC_ENDPOINT && d[0] >= 7) {
            const int size = d[4] | d[5] << 8;
            probe_log("  endpoint %#04x %s %s, max packet %d, interval %u\n", d[2], (d[2] & UE_DIR_IN) ? "IN" : "OUT",
                      (d[3] & UE_XFERTYPE) == UE_INTERRUPT ? "interrupt" : "other", size, d[6]);
            if (is_hid && !is_boot && (d[2] & UE_DIR_IN) && (d[3] & UE_XFERTYPE) == UE_INTERRUPT &&
                (w->ep_in < 0 || size > w->ep_in_size)) {
                w->ep_in = d[2];
                w->ep_in_size = size;
                w->iface = iface;
            }
        } else if (d[1] == UDESC_HID && d[0] >= 9 && is_hid && d[6] == UDESC_REPORT) {
            struct usb_ctl_request r;
            memset(&r, 0, sizeof(r));
            int len = d[7] | d[8] << 8;
            if (len > (int)sizeof(rep))
                len = sizeof(rep);
            r.ucr_data = rep;
            r.ucr_flags = USB_SHORT_XFER_OK;
            r.ucr_request.bmRequestType = UT_READ_INTERFACE;
            r.ucr_request.bRequest = UR_GET_DESCRIPTOR;
            USETW(r.ucr_request.wValue, UDESC_REPORT << 8);
            USETW(r.ucr_request.wIndex, iface);
            USETW(r.ucr_request.wLength, len);
            if (ioctl(w->fd, USB_DO_REQUEST, &r) != 0) {
                probe_log("  HID report descriptor (%d bytes): error %d\n", len, errno);
                continue;
            }
            probe_log("  HID report descriptor, %d bytes:\n", r.ucr_actlen);
            for (int off = 0; off < r.ucr_actlen; off += 64) {
                probe_hex(hex, sizeof(hex), rep + off, (size_t)(r.ucr_actlen - off < 64 ? r.ucr_actlen - off : 64));
                probe_log("  report[%3d]: %s\n", off, hex);
            }
        }
    }
    if (w->ep_in < 0)
        probe_log("wheel: no HID interrupt IN endpoint found\n");
    else
        probe_log("wheel: using interface %d, interrupt IN %#04x (%d bytes)\n", w->iface, w->ep_in, w->ep_in_size);
}

/* ---------------------------------------------------------------- usbfs reads */

static int fs_open(wheel_t *w)
{
    memset(w->ep, 0, sizeof(w->ep));
    struct usb_fs_init init;
    memset(&init, 0, sizeof(init));
    init.pEndpoints = w->ep;
    init.ep_index_max = 1;
    if (ioctl(w->fd, USB_FS_INIT, &init) != 0) {
        probe_log("usbfs: USB_FS_INIT error %d\n", errno);
        return -1;
    }
    struct usb_fs_open o;
    memset(&o, 0, sizeof(o));
    o.max_bufsize = sizeof(w->rx);
    o.max_frames = 1;
    o.ep_index = 0;
    o.ep_no = (uint8_t)w->ep_in;
    if (ioctl(w->fd, USB_FS_OPEN, &o) != 0) {
        probe_log("usbfs: USB_FS_OPEN endpoint %#04x error %d%s\n", w->ep_in, errno,
                  errno == EBUSY ? " (busy: the console's driver may own it)" : "");
        struct usb_fs_uninit u;
        memset(&u, 0, sizeof(u));
        (void)ioctl(w->fd, USB_FS_UNINIT, &u);
        return -1;
    }
    w->frame[0] = w->rx;
    w->ep[0].ppBuffer = w->frame;
    w->ep[0].pLength = w->len;
    w->ep[0].nFrames = 1;
    w->ep[0].flags = USB_FS_FLAG_SINGLE_SHORT_OK;
    w->fs_ok = 1;
    probe_log("usbfs: interrupt IN %#04x open (max packet %u)\n", w->ep_in, o.max_packet_length);
    return 0;
}

static void fs_close(wheel_t *w)
{
    if (w->fs_ok) {
        struct usb_fs_close c;
        memset(&c, 0, sizeof(c));
        c.ep_index = 0;
        (void)ioctl(w->fd, USB_FS_CLOSE, &c);
        struct usb_fs_uninit u;
        memset(&u, 0, sizeof(u));
        (void)ioctl(w->fd, USB_FS_UNINIT, &u);
        w->fs_ok = 0;
    }
    if (w->fd >= 0)
        close(w->fd);
    w->fd = -1;
}

/* One input report. Returns its length, 0 on timeout (no new report), < 0 on error. */
static int read_report(wheel_t *w, uint8_t *out)
{
    w->len[0] = sizeof(w->rx);
    w->ep[0].timeout = READ_TIMEOUT_MS;
    w->ep[0].status = -1;
    struct usb_fs_start s;
    memset(&s, 0, sizeof(s));
    s.ep_index = 0;
    if (ioctl(w->fd, USB_FS_START, &s) != 0 && errno != EBUSY)
        return -errno;
    for (int spin = 0; spin < READ_TIMEOUT_MS + 20; spin++) {
        struct usb_fs_complete c;
        memset(&c, 0, sizeof(c));
        c.ep_index = 0;
        if (ioctl(w->fd, USB_FS_COMPLETE, &c) == 0) {
            if (w->ep[0].status == USB_ERR_TIMEOUT || w->ep[0].status == USB_ERR_CANCELLED)
                return 0;
            if (w->ep[0].status != 0)
                return -1000 - w->ep[0].status;
            const int n = (int)(w->len[0] > REPORT_MAX ? REPORT_MAX : w->len[0]);
            memcpy(out, w->rx, (size_t)n);
            return n;
        }
        if (errno != EBUSY)
            return -errno;
        usleep(1000);
    }
    struct usb_fs_stop st;
    memset(&st, 0, sizeof(st));
    st.ep_index = 0;
    (void)ioctl(w->fd, USB_FS_STOP, &st);
    return 0;
}

#ifndef HOOKPROBE
/* ---------------------------------------------------------------- guided test */

static uint8_t g_cur[REPORT_MAX];
static size_t g_cur_len;
static unsigned g_reports, g_errors;

/* Reads the next report into g_cur (keeps the previous one on timeout). 1 = new report. */
static int poll_report(wheel_t *w)
{
    uint8_t r[REPORT_MAX];
    const int n = read_report(w, r);
    if (n > 0) {
        memcpy(g_cur, r, (size_t)n);
        g_cur_len = (size_t)n;
        g_reports++;
        return 1;
    }
    if (n < 0 && g_errors++ < 20)
        probe_log("read: error %d\n", n);
    if (n < 0)
        usleep(10000);
    return 0;
}

#endif
/* ---------------------------------------------------------------- exclusive access */

/* Takes the wheel's interface away from the console's HID driver: every report then comes to us,
 * and the console menus stop reacting to the wheel while the test runs. 1 = detached. */
static int detach_console_driver(wheel_t *w)
{
    int iface = w->iface;
    if (probe_flag_exists("shared")) {
        probe_log("detach: skipped (/data/wheelprobe/shared exists)\n");
        return 0;
    }
    if (ioctl(w->fd, USB_IFACE_DRIVER_ACTIVE, &iface) != 0) {
        probe_log("detach: no driver attached to interface %d (errno %d)\n", iface, errno);
        return 0;
    }
    if (ioctl(w->fd, USB_IFACE_DRIVER_DETACH, &iface) != 0) {
        probe_log("detach: USB_IFACE_DRIVER_DETACH interface %d error %d\n", iface, errno);
        return 0;
    }
    probe_log("detach: console driver detached from interface %d\n", iface);
    return 1;
}

/* Gives the wheel back: a re-enumeration makes the console probe it again. */
static void give_back(wheel_t *w, int detached)
{
    if (!detached || w->fd < 0)
        return;
    int zero = 0;
    if (ioctl(w->fd, USB_DEVICEENUMERATE, &zero) == 0)
        probe_log("give back: device re-enumerated\n");
    else
        probe_log("give back: USB_DEVICEENUMERATE error %d - unplug and replug the wheel\n", errno);
}

#ifdef HOOKPROBE
#include "hookprobe_report.h"
#include "wheel_map.h"

static void run_mapper(wheel_t *w)
{
    FILE *out = fopen(PROBE_DIR "/hookprobe.txt", "w");
    if (!out) {
        probe_notify("HookProbe: cannot open report");
        return;
    }
    probe_notify("HookProbe: steer both ways and press both pedals for 30 seconds");
    fputs("ms lx l2 r2\n", out);
    hookprobe hp;
    unsigned invalid = 0;
    hp_start(&hp, probe_ms());
    while (probe_ms() - hp.start_ms < 30000 && !probe_stop_requested()) {
        uint8_t r[REPORT_MAX];
        int n = read_report(w, r);
        /* Each USB read returns at most one report, regardless of byte count. */
        hp_record(&hp, HP_USB, w->fd, n > 0 ? 1 : n);
        if (n < 0) {
            probe_log("USB read error %d\n", n);
            break;
        }
        if (!n)
            continue;
        pad_axes pad = {128, 0, 0};
        if (!wheel_to_pad(r, (size_t)n, &pad, WHEEL_DEFAULTS)) {
            ++invalid;
            continue;
        }
        fprintf(out, "%llu %u %u %u\n", (unsigned long long)(probe_ms() - hp.start_ms),
                pad.lx, pad.l2, pad.r2);
    }
    hp_stop(&hp, probe_ms());
    fprintf(out, "invalid=%u\n", invalid);
    int failed = hp_report(out, &hp) || ferror(out);
    if (fclose(out) || failed)
        probe_notify("HookProbe: report write failed");
}
#else
/* ---------------------------------------------------------------- checklist */

#define CHECKLIST_MS 300000 /* 5 minutes at most */

static void run_checklist(wheel_t *w, int detached)
{
    uint8_t seen[64];
    memset(seen, 0, sizeof(seen));
    size_t done = 0;
    uint8_t rest[REPORT_MAX], unknown_seen[REPORT_MAX], unk[REPORT_MAX];
    memcpy(rest, g_cur, sizeof(rest));
    memset(unknown_seen, 0, sizeof(unknown_seen));

    FILE *raw = fopen(PROBE_DIR "/raw.txt", "w");
    if (raw)
        fputs("# ms  decoded state | raw report (hex)\n", raw);

    probe_notify("WheelProbe: press EVERY button, turn the wheel to both ends, floor each pedal. Any order. "
                 "Each new one gets a toast. %zu to go.%s",
                 G29_CONTROL_COUNT, detached ? "" : " (Console still sees the wheel: wiggle it while holding a button)");

    uint8_t last[REPORT_MAX];
    memset(last, 0, sizeof(last));
    char dec[512], hex[3 * REPORT_MAX + 8];
    const uint64_t t0 = probe_ms();
    uint64_t last_klog = 0;
    while (done < G29_CONTROL_COUNT && probe_ms() - t0 < CHECKLIST_MS && !probe_stop_requested()) {
        if (!poll_report(w) || memcmp(last, g_cur, g_cur_len) == 0)
            continue;
        memcpy(last, g_cur, g_cur_len);
        g29_describe(dec, sizeof(dec), g_cur, g_cur_len);
        if (raw) {
            probe_hex(hex, sizeof(hex), g_cur, g_cur_len);
            fprintf(raw, "%6llu  %s | %s\n", (unsigned long long)(probe_ms() - t0), dec, hex);
        }
        if (probe_ms() - last_klog > 150) { /* live view over klog, ~6 lines a second */
            probe_log_klog_only("%s\n", dec);
            last_klog = probe_ms();
        }
        for (size_t k = 0; k < G29_CONTROL_COUNT; k++) {
            const g29_control_t *c = &G29_CONTROLS[k];
            if (seen[k] || !g29_active(c, g_cur, g_cur_len))
                continue;
            seen[k] = 1;
            done++;
            if (c->kind == G29_BIT)
                probe_notify("OK %s  (byte %u bit 0x%02x)  %zu left", c->name, c->byte, c->mask,
                             G29_CONTROL_COUNT - done);
            else
                probe_notify("OK %s  %zu left", c->name, G29_CONTROL_COUNT - done);
        }
        /* bits no known control explains: a button the layout doesn't know yet */
        if (g29_unknown_bits(g_cur, rest, g_cur_len, unk))
            for (size_t i = 0; i < g_cur_len; i++) {
                const uint8_t fresh = (uint8_t)(unk[i] & ~unknown_seen[i]);
                if (!fresh)
                    continue;
                unknown_seen[i] |= fresh;
                probe_notify("NEW: unknown control at byte %zu bits 0x%02x (%02x -> %02x). Tell me which you pressed",
                             i, fresh, rest[i], g_cur[i]);
            }
    }
    if (raw)
        fclose(raw);

    FILE *sum = fopen(PROBE_DIR "/summary.txt", "w");
    char missing[1024];
    size_t mk = 0;
    missing[0] = 0;
    if (sum)
        fprintf(sum, "# WheelProbe checklist: %zu of %zu controls seen in %llu s (%s access)\n", done,
                G29_CONTROL_COUNT, (unsigned long long)((probe_ms() - t0) / 1000), detached ? "exclusive" : "shared");
    for (size_t k = 0; k < G29_CONTROL_COUNT; k++) {
        const g29_control_t *c = &G29_CONTROLS[k];
        if (sum)
            fprintf(sum, "%s  %-22s byte %2u %s 0x%04x\n", seen[k] ? "OK     " : "MISSING", c->name, c->byte,
                    c->kind == G29_BIT ? "bit " : c->kind == G29_HAT ? "hat " : "axis", c->kind == G29_BIT ? c->mask
                    : c->kind == G29_HAT ? c->mask : c->threshold);
        if (!seen[k] && mk < sizeof(missing) - 40)
            mk += (size_t)snprintf(missing + mk, sizeof(missing) - mk, "%s%s", mk ? ", " : "", c->name);
    }
    for (size_t i = 0; i < REPORT_MAX; i++)
        if (unknown_seen[i] && sum)
            fprintf(sum, "UNKNOWN byte %2zu bits 0x%02x (rest %02x)\n", i, unknown_seen[i], rest[i]);
    if (sum)
        fclose(sum);
    probe_log("checklist: %zu of %zu seen; missing: %s\n", done, G29_CONTROL_COUNT, mk ? missing : "none");
    if (done == G29_CONTROL_COUNT)
        probe_notify("WheelProbe: ALL %zu controls work!", G29_CONTROL_COUNT);
    else
        probe_notify("WheelProbe: %zu of %zu. Missing: %s", done, G29_CONTROL_COUNT, missing);
}

#endif
int main(void)
{
#ifdef HOOKPROBE
    probe_log_open("hookprobe-usb.txt");
#else
    probe_log_open("usb.txt");
    probe_log("WheelProbe USB v2 (checklist) starting (pid %d)\n", getpid());
#endif
    probe_raise_rights();
    unlink(PROBE_DIR "/stop");

    wheel_t w;
    memset(&w, 0, sizeof(w));
    w.fd = -1;
    if (find_wheel(&w) != 0) {
        probe_notify("WheelProbe: no racing wheel found on USB. Plug it in (switch on PS4), power on, and retry.");
        return 1;
    }
#ifdef HOOKPROBE
    if (w.vid != LOGITECH_VID || w.pid != 0xc260) {
        probe_notify("HookProbe: expected a G29 in PS4 mode");
        fs_close(&w);
        return 1;
    }
#endif
    describe_wheel(&w);
    if (w.ep_in < 0) {
        probe_notify("WheelProbe: found %s but no input endpoint. Check /data/wheelprobe/", known_name(w.pid));
        fs_close(&w);
        return 1;
    }
    const int detached = detach_console_driver(&w);
    if (fs_open(&w) != 0) {
        probe_notify("WheelProbe: found %s but cannot read it. Check /data/wheelprobe/", known_name(w.pid));
        give_back(&w, detached);
        fs_close(&w);
        return 1;
    }
#ifdef HOOKPROBE
    run_mapper(&w);
#else
    probe_notify("WheelProbe: %s found%s. Turn the wheel a little to start", known_name(w.pid),
                 detached ? " - the console ignores it until the test ends" : "");
    const uint64_t t0 = probe_ms();
    while (probe_ms() - t0 < 20000 && !g_reports && !probe_stop_requested())
        poll_report(&w);
    if (!g_reports) {
        probe_log("read: no report in 20 s (%u errors)\n", g_errors);
        probe_notify("WheelProbe: wheel opened but sent nothing in 20 s. Check /data/wheelprobe/");
    } else {
        char hex[3 * REPORT_MAX + 8];
        probe_hex(hex, sizeof(hex), g_cur, g_cur_len);
        probe_log("first report (%zu bytes): %s\n", g_cur_len, hex);
        run_checklist(&w, detached);
    }
    probe_log("done: %u reports, %u read errors\n", g_reports, g_errors);
#endif
    /* close our endpoint first, then let the console have the wheel back */
    if (w.fs_ok) {
        struct usb_fs_close c;
        memset(&c, 0, sizeof(c));
        (void)ioctl(w.fd, USB_FS_CLOSE, &c);
        struct usb_fs_uninit u;
        memset(&u, 0, sizeof(u));
        (void)ioctl(w.fd, USB_FS_UNINIT, &u);
        w.fs_ok = 0;
    }
    give_back(&w, detached);
    fs_close(&w);
    probe_notify("WheelProbe: done, wheel handed back to the console. Logs in /data/wheelprobe/");
    return 0;
}
