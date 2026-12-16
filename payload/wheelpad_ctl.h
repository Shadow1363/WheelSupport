/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WheelPad's control service: what the WheelPad app asks WheelPad to do. Pure logic, so it is host-tested;
 * wheelpad.c serves it on 127.0.0.1:WHEELPAD_CTL_PORT and supplies the store.
 *
 * One request per connection. The request is a command line, then for PUT the preset text:
 *   STATUS | INPUT | LIST | GET name | PUT name\n<text> | DELETE name | RENAME old new |
 *   ASSIGN TITLEID name|none | SET preset name|auto | STOP
 * The reply's first line is "OK" or "ERR <reason>"; the rest is the answer:
 *   STATUS, INPUT: key=value lines. LIST: one "name<TAB>title,title" line per preset, default first.
 *   GET: the file. Others: nothing. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "wheelpad_map.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WHEELPAD_VERSION "3.0.0"
#define WHEELPAD_CTL_PORT 47329
#define WHEELPAD_CTL_MAX_REQUEST 16384
#define WHEELPAD_CTL_MAX_PRESETS 16

typedef struct {
    int wheel;                         /* 1 while the G29 is connected */
    char title[16];                    /* running game, "" if none */
    char active[PRESET_NAME_LEN];      /* preset in use */
    char mode[PRESET_NAME_LEN];        /* "auto" or the preset wheelpad.conf forces */
    int reports_per_s;                 /* wheel reports in the last second */
    wheel_input in;                    /* latest wheel state, with steer_rate */
    pad_state pad;                     /* what the virtual DualSense was last sent */
} wheelpad_status;

/* Files are named relative to /data/wheelprobe: "wheelpad.conf" or "presets/NAME.conf". */
typedef struct {
    void *ctx;
    int (*read)(void *ctx, const char *file, char *buf, size_t cap); /* length, or -1 if missing */
    int (*write)(void *ctx, const char *file, const char *text);    /* 0, or -1; must replace whole */
    int (*remove)(void *ctx, const char *file);                      /* 0, or -1 */
    int (*list)(void *ctx, char names[][PRESET_NAME_LEN], int max);  /* preset names, no ".conf" */
    void (*status)(void *ctx, wheelpad_status *st);
    void (*stop)(void *ctx);
    void (*changed)(void *ctx); /* files changed: apply them now */
} ctl_store;

/* 1 if name is a usable preset name: 1-23 of a-z 0-9 _ - (so it is also a safe file name). */
int ctl_valid_name(const char *name);
/* 1 if t looks like a title ID: four capital letters and five digits. */
int ctl_valid_title(const char *t);

/* Handles one request; writes the reply (always "\n"-terminated, cut to cap) and returns its length. */
size_t wheelpad_ctl_handle(const ctl_store *s, const char *req, size_t len, char *out, size_t cap);

/* Removes every "title = <title>" line from text (in place). Returns how many were removed. */
int ctl_remove_title(char *text, const char *title);

#ifdef __cplusplus
}
#endif
