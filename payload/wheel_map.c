/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "wheel_map.h"
#include <stdlib.h>

static int axis(const uint8_t *p)
{
    return p[0] | (p[1] << 8);
}

static uint8_t pedal(int travel, int full, int current)
{
    int value = travel >= full ? 255 : (travel * 255 + full / 2) / full;
    return value > current ? value : current;
}

int wheel_to_pad(const uint8_t *r, size_t len, pad_axes *pad, wheel_config c)
{
    if (!r || !pad || len != G29_REPORT_LEN || r[0] != G29_REPORT_ID ||
        c.dead_zone < 0 || c.half_range <= c.dead_zone || c.half_range > 32767 ||
        c.min_stick < 0 || c.min_stick > 100 || c.stick_override < 0 || c.stick_override > 128 ||
        c.gas_full < 1 || c.gas_full > 65535 || c.brake_full < 1 || c.brake_full > 65535)
        return 0;

    if (abs(pad->lx - 128) <= c.stick_override) {
        int x = axis(r + 43) - 32768;
        int span = c.half_range - c.dead_zone;
        int d = abs(x) - c.dead_zone;
        d = d < 0 ? 0 : d > span ? span : d;
        int reach = (x < 0 ? 128 : 127) - c.min_stick;
        int offset = d ? c.min_stick + (d * reach + span / 2) / span : 0;
        pad->lx = 128 + (x < 0 ? -offset : offset);
    }
    pad->r2 = pedal(65535 - axis(r + 45), c.gas_full, pad->r2);
    pad->l2 = pedal(65535 - axis(r + 47), c.brake_full, pad->l2);
    return 1;
}
