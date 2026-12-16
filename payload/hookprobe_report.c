// SPDX-License-Identifier: GPL-3.0-or-later
#include "hookprobe_report.h"
#include <inttypes.h>

int hp_report(FILE *out, const hookprobe *p)
{
    if (!out || !p || p->active)
        return -1;

    uint64_t duration = p->end_ms > p->start_ms ? p->end_ms - p->start_ms : 0;
    if (fprintf(out, "duration_ms=%" PRIu64 " dropped_calls=%" PRIu64 "\n",
                duration, p->dropped) < 0 ||
        fputs("api handle calls samples errors calls_per_second\n", out) == EOF)
        return -1;

    for (size_t i = 0; i < p->used; ++i) {
        const hp_counter *row = &p->rows[i];
        if (fprintf(out, "%s %d %" PRIu64 " %" PRIu64 " %" PRIu64 " ",
                    row->api == HP_STATE ? "state" : row->api == HP_USB ? "usb" : "queue", row->handle,
                    row->calls, row->samples, row->errors) < 0)
            return -1;
        if (duration) {
            if (fprintf(out, "%.2f\n", hp_calls_per_second(p, i)) < 0)
                return -1;
        } else if (fputs("n/a\n", out) == EOF) {
            return -1;
        }
    }
    return 0;
}
