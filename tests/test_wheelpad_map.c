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

static pad_state map(const uint8_t *r, const wheel_preset *p)
{
    wheel_input in;
    pad_state s;
    assert(g29_read(r, 64, &in));
    wheel_map(&in, p, &s);
    return s;
}

static void expect_button(int byte, int value, uint32_t want, const wheel_preset *p)
{
    uint8_t r[64];
    rest(r);
    r[byte] = (uint8_t)value;
    const pad_state s = map(r, p);
    if (s.buttons != want) {
        fprintf(stderr, "byte %d = %#x: buttons %#x, want %#x\n", byte, value, s.buttons, want);
        abort();
    }
}

static wheel_preset builtin(const char *name)
{
    wheel_preset p;
    preset_defaults(&p, name);
    for (size_t i = 0; i < BUILTIN_PRESET_COUNT; i++)
        if (!strcmp(BUILTIN_PRESETS[i].name, name)) {
            char bad[256];
            const int n = preset_parse(BUILTIN_PRESETS[i].text, &p, bad, sizeof(bad));
            if (n) {
                fprintf(stderr, "built-in %s: %d bad lines: %s\n", name, n, bad);
                abort();
            }
            return p;
        }
    abort();
}

static void floor_pedal(uint8_t *r, int i)
{
    r[45 + 2 * i] = r[46 + 2 * i] = 0;
}

