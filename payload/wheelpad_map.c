/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "wheelpad_map.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRIGGER_PRESSED 32         /* analog trigger value from which the digital L2/R2 bit is set too */
#define COUNTS_PER_DEGREE (65536.0 / 900.0) /* the G29 turns 900 degrees over the 16-bit range */
#define STEER_SPEED_REF 180.0                /* degrees a second at which steer_speed applies in full */
#define STEER_RATE_SMOOTH_S 0.03             /* turning speed is smoothed over about 30 ms */

const char *const WHEEL_SOURCE_NAMES[SRC_COUNT] = {
    "cross", "circle", "square", "triangle", "up", "right", "down", "left",
    "left_paddle", "right_paddle", "l2_button", "r2_button",
    "share", "options", "l3", "r3", "ps",
    "dial_press", "dial_clockwise", "dial_anticlockwise", "minus", "plus",
    "gas", "brake", "clutch",
};

static const struct {
    const char *name;
    uint32_t bits;
} TARGETS[] = {
    {"cross", PAD_CROSS},     {"circle", PAD_CIRCLE},     {"square", PAD_SQUARE},   {"triangle", PAD_TRIANGLE},
    {"up", PAD_UP},           {"right", PAD_RIGHT},       {"down", PAD_DOWN},       {"left", PAD_LEFT},
    {"l1", PAD_L1},           {"r1", PAD_R1},             {"l2", PAD_L2},           {"r2", PAD_R2},
    {"l3", PAD_L3},           {"r3", PAD_R3},             {"options", PAD_OPTIONS}, {"create", PAD_CREATE},
    {"share", PAD_CREATE},    {"ps", PAD_PS},             {"touchpad", PAD_TOUCHPAD},
    {"rs_left", OUT_RS_LEFT}, {"rs_right", OUT_RS_RIGHT}, {"rs_up", OUT_RS_UP},     {"rs_down", OUT_RS_DOWN},
    {"ls_up", OUT_LS_UP},     {"ls_down", OUT_LS_DOWN},   {"none", 0},
};
#define NTARGETS (sizeof(TARGETS) / sizeof(TARGETS[0]))

size_t preset_target_count(void)
{
    return NTARGETS - 1; /* "share" is another name for "create": listed once */
}

const char *preset_target(size_t i, uint32_t *bits)
{
    size_t k = 0;
    for (size_t t = 0; t < NTARGETS; t++) {
        if (!strcmp(TARGETS[t].name, "share"))
            continue;
        if (k++ == i) {
            if (bits)
                *bits = TARGETS[t].bits;
            return TARGETS[t].name;
        }
    }
    return NULL;
}

/* ---------------------------------------------------------------- reading the wheel */

int g29_read(const uint8_t *r, size_t len, wheel_input *in)
{
    static const struct {
        uint8_t byte, mask, src;
    } bits[] = {
        {5, 0x10, SRC_SQUARE},      {5, 0x20, SRC_CROSS},        {5, 0x40, SRC_CIRCLE},
        {5, 0x80, SRC_TRIANGLE},    {6, 0x01, SRC_LEFT_PADDLE},  {6, 0x02, SRC_RIGHT_PADDLE},
        {6, 0x04, SRC_L2_BUTTON},   {6, 0x08, SRC_R2_BUTTON},    {6, 0x10, SRC_SHARE},
        {6, 0x20, SRC_OPTIONS},     {6, 0x40, SRC_L3},           {6, 0x80, SRC_R3},
        {7, 0x01, SRC_PS},          {54, 0x01, SRC_DIAL_PRESS},  {54, 0x02, SRC_DIAL_CCW},
        {54, 0x04, SRC_DIAL_CW},    {54, 0x08, SRC_MINUS},       {54, 0x10, SRC_PLUS},
    };
    /* hat 0..7 clockwise from up */
    static const uint32_t hat[8] = {
        SRC_BIT(SRC_UP),   SRC_BIT(SRC_UP) | SRC_BIT(SRC_RIGHT),  SRC_BIT(SRC_RIGHT), SRC_BIT(SRC_DOWN) | SRC_BIT(SRC_RIGHT),
        SRC_BIT(SRC_DOWN), SRC_BIT(SRC_DOWN) | SRC_BIT(SRC_LEFT), SRC_BIT(SRC_LEFT),  SRC_BIT(SRC_UP) | SRC_BIT(SRC_LEFT),
    };
    if (!r || len < G29_REPORT_LEN || r[0] != G29_REPORT_ID)
        return 0;
    wheel_input w;
    memset(&w, 0, sizeof(w));
    for (size_t i = 0; i < sizeof(bits) / sizeof(bits[0]); i++)
        if (r[bits[i].byte] & bits[i].mask)
            w.held |= SRC_BIT(bits[i].src);
    if ((r[5] & 0x0f) < 8)
        w.held |= hat[r[5] & 0x0f];
    w.steer = (uint16_t)(r[43] | r[44] << 8);
    for (int i = 0; i < 3; i++)
        w.pedal[i] = (uint16_t)(0xffff - (r[45 + 2 * i] | r[46 + 2 * i] << 8));
    *in = w;
    return 1;
}

