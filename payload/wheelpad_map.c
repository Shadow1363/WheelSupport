/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "wheelpad_map.h"

#include <stdio.h>
#include <string.h>

#define TRIGGER_PRESSED 32 /* analog trigger value from which the digital L2/R2 bit is set too */

int pad_settings_parse(const char *text, pad_settings *s)
{
    const struct {
        const char *name;
        int *value, min, max;
    } keys[] = {
        {"steer_range", &s->steer_range, 90, 900}, {"steer_dead", &s->steer_dead, 0, 20},
        {"min_stick", &s->min_stick, 0, 50},       {"gas_full", &s->gas_full, 10, 100},
        {"brake_full", &s->brake_full, 10, 100},
    };
    int bad = 0;
    while (*text) {
        char line[128], name[32], extra;
        const size_t n = strcspn(text, "\r\n");
        snprintf(line, sizeof(line), "%.*s", (int)(n < sizeof(line) ? n : sizeof(line) - 1), text);
        text += n;
        text += strspn(text, "\r\n");
        line[strcspn(line, "#")] = 0;
        if (!line[strspn(line, " \t")])
            continue;
        int v, known = 0;
        if (sscanf(line, " %31[a-z_] = %d %c", name, &v, &extra) == 2)
            for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
                if (!strcmp(name, keys[i].name)) {
                    *keys[i].value = v < keys[i].min ? keys[i].min : v > keys[i].max ? keys[i].max : v;
                    known = 1;
                }
        bad += !known;
    }
    return bad;
}

wheel_config pad_settings_config(const pad_settings *s)
{
    /* the wheel turns 900 degrees over the 16-bit range */
    wheel_config c = WHEEL_DEFAULTS;
    c.half_range = s->steer_range * 32767 / 900;
    c.dead_zone = s->steer_dead * 65535 / 900;
    c.min_stick = s->min_stick * 127 / 100;
    c.gas_full = s->gas_full * 65535 / 100;
    c.brake_full = s->brake_full * 65535 / 100;
    return c;
}

#define DIAL_PRESS_MS 50
#define DIAL_GAP_MS 50
#define DIAL_QUEUE 6

void dial_report(dial_state *d, const uint8_t *r)
{
    const uint8_t now = r[54] & 0x06, fresh = (uint8_t)(now & ~d->last);
    d->last = now;
    if ((fresh & 0x04) && d->queued < DIAL_QUEUE)
        d->queued++;
    if ((fresh & 0x02) && d->queued > -DIAL_QUEUE)
        d->queued--;
}

uint32_t dial_buttons(dial_state *d, uint64_t now_ms)
{
    if (now_ms < d->until)
        return d->button;
    if (d->button) { /* released between two clicks */
        d->button = 0;
        d->until = now_ms + DIAL_GAP_MS;
    } else if (d->queued) {
        d->button = d->queued > 0 ? PAD_RIGHT : PAD_LEFT;
        d->queued += d->queued > 0 ? -1 : 1;
        d->until = now_ms + DIAL_PRESS_MS;
    }
    return d->button;
}

int g29_to_dualsense(const uint8_t *r, size_t len, const wheel_config *cfg, pad_state *out)
{
    static const struct {
        uint8_t byte, mask;
        uint32_t pad;
    } buttons[] = {
        {5, 0x10, PAD_SQUARE}, {5, 0x20, PAD_CROSS},   {5, 0x40, PAD_CIRCLE}, {5, 0x80, PAD_TRIANGLE},
        {6, 0x01, PAD_L1},     {6, 0x02, PAD_R1},      {6, 0x10, PAD_CREATE}, {6, 0x20, PAD_OPTIONS},
        {6, 0x40, PAD_L3},     {6, 0x80, PAD_R3},      {7, 0x01, PAD_PS},
        {54, 0x01, PAD_TOUCHPAD}, /* the G29 has no touchpad: the red dial's press stands in */
    };
    /* hat 0..7 clockwise from up */
    static const uint32_t hat[8] = {PAD_UP,   PAD_UP | PAD_RIGHT,  PAD_RIGHT, PAD_DOWN | PAD_RIGHT,
                                    PAD_DOWN, PAD_DOWN | PAD_LEFT, PAD_LEFT,  PAD_UP | PAD_LEFT};

    pad_axes axes = {128, 0, 0};
    if (!wheel_to_pad(r, len, &axes, *cfg))
        return 0;

    pad_state p = PAD_NEUTRAL;
    p.lx = axes.lx;
    p.l2 = (r[6] & 0x04) ? 255 : axes.l2; /* the L2/R2 buttons act as a floored trigger */
    p.r2 = (r[6] & 0x08) ? 255 : axes.r2;
    for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++)
        if (r[buttons[i].byte] & buttons[i].mask)
            p.buttons |= buttons[i].pad;
    if ((r[5] & 0x0f) < 8)
        p.buttons |= hat[r[5] & 0x0f];
    if (p.l2 >= TRIGGER_PRESSED)
        p.buttons |= PAD_L2;
    if (p.r2 >= TRIGGER_PRESSED)
        p.buttons |= PAD_R2;
    /* Minus / Plus: camera left / right */
    if (r[54] & 0x08)
        p.rx = 0;
    else if (r[54] & 0x10)
        p.rx = 255;
    *out = p;
    return 1;
}
