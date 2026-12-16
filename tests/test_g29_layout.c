/* Replays a real capture (tests/raw.txt from wheelprobe-usb v1: "ms  hex bytes") through the G29 decoder.
 *   cc -Wall -Wextra -Werror -Ipayload tests/test_g29_layout.c payload/g29_layout.c -o /tmp/t && /tmp/t tests/raw.txt */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "g29_layout.h"

static void synthetic(void)
{
    /* the at-rest report captured on the console */
    static const uint8_t rest[64] = {0x01, 0x80, 0x80, 0x80, 0x80, 0x08, [43] = 0x0f, 0x7f, 0xff, 0xff, 0xff,
                                     0xff, 0xff, 0xff, 0x00, 0xff, 0xff};
    uint8_t r[64], unk[64];
    char d[256];
    for (size_t k = 0; k < G29_CONTROL_COUNT; k++)
        assert(!g29_active(&G29_CONTROLS[k], rest, 64));
    assert(g29_unknown_bits(rest, rest, 64, unk) == 0);

    memcpy(r, rest, 64);
    r[5] = 0x28; /* Cross + hat released */
    g29_describe(d, sizeof(d), r, 64);
    assert(strstr(d, " Cross") && !strstr(d, "Circle") && !strstr(d, "D-pad"));
    r[5] = 0x04; /* D-pad down */
    g29_describe(d, sizeof(d), r, 64);
    assert(strstr(d, "D-pad Down"));
    r[45] = r[46] = 0; /* gas floored */
    assert(g29_active(&G29_CONTROLS[2], r, 64));
    r[20] = 0x40; /* a bit nobody knows */
    assert(g29_unknown_bits(r, rest, 64, unk) == 1 && unk[20] == 0x40);
    r[0] = 0x02; /* wrong report ID: nothing decodes */
    assert(!g29_active(&G29_CONTROLS[2], r, 64));
}

int main(int argc, char **argv)
{
    synthetic();
    if (argc < 2) {
        puts("synthetic ok (pass tests/raw.txt to replay a capture)");
        return 0;
    }
    FILE *f = fopen(argv[1], "r");
    assert(f);
    char line[1024];
    unsigned reports = 0, seen[64] = {0};
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#')
            continue;
        char *p = line;
        strtoul(p, &p, 10); /* ms */
        char *sep = strrchr(p, '|');
        if (sep)
            p = sep + 1;
        uint8_t r[64];
        size_t n = 0;
        while (n < 64) {
            char *e;
            const unsigned long v = strtoul(p, &e, 16);
            if (e == p)
                break;
            r[n++] = (uint8_t)v;
            p = e;
        }
        if (n != 64)
            continue;
        reports++;
        for (size_t k = 0; k < G29_CONTROL_COUNT; k++)
            seen[k] += (unsigned)g29_active(&G29_CONTROLS[k], r, n);
    }
    fclose(f);
    assert(reports > 0);
    printf("%u reports replayed\n", reports);
    for (size_t k = 0; k < G29_CONTROL_COUNT; k++)
        printf("  %-22s %s (%u reports)\n", G29_CONTROLS[k].name, seen[k] ? "seen" : "-", seen[k]);
    return 0;
}
