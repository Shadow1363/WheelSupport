/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "probe_common.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>

#define AUTHID_DEBUGGER UINT64_C(0x4800000000010003)

static char g_log_path[128];

void probe_log_open(const char *name)
{
    mkdir(PROBE_DIR, 0777);
    snprintf(g_log_path, sizeof(g_log_path), "%s/%s", PROBE_DIR, name);
    const int fd = open(g_log_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0)
        close(fd);
}

static void log_write(int to_klog, const char *fmt, va_list ap)
{
    char line[1024];
    const int n = vsnprintf(line, sizeof(line), fmt, ap);
    if (n <= 0)
        return;
    if (to_klog) {
        klog_printf("[wheelprobe] %s", line);
        printf("%s", line);
    }
    if (!g_log_path[0])
        return;
    const int fd = open(g_log_path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0)
        return;
    char stamp[16];
    const uint64_t ms = probe_ms();
    const int sn = snprintf(stamp, sizeof(stamp), "%6llu.%03llu ", (unsigned long long)(ms / 1000),
                            (unsigned long long)(ms % 1000));
    (void)!write(fd, stamp, (size_t)sn);
    (void)!write(fd, line, strlen(line));
    /* fsync: if the next call hangs or kills us, the log shows how far we got */
    fsync(fd);
    close(fd);
}

void probe_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_write(1, fmt, ap);
    va_end(ap);
}

void probe_log_quiet(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_write(0, fmt, ap);
    va_end(ap);
}

/* The notification layout PoorDS4 and other payloads use. */
typedef struct {
    char unknown[45];
    char message[3075];
} probe_notify_request_t;

int sceKernelSendNotificationRequest(int, probe_notify_request_t *, size_t, int);

void probe_notify(const char *fmt, ...)
{
    probe_notify_request_t req;
    memset(&req, 0, sizeof(req));
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(req.message, sizeof(req.message), fmt, ap);
    va_end(ap);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
    probe_log("notify: %s\n", req.message);
}

void probe_raise_rights(void)
{
    uint8_t caps[16];
    memset(caps, 0xff, sizeof(caps));
    const pid_t self = getpid();
    if (kernel_get_ucred_authid(self) != AUTHID_DEBUGGER) {
        kernel_set_ucred_authid(self, AUTHID_DEBUGGER);
        kernel_set_ucred_caps(self, caps);
    }
    probe_log("rights: authid %#llx\n", (unsigned long long)kernel_get_ucred_authid(self));
}

uint64_t probe_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

void probe_hex(char *out, size_t cap, const uint8_t *b, size_t n)
{
    size_t k = 0;
    if (!cap)
        return;
    out[0] = 0;
    for (size_t i = 0; i < n && k + 4 < cap; i++)
        k += (size_t)snprintf(out + k, cap - k, i ? " %02x" : "%02x", b[i]);
}

void probe_log_klog_only(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    klog_printf("[wheelprobe] %s", line);
}

int probe_flag_exists(const char *name)
{
    char path[128];
    snprintf(path, sizeof(path), "%s/%s", PROBE_DIR, name);
    struct stat st;
    return stat(path, &st) == 0;
}

int probe_stop_requested(void)
{
    return probe_flag_exists("stop");
}
