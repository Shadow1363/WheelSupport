/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host tests for WheelPad's control service, with an in-memory store.
 *   cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -Ipayload \
 *      tests/test_wheelpad_ctl.c payload/wheelpad_ctl.c payload/wheelpad_map.c -lm */
#include "wheelpad_ctl.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILES 24

typedef struct {
    char name[64];
    char *text;
} mem_file;

typedef struct {
    mem_file files[MAX_FILES];
    int changed, stopped, fail_writes;
    wheelpad_status st;
} mem_store;

static mem_file *find(mem_store *m, const char *name)
{
    for (int i = 0; i < MAX_FILES; i++)
        if (m->files[i].text && !strcmp(m->files[i].name, name))
            return &m->files[i];
    return NULL;
}

static int m_read(void *ctx, const char *file, char *buf, size_t cap)
{
    mem_file *f = find(ctx, file);
    if (!f)
        return -1;
    const size_t n = strlen(f->text) < cap - 1 ? strlen(f->text) : cap - 1;
    memcpy(buf, f->text, n);
    buf[n] = 0;
    return (int)n;
}

static int m_write(void *ctx, const char *file, const char *text)
{
    mem_store *m = ctx;
    if (m->fail_writes)
        return -1;
    mem_file *f = find(m, file);
    for (int i = 0; !f && i < MAX_FILES; i++)
        if (!m->files[i].text) {
            f = &m->files[i];
            snprintf(f->name, sizeof(f->name), "%s", file);
        }
    assert(f);
    free(f->text);
    f->text = strdup(text);
    return 0;
}

static int m_remove(void *ctx, const char *file)
{
    mem_file *f = find(ctx, file);
    if (!f)
        return -1;
    free(f->text);
    f->text = NULL;
    return 0;
}

static int m_list(void *ctx, char names[][PRESET_NAME_LEN], int max)
{
    mem_store *m = ctx;
    int n = 0;
    for (int i = 0; i < MAX_FILES && n < max; i++) {
        const char *f = m->files[i].name;
        const size_t len = strlen(f);
        if (m->files[i].text && !strncmp(f, "presets/", 8) && len > 13 && !strcmp(f + len - 5, ".conf"))
            snprintf(names[n++], PRESET_NAME_LEN, "%.*s", (int)(len - 13), f + 8);
    }
    return n;
}

static void m_status(void *ctx, wheelpad_status *st)
{
    *st = ((mem_store *)ctx)->st;
}

static void m_stop(void *ctx)
{
    ((mem_store *)ctx)->stopped = 1;
}

static void m_changed(void *ctx)
{
    ((mem_store *)ctx)->changed++;
}

static mem_store M;
static const ctl_store S = {&M, m_read, m_write, m_remove, m_list, m_status, m_stop, m_changed};
static char R[32768];

static const char *ask(const char *req)
{
    const size_t n = wheelpad_ctl_handle(&S, req, strlen(req), R, sizeof(R));
    assert(n == strlen(R) && n > 0 && R[n - 1] == '\n');
    return R;
}

static void expect_ok(const char *req)
{
    if (strncmp(ask(req), "OK\n", 3)) {
        fprintf(stderr, "%s -> %s", req, R);
        abort();
    }
}

static void expect_err(const char *req, const char *contains)
{
    if (strncmp(ask(req), "ERR ", 4) || !strstr(R, contains)) {
        fprintf(stderr, "%s -> %s (wanted an error with \"%s\")", req, R, contains);
        abort();
    }
}

static const char *text_of(const char *file)
{
    mem_file *f = find(&M, file);
    return f ? f->text : NULL;
}

static void install_builtins(void)
{
    for (size_t i = 0; i < BUILTIN_PRESET_COUNT; i++) {
        char path[64];
        snprintf(path, sizeof(path), "presets/%s.conf", BUILTIN_PRESETS[i].name);
        m_write(&M, path, BUILTIN_PRESETS[i].text);
    }
    m_write(&M, "wheelpad.conf", "# WheelPad\npreset = auto   # or a preset name\nsend_hz = 125\n");
}

