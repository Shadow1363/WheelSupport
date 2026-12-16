/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WheelProbe (libScePad) - EXPERIMENTAL. Reads the wheel the way a game does:
 * libScePad's special port (type 2), device class 6, scePadDeviceClassParseData.
 * Offsets are the ones VIVR measured on 13.60 inside GTA's process.
 *
 * VIVR saw libScePad hang or kill its standalone launcher payload on 13.60, so
 * every step is logged (and fsync'd) BEFORE it runs: if this payload freezes,
 * the last line of /data/wheelprobe/pad.txt names the call that did it.
 * A hung payload is just a stuck process; reboot the console to clear it.
 *
 * Runs for 90 s (or until /data/wheelprobe/stop exists) and logs every change. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "probe_common.h"

int32_t sceUserServiceInitialize(void *params);
int32_t sceUserServiceGetForegroundUser(int32_t *user);
int32_t sceUserServiceGetLoginUserIdList(int32_t ids[4]);
int32_t scePadInit(void);
int32_t scePadOpen(int32_t user, int32_t type, int32_t index, const void *param);
int32_t scePadGetHandle(int32_t user, int32_t type, int32_t index);
int32_t scePadClose(int32_t handle);
int32_t scePadReadState(int32_t handle, void *data);
int32_t scePadGetControllerInformation(int32_t handle, void *info);
int32_t scePadDeviceClassParseData(int32_t handle, const void *data, void *out);
int32_t scePadDeviceClassGetExtendedInformation(int32_t handle, void *info);

#define PAD_TYPE_SPECIAL 2
#define CLASS_WHEEL 6
#define RUN_MS 90000

#define STEP(call_text) probe_log("step: %s ...\n", call_text)

static int32_t open_special(int32_t user, int32_t index)
{
    char what[96];
    snprintf(what, sizeof(what), "scePadOpen(user %#x, type 2, index %d)", (unsigned)user, index);
    STEP(what);
    int32_t h = scePadOpen(user, PAD_TYPE_SPECIAL, index, NULL);
    if ((uint32_t)h == 0x80920004u) { /* already open */
        STEP("scePadGetHandle");
        h = scePadGetHandle(user, PAD_TYPE_SPECIAL, index);
    }
    probe_log("  -> handle %#x\n", (unsigned)h);
    if (h < 0)
        return h;
    uint8_t info[0x100];
    memset(info, 0, sizeof(info));
    STEP("scePadGetControllerInformation");
    const int32_t rc = scePadGetControllerInformation(h, info);
    int32_t cls = -1;
    memcpy(&cls, info + 0x10, 4);
    char hex[3 * 0x40 + 8];
    probe_hex(hex, sizeof(hex), info, 0x40);
    probe_log("  -> %#x, connected %u, device class %d%s\n  info: %s\n", (unsigned)rc, info[0x0c], cls,
              cls == CLASS_WHEEL ? " (steering wheel)" : "", hex);
    if (cls == CLASS_WHEEL) {
        uint8_t ext[0x40];
        memset(ext, 0, sizeof(ext));
        STEP("scePadDeviceClassGetExtendedInformation");
        const int32_t xr = scePadDeviceClassGetExtendedInformation(h, ext);
        uint16_t rot = 0;
        memcpy(&rot, ext + 0x0a, 2);
        probe_hex(hex, sizeof(hex), ext, 0x14);
        probe_log("  -> %#x, capability %#x, full rotation %u deg\n  ext: %s\n", (unsigned)xr, ext[0x08], rot, hex);
    }
    return cls == CLASS_WHEEL ? h : -1;
}

int main(void)
{
    probe_log_open("pad.txt");
    probe_log("WheelProbe libScePad (experimental) starting (pid %d)\n", getpid());
    probe_raise_rights();
    unlink(PROBE_DIR "/stop");

    STEP("sceUserServiceInitialize");
    probe_log("  -> %#x\n", (unsigned)sceUserServiceInitialize(NULL));
    STEP("scePadInit");
    probe_log("  -> %#x\n", (unsigned)scePadInit());

    int32_t fg = -1, ids[4] = {-1, -1, -1, -1};
    STEP("sceUserServiceGetForegroundUser");
    probe_log("  -> %#x, user %#x\n", (unsigned)sceUserServiceGetForegroundUser(&fg), (unsigned)fg);
    sceUserServiceGetLoginUserIdList(ids);
    probe_log("logged-in users: %#x %#x %#x %#x\n", (unsigned)ids[0], (unsigned)ids[1], (unsigned)ids[2],
              (unsigned)ids[3]);

    int32_t h = open_special(fg, 0);
    if (h < 0)
        h = open_special(fg, 1);
    for (int i = 0; h < 0 && i < 4; i++)
        if (ids[i] != -1 && ids[i] != fg)
            h = open_special(ids[i], 0);
    if (h < 0) {
        probe_notify("WheelProbe pad: no steering wheel on the special port. Press the wheel's PS button, pick your "
                     "user, retry");
        return 1;
    }
    probe_notify("WheelProbe pad: wheel open. Use every control for 90 s");

    uint8_t d[0x400], c[0x40], last_d[0x10], last_c[0x18];
    memset(last_d, 0, sizeof(last_d));
    memset(last_c, 0, sizeof(last_c));
    unsigned reads = 0, lines = 0;
    const uint64_t end = probe_ms() + RUN_MS;
    STEP("read loop (scePadReadState + scePadDeviceClassParseData every 4 ms)");
    while (probe_ms() < end && !probe_stop_requested()) {
        memset(c, 0, sizeof(c));
        const int32_t rr = scePadReadState(h, d);
        if (rr != 0) {
            probe_log("read: %#x - stopping\n", (unsigned)rr);
            break;
        }
        reads++;
        const int32_t pr = d[0x4c] ? scePadDeviceClassParseData(h, d, c) : -1;
        if (memcmp(last_d, d, sizeof(last_d)) || memcmp(last_c, c, sizeof(last_c))) {
            memcpy(last_d, d, sizeof(last_d));
            memcpy(last_c, c, sizeof(last_c));
            uint32_t buttons;
            float angle;
            uint16_t raw, gas, brake, clutch, hand;
            memcpy(&buttons, d, 4);
            memcpy(&angle, c + 0x08, 4);
            memcpy(&raw, c + 0x0c, 2);
            memcpy(&gas, c + 0x0e, 2);
            memcpy(&brake, c + 0x10, 2);
            memcpy(&clutch, c + 0x12, 2);
            memcpy(&hand, c + 0x14, 2);
            probe_log_quiet("buttons %08x angle %8.2f raw %5u gas %5u brake %5u clutch %5u hand %5u gear %u "
                            "dial %02x parse %#x\n",
                            buttons & 0x7fffffffu, (double)angle, raw, gas, brake, clutch, hand, c[0x16], d[0x77],
                            (unsigned)pr);
            lines++;
        }
        usleep(4000);
    }
    probe_log("done: %u reads, %u changes logged\n", reads, lines);
    scePadClose(h);
    probe_notify("WheelProbe pad: done. Log in /data/wheelprobe/pad.txt");
    return 0;
}
