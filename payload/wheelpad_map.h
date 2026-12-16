/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WheelPad's logic, with no console calls so it can be tested on a PC:
 * G29 report -> wheel_input -> (preset) -> DualSense state, the dial's click stretcher,
 * the preset and settings file parsers, and the built-in presets. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "g29_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- DualSense side */

/* Button bits as the virtual pad report carries them (from AnyController, GPL-3.0). */
#define PAD_L3 0x00000002u
#define PAD_R3 0x00000004u
#define PAD_OPTIONS 0x00000008u
#define PAD_UP 0x00000010u
#define PAD_RIGHT 0x00000020u
#define PAD_DOWN 0x00000040u
#define PAD_LEFT 0x00000080u
#define PAD_L2 0x00000100u
#define PAD_R2 0x00000200u
#define PAD_L1 0x00000400u
#define PAD_R1 0x00000800u
#define PAD_TRIANGLE 0x00001000u
#define PAD_CIRCLE 0x00002000u
#define PAD_CROSS 0x00004000u
#define PAD_SQUARE 0x00008000u
#define PAD_PS 0x00010000u
#define PAD_TOUCHPAD 0x00100000u
#define PAD_CREATE 0x00200000u /* AnyController lists this one as unverified */
#define PAD_BUTTONS 0x0031fffeu

/* Mapping targets that are not buttons: a stick pushed all the way. Never sent as button bits. */
#define OUT_RS_LEFT 0x01000000u
#define OUT_RS_RIGHT 0x02000000u
#define OUT_RS_UP 0x04000000u
#define OUT_RS_DOWN 0x08000000u
#define OUT_LS_UP 0x10000000u
#define OUT_LS_DOWN 0x20000000u

typedef struct {
    uint32_t buttons;
    uint8_t lx, ly, rx, ry; /* 128 = centre */
    uint8_t l2, r2;
    uint8_t reserved[2]; /* explicit padding, so states can be compared with memcmp */
} pad_state;

#define PAD_NEUTRAL ((pad_state){0, 128, 128, 128, 128, 0, 0, {0, 0}})

/* ---------------------------------------------------------------- wheel side */

/* Every G29 control a preset can map. The names are what preset files use. */
enum {
    SRC_CROSS, SRC_CIRCLE, SRC_SQUARE, SRC_TRIANGLE,
    SRC_UP, SRC_RIGHT, SRC_DOWN, SRC_LEFT,
    SRC_LEFT_PADDLE, SRC_RIGHT_PADDLE, SRC_L2_BUTTON, SRC_R2_BUTTON,
    SRC_SHARE, SRC_OPTIONS, SRC_L3, SRC_R3, SRC_PS,
    SRC_DIAL_PRESS, SRC_DIAL_CW, SRC_DIAL_CCW, SRC_MINUS, SRC_PLUS,
    SRC_GAS, SRC_BRAKE, SRC_CLUTCH, /* pedals: analog if mapped to l2 / r2, else pressed past pedal_press */
    SRC_COUNT
};
#define SRC_BIT(s) (1u << (s))

extern const char *const WHEEL_SOURCE_NAMES[SRC_COUNT];

typedef struct {
    uint32_t held;     /* SRC_BIT of every button held (pedals not included) */
    uint16_t steer;    /* 0 = full left .. 65535 = full right */
    uint16_t pedal[3]; /* gas, brake, clutch: 0 = released .. 65535 = floored */
    int16_t steer_rate; /* degrees a second the wheel is turning, + = right; 0 from g29_read */
} wheel_input;

/* Returns 0 (and leaves *in alone) if r is not a G29 input report. */
int g29_read(const uint8_t *r, size_t len, wheel_input *in);

/* The dial pulses for only 3-8 ms per click, shorter than a game's frame. This turns every click into a
 * press a game can see, and queues fast clicks (opposite ones cancel out). Zero-initialise. */
