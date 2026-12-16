/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared helpers for the WheelProbe payloads: logging, on-screen notifications,
 * elevated rights and small utilities. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define PROBE_DIR "/data/wheelprobe"

/* Start a fresh log file (PROBE_DIR/<name>). Every probe_log line also goes
 * to the kernel log (klog) and stdout, so `nc <ps5-ip> 3232` shows it live. */
void probe_log_open(const char *name);
void probe_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* A line to the log file only (no klog): for high-volume raw dumps. */
void probe_log_quiet(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* A toast notification on the TV. */
void probe_notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Debugger authid + all capabilities for this process (what VIVR's launcher
 * does on 13.60 before touching USB devices). */
void probe_raise_rights(void);

/* Monotonic milliseconds. */
uint64_t probe_ms(void);

/* Hex dump of n bytes into out (cap >= 3*n+1 recommended), space separated. */
void probe_hex(char *out, size_t cap, const uint8_t *b, size_t n);

/* A live line for `nc <ps5-ip> 3232` only (not the log file). */
void probe_log_klog_only(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* True if PROBE_DIR/<name> exists (switches you can create over FTP). */
int probe_flag_exists(const char *name);

/* True while PROBE_DIR/stop exists (lets you end a probe early over FTP). */
int probe_stop_requested(void);