/* ---------------------------------------------------------------- the dial */

#define DIAL_PRESS_MS 50
#define DIAL_GAP_MS 50
#define DIAL_QUEUE 6
#define DIAL_BITS (SRC_BIT(SRC_DIAL_CW) | SRC_BIT(SRC_DIAL_CCW))

void dial_report(dial_state *d, const wheel_input *in)
{
    const uint32_t now = in->held & DIAL_BITS, fresh = now & ~d->last;
    d->last = now;
    if ((fresh & SRC_BIT(SRC_DIAL_CW)) && d->queued < DIAL_QUEUE)
        d->queued++;
    if ((fresh & SRC_BIT(SRC_DIAL_CCW)) && d->queued > -DIAL_QUEUE)
        d->queued--;
}

uint32_t dial_held(dial_state *d, uint64_t now_ms)
{
    if (now_ms < d->until)
        return d->held;
    if (d->held) { /* released between two clicks */
        d->held = 0;
        d->until = now_ms + DIAL_GAP_MS;
    } else if (d->queued) {
        d->held = SRC_BIT(d->queued > 0 ? SRC_DIAL_CW : SRC_DIAL_CCW);
        d->queued += d->queued > 0 ? -1 : 1;
        d->until = now_ms + DIAL_PRESS_MS;
    }
    return d->held;
}

/* ---------------------------------------------------------------- presets */

void preset_defaults(wheel_preset *p, const char *name)
{
    static const uint32_t straight[SRC_COUNT] = {
        [SRC_CROSS] = PAD_CROSS,          [SRC_CIRCLE] = PAD_CIRCLE,
        [SRC_SQUARE] = PAD_SQUARE,        [SRC_TRIANGLE] = PAD_TRIANGLE,
        [SRC_UP] = PAD_UP,                [SRC_RIGHT] = PAD_RIGHT,
        [SRC_DOWN] = PAD_DOWN,            [SRC_LEFT] = PAD_LEFT,
        [SRC_LEFT_PADDLE] = PAD_L1,       [SRC_RIGHT_PADDLE] = PAD_R1,
        [SRC_L2_BUTTON] = PAD_L2,         [SRC_R2_BUTTON] = PAD_R2,
        [SRC_SHARE] = PAD_CREATE,         [SRC_OPTIONS] = PAD_OPTIONS,
        [SRC_L3] = PAD_L3,                [SRC_R3] = PAD_R3,
        [SRC_PS] = PAD_PS,                [SRC_DIAL_PRESS] = PAD_TOUCHPAD,
        [SRC_DIAL_CW] = PAD_RIGHT,        [SRC_DIAL_CCW] = PAD_LEFT,
        [SRC_MINUS] = OUT_RS_LEFT,        [SRC_PLUS] = OUT_RS_RIGHT,
        [SRC_GAS] = PAD_R2,               [SRC_BRAKE] = PAD_L2,
        [SRC_CLUTCH] = 0,
    };
    memset(p, 0, sizeof(*p));
    snprintf(p->name, sizeof(p->name), "%s", name ? name : "default");
    p->steer_range = 360;
    p->steer_dead = 2;
    p->min_stick = 0;
    p->steer_curve = 100;
    p->steer_speed = 0;
    p->gas_full = p->brake_full = p->clutch_full = 100;
    p->pedal_press = 30;
    memcpy(p->map, straight, sizeof(straight));
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s))
        s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1]))
        *--e = 0;
    return s;
}

