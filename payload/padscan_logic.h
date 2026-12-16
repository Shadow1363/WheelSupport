/* SPDX-License-Identifier: GPL-3.0-or-later */
/* padscan's pure helpers (no PS5 APIs), testable on a PC. */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* A PS5 import symbol name is "<11-char NID>#<library>#<module>" (or a plain name).
 * Returns the index of the matching NID / plain name, or -1. */
int padscan_match_symbol(const char *sym, const char (*nids)[12], const char *const *names, size_t n);

/* Calls hit(ctx, address, target_index) for every 8-byte-aligned qword in buf (which starts at
 * base_address in the target process) that equals one of targets[0..n). Zero targets are ignored.
 * Returns the number of hits. */
size_t padscan_scan_qwords(const uint8_t *buf, size_t len, uint64_t base_address, const uint64_t *targets, size_t n,
                           void (*hit)(void *ctx, uint64_t address, size_t index), void *ctx);

/* 1 if addr looks like a kernel pointer (canonical upper half, not near the top). */
int padscan_is_kernel_ptr(uint64_t addr);
/* 1 if addr looks like a user-space pointer in the target process. */
int padscan_is_user_ptr(uint64_t addr);