int main(void)
{
    install_builtins();

    /* names and titles */
    assert(ctl_valid_name("mariokart") && ctl_valid_name("my_kart-2") && !ctl_valid_name(""));
    assert(!ctl_valid_name("../wheelpad") && !ctl_valid_name("Kart") && !ctl_valid_name("a/b"));
    assert(!ctl_valid_name("abcdefghijklmnopqrstuvwx")); /* 24 characters */
    assert(ctl_valid_title("PPSA01234") && !ctl_valid_title("ppsa01234") && !ctl_valid_title("PPSA0123"));
    assert(!ctl_valid_title("PPSA01234X") && !ctl_valid_title("PP5A01234"));

    /* STATUS and INPUT report what WheelPad publishes */
    M.st.wheel = 1;
    snprintf(M.st.title, sizeof(M.st.title), "PPSA99016");
    snprintf(M.st.active, sizeof(M.st.active), "mariokart");
    snprintf(M.st.mode, sizeof(M.st.mode), "auto");
    M.st.reports_per_s = 250;
    M.st.in.steer = 32768 + 728; /* 10 degrees right */
    M.st.in.pedal[0] = 65535;
    M.st.in.held = 0x5;
    M.st.pad = PAD_NEUTRAL;
    M.st.pad.lx = 200;
    ask("STATUS");
    assert(strstr(R, "OK\nversion=" WHEELPAD_VERSION "\n") && strstr(R, "\nwheel=1\n") &&
           strstr(R, "\ntitle=PPSA99016\n") && strstr(R, "\npreset=mariokart\n") && strstr(R, "\nmode=auto\n") &&
           strstr(R, "\nrate=250\n"));
    ask("INPUT");
    assert(strstr(R, "\nsteer=99\n") && strstr(R, "\ngas=100\n") && strstr(R, "\nbrake=0\n") &&
           strstr(R, "\nheld=00000005\n") && strstr(R, "\nlx=200\n"));

    /* LIST: default first, then by name, each with its titles */
    ask("LIST");
    assert(!strncmp(R, "OK\ndefault\t\n", 12));
    const char *g = strstr(R, "\ngta6\tPPSA38500\n"), *k = strstr(R, "\nmariokart\tPPSA99016\n");
    assert(g && k && g < k);

    /* GET */
    ask("GET mariokart");
    assert(!strncmp(R, "OK\n# WheelPad preset: Mario Kart", 32));
    expect_err("GET nothere", "no preset");
    expect_err("GET ../wheelpad", "no preset");

    /* PUT: a good preset is saved and applied; a bad one changes nothing */
    M.changed = 0;
    expect_ok("PUT drift\ntitle = PPSA11111\nsteer_range = 60\nleft_paddle = l1+r1\n");
    assert(M.changed == 1 && strstr(text_of("presets/drift.conf"), "steer_range = 60"));
    expect_err("PUT drift\nsteer_range = 60\nwobble = 3\n", "1 line(s) not understood: \"wobble = 3\"");
    assert(strstr(text_of("presets/drift.conf"), "steer_range = 60") && M.changed == 1);
    expect_err("PUT drift\n", "empty");
    expect_err("PUT ../evil\nsteer_range = 60\n", "a preset name");
    expect_err("PUT Bad\nsteer_range = 60\n", "a preset name");
    M.fail_writes = 1;
    expect_err("PUT drift\nsteer_range = 70\n", "could not save");
    M.fail_writes = 0;

    /* SET preset forces a preset; auto goes back to picking by game */
    expect_ok("SET preset drift");
    assert(strstr(text_of("wheelpad.conf"), "preset = drift\n") && strstr(text_of("wheelpad.conf"), "send_hz = 125"));
    assert(!strstr(text_of("wheelpad.conf"), "preset = auto"));
    expect_err("SET preset nothere", "no preset");
    expect_err("SET send_hz 60", "only");

    /* RENAME follows a forced preset; DELETE of the forced one goes back to auto */
    expect_ok("RENAME drift drift2");
    assert(!text_of("presets/drift.conf") && strstr(text_of("presets/drift2.conf"), "steer_range = 60"));
    assert(strstr(text_of("wheelpad.conf"), "preset = drift2\n"));
    expect_err("RENAME drift2 gta6", "already");
    expect_err("RENAME default x", "keeps its name");
    expect_err("RENAME drift2 default", "keeps its name");
    expect_err("RENAME nothere x", "no preset");
    expect_err("DELETE default", "can't be deleted");
    expect_ok("DELETE drift2");
    assert(!text_of("presets/drift2.conf") && strstr(text_of("wheelpad.conf"), "preset = auto\n"));
    expect_err("DELETE drift2", "no preset");

    /* ASSIGN moves a game between presets, keeping each file's other lines and comments */
    expect_ok("ASSIGN PPSA99016 gta6");
    ask("LIST");
    assert(strstr(R, "\ngta6\tPPSA38500,PPSA99016\n") && strstr(R, "\nmariokart\t\n"));
    assert(strstr(text_of("presets/mariokart.conf"), "# Eden has one title ID") &&
           !strstr(text_of("presets/mariokart.conf"), "title = PPSA99016"));
    assert(strstr(text_of("presets/gta6.conf"), "title = PPSA38500\ntitle = PPSA99016\n"));
    expect_ok("ASSIGN PPSA99016 mariokart");
    ask("LIST");
    assert(strstr(R, "\ngta6\tPPSA38500\n") && strstr(R, "\nmariokart\tPPSA99016\n"));
    expect_ok("ASSIGN PPSA38500 none");
    ask("LIST");
    assert(strstr(R, "\ngta6\t\n"));
    /* a preset with no title line gets one before its first setting */
    expect_ok("ASSIGN PPSA12345 gta6");
    assert(strstr(text_of("presets/gta6.conf"), "title = PPSA12345\n\nsteer_range") ||
           strstr(text_of("presets/gta6.conf"), "title = PPSA12345\nsteer_range"));
    expect_err("ASSIGN ppsa12345 gta6", "title ID");
    expect_err("ASSIGN PPSA12345 nothere", "no preset");
    /* at most eight games per preset */
    for (int i = 0; i < 7; i++) {
        char req[64];
        snprintf(req, sizeof(req), "ASSIGN PPSA2000%d gta6", i);
        expect_ok(req);
    }
    expect_err("ASSIGN PPSA30000 gta6", "already has 8 games");
    expect_ok("ASSIGN PPSA20000 gta6"); /* one it already has is fine */

    /* ctl_remove_title only removes exact title lines */
    char t[] = "title = PPSA00001\n# title = PPSA00002\ntitle=PPSA00002   # kart\ntitle = PPSA000021\nx = 1";
    assert(ctl_remove_title(t, "PPSA00002") == 1);
    assert(!strcmp(t, "title = PPSA00001\n# title = PPSA00002\ntitle = PPSA000021\nx = 1"));

    /* the preset limit */
    for (int i = 0; i < 20; i++) {
        char req[64];
        snprintf(req, sizeof(req), "PUT extra%d\nsteer_range = 100\n", i);
        ask(req);
    }
    expect_err("PUT one_more\nsteer_range = 100\n", "already 16 presets");
    expect_ok("PUT extra0\nsteer_range = 200\n"); /* editing one that exists still works */

    /* odd requests */
    expect_err("", "empty");
    expect_err("FLY", "unknown");
    expect_err("GET", "unknown");
    {
        static char big[WHEELPAD_CTL_MAX_REQUEST + 10];
        memset(big, 'a', sizeof(big) - 1);
        big[sizeof(big) - 1] = 0;
        assert(!strncmp(ask(big), "ERR the request is too long", 27));
        const char zero[] = "STATUS\0x";
        wheelpad_ctl_handle(&S, zero, sizeof(zero) - 1, R, sizeof(R));
        assert(strstr(R, "zero byte"));
        char tiny[12];
        const size_t n = wheelpad_ctl_handle(&S, "LIST", 4, tiny, sizeof(tiny));
        assert(n == strlen(tiny) && tiny[n - 1] == '\n');
    }
    expect_ok("STOP");
    assert(M.stopped);

    for (int i = 0; i < MAX_FILES; i++)
        free(M.files[i].text);
    printf("control service: all requests behave\n");
    return 0;
}