/* "l1", "l1+r1", "none". Returns 0 if any part is unknown. */
static int parse_targets(char *v, uint32_t *out)
{
    uint32_t bits = 0;
    for (char *part = strtok(v, "+"); part; part = strtok(NULL, "+")) {
        part = trim(part);
        for (char *c = part; *c; c++)
            *c = (char)tolower((unsigned char)*c);
        size_t i = 0;
        while (i < NTARGETS && strcmp(part, TARGETS[i].name))
            i++;
        if (i == NTARGETS)
            return 0;
        bits |= TARGETS[i].bits;
    }
    *out = bits;
    return 1;
}

static int parse_int(const char *v, int *out)
{
    char *end;
    const long n = strtol(v, &end, 10);
    if (end == v || *trim(end))
        return 0;
    *out = n < -100000 ? -100000 : n > 100000 ? 100000 : (int)n;
    return 1;
}

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* Splits "name = value # comment" in place. Returns 0 for blank / comment-only lines, -1 if malformed. */
static int split_line(char *line, char **name, char **value)
{
    line[strcspn(line, "#")] = 0;
    char *t = trim(line);
    if (!*t)
        return 0;
    char *eq = strchr(t, '=');
    if (!eq)
        return -1;
    *eq = 0;
    *name = trim(t);
    *value = trim(eq + 1);
    for (char *c = *name; *c; c++)
        *c = (char)tolower((unsigned char)*c);
    return **name && **value ? 1 : -1;
}

/* Calls one(ctx, name, value) per setting line; counts the lines one() or the splitter rejected. */
static int each_line(const char *text, int (*one)(void *ctx, char *name, char *value), void *ctx, char *bad,
                     size_t cap)
{
    int nbad = 0;
    size_t used = 0;
    if (bad && cap)
        bad[0] = 0;
    while (text && *text) {
        char line[160], *name, *value;
        const size_t n = strcspn(text, "\r\n");
        snprintf(line, sizeof(line), "%.*s", (int)(n < sizeof(line) ? n : sizeof(line) - 1), text);
        text += n;
        text += strspn(text, "\r\n");
        char shown[48];
        snprintf(shown, sizeof(shown), "%s", trim(line));
        const int k = split_line(line, &name, &value);
        if (k == 0 || (k > 0 && one(ctx, name, value)))
            continue;
        nbad++;
        if (bad && used + 4 < cap)
            used += (size_t)snprintf(bad + used, cap - used, "%s\"%s\"", used ? ", " : "", shown);
    }
    if (bad && used >= cap && cap)
        bad[cap - 1] = 0;
    return nbad;
}

static int preset_line(void *ctx, char *name, char *value)
{
    wheel_preset *p = ctx;
    const struct {
        const char *name;
        int *v, lo, hi;
    } ints[] = {
        {"steer_range", &p->steer_range, 30, 900}, {"steer_dead", &p->steer_dead, 0, 20},
        {"min_stick", &p->min_stick, 0, 50},       {"steer_curve", &p->steer_curve, 40, 250},
        {"steer_speed", &p->steer_speed, 0, 100},
        {"gas_full", &p->gas_full, 10, 100},       {"brake_full", &p->brake_full, 10, 100},
        {"clutch_full", &p->clutch_full, 10, 100}, {"pedal_press", &p->pedal_press, 5, 95},
    };
    if (!strcmp(name, "title")) {
        if (p->ntitles >= PRESET_MAX_TITLES || strlen(value) >= sizeof(p->titles[0]))
            return 0;
        for (char *c = value; *c; c++)
            *c = (char)toupper((unsigned char)*c);
        snprintf(p->titles[p->ntitles++], sizeof(p->titles[0]), "%s", value);
        return 1;
    }
    for (size_t i = 0; i < sizeof(ints) / sizeof(ints[0]); i++)
        if (!strcmp(name, ints[i].name)) {
            int v;
            if (!parse_int(value, &v))
                return 0;
            *ints[i].v = clamp(v, ints[i].lo, ints[i].hi);
            return 1;
        }
    for (int s = 0; s < SRC_COUNT; s++)
        if (!strcmp(name, WHEEL_SOURCE_NAMES[s]))
            return parse_targets(value, &p->map[s]);
    return 0;
}

