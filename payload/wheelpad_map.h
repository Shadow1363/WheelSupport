/* SPDX-License-Identifier: GPL-3.0-or-later */
/* G29 report -> DualSense state, plus the settings file. No console calls: host-testable. */
#pragma once

#include "wheel_map.h"

/* DualSense button bits as the virtual pad report carries them (from AnyController, GPL-3.0). */
#define PAD_L3 0x00000002u
#define PAD_R3 0x00000004u
#define PAD_OPTIONS 0x00000008u
#define PAD_UP 0x00000010u
#define PAD_RIGHT 0x00000020u
#define PAD_DOWN 0x00000040u
#define PAD_LEFT 0x00000080u
#define PAD_L2 0x00000100u
#define PAD_R2 0x00000200u
#define PAD_L1 0x00000400u
#define PAD_R1 0x00000800u
#define PAD_TRIANGLE 0x00001000u
#define PAD_CIRCLE 0x00002000u
#define PAD_CROSS 0x00004000u
#define PAD_SQUARE 0x00008000u
#define PAD_PS 0x00010000u
#define PAD_TOUCHPAD 0x00100000u
#define PAD_CREATE 0x00200000u /* AnyController lists this one as unverified */

typedef struct {
    uint32_t buttons;
    uint8_t lx, ly, rx, ry; /* 128 = centre */
    uint8_t l2, r2;
    uint8_t reserved[2]; /* explicit padding, so states can be compared with memcmp */
} pad_state;

#define PAD_NEUTRAL ((pad_state){0, 128, 128, 128, 128, 0, 0, {0, 0}})

/* What the settings file holds, in human units. */
typedef struct {
    int steer_range; /* degrees lock to lock for full stick, 90..900 */
    int steer_dead;  /* degrees ignored each side of centre, 0..20 */
    int min_stick;   /* percent of stick travel to jump to outside the dead zone, 0..50 */
    int gas_full;    /* percent of pedal travel that counts as floored, 10..100 */
    int brake_full;
} pad_settings;

#define PAD_SETTINGS_DEFAULT ((pad_settings){360, 2, 0, 100, 100})

/* Applies "name = value" lines ('#' starts a comment) to s; values are clamped to their range.
 * Returns the number of lines that weren't understood. */
int pad_settings_parse(const char *text, pad_settings *s);

wheel_config pad_settings_config(const pad_settings *s);

/* The dial pulses for only 3-8 ms per click, shorter than a game's frame. This turns every click into a
 * D-pad press a game can see, and queues fast clicks (opposite ones cancel out). Zero-initialise. */
typedef struct {
    int queued; /* clicks still to play: > 0 clockwise, < 0 anticlockwise */
    uint8_t last;
    uint32_t button;
    uint64_t until;
} dial_state;

void dial_report(dial_state *d, const uint8_t *r); /* every G29 input report */
uint32_t dial_buttons(dial_state *d, uint64_t now_ms); /* PAD_LEFT, PAD_RIGHT or 0 for this frame */

/* Everything except the dial's clicks. Returns 0 (and leaves *out alone) if r is not a G29 input report. */
int g29_to_dualsense(const uint8_t *r, size_t len, const wheel_config *cfg, pad_state *out);
