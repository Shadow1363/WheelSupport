/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "g29_layout.h"

typedef struct {
    uint8_t lx, l2, r2;
} pad_axes;

typedef struct {
    int half_range, dead_zone, stick_override;
    int gas_full, brake_full; /* travel from rest, 1..65535 */
    int min_stick; /* stick offset just outside the dead zone, 0..100: skips a game's own dead zone */
} wheel_config;

#define WHEEL_DEFAULTS ((wheel_config){13107, 512, 24, 65535, 65535, 0})

/* Supply fresh controller axes for every report. Returns 0 on invalid input. */
int wheel_to_pad(const uint8_t *r, size_t len, pad_axes *pad, wheel_config cfg);