int preset_parse(const char *text, wheel_preset *p, char *bad, size_t cap)
{
    return each_line(text, preset_line, p, bad, cap);
}

static size_t target_names(uint32_t bits, char *out, size_t cap)
{
    size_t k = 0;
    out[0] = 0;
    for (size_t i = 0; i < NTARGETS && bits; i++)
        if (TARGETS[i].bits && (bits & TARGETS[i].bits) == TARGETS[i].bits && strcmp(TARGETS[i].name, "share")) {
            k += (size_t)snprintf(out + k, cap > k ? cap - k : 0, "%s%s", k ? "+" : "", TARGETS[i].name);
            bits &= ~TARGETS[i].bits;
        }
    if (!k)
        k = (size_t)snprintf(out, cap, "none");
    return k;
}

size_t preset_format(const wheel_preset *p, char *out, size_t cap)
{
    size_t k = 0;
#define PUT(...) k += (size_t)snprintf(out + k, cap > k ? cap - k : 0, __VA_ARGS__)
    for (int i = 0; i < p->ntitles; i++)
        PUT("title = %s\n", p->titles[i]);
    PUT("steer_range = %d\nsteer_dead = %d\nmin_stick = %d\nsteer_curve = %d\nsteer_speed = %d\n", p->steer_range,
        p->steer_dead, p->min_stick, p->steer_curve, p->steer_speed);
    PUT("gas_full = %d\nbrake_full = %d\nclutch_full = %d\npedal_press = %d\n", p->gas_full, p->brake_full,
        p->clutch_full, p->pedal_press);
    for (int s = 0; s < SRC_COUNT; s++) {
        char t[160];
        target_names(p->map[s], t, sizeof(t));
        PUT("%s = %s\n", WHEEL_SOURCE_NAMES[s], t);
    }
#undef PUT
    return k;
}

int preset_for_title(const wheel_preset *presets, int n, const char *title)
{
    int fallback = 0;
    for (int i = 0; i < n; i++) {
        if (!strcmp(presets[i].name, "default"))
            fallback = i;
        for (int t = 0; title && *title && t < presets[i].ntitles; t++)
            if (!strcmp(presets[i].titles[t], title))
                return i;
    }
    return fallback;
}

/* ---------------------------------------------------------------- mapping */

/* Stick from wheel angle: -1 (full left) .. 1 (full right). */
static double steer_from_angle(uint16_t raw, const wheel_preset *p)
{
    const double x = (double)raw - 32768.0;
    const double half = p->steer_range / 2.0 * COUNTS_PER_DEGREE;
    double dead = p->steer_dead * COUNTS_PER_DEGREE;
    if (dead > half / 2) /* a small range with a big dead zone: keep at least half the range for steering */
        dead = half / 2;
    double t = (fabs(x) - dead) / (half - dead);
    if (t <= 0)
        return 0;
    if (t > 1)
        t = 1;
    const double m = p->min_stick / 100.0;
    const double v = m + (1.0 - m) * pow(t, p->steer_curve / 100.0);
    return x < 0 ? -v : v;
}

static uint8_t steer_to_stick(const wheel_input *in, const wheel_preset *p)
{
    double v = steer_from_angle(in->steer, p);
    /* Turning fast adds stick the way you turn (and takes it away when you turn back): steer_speed percent of
     * full stick at STEER_SPEED_REF degrees a second, more above that. Gone once the wheel stops. */
    v += p->steer_speed / 100.0 * in->steer_rate / STEER_SPEED_REF;
    if (v > 1)
        v = 1;
    if (v < -1)
        v = -1;
    const int offset = (int)lround(v * (v < 0 ? 128 : 127));
    return (uint8_t)(128 + offset);
}

