// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <stddef.h>

// One instance per polling thread. Inspect after stopping on the same thread.
typedef enum { HP_STATE, HP_QUEUE, HP_USB } hp_api;
typedef struct {
    int handle;
    hp_api api;
    uint64_t calls, samples, errors;
} hp_counter;
typedef struct {
    hp_counter rows[32];
    size_t used;
    uint64_t dropped, start_ms, end_ms;
    int active;
} hookprobe;

static inline void hp_start(hookprobe *p, uint64_t now_ms)
{
    *p = (hookprobe){.start_ms = now_ms, .active = 1};
}

// Record the result of an existing controller read. Never accesses the input buffer.
static inline int hp_record(hookprobe *p, hp_api api, int handle, int result)
{
    if (!p->active)
        return result;
    size_t i = 0;
    while (i < p->used && (p->rows[i].handle != handle || p->rows[i].api != api))
        ++i;
    if (i == p->used) {
        if (i == sizeof(p->rows) / sizeof(p->rows[0])) {
            ++p->dropped;
            return result;
        }
        p->rows[p->used++] = (hp_counter){.handle = handle, .api = api};
    }
    hp_counter *row = &p->rows[i];
    ++row->calls;
    if (result < 0)
        ++row->errors;
    else
        row->samples += api == HP_STATE ? 1 : result;
    return result;
}

static inline void hp_stop(hookprobe *p, uint64_t now_ms)
{
    if (p->active) {
        p->end_ms = now_ms;
        p->active = 0;
    }
}

static inline double hp_calls_per_second(const hookprobe *p, size_t i)
{
    if (p->active || i >= p->used || p->end_ms <= p->start_ms)
        return 0;
    return 1000.0 * p->rows[i].calls / (p->end_ms - p->start_ms);
}
