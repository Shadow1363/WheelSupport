/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "padscan_logic.h"

#include <string.h>

int padscan_match_symbol(const char *sym, const char (*nids)[12], const char *const *names, size_t n)
{
    if (!sym)
        return -1;
    const size_t len = strlen(sym);
    for (size_t i = 0; i < n; i++) {
        if (nids && len >= 11 && (len == 11 || sym[11] == '#') && memcmp(sym, nids[i], 11) == 0)
            return (int)i;
        if (names && names[i]) {
            const size_t nl = strlen(names[i]);
            if (len >= nl && (len == nl || sym[nl] == '#') && memcmp(sym, names[i], nl) == 0)
                return (int)i;
        }
    }
    return -1;
}

size_t padscan_scan_qwords(const uint8_t *buf, size_t len, uint64_t base_address, const uint64_t *targets, size_t n,
                           void (*hit)(void *ctx, uint64_t address, size_t index), void *ctx)
{
    size_t hits = 0;
    /* start at the first 8-byte aligned address */
    size_t i = (size_t)((8 - (base_address & 7)) & 7);
    for (; i + 8 <= len; i += 8) {
        uint64_t v;
        memcpy(&v, buf + i, 8);
        if (!v)
            continue;
        for (size_t k = 0; k < n; k++)
            if (targets[k] && v == targets[k]) {
                hits++;
                if (hit)
                    hit(ctx, base_address + i, k);
            }
    }
    return hits;
}

int padscan_is_kernel_ptr(uint64_t addr)
{
    return addr >= UINT64_C(0xffff800000000000) && addr < UINT64_C(0xfffffffffffff000);
}

int padscan_is_user_ptr(uint64_t addr)
{
    return addr >= UINT64_C(0x10000) && addr < UINT64_C(0x0000800000000000);
}