void steer_motion_update(steer_motion *m, wheel_input *in, uint64_t now_us)
{
    const double deg = ((double)in->steer - 32768.0) / COUNTS_PER_DEGREE;
    const double dt = m->primed ? (double)(now_us - m->last_us) / 1e6 : 0;
    if (!m->primed || dt <= 0 || dt > 0.2) {
        m->rate = 0; /* first sample, or a gap: start over rather than guess */
    } else {
        const double instant = (deg - m->last_deg) / dt;
        const double a = dt / (STEER_RATE_SMOOTH_S + dt);
        m->rate += a * (instant - m->rate);
    }
    m->primed = 1;
    m->last_deg = deg;
    m->last_us = now_us;
    double r = m->rate;
    if (r > 30000)
        r = 30000;
    if (r < -30000)
        r = -30000;
    in->steer_rate = (int16_t)lround(r);
}

void wheel_map(const wheel_input *in, const wheel_preset *p, pad_state *out)
{
    pad_state s = PAD_NEUTRAL;
    uint32_t outs = 0;
    for (int src = 0; src < SRC_GAS; src++)
        if (in->held & SRC_BIT(src))
            outs |= p->map[src];
    const int full[3] = {p->gas_full, p->brake_full, p->clutch_full};
    for (int i = 0; i < 3; i++) {
        const uint32_t m = p->map[SRC_GAS + i];
        if (!m)
            continue;
        double t = in->pedal[i] / (full[i] * 655.35);
        if (t > 1)
            t = 1;
        const uint8_t analog = (uint8_t)lround(t * 255);
        if ((m & PAD_L2) && analog > s.l2)
            s.l2 = analog;
        if ((m & PAD_R2) && analog > s.r2)
            s.r2 = analog;
        if ((m & ~(PAD_L2 | PAD_R2)) && t * 100 >= p->pedal_press)
            outs |= m & ~(PAD_L2 | PAD_R2);
    }
    if (outs & PAD_L2)
        s.l2 = 255;
    if (outs & PAD_R2)
        s.r2 = 255;
    s.buttons = outs & PAD_BUTTONS & ~(PAD_L2 | PAD_R2);
    if (s.l2 >= TRIGGER_PRESSED)
        s.buttons |= PAD_L2;
    if (s.r2 >= TRIGGER_PRESSED)
        s.buttons |= PAD_R2;
    s.lx = steer_to_stick(in, p);
    if ((outs & OUT_LS_UP) && !(outs & OUT_LS_DOWN))
        s.ly = 0;
    else if ((outs & OUT_LS_DOWN) && !(outs & OUT_LS_UP))
        s.ly = 255;
    if ((outs & OUT_RS_LEFT) && !(outs & OUT_RS_RIGHT))
        s.rx = 0;
    else if ((outs & OUT_RS_RIGHT) && !(outs & OUT_RS_LEFT))
        s.rx = 255;
    if ((outs & OUT_RS_UP) && !(outs & OUT_RS_DOWN))
        s.ry = 0;
    else if ((outs & OUT_RS_DOWN) && !(outs & OUT_RS_UP))
        s.ry = 255;
    *out = s;
}

/* ---------------------------------------------------------------- wheelpad.conf */

static int conf_line(void *ctx, char *name, char *value)
{
    wheelpad_conf *c = ctx;
    if (!strcmp(name, "preset")) {
        if (strlen(value) >= sizeof(c->preset) || value[strspn(value, "abcdefghijklmnopqrstuvwxyz0123456789_-")])
            return 0;
        snprintf(c->preset, sizeof(c->preset), "%s", value);
        return 1;
    }
    if (!strcmp(name, "send_hz")) {
        int v;
        if (!parse_int(value, &v))
            return 0;
        c->send_hz = clamp(v, 30, 250);
        return 1;
    }
    return 0;
}

int wheelpad_conf_parse(const char *text, wheelpad_conf *c)
{
    return each_line(text, conf_line, c, NULL, 0);
}

/* ---------------------------------------------------------------- built-in presets */

