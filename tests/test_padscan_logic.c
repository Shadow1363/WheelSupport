/* cc -Wall -Wextra -Werror -Ipayload tests/test_padscan_logic.c payload/padscan_logic.c -o /tmp/p && /tmp/p */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "padscan_logic.h"

static uint64_t hit_addr[16];
static size_t hit_idx[16], nhits;

static void on_hit(void *ctx, uint64_t address, size_t index)
{
    (void)ctx;
    hit_addr[nhits] = address;
    hit_idx[nhits++] = index;
}

int main(void)
{
    /* symbol matching: NID form, NID#lib#module form, plain names, no prefix false positives */
    static const char nids[3][12] = {"YndgXqQVV7c", "q1cHNfGycLI", "AAAAAAAAAAA"};
    static const char *const names[3] = {"scePadReadState", "scePadRead", "scePadOpen"};
    assert(padscan_match_symbol("YndgXqQVV7c#C#A", nids, names, 3) == 0);
    assert(padscan_match_symbol("YndgXqQVV7c", nids, names, 3) == 0);
    assert(padscan_match_symbol("q1cHNfGycLI#B#B", nids, names, 3) == 1);
    assert(padscan_match_symbol("YndgXqQVV7cX#C#A", nids, names, 3) == -1); /* 12th char not '#' */
    assert(padscan_match_symbol("scePadRead", nids, names, 3) == 1);
    assert(padscan_match_symbol("scePadReadState#C", nids, names, 3) == 0);
    assert(padscan_match_symbol("scePadReadStateExt", nids, names, 3) == -1); /* not a prefix match */
    assert(padscan_match_symbol("", nids, names, 3) == -1);

    /* value scan: finds aligned qwords, honours an unaligned base, ignores zero targets */
    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    const uint64_t targets[3] = {0x0000000812345678ull, 0, 0x00000008deadbeefull};
    uint64_t v = targets[0];
    memcpy(buf + 8, &v, 8);
    v = targets[2];
    memcpy(buf + 40, &v, 8);
    memcpy(buf + 20, &v, 8); /* misaligned copy: must not count */
    assert(padscan_scan_qwords(buf, sizeof(buf), 0x1000, targets, 3, on_hit, NULL) == 2);
    assert(hit_addr[0] == 0x1008 && hit_idx[0] == 0 && hit_addr[1] == 0x1028 && hit_idx[1] == 2);
    /* the buffer starts 4 bytes past an aligned address: first aligned qword is at buf+4 */
    nhits = 0;
    memset(buf, 0, sizeof(buf));
    v = targets[0];
    memcpy(buf + 4, &v, 8);
    assert(padscan_scan_qwords(buf, sizeof(buf), 0x2004, targets, 3, on_hit, NULL) == 1 && hit_addr[0] == 0x2008);

    /* pointer classes */
    assert(padscan_is_kernel_ptr(0xffffffff8a000000ull) && !padscan_is_kernel_ptr(0x812345678ull));
    assert(padscan_is_user_ptr(0x812345678ull) && !padscan_is_user_ptr(0) && !padscan_is_user_ptr(0xffff800000000000ull));
    puts("padscan logic ok");
    return 0;
}