typedef struct {
    int queued; /* clicks still to play: > 0 clockwise, < 0 anticlockwise */
    uint32_t last, held;
    uint64_t until;
} dial_state;

void dial_report(dial_state *d, const wheel_input *in);      /* every G29 input report */
uint32_t dial_held(dial_state *d, uint64_t now_ms);          /* SRC_BIT(SRC_DIAL_CW / CCW) or 0 */

/* How fast the wheel turns, for steer_speed. Call with each state sent to the pad: it sets in->steer_rate.
 * Zero-initialise. */
typedef struct {
    double last_deg, rate;
    uint64_t last_us;
    int primed;
} steer_motion;

void steer_motion_update(steer_motion *m, wheel_input *in, uint64_t now_us);

/* ---------------------------------------------------------------- presets */

#define PRESET_NAME_LEN 24
#define PRESET_MAX_TITLES 8

typedef struct {
    char name[PRESET_NAME_LEN];
    char titles[PRESET_MAX_TITLES][16]; /* title IDs that pick this preset automatically */
    int ntitles;
    int steer_range; /* degrees of wheel rotation for full left to full right stick, 30..900 */
    int steer_dead;  /* degrees ignored on each side of centre, 0..20 */
    int min_stick;   /* percent of stick the first bit of steering jumps to, 0..50 (beats a game's dead zone) */
    int steer_curve; /* percent: 100 straight, below 100 quicker near centre, above slower; 40..250 */
    int steer_speed; /* percent of full stick added while turning at 180 degrees a second; 0..100 */
    int gas_full, brake_full, clutch_full; /* percent of pedal travel that counts as floored, 10..100 */
    int pedal_press; /* percent of travel at which a pedal mapped to a button presses it, 5..95 */
    uint32_t map[SRC_COUNT]; /* PAD_* and OUT_* bits per source; 0 = does nothing */
} wheel_preset;

/* The straight mapping: every button to the DualSense button with the same label, steering to the left
 * stick, gas to R2, brake to L2. */
void preset_defaults(wheel_preset *p, const char *name);

/* Applies a preset file ("name = value" lines, '#' starts a comment) on top of *p. Values are clamped to
 * their range. Returns the number of lines that weren't understood; up to 'cap' bytes of their text go to
 * 'bad' (may be NULL). */
int preset_parse(const char *text, wheel_preset *p, char *bad, size_t cap);

/* Writes the preset back out as a file preset_parse reads (the WheelPad app saves edits this way). */
size_t preset_format(const wheel_preset *p, char *out, size_t cap);

/* The DualSense targets a mapping can name, in the order the app lists them; the last is "none" (bits 0).
 * preset_target returns NULL past the end. */
size_t preset_target_count(void);
const char *preset_target(size_t i, uint32_t *bits);

typedef struct {
    const char *name, *text;
} builtin_preset;

extern const builtin_preset BUILTIN_PRESETS[];
extern const size_t BUILTIN_PRESET_COUNT;

/* 1 if text is exactly how an earlier version wrote the built-in preset 'name' (so nobody edited it). */
int preset_is_retired(const char *name, const char *text);

/* Picks the preset for the running game: the first of presets[] that lists the title, else the one named
 * "default", else presets[0]. title may be "" (no game running). */
int preset_for_title(const wheel_preset *presets, int n, const char *title);

void wheel_map(const wheel_input *in, const wheel_preset *p, pad_state *out);

/* ---------------------------------------------------------------- wheelpad.conf */

typedef struct {
    char preset[PRESET_NAME_LEN]; /* "auto" = by the running game */
    int send_hz;                  /* virtual pad updates a second, 30..250 */
} wheelpad_conf;

#define WHEELPAD_CONF_DEFAULT ((wheelpad_conf){"auto", 125})

/* Returns the number of lines that weren't understood. */
int wheelpad_conf_parse(const char *text, wheelpad_conf *c);

#ifdef __cplusplus
}
#endif
