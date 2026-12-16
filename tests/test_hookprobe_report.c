// SPDX-License-Identifier: GPL-3.0-or-later
#include "hookprobe_report.h"
#include <assert.h>
#include <string.h>

int main(void)
{
    hookprobe p;
    FILE *out = tmpfile();
    assert(out);
    hp_start(&p, 100);
    assert(hp_report(out, &p) == -1 && ftell(out) == 0);
    hp_record(&p, HP_STATE, 4, 0);
    hp_record(&p, HP_QUEUE, 4, 3);
    hp_record(&p, HP_QUEUE, 4, -7);
    hp_stop(&p, 2100);
    assert(hp_report(out, &p) == 0);
    rewind(out);
    char buf[4096] = {0};
    assert(fread(buf, 1, sizeof(buf)-1, out) > 0);
    assert(strcmp(buf, "duration_ms=2000 dropped_calls=0\n"
                       "api handle calls samples errors calls_per_second\n"
                       "state 4 1 1 0 0.50\n"
                       "queue 4 2 3 1 1.00\n") == 0);
    rewind(out);
    hp_start(&p, 100);
    for (int i = 0; i < 33; ++i)
        hp_record(&p, HP_STATE, i, 0);
    hp_stop(&p, 99);
    assert(hp_report(out, &p) == 0);
    rewind(out);
    assert(fgets(buf, sizeof(buf), out));
    assert(strcmp(buf, "duration_ms=0 dropped_calls=1\n") == 0);
    assert(fgets(buf, sizeof(buf), out));
    assert(fgets(buf, sizeof(buf), out));
    assert(strcmp(buf, "state 0 1 1 0 n/a\n") == 0);
    assert(fclose(out) == 0);
    puts("HookProbe report tests passed");
}
