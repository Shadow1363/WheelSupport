/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Usage: test_wheelpad_map [raw.txt]   (raw.txt: a wheelprobe-usb capture to replay) */
#include "wheelpad_map.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void rest(uint8_t *r)
{
    memset(r, 0, 64);
    r[0] = 1;
    memset(r + 1, 0x80, 4);
    r[5] = 8;
    r[44] = 0x80;
    memset(r + 45, 0xff, 6);
}

static pad_state map(const uint8_t *r, const wheel_config *c)
{
    pad_state p;
    assert(g29_to_dualsense(r, 64, c, &p));
    return p;
}

static void expect_button(int byte, int value, uint32_t want, const wheel_config *c)
{
    uint8_t r[64];
    rest(r);
    r[byte] = (uint8_t)value;
    assert(map(r, c).buttons == want);
}

int main(int argc, char **argv)
{
    pad_settings s = PAD_SETTINGS_DEFAULT;
    wheel_config c = pad_settings_config(&s);
    uint8_t r[64];
    rest(r);
    pad_state p = map(r, &c), n = PAD_NEUTRAL;
    assert(!memcmp(&p, &n, sizeof(p)));

    static const int hats[8][2] = {{0, PAD_UP}, {1, PAD_UP | PAD_RIGHT}, {2, PAD_RIGHT}, {3, PAD_RIGHT | PAD_DOWN},
                                   {4, PAD_DOWN}, {5, PAD_DOWN | PAD_LEFT}, {6, PAD_LEFT}, {7, PAD_LEFT | PAD_UP}};
    for (int i = 0; i < 8; i++)
        expect_button(5, hats[i][0], (uint32_t)hats[i][1], &c);
    expect_button(5, 0x18, PAD_SQUARE, &c);
    expect_button(5, 0x28, PAD_CROSS, &c);
    expect_button(5, 0x48, PAD_CIRCLE, &c);
    expect_button(5, 0x88, PAD_TRIANGLE, &c);
    expect_button(6, 0x01, PAD_L1, &c);
    expect_button(6, 0x02, PAD_R1, &c);
    expect_button(6, 0x04, PAD_L2, &c);
    expect_button(6, 0x08, PAD_R2, &c);
    expect_button(6, 0x10, PAD_CREATE, &c);
    expect_button(6, 0x20, PAD_OPTIONS, &c);
    expect_button(6, 0x40, PAD_L3, &c);
    expect_button(6, 0x80, PAD_R3, &c);
    expect_button(7, 0x01, PAD_PS, &c);
    expect_button(54, 0x01, PAD_TOUCHPAD, &c);

    /* dial: three quick clockwise clicks become three separate presses of at least 50 ms */
    dial_state d = {0};
    rest(r);
    for (int i = 0; i < 3; i++) {
        r[54] = 0x04;
        dial_report(&d, r);
        dial_report(&d, r); /* still held: not another click */
        r[54] = 0;
        dial_report(&d, r);
    }
    int presses = 0, held = 0;
    uint32_t was = 0;
    for (uint64_t t = 1000; t < 2000; t++) {
        const uint32_t b = dial_buttons(&d, t);
        assert(b == 0 || b == PAD_RIGHT);
        presses += b && !was;
        held += b != 0;
        was = b;
    }
    assert(presses == 3 && held == 150 && !was);
    r[54] = 0x02;
    dial_report(&d, r);
    assert(dial_buttons(&d, 3000) == PAD_LEFT && dial_buttons(&d, 3050) == 0);
    rest(r);
    r[54] = 0x08;
    assert(map(r, &c).rx == 0);
    r[54] = 0x10;
    assert(map(r, &c).rx == 255);

    /* pedals: gas is R2, brake is L2, clutch does nothing */
    rest(r);
    r[45] = r[46] = 0;
    p = map(r, &c);
    assert(p.r2 == 255 && p.l2 == 0 && p.buttons == PAD_R2);
    rest(r);
    r[47] = r[48] = 0;
    p = map(r, &c);
    assert(p.l2 == 255 && p.r2 == 0 && p.buttons == PAD_L2);
    rest(r);
    r[49] = r[50] = 0;
    p = map(r, &c);
    assert(!memcmp(&p, &n, sizeof(p)));

    /* steering stays monotonic and reaches both ends for every allowed setting */
    for (s.steer_range = 90; s.steer_range <= 900; s.steer_range += 10)
        for (s.steer_dead = 0; s.steer_dead <= 20; s.steer_dead += 5)
            for (s.min_stick = 0; s.min_stick <= 50; s.min_stick += 25) {
                c = pad_settings_config(&s);
                int last = -1;
                rest(r);
                for (int x = 0; x <= 0xffff; x += 15) {
                    r[43] = (uint8_t)x;
                    r[44] = (uint8_t)(x >> 8);
                    p = map(r, &c);
                    assert(p.lx >= last);
                    last = p.lx;
                    if (x == 0)
                        assert(p.lx == 0);
                }
                assert(last == 255);
            }

    /* settings file */
    s = PAD_SETTINGS_DEFAULT;
    assert(pad_settings_parse("# hi\r\nsteer_range = 270 # ok\r\n\n  min_stick=20\ngas_full = 5\nbrake_full = 900", &s) == 0);
    assert(s.steer_range == 270 && s.min_stick == 20 && s.gas_full == 10 && s.brake_full == 100 && s.steer_dead == 2);
    assert(pad_settings_parse("nonsense\nfoo = 3\nsteer_dead = x\nsteer_range = 200 9\n", &s) == 4);
    assert(s.steer_range == 270 && s.steer_dead == 2);
    assert(!g29_to_dualsense(r, 63, &c, &p));
    r[0] = 2;
    assert(!g29_to_dualsense(r, 64, &c, &p));
    puts("wheelpad mapping passed");

    if (argc < 2)
        return 0;
    FILE *f = fopen(argv[1], "r");
    assert(f);
    s = PAD_SETTINGS_DEFAULT;
    c = pad_settings_config(&s);
    char line[1024];
    unsigned count = 0;
    uint32_t buttons = 0;
    dial_state rd = {0};
    int lo = 255, hi = 0, l2 = 0, r2 = 0, rlo = 128, rhi = 128;
    while (fgets(line, sizeof(line), f)) {
        char *q = strrchr(line, '|');
        if (line[0] == '#' || !q)
            continue;
        q++;
        size_t k = 0;
        for (char *e; k < 64; k++, q = e) {
            const unsigned long v = strtoul(q, &e, 16);
            if (e == q)
                break;
            r[k] = (uint8_t)v;
        }
        if (k != 64 || !g29_to_dualsense(r, k, &c, &p))
            continue;
        count++;
        dial_report(&rd, r);
        buttons |= p.buttons | dial_buttons(&rd, strtoul(line, NULL, 10));
        if (p.lx < lo) lo = p.lx;
        if (p.lx > hi) hi = p.lx;
        if (p.rx < rlo) rlo = p.rx;
        if (p.rx > rhi) rhi = p.rx;
        if (p.l2 > l2) l2 = p.l2;
        if (p.r2 > r2) r2 = p.r2;
    }
    fclose(f);
    printf("%u reports: buttons %08x, LX %d..%d, RX %d..%d, L2 max %d, R2 max %d\n", count, buttons, lo, hi, rlo, rhi, l2, r2);
    const uint32_t all = PAD_L3 | PAD_R3 | PAD_OPTIONS | PAD_UP | PAD_RIGHT | PAD_DOWN | PAD_LEFT | PAD_L2 | PAD_R2 |
                         PAD_L1 | PAD_R1 | PAD_TRIANGLE | PAD_CIRCLE | PAD_CROSS | PAD_SQUARE | PAD_PS | PAD_TOUCHPAD | PAD_CREATE;
    assert(count && buttons == all && lo == 0 && hi == 255 && rlo == 0 && rhi == 255 && l2 == 255 && r2 == 255);
    puts("capture replay passed: every DualSense control reached");
    return 0;
}