/* Written to /data/wheelprobe/presets/ on the first run; the files are what WheelPad uses after that. */
const builtin_preset BUILTIN_PRESETS[] = {
    {"default",
     "# WheelPad preset: default. Used when no other preset lists the running game.\n"
     "# Every wheel button sends the DualSense button with the same label.\n"
     "#\n"
     "# Settings\n"
     "steer_range = 360     # degrees of wheel turn for full stick, 30-900. Lower = quicker steering\n"
     "steer_dead = 2        # degrees ignored each side of centre, 0-20\n"
     "min_stick = 0         # percent the stick jumps to as soon as you steer, 0-50. Beats a game's dead zone\n"
     "steer_curve = 100     # 100 = straight. Lower = more turn near centre, higher = less. 40-250\n"
     "steer_speed = 0       # extra stick while you turn the wheel fast, percent at 180 degrees a second. 0-100\n"
     "gas_full = 100        # percent of pedal travel that counts as floored, 10-100\n"
     "brake_full = 100\n"
     "clutch_full = 100\n"
     "pedal_press = 30      # percent of travel where a pedal mapped to a button presses it, 5-95\n"
     "#\n"
     "# Wheel control = what the DualSense sends. Targets: cross circle square triangle up down left right\n"
     "# l1 r1 l2 r2 l3 r3 options create ps touchpad rs_left rs_right rs_up rs_down ls_up ls_down none.\n"
     "# Join targets with + to send several. A pedal mapped to l2 or r2 is analog.\n"
     "gas = r2\n"
     "brake = l2\n"
     "clutch = none\n"
     "cross = cross\n"
     "circle = circle\n"
     "square = square\n"
     "triangle = triangle\n"
     "up = up\n"
     "down = down\n"
     "left = left\n"
     "right = right\n"
     "left_paddle = l1\n"
     "right_paddle = r1\n"
     "l2_button = l2\n"
     "r2_button = r2\n"
     "share = create\n"
     "options = options\n"
     "l3 = l3\n"
     "r3 = r3\n"
     "ps = ps\n"
     "dial_press = touchpad\n"
     "dial_clockwise = right\n"
     "dial_anticlockwise = left\n"
     "minus = rs_left\n"
     "plus = rs_right\n"},
    {"mariokart",
     "# WheelPad preset: Mario Kart 8 Deluxe in Prospero Eden (PPSA99016).\n"
     "# Eden has one title ID for every Switch game, so this preset applies to all of them.\n"
     "# Anything not listed here is as in default.conf.\n"
     "title = PPSA99016\n"
     "\n"
     "# Full lock with a small turn, so one hand can stay on the drift paddle:\n"
     "# full stick at 20 degrees each way, about 40 % at 5 degrees and 65 % at 10.\n"
     "steer_range = 40\n"
     "steer_dead = 1\n"
     "min_stick = 20       # Eden and the game both ignore small stick moves; this skips that\n"
     "steer_curve = 80     # a little more turn near the centre\n"
     "steer_speed = 25     # a quick flick adds a little; you never need to spin the wheel\n"
     "\n"
     "# Mario Kart accelerates with Switch A and brakes with B, which are buttons, not triggers.\n"
     "# Eden puts Switch A on Circle and B on Cross. If the gas pedal brakes, swap these two.\n"
     "gas = circle\n"
     "brake = cross\n"
     "pedal_press = 15\n"
     "\n"
     "left_paddle = l1     # use item\n"
     "right_paddle = r1    # hop and drift\n"},
    {"gta6",
     "# WheelPad preset: GTA 6 (PPSA38500).\n"
     "# Anything not listed here is as in default.conf.\n"
     "title = PPSA38500\n"
     "\n"
     "steer_range = 240\n"
     "steer_dead = 1\n"
     "min_stick = 12       # GTA ignores small stick moves; this skips that dead zone\n"
     "\n"
     "# Guns on the paddle shifters. From a car GTA aims with L1 and shoots with R1.\n"
     "# R1 is also the handbrake while you are not aiming.\n"
     "left_paddle = l1     # aim\n"
     "right_paddle = r1    # shoot\n"
     "\n"
     "# On foot GTA aims with L2 and shoots with R2: the brake and gas pedals, or the\n"
     "# L2 and R2 buttons on the wheel.\n"
     "gas = r2\n"
     "brake = l2\n"
     "brake_full = 85      # full brake a little before the pedal bottoms out\n"},
};
const size_t BUILTIN_PRESET_COUNT = sizeof(BUILTIN_PRESETS) / sizeof(BUILTIN_PRESETS[0]);

