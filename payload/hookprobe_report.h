// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "hookprobe.h"
#include <stdio.h>

// Write a stopped session on the polling thread. Caller owns and flushes out.
// Returns -1 for invalid arguments, an active session or a stream error.
int hp_report(FILE *out, const hookprobe *p);
