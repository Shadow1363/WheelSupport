/*
 * WheelPad app - starts the bundled wheelpad.elf through the console's ELF loader.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

enum launch_result
{
    LAUNCH_OK,
    LAUNCH_NO_PAYLOAD,  /* the app has no readable wheelpad.elf */
    LAUNCH_BAD_PAYLOAD, /* it is not an ELF, or is empty or too big */
    LAUNCH_NO_LOADER,   /* nothing accepts connections on the loader port */
    LAUNCH_SEND_FAILED, /* the loader closed the connection before taking all of it */
};

/* Sends the ELF at path to the ELF loader on 127.0.0.1:port, the way `nc <ps5> 9021 < x.elf` does. */
enum launch_result launch_payload(const char *path, int port);

#ifdef __cplusplus
}
#endif
