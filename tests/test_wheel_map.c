/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "wheel_map.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    uint8_t r[64] = {1, [44]=128, [45]=255, [46]=255, [47]=255, [48]=255};
    wheel_config c = WHEEL_DEFAULTS;
    pad_axes p = {128, 0, 0};
    assert(wheel_to_pad(r, 64, &p, c) && p.lx == 128 && !p.l2 && !p.r2);
    int last = 0;
    for (int i = 0; i <= 65535; i++) {
        r[43] = i;
        r[44] = i >> 8;
        p.lx = 128;
        assert(wheel_to_pad(r, 64, &p, c) && p.lx >= last);
        if (i <= 32768 - c.half_range) assert(!p.lx);
        if (i >= 32768 + c.half_range) assert(p.lx == 255);
        if (i >= 32256 && i <= 33280) assert(p.lx == 128);
        last = p.lx;
    }
    p = (pad_axes){60, 150, 0};
    r[46] = 127;
    r[48] = 127;
    c.gas_full = 32768;
    assert(wheel_to_pad(r, 64, &p, c) && p.lx == 60 && p.r2 == 255 && p.l2 == 150);
    p.l2 = 0;
    assert(wheel_to_pad(r, 64, &p, c) && p.l2 == 128);
    assert(!wheel_to_pad(r, 63, &p, c));
    c.dead_zone = c.half_range;
    assert(!wheel_to_pad(r, 64, &p, c));
    puts("Wheel mapping passed");
}
