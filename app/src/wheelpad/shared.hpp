// WheelPad app - WheelPad's own preset logic and control service, shared with the ELF.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The app compiles payload/wheelpad_map.c and payload/wheelpad_ctl.c as they are
// (shared_map.c, shared_ctl.c), so it reads, checks and writes presets exactly
// as WheelPad does, and the steering graph runs WheelPad's own steering math.

#pragma once

#include "../../../payload/wheelpad_ctl.h"
#include "../../../payload/wheelpad_map.h"
