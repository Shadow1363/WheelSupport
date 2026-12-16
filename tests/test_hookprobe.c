// SPDX-License-Identifier: GPL-3.0-or-later
#include "hookprobe.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    hookprobe p;
    hp_start(&p, 100);
    for (int i = 0; i < 120; ++i)
        assert(hp_record(&p, HP_STATE, 4, 0) == 0);
    assert(hp_record(&p, HP_QUEUE, 4, 3) == 3);
    assert(hp_record(&p, HP_QUEUE, 4, 0) == 0);
    assert(hp_record(&p, HP_QUEUE, 4, -7) == -7);
    assert(hp_record(&p, HP_STATE, 8, -1) == -1);
    hp_stop(&p, 2100);
    assert(hp_record(&p, HP_STATE, 4, 0) == 0);
    hp_stop(&p, 3100);
    assert(p.used == 3 && p.rows[0].samples == 120);
    assert(hp_calls_per_second(&p, 0) == 60);
    assert(p.rows[1].samples == 3 && p.rows[1].calls == 3 && p.rows[1].errors == 1);
    assert(p.rows[2].errors == 1 && !p.rows[2].samples);
    hp_start(&p, 42);
    for (int i = 0; i < 33; ++i)
        hp_record(&p, HP_STATE, i, 0);
    hp_record(&p, HP_STATE, 0, 0);
    hp_stop(&p, 42);
    assert(p.dropped == 1 && p.used == 32 && p.rows[0].calls == 2);
    assert(hp_calls_per_second(&p, 0) == 0);
    puts("HookProbe host tests passed");
}