/* Built-in presets as earlier versions wrote them. A file on the console that still matches one was never
 * edited, so WheelPad replaces it with the current version. */
const builtin_preset RETIRED_PRESETS[] = {
    /* 2.0.0 */
    {"mariokart",
     "# WheelPad preset: Mario Kart 8 Deluxe in Prospero Eden (PPSA99016).\n"
     "# Eden has one title ID for every Switch game, so this preset applies to all of them.\n"
     "# Anything not listed here is as in default.conf.\n"
     "title = PPSA99016\n"
     "\n"
     "# Karts steer with small stick moves, so full lock comes quickly.\n"
     "steer_range = 150\n"
     "steer_dead = 1\n"
     "min_stick = 10       # Eden and the game both ignore small stick moves; this skips that\n"
     "\n"
     "# Mario Kart accelerates with Switch A and brakes with B, which are buttons, not triggers.\n"
     "# Eden puts Switch A on Circle and B on Cross. If the gas pedal brakes, swap these two.\n"
     "gas = circle\n"
     "brake = cross\n"
     "pedal_press = 15\n"
     "\n"
     "left_paddle = l1     # use item\n"
     "right_paddle = r1    # hop and drift\n"},
    /* 2.0.0 and 2.1.0 */
    {"default",
     "# WheelPad preset: default. Used when no other preset lists the running game.\n"
     "# Every wheel button sends the DualSense button with the same label.\n"
     "#\n"
     "# Settings\n"
     "steer_range = 360     # degrees of wheel turn for full stick, 90-900. Lower = quicker steering\n"
     "steer_dead = 2        # degrees ignored each side of centre, 0-20\n"
     "min_stick = 0         # percent the stick jumps to as soon as you steer, 0-50. Beats a game's dead zone\n"
     "steer_curve = 100     # 100 = straight. Lower = more turn near centre, higher = less. 40-250\n"
     "gas_full = 100        # percent of pedal travel that counts as floored, 10-100\n"
     "brake_full = 100\n"
     "clutch_full = 100\n"
     "pedal_press = 30      # percent of travel where a pedal mapped to a button presses it, 5-95\n"
     "#\n"
     "# Wheel control = what the DualSense sends. Targets: cross circle square triangle up down left right\n"
     "# l1 r1 l2 r2 l3 r3 options create ps touchpad rs_left rs_right rs_up rs_down ls_up ls_down none.\n"
     "# Join targets with + to send several. A pedal mapped to l2 or r2 is analog.\n"
     "gas = r2\n"
     "brake = l2\n"
     "clutch = none\n"
     "cross = cross\n"
     "circle = circle\n"
     "square = square\n"
     "triangle = triangle\n"
     "up = up\n"
     "down = down\n"
     "left = left\n"
     "right = right\n"
     "left_paddle = l1\n"
     "right_paddle = r1\n"
     "l2_button = l2\n"
     "r2_button = r2\n"
     "share = create\n"
     "options = options\n"
     "l3 = l3\n"
     "r3 = r3\n"
     "ps = ps\n"
     "dial_press = touchpad\n"
     "dial_clockwise = right\n"
     "dial_anticlockwise = left\n"
     "minus = rs_left\n"
     "plus = rs_right\n"},
    /* 2.1.0 */
    {"mariokart",
     "# WheelPad preset: Mario Kart 8 Deluxe in Prospero Eden (PPSA99016).\n"
     "# Eden has one title ID for every Switch game, so this preset applies to all of them.\n"
     "# Anything not listed here is as in default.conf.\n"
     "title = PPSA99016\n"
     "\n"
     "# Karts steer with small stick moves, so small wheel turns count for a lot:\n"
     "# full stick at 45 degrees each way, half stick at about 10 degrees.\n"
     "steer_range = 90\n"
     "steer_dead = 1\n"
     "min_stick = 20       # Eden and the game both ignore small stick moves; this skips that\n"
     "steer_curve = 60     # more turn near the centre\n"
     "\n"
     "# Mario Kart accelerates with Switch A and brakes with B, which are buttons, not triggers.\n"
     "# Eden puts Switch A on Circle and B on Cross. If the gas pedal brakes, swap these two.\n"
     "gas = circle\n"
     "brake = cross\n"
     "pedal_press = 15\n"
     "\n"
     "left_paddle = l1     # use item\n"
     "right_paddle = r1    # hop and drift\n"},
    /* 2.2.0 */
    {"default",
     "# WheelPad preset: default. Used when no other preset lists the running game.\n"
     "# Every wheel button sends the DualSense button with the same label.\n"
     "#\n"
     "# Settings\n"
     "steer_range = 360     # degrees of wheel turn for full stick, 90-900. Lower = quicker steering\n"
     "steer_dead = 2        # degrees ignored each side of centre, 0-20\n"
     "min_stick = 0         # percent the stick jumps to as soon as you steer, 0-50. Beats a game's dead zone\n"
     "steer_curve = 100     # 100 = straight. Lower = more turn near centre, higher = less. 40-250\n"
     "steer_speed = 0       # extra stick while you turn the wheel fast, percent at 180 degrees a second. 0-100\n"
     "gas_full = 100        # percent of pedal travel that counts as floored, 10-100\n"
     "brake_full = 100\n"
     "clutch_full = 100\n"
     "pedal_press = 30      # percent of travel where a pedal mapped to a button presses it, 5-95\n"
     "#\n"
     "# Wheel control = what the DualSense sends. Targets: cross circle square triangle up down left right\n"
     "# l1 r1 l2 r2 l3 r3 options create ps touchpad rs_left rs_right rs_up rs_down ls_up ls_down none.\n"
     "# Join targets with + to send several. A pedal mapped to l2 or r2 is analog.\n"
     "gas = r2\n"
     "brake = l2\n"
     "clutch = none\n"
     "cross = cross\n"
     "circle = circle\n"
     "square = square\n"
     "triangle = triangle\n"
     "up = up\n"
     "down = down\n"
     "left = left\n"
     "right = right\n"
     "left_paddle = l1\n"
     "right_paddle = r1\n"
     "l2_button = l2\n"
     "r2_button = r2\n"
     "share = create\n"
     "options = options\n"
     "l3 = l3\n"
     "r3 = r3\n"
     "ps = ps\n"
     "dial_press = touchpad\n"
     "dial_clockwise = right\n"
     "dial_anticlockwise = left\n"
     "minus = rs_left\n"
     "plus = rs_right\n"},
    /* 2.2.0 */
    {"mariokart",
     "# WheelPad preset: Mario Kart 8 Deluxe in Prospero Eden (PPSA99016).\n"
     "# Eden has one title ID for every Switch game, so this preset applies to all of them.\n"
     "# Anything not listed here is as in default.conf.\n"
     "title = PPSA99016\n"
     "\n"
     "# Karts steer with small stick moves, so small wheel turns count for a lot:\n"
     "# full stick at 45 degrees each way, half stick at about 10 degrees.\n"
     "steer_range = 90\n"
     "steer_dead = 1\n"
     "min_stick = 20       # Eden and the game both ignore small stick moves; this skips that\n"
     "steer_curve = 60     # more turn near the centre\n"
     "steer_speed = 60     # a quick turn of the wheel turns the kart harder, for as long as you keep turning\n"
     "\n"
     "# Mario Kart accelerates with Switch A and brakes with B, which are buttons, not triggers.\n"
     "# Eden puts Switch A on Circle and B on Cross. If the gas pedal brakes, swap these two.\n"
     "gas = circle\n"
     "brake = cross\n"
     "pedal_press = 15\n"
     "\n"
     "left_paddle = l1     # use item\n"
     "right_paddle = r1    # hop and drift\n"},
};
const size_t RETIRED_PRESET_COUNT = sizeof(RETIRED_PRESETS) / sizeof(RETIRED_PRESETS[0]);

int preset_is_retired(const char *name, const char *text)
{
    for (size_t i = 0; i < RETIRED_PRESET_COUNT; i++)
        if (!strcmp(RETIRED_PRESETS[i].name, name) && !strcmp(RETIRED_PRESETS[i].text, text))
            return 1;
    return 0;
}
