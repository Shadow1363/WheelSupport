/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "g29_layout.h"

#include <stdio.h>
#include <string.h>

#define AXIS_EDGE 0x0c00 /* within ~5 % of the end of travel */

const g29_control_t G29_CONTROLS[] = {
    {"Steering full LEFT", G29_AXIS_LOW, 43, 0, AXIS_EDGE},
    {"Steering full RIGHT", G29_AXIS_HIGH, 43, 0, 0xffff - AXIS_EDGE},
    {"Gas pedal (full)", G29_AXIS_LOW, 45, 0, AXIS_EDGE},
    {"Brake pedal (full)", G29_AXIS_LOW, 47, 0, AXIS_EDGE},
    {"Clutch pedal (full)", G29_AXIS_LOW, 49, 0, AXIS_EDGE},
    {"Cross", G29_BIT, 5, 0x20, 0},
    {"Circle", G29_BIT, 5, 0x40, 0},
    {"Square", G29_BIT, 5, 0x10, 0},
    {"Triangle", G29_BIT, 5, 0x80, 0},
    {"D-pad Up", G29_HAT, 5, 0, 0},
    {"D-pad Right", G29_HAT, 5, 2, 0},
    {"D-pad Down", G29_HAT, 5, 4, 0},
    {"D-pad Left", G29_HAT, 5, 6, 0},
    {"Left paddle (L1)", G29_BIT, 6, 0x01, 0},
    {"Right paddle (R1)", G29_BIT, 6, 0x02, 0},
    {"L2", G29_BIT, 6, 0x04, 0},
    {"R2", G29_BIT, 6, 0x08, 0},
    {"Share", G29_BIT, 6, 0x10, 0},
    {"Options", G29_BIT, 6, 0x20, 0},
    {"L3", G29_BIT, 6, 0x40, 0},
    {"R3", G29_BIT, 6, 0x80, 0},
    {"PS button", G29_BIT, 7, 0x01, 0},
    {"Dial press (Enter)", G29_BIT, 54, 0x01, 0},
    {"Dial clockwise", G29_BIT, 54, 0x04, 0},
    {"Dial anticlockwise", G29_BIT, 54, 0x02, 0},
    {"Minus (-)", G29_BIT, 54, 0x08, 0},
    {"Plus (+)", G29_BIT, 54, 0x10, 0},
};
const size_t G29_CONTROL_COUNT = sizeof(G29_CONTROLS) / sizeof(G29_CONTROLS[0]);

static uint16_t u16(const uint8_t *r, size_t i)
{
    return (uint16_t)(r[i] | r[i + 1] << 8);
}

int g29_active(const g29_control_t *c, const uint8_t *r, size_t len)
{
    if (len < G29_REPORT_LEN || r[0] != G29_REPORT_ID)
        return 0;
    switch (c->kind) {
    case G29_BIT:
        return (r[c->byte] & c->mask) != 0;
    case G29_HAT:
        return (r[c->byte] & 0x0f) == c->mask;
    case G29_AXIS_LOW:
        return u16(r, c->byte) < c->threshold;
    case G29_AXIS_HIGH:
        return u16(r, c->byte) > c->threshold;
    }
    return 0;
}

size_t g29_unknown_bits(const uint8_t *r, const uint8_t *rest, size_t len, uint8_t *out)
{
    uint8_t known[G29_REPORT_LEN];
    memset(known, 0, sizeof(known));
    for (size_t k = 0; k < G29_CONTROL_COUNT; k++) {
        const g29_control_t *c = &G29_CONTROLS[k];
        if (c->kind == G29_BIT)
            known[c->byte] |= c->mask;
        else if (c->kind == G29_HAT)
            known[c->byte] |= 0x0f;
        else
            known[c->byte] = known[c->byte + 1] = 0xff;
    }
    size_t n = 0;
    for (size_t i = 0; i < len && i < G29_REPORT_LEN; i++) {
        out[i] = (uint8_t)((r[i] ^ rest[i]) & ~known[i]);
        if (out[i])
            n++;
    }
    return n;
}

void g29_describe(char *out, size_t cap, const uint8_t *r, size_t len)
{
    if (!cap)
        return;
    if (len < G29_REPORT_LEN || r[0] != G29_REPORT_ID) {
        snprintf(out, cap, "(not a G29 input report: id %02x, %zu bytes)", len ? r[0] : 0, len);
        return;
    }
    int k = snprintf(out, cap, "steer %5u gas %5u brake %5u clutch %5u |", u16(r, 43), 0xffffu - u16(r, 45),
                     0xffffu - u16(r, 47), 0xffffu - u16(r, 49));
    for (size_t i = 0; i < G29_CONTROL_COUNT && k > 0 && (size_t)k < cap; i++) {
        const g29_control_t *c = &G29_CONTROLS[i];
        if (c->kind != G29_AXIS_LOW && c->kind != G29_AXIS_HIGH && g29_active(c, r, len))
            k += snprintf(out + k, cap - (size_t)k, " %s", c->name);
    }
}