int main(int argc, char **argv)
{
    wheel_preset d;
    preset_defaults(&d, "default");
    uint8_t r[64];
    rest(r);
    pad_state p = map(r, &d), n = PAD_NEUTRAL;
    assert(!memcmp(&p, &n, sizeof(p)));

    /* the default.conf text says exactly what preset_defaults does */
    wheel_preset fromfile = builtin("default");
    assert(!memcmp(&fromfile, &d, sizeof(d)));
    /* and formatting a preset reads back the same */
    for (size_t i = 0; i < BUILTIN_PRESET_COUNT; i++) {
        wheel_preset a = builtin(BUILTIN_PRESETS[i].name), b;
        char text[4096];
        assert(preset_format(&a, text, sizeof(text)) < sizeof(text));
        preset_defaults(&b, BUILTIN_PRESETS[i].name);
        assert(preset_parse(text, &b, NULL, 0) == 0 && !memcmp(&a, &b, sizeof(a)));
    }

    /* default: every button straight through */
    static const int hats[8][2] = {{0, PAD_UP}, {1, PAD_UP | PAD_RIGHT}, {2, PAD_RIGHT}, {3, PAD_RIGHT | PAD_DOWN},
                                   {4, PAD_DOWN}, {5, PAD_DOWN | PAD_LEFT}, {6, PAD_LEFT}, {7, PAD_LEFT | PAD_UP}};
    for (int i = 0; i < 8; i++)
        expect_button(5, hats[i][0], (uint32_t)hats[i][1], &d);
    expect_button(5, 0x18, PAD_SQUARE, &d);
    expect_button(5, 0x28, PAD_CROSS, &d);
    expect_button(5, 0x48, PAD_CIRCLE, &d);
    expect_button(5, 0x88, PAD_TRIANGLE, &d);
    expect_button(6, 0x01, PAD_L1, &d);
    expect_button(6, 0x02, PAD_R1, &d);
    expect_button(6, 0x04, PAD_L2, &d);
    expect_button(6, 0x08, PAD_R2, &d);
    expect_button(6, 0x10, PAD_CREATE, &d);
    expect_button(6, 0x20, PAD_OPTIONS, &d);
    expect_button(6, 0x40, PAD_L3, &d);
    expect_button(6, 0x80, PAD_R3, &d);
    expect_button(7, 0x01, PAD_PS, &d);
    expect_button(54, 0x01, PAD_TOUCHPAD, &d);
    rest(r);
    r[54] = 0x08;
    assert(map(r, &d).rx == 0);
    r[54] = 0x10;
    assert(map(r, &d).rx == 255);
    r[54] = 0x18; /* both: cancel out */
    assert(map(r, &d).rx == 128);

    /* default pedals: gas is analog R2, brake analog L2, clutch nothing */
    rest(r);
    floor_pedal(r, 0);
    p = map(r, &d);
    assert(p.r2 == 255 && p.l2 == 0 && p.buttons == PAD_R2);
    rest(r);
    r[47] = 0xff;
    r[48] = 0xbf; /* brake a quarter down */
    p = map(r, &d);
    assert(p.l2 > 60 && p.l2 < 68 && p.buttons == PAD_L2);
    rest(r);
    floor_pedal(r, 2);
    p = map(r, &d);
    assert(!memcmp(&p, &n, sizeof(p)));

    /* the dial: three quick clockwise clicks become three separate presses of at least 50 ms */
    dial_state ds = {0};
    wheel_input in;
    rest(r);
    for (int i = 0; i < 3; i++) {
        r[54] = 0x04;
        g29_read(r, 64, &in);
        dial_report(&ds, &in);
        dial_report(&ds, &in); /* still held: not another click */
        r[54] = 0;
        g29_read(r, 64, &in);
        dial_report(&ds, &in);
    }
    int presses = 0, held = 0;
    uint32_t was = 0;
    for (uint64_t t = 1000; t < 2000; t++) {
        const uint32_t b = dial_held(&ds, t);
        assert(b == 0 || b == SRC_BIT(SRC_DIAL_CW));
        presses += b && !was;
        held += b != 0;
        was = b;
    }
    assert(presses == 3 && held == 150 && !was);
    in.held = SRC_BIT(SRC_DIAL_CCW);
    dial_report(&ds, &in);
    assert(dial_held(&ds, 3000) == SRC_BIT(SRC_DIAL_CCW) && dial_held(&ds, 3050) == 0);
    in.held = SRC_BIT(SRC_DIAL_CW);
    in.pedal[0] = in.pedal[1] = in.pedal[2] = 0;
    in.steer = 32768;
    wheel_map(&in, &d, &p);
    assert(p.buttons == PAD_RIGHT);

    /* steering stays monotonic, centred and reaches both ends for every allowed setting */
    wheel_preset s = d;
    for (s.steer_range = 30; s.steer_range <= 900; s.steer_range += 30)
        for (s.steer_dead = 0; s.steer_dead <= 20; s.steer_dead += 10)
            for (s.min_stick = 0; s.min_stick <= 50; s.min_stick += 25)
                for (s.steer_curve = 40; s.steer_curve <= 250; s.steer_curve += 70) {
                    int last = -1;
                    rest(r);
                    for (int x = 0; x <= 0xffff; x += 7) {
                        r[43] = (uint8_t)x;
                        r[44] = (uint8_t)(x >> 8);
                        const int lx = map(r, &s).lx;
                        assert(lx >= last);
                        last = lx;
                        if (x == 0)
                            assert(lx == 0);
                    }
                    assert(last == 255);
                    r[43] = 0;
                    r[44] = 0x80;
                    assert(map(r, &s).lx == 128);
                }
    /* min_stick: a turn just past the dead zone already gives that much stick */
    s = d;
    s.min_stick = 20;
    rest(r);
    r[43] = 0x00;
    r[44] = 0x83; /* 0x8300: ~5 degrees right */
    assert(map(r, &s).lx >= 128 + 25);
    /* curve below 100 gives more stick for the same small turn */
    s = d;
    const int straight = map(r, &s).lx;
    s.steer_curve = 60;
    assert(map(r, &s).lx > straight);

    /* Mario Kart: pedals are Circle and Cross buttons, not triggers */
    wheel_preset mk = builtin("mariokart");
    assert(mk.ntitles == 1 && !strcmp(mk.titles[0], "PPSA99016") && mk.steer_range == 40 && mk.min_stick == 20 &&
           mk.steer_curve == 80);
    /* Mario Kart: full lock at 20 degrees each way, so no spinning the wheel while holding a drift */
    {
        const struct { double degrees; int min_lx, max_lx; } turns[] = {
            {3, 128 + 36, 128 + 48}, {5, 128 + 48, 128 + 60}, {10, 128 + 76, 128 + 88}, {20, 255, 255}, {45, 255, 255}};
        for (size_t i = 0; i < sizeof(turns) / sizeof(turns[0]); i++) {
            const unsigned raw = 32768 + (unsigned)(turns[i].degrees * 65536.0 / 900.0);
            rest(r);
            r[43] = raw & 0xff;
            r[44] = raw >> 8;
            const int lx = map(r, &mk).lx;
            if (lx < turns[i].min_lx || lx > turns[i].max_lx) {
                fprintf(stderr, "mariokart at %.0f degrees: lx %d\n", turns[i].degrees, lx);
                return 1;
            }
        }
    }
    /* steer_speed: turning fast adds stick; holding still or the default preset does not */
    {
        assert(mk.steer_speed == 25 && builtin("default").steer_speed == 0 && builtin("gta6").steer_speed == 0);
        steer_motion m;
        memset(&m, 0, sizeof(m));
        wheel_input w;
        memset(&w, 0, sizeof(w));
        uint64_t t = 1000000;
        double deg = 0;
        /* hold still: no speed */
        for (int i = 0; i < 20; i++, t += 8000) {
            w.steer = (uint16_t)(32768 + deg * 65536.0 / 900.0);
            steer_motion_update(&m, &w, t);
        }
        assert(w.steer_rate == 0);
        /* turn right at 180 degrees a second for 80 ms (to 14.4 degrees): speed builds to about 180 */
        for (int i = 0; i < 10; i++, t += 8000) {
            deg += 180 * 0.008;
            w.steer = (uint16_t)(32768 + deg * 65536.0 / 900.0);
            steer_motion_update(&m, &w, t);
        }
        if (w.steer_rate < 150 || w.steer_rate > 185) {
            fprintf(stderr, "steer_rate after a 180 deg/s turn: %d\n", w.steer_rate);
            return 1;
        }
        pad_state fast, still;
        wheel_map(&w, &mk, &fast);
        wheel_input held = w;
        held.steer_rate = 0;
        wheel_map(&held, &mk, &still);
        assert(still.lx < 255 && fast.lx >= still.lx + 20); /* the quick turn gives more than the angle held */
        /* stop: within 150 ms the extra stick is gone */
        for (int i = 0; i < 19; i++, t += 8000)
            steer_motion_update(&m, &w, t);
        assert(abs(w.steer_rate) <= 2);
        wheel_map(&w, &mk, &fast);
        assert(abs(fast.lx - still.lx) <= 1);
        /* turning back towards centre quickly gives less stick than holding that angle */
        w.steer_rate = -180;
        wheel_map(&w, &mk, &fast);
        assert(fast.lx <= still.lx - 20);
        /* the default preset ignores speed */
        const wheel_preset d0 = builtin("default");
        w.steer_rate = 400;
        wheel_map(&w, &d0, &fast);
        held.steer_rate = 0;
        wheel_map(&held, &d0, &still);
        assert(fast.lx == still.lx);
        /* a gap in updates (wheel unplugged) starts over instead of seeing a huge jump */
        deg = -200;
        w.steer = (uint16_t)(32768 + deg * 65536.0 / 900.0);
        steer_motion_update(&m, &w, t + 500000);
        assert(w.steer_rate == 0);
    }
    /* a mariokart.conf as 2.0.0 wrote it gets replaced; an edited one, or the current one, does not */
    {
        const char *current = NULL;
        for (size_t i = 0; i < BUILTIN_PRESET_COUNT; i++)
            if (!strcmp(BUILTIN_PRESETS[i].name, "mariokart"))
                current = BUILTIN_PRESETS[i].text;
        assert(current && !preset_is_retired("mariokart", current));
        static const char v200_start[] = "# WheelPad preset: Mario Kart 8 Deluxe in Prospero Eden (PPSA99016).\n";
        extern const builtin_preset RETIRED_PRESETS[];
        const char *old = RETIRED_PRESETS[0].text;
        assert(!strncmp(old, v200_start, sizeof(v200_start) - 1) && strstr(old, "steer_range = 150\n"));
        assert(preset_is_retired("mariokart", old) && !preset_is_retired("gta6", old));
        char edited[4096];
        snprintf(edited, sizeof(edited), "%s# my change\n", old);
        assert(!preset_is_retired("mariokart", edited));
        /* the 2.1.0 mariokart.conf and the 2.0.0/2.1.0 default.conf are retired too */
        assert(strstr(RETIRED_PRESETS[2].text, "steer_range = 90\n") && preset_is_retired("mariokart", RETIRED_PRESETS[2].text));
        assert(!strcmp(RETIRED_PRESETS[1].name, "default") && preset_is_retired("default", RETIRED_PRESETS[1].text));
        /* and the 2.2.0 ones */
        assert(!strcmp(RETIRED_PRESETS[3].name, "default") && strstr(RETIRED_PRESETS[3].text, "steer_speed = 0 "));
        assert(!strcmp(RETIRED_PRESETS[4].name, "mariokart") && strstr(RETIRED_PRESETS[4].text, "steer_speed = 60 "));
        for (size_t i = 0; i < BUILTIN_PRESET_COUNT; i++)
            assert(!preset_is_retired(BUILTIN_PRESETS[i].name, BUILTIN_PRESETS[i].text));
    }
    rest(r);
    floor_pedal(r, 0);
    p = map(r, &mk);
    assert(p.buttons == PAD_CIRCLE && p.r2 == 0 && p.l2 == 0);
    rest(r);
    r[45] = 0xff;
    r[46] = 0xe0; /* gas 12 % down: not yet */
    assert(map(r, &mk).buttons == 0);
    r[46] = 0xc0; /* 25 %: pressed */
    assert(map(r, &mk).buttons == PAD_CIRCLE);
    rest(r);
    floor_pedal(r, 1);
    assert(map(r, &mk).buttons == PAD_CROSS);
    expect_button(6, 0x02, PAD_R1, &mk); /* drift */
    expect_button(5, 0x28, PAD_CROSS, &mk); /* the wheel's own buttons still work */

    /* GTA 6: guns on the paddles, analog pedals */
    wheel_preset gta = builtin("gta6");
    assert(gta.ntitles == 1 && !strcmp(gta.titles[0], "PPSA38500"));
    expect_button(6, 0x01, PAD_L1, &gta);
    expect_button(6, 0x03, PAD_L1 | PAD_R1, &gta);
    rest(r);
    floor_pedal(r, 0);
    assert(map(r, &gta).r2 == 255);
    rest(r);
    r[47] = 0xff;
    r[48] = 0x20; /* brake 87 % down: already full */
    assert(map(r, &gta).l2 == 255 && map(r, &d).l2 < 255);

    /* choosing a preset by the running game */
    wheel_preset all[3] = {gta, d, mk};
    assert(preset_for_title(all, 3, "PPSA99016") == 2);
    assert(preset_for_title(all, 3, "PPSA38500") == 0);
    assert(preset_for_title(all, 3, "PPSA99303") == 1);
    assert(preset_for_title(all, 3, "") == 1);

    /* preset files: remaps, combos, bad lines reported, values clamped */
    wheel_preset c = d;
    char bad[256];
    assert(preset_parse("# hi\r\n left_paddle = L1 + R2 # both\r\n\ngas=cross\nsteer_range = 5000\n"
                        "title = ppsa12345\nclutch = rs_up\n",
                        &c, bad, sizeof(bad)) == 0);
    assert(c.map[SRC_LEFT_PADDLE] == (PAD_L1 | PAD_R2) && c.map[SRC_GAS] == PAD_CROSS && c.steer_range == 900);
    assert(c.ntitles == 1 && !strcmp(c.titles[0], "PPSA12345") && c.map[SRC_CLUTCH] == OUT_RS_UP);
    assert(preset_parse("nonsense\nfoo = 3\nsteer_dead = x\ncross = jump\ncross =\n", &c, bad, sizeof(bad)) == 5);
    assert(strstr(bad, "\"cross = jump\"") && c.map[SRC_CROSS] == PAD_CROSS && c.steer_dead == 2);
    rest(r);
    r[6] = 0x01;
    p = map(r, &c);
    assert(p.buttons == (PAD_L1 | PAD_R2) && p.r2 == 255);

    /* wheelpad.conf */
    wheelpad_conf conf = WHEELPAD_CONF_DEFAULT;
    assert(wheelpad_conf_parse("preset = gta6\nsend_hz = 1000\n", &conf) == 0);
    assert(!strcmp(conf.preset, "gta6") && conf.send_hz == 250);
    assert(wheelpad_conf_parse("preset = ../x\nsteer_range = 200\n", &conf) == 2 && !strcmp(conf.preset, "gta6"));

    assert(!g29_read(r, 63, &in));
    r[0] = 2;
    assert(!g29_read(r, 64, &in));
    puts("wheelpad mapping passed");

    if (argc < 2)
        return 0;
    /* replay a real capture through the default and Mario Kart presets */
    FILE *f = fopen(argv[1], "r");
    assert(f);
    char line[1024];
    unsigned count = 0;
    uint32_t buttons = 0, mk_buttons = 0;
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
        if (k != 64 || !g29_read(r, k, &in))
            continue;
        count++;
        dial_report(&rd, &in);
        in.held = (in.held & ~(SRC_BIT(SRC_DIAL_CW) | SRC_BIT(SRC_DIAL_CCW))) | dial_held(&rd, strtoul(line, NULL, 10));
        wheel_map(&in, &d, &p);
        buttons |= p.buttons;
        if (p.lx < lo) lo = p.lx;
        if (p.lx > hi) hi = p.lx;
        if (p.rx < rlo) rlo = p.rx;
        if (p.rx > rhi) rhi = p.rx;
        if (p.l2 > l2) l2 = p.l2;
        if (p.r2 > r2) r2 = p.r2;
        wheel_map(&in, &mk, &p);
        mk_buttons |= p.buttons;
    }
    fclose(f);
    printf("%u reports: buttons %08x, LX %d..%d, RX %d..%d, L2 max %d, R2 max %d\n", count, buttons, lo, hi, rlo, rhi,
           l2, r2);
    assert(count && buttons == PAD_BUTTONS && lo == 0 && hi == 255 && rlo == 0 && rhi == 255 && l2 == 255 && r2 == 255);
    assert((mk_buttons & (PAD_CIRCLE | PAD_CROSS)) == (PAD_CIRCLE | PAD_CROSS));
    puts("capture replay passed: every DualSense control reached");
    return 0;
}
