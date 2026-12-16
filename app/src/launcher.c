/*
 * WheelPad app - starts the bundled wheelpad.elf through the console's ELF loader.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "launcher.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

/* wheelpad.elf is about 150 KiB; anything near this size is not it. */
static unsigned char payload[4u << 20];

static long read_payload(const char *path)
{
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    size_t size = 0;
    ssize_t got = 0;
    while (size < sizeof(payload) && (got = read(fd, payload + size, sizeof(payload) - size)) > 0)
        size += (size_t)got;
    close(fd);
    if (got < 0 || size < 64 || size == sizeof(payload) || memcmp(payload, "\x7f" "ELF", 4) != 0)
        return 0;
    return (long)size;
}

static int connect_loader(int port)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    struct timeval timeout = {.tv_sec = 5, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    const int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));

    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_len = sizeof(address);
    address.sin_family = AF_INET;
    address.sin_port = htons((unsigned short)port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (const struct sockaddr *)&address, sizeof(address)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

enum launch_result launch_payload(const char *path, int port)
{
    const long size = read_payload(path);
    if (size < 0)
        return LAUNCH_NO_PAYLOAD;
    if (size == 0)
        return LAUNCH_BAD_PAYLOAD;

    const int fd = connect_loader(port);
    if (fd < 0)
        return LAUNCH_NO_LOADER;
    long sent = 0;
    while (sent < size) {
        const ssize_t n = send(fd, payload + sent, (size_t)(size - sent), 0);
        if (n <= 0)
            break;
        sent += n;
    }
    close(fd); /* the loader runs the ELF once the connection closes */
    return sent == size ? LAUNCH_OK : LAUNCH_SEND_FAILED;
}
