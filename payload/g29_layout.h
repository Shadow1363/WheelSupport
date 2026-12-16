/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Logitech G29 (046d:c260, switch on PS4) USB input report, report ID 1, 64 bytes.
 * Measured on a PS5 at 13.60 with wheelprobe-usb (tests/usb.txt, tests/raw.txt, 2026-12-16).
 * It is a DualShock 4 style report plus wheel data; the wheel only sends it when something changes.
 *
 *   byte 0       report ID (0x01)
 *   bytes 1..4   stick bytes, always 0x80 (unused by the wheel)
 *   byte 5       low nibble: D-pad hat (0 up, 2 right, 4 down, 6 left, 8 released; odd = diagonals)
 *                high nibble: Square 0x10, Cross 0x20, Circle 0x40, Triangle 0x80
 *   byte 6       L1/left paddle 0x01, R1/right paddle 0x02, L2 0x04, R2 0x08,
 *                Share 0x10, Options 0x20, L3 0x40, R3 0x80
 *   byte 7       PS 0x01
 *   bytes 43..44 steering, u16 LE, 0 = full left .. 0xffff = full right (~0x8000 centre)
 *   bytes 45..46 gas    u16 LE, 0xffff released .. 0 fully pressed
 *   bytes 47..48 brake  u16 LE, same
 *   bytes 49..50 clutch u16 LE, same
 *   byte 54      red dial: press 0x01, anticlockwise 0x02, clockwise 0x04 (short pulses per click),
 *                Minus 0x08, Plus 0x10
 * All 27 controls confirmed on the console 2026-12-16 (wheelprobe-usb v2 checklist, exclusive access).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define G29_REPORT_ID 0x01
#define G29_REPORT_LEN 64

typedef enum { G29_BIT, G29_HAT, G29_AXIS_LOW, G29_AXIS_HIGH } g29_kind_t;

typedef struct {
    const char *name;
    g29_kind_t kind;
    uint8_t byte; /* G29_BIT: byte with the bit; G29_HAT: byte 5; axes: low byte of the u16 */
    uint8_t mask; /* G29_BIT: the bit; G29_HAT: the hat value */
    uint16_t threshold; /* axes: below (LOW) / above (HIGH) this counts as reached */
} g29_control_t;

extern const g29_control_t G29_CONTROLS[];
extern const size_t G29_CONTROL_COUNT;

/* 1 if the control is active in this report (pressed / held / axis past its threshold). */
int g29_active(const g29_control_t *c, const uint8_t *r, size_t len);

/* Report bits that no known control explains and that differ from rest: out[i] = unexplained bits of byte i.
 * Returns how many bytes have unexplained bits. Axis bytes are never reported. */
size_t g29_unknown_bits(const uint8_t *r, const uint8_t *rest, size_t len, uint8_t *out);

/* One-line human readable decode, e.g. "steer 32768 gas 0 brake 0 clutch 0 | Cross L2 dial+". */
void g29_describe(char *out, size_t cap, const uint8_t *r, size_t len);
