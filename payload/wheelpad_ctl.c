/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WheelPad's control service logic. See wheelpad_ctl.h. */
#include "wheelpad_ctl.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_CAP 8192

typedef struct {
    char *out;
    size_t cap, len;
} reply;

static void put(reply *r, const char *fmt, ...)
{
    if (r->len + 1 >= r->cap)
        return;
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(r->out + r->len, r->cap - r->len, fmt, ap);
    va_end(ap);
    if (n > 0)
        r->len += (size_t)n < r->cap - r->len ? (size_t)n : r->cap - r->len - 1;
}

static size_t finish(reply *r)
{
    if (r->cap == 0)
        return 0;
    if (r->len == 0 || r->out[r->len - 1] != '\n') {
        if (r->len + 1 >= r->cap)
            r->len = r->cap - 2;
        r->out[r->len++] = '\n';
    }
    r->out[r->len] = 0;
    return r->len;
}

static size_t fail(reply *r, const char *fmt, ...)
{
    r->len = 0;
    put(r, "ERR ");
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(r->out + r->len, r->cap > r->len ? r->cap - r->len : 0, fmt, ap);
    va_end(ap);
    if (n > 0)
        r->len += (size_t)n < r->cap - r->len ? (size_t)n : r->cap - r->len - 1;
    return finish(r);
}

int ctl_valid_name(const char *name)
{
    const size_t n = strlen(name);
    if (n == 0 || n >= PRESET_NAME_LEN)
        return 0;
    for (size_t i = 0; i < n; i++) {
        const char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

int ctl_valid_title(const char *t)
{
    if (strlen(t) != 9)
        return 0;
    for (int i = 0; i < 4; i++)
        if (t[i] < 'A' || t[i] > 'Z')
            return 0;
    for (int i = 4; i < 9; i++)
        if (t[i] < '0' || t[i] > '9')
            return 0;
    return 1;
}

static void preset_file(char *path, size_t cap, const char *name)
{
    snprintf(path, cap, "presets/%s.conf", name);
}

/* key and value of one settings line, comment and spaces removed; 0 if it has no "=". */
static int line_kv(const char *line, size_t len, char *key, size_t kcap, char *val, size_t vcap)
{
    char buf[256];
    if (len >= sizeof(buf))
        len = sizeof(buf) - 1;
    memcpy(buf, line, len);
    buf[len] = 0;
    char *hash = strchr(buf, '#');
    if (hash)
        *hash = 0;
    char *eq = strchr(buf, '=');
    if (!eq)
        return 0;
    *eq = 0;
    char *k = buf, *v = eq + 1;
    while (*k == ' ' || *k == '\t')
        k++;
    while (*v == ' ' || *v == '\t')
        v++;
    for (char *e = k + strlen(k); e > k && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r');)
        *--e = 0;
    for (char *e = v + strlen(v); e > v && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r');)
        *--e = 0;
    snprintf(key, kcap, "%s", k);
    snprintf(val, vcap, "%s", v);
    return 1;
}

int ctl_remove_title(char *text, const char *title)
{
    int removed = 0;
    char *w = text;
    for (const char *p = text; *p;) {
        const char *nl = strchr(p, '\n');
        const size_t len = nl ? (size_t)(nl - p) : strlen(p);
        const size_t whole = nl ? len + 1 : len;
        char k[32], v[64];
        if (line_kv(p, len, k, sizeof(k), v, sizeof(v)) && !strcmp(k, "title") && !strcmp(v, title)) {
            removed++;
        } else {
            memmove(w, p, whole);
            w += whole;
        }
        p += whole;
    }
    *w = 0;
    return removed;
}

/* Adds "title = T" after the file's last title line, else before its first setting. */
static int add_title(const char *text, const char *title, char *out, size_t cap)
{
    const char *at = NULL, *first_setting = NULL;
    for (const char *p = text; *p;) {
        const char *nl = strchr(p, '\n');
        const size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char k[32], v[64];
        if (line_kv(p, len, k, sizeof(k), v, sizeof(v))) {
            if (!strcmp(k, "title"))
                at = nl ? nl + 1 : p + len;
            else if (!first_setting)
                first_setting = p;
        }
        p += nl ? len + 1 : len;
    }
    if (!at)
        at = first_setting ? first_setting : text + strlen(text);
    const size_t head = (size_t)(at - text);
    const int sep = head > 0 && text[head - 1] != '\n';
    const int n = snprintf(out, cap, "%.*s%stitle = %s\n%s", (int)head, text, sep ? "\n" : "", title, at);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

static int exists(const ctl_store *s, const char *name)
{
    char path[64], buf[2];
    preset_file(path, sizeof(path), name);
    return s->read(s->ctx, path, buf, sizeof(buf)) >= 0;
}

/* wheelpad.conf with its preset line set to value (other lines kept). */
static int set_conf_preset(const ctl_store *s, const char *value)
{
    static char text[FILE_CAP], out[FILE_CAP + 64];
    const int n = s->read(s->ctx, "wheelpad.conf", text, sizeof(text));
    if (n < 0)
        text[0] = 0;
    size_t o = 0;
    int done = 0;
    for (const char *p = text; *p;) {
        const char *nl = strchr(p, '\n');
        const size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char k[32], v[64];
        if (line_kv(p, len, k, sizeof(k), v, sizeof(v)) && !strcmp(k, "preset")) {
            if (!done)
                o += (size_t)snprintf(out + o, sizeof(out) - o, "preset = %s\n", value);
            done = 1;
        } else {
            o += (size_t)snprintf(out + o, sizeof(out) - o, "%.*s\n", (int)len, p);
        }
        if (o >= sizeof(out))
            return -1;
        p += nl ? len + 1 : len;
    }
    if (!done && (size_t)snprintf(out + o, sizeof(out) - o, "preset = %s\n", value) >= sizeof(out) - o)
        return -1;
    return s->write(s->ctx, "wheelpad.conf", out);
}

/* The preset wheelpad.conf forces, or "auto". */
static void conf_mode(const ctl_store *s, char *mode)
{
    static char text[FILE_CAP];
    wheelpad_conf c = WHEELPAD_CONF_DEFAULT;
    if (s->read(s->ctx, "wheelpad.conf", text, sizeof(text)) >= 0)
        wheelpad_conf_parse(text, &c);
    snprintf(mode, PRESET_NAME_LEN, "%s", c.preset);
}

static int sorted_names(const ctl_store *s, char names[][PRESET_NAME_LEN])
{
    int n = s->list(s->ctx, names, WHEELPAD_CTL_MAX_PRESETS);
    if (n < 0)
        n = 0;
    /* default first, then by name */
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0; j--) {
            const int a_default = !strcmp(names[j - 1], "default"), b_default = !strcmp(names[j], "default");
            if (a_default || (!b_default && strcmp(names[j - 1], names[j]) <= 0))
                break;
            char t[PRESET_NAME_LEN];
            memcpy(t, names[j], sizeof(t));
            memcpy(names[j], names[j - 1], sizeof(t));
            memcpy(names[j - 1], t, sizeof(t));
        }
    return n;
}

static size_t do_status(const ctl_store *s, reply *r)
{
    wheelpad_status st;
    memset(&st, 0, sizeof(st));
    s->status(s->ctx, &st);
    put(r, "OK\nversion=%s\nwheel=%d\ntitle=%s\npreset=%s\nmode=%s\nrate=%d\n", WHEELPAD_VERSION, st.wheel,
        st.title, st.active, st.mode[0] ? st.mode : "auto", st.reports_per_s);
    return finish(r);
}

static size_t do_input(const ctl_store *s, reply *r)
{
    wheelpad_status st;
    memset(&st, 0, sizeof(st));
    s->status(s->ctx, &st);
    const wheel_input *w = &st.in;
    /* steer in tenths of a degree from centre; pedals in percent of travel */
    const long steer = ((long)w->steer - 32768L) * 9000L / 65536L; /* the G29 turns 900 degrees over 0..65535 */
    put(r, "OK\nwheel=%d\nsteer=%ld\nrate=%d\ngas=%d\nbrake=%d\nclutch=%d\nheld=%08x\n", st.wheel, steer,
        w->steer_rate, (int)(w->pedal[0] * 100u / 65535u), (int)(w->pedal[1] * 100u / 65535u),
        (int)(w->pedal[2] * 100u / 65535u), w->held);
    put(r, "buttons=%08x\nlx=%d\nly=%d\nrx=%d\nry=%d\nl2=%d\nr2=%d\n", st.pad.buttons, st.pad.lx, st.pad.ly,
        st.pad.rx, st.pad.ry, st.pad.l2, st.pad.r2);
    return finish(r);
}

static size_t do_list(const ctl_store *s, reply *r)
{
    static char text[FILE_CAP];
    char names[WHEELPAD_CTL_MAX_PRESETS][PRESET_NAME_LEN];
    const int n = sorted_names(s, names);
    put(r, "OK\n");
    for (int i = 0; i < n; i++) {
        char path[64];
        preset_file(path, sizeof(path), names[i]);
        wheel_preset p;
        preset_defaults(&p, names[i]);
        if (s->read(s->ctx, path, text, sizeof(text)) >= 0)
            preset_parse(text, &p, NULL, 0);
        put(r, "%s\t", names[i]);
        for (int t = 0; t < p.ntitles; t++)
            put(r, "%s%s", t ? "," : "", p.titles[t]);
        put(r, "\n");
    }
    return finish(r);
}

static size_t do_put(const ctl_store *s, reply *r, const char *name, const char *text)
{
    if (!ctl_valid_name(name))
        return fail(r, "a preset name is 1-23 of a-z 0-9 _ -");
    if (!text[0])
        return fail(r, "the preset is empty");
    if (strlen(text) + 1 >= FILE_CAP)
        return fail(r, "the preset is too long");
    char names[WHEELPAD_CTL_MAX_PRESETS][PRESET_NAME_LEN];
    if (!exists(s, name) && s->list(s->ctx, names, WHEELPAD_CTL_MAX_PRESETS) >= WHEELPAD_CTL_MAX_PRESETS)
        return fail(r, "there are already %d presets", WHEELPAD_CTL_MAX_PRESETS);
    wheel_preset p;
    preset_defaults(&p, name);
    char bad[200];
    const int nbad = preset_parse(text, &p, bad, sizeof(bad));
    if (nbad)
        return fail(r, "%d line(s) not understood: %s", nbad, bad);
    char path[64];
    preset_file(path, sizeof(path), name);
    if (s->write(s->ctx, path, text))
        return fail(r, "could not save %s", path);
    s->changed(s->ctx);
    put(r, "OK\n");
    return finish(r);
}

static size_t do_delete(const ctl_store *s, reply *r, const char *name)
{
    if (!ctl_valid_name(name) || !exists(s, name))
        return fail(r, "no preset called %s", name);
    if (!strcmp(name, "default"))
        return fail(r, "the default preset can't be deleted");
    char path[64], mode[PRESET_NAME_LEN];
    preset_file(path, sizeof(path), name);
    if (s->remove(s->ctx, path))
        return fail(r, "could not delete %s", path);
    conf_mode(s, mode);
    if (!strcmp(mode, name))
        set_conf_preset(s, "auto");
    s->changed(s->ctx);
    put(r, "OK\n");
    return finish(r);
}

static size_t do_rename(const ctl_store *s, reply *r, const char *from, const char *to)
{
    static char text[FILE_CAP];
    if (!ctl_valid_name(from) || !exists(s, from))
        return fail(r, "no preset called %s", from);
    if (!ctl_valid_name(to))
        return fail(r, "a preset name is 1-23 of a-z 0-9 _ -");
    if (!strcmp(from, "default") || !strcmp(to, "default"))
        return fail(r, "the default preset keeps its name");
    if (exists(s, to))
        return fail(r, "there is already a preset called %s", to);
    char a[64], b[64], mode[PRESET_NAME_LEN];
    preset_file(a, sizeof(a), from);
    preset_file(b, sizeof(b), to);
    if (s->read(s->ctx, a, text, sizeof(text)) < 0 || s->write(s->ctx, b, text) || s->remove(s->ctx, a))
        return fail(r, "could not rename %s", from);
    conf_mode(s, mode);
    if (!strcmp(mode, from))
        set_conf_preset(s, to);
    s->changed(s->ctx);
    put(r, "OK\n");
    return finish(r);
}

static size_t do_assign(const ctl_store *s, reply *r, const char *title, const char *name)
{
    static char text[FILE_CAP], out[FILE_CAP + 64];
    if (!ctl_valid_title(title))
        return fail(r, "a title ID is four capital letters and five digits, like PPSA01234");
    const int none = !strcmp(name, "none");
    if (!none && (!ctl_valid_name(name) || !exists(s, name)))
        return fail(r, "no preset called %s", name);
    if (!none) {
        char path[64];
        preset_file(path, sizeof(path), name);
        wheel_preset p;
        preset_defaults(&p, name);
        if (s->read(s->ctx, path, text, sizeof(text)) >= 0)
            preset_parse(text, &p, NULL, 0);
        int already = 0;
        for (int t = 0; t < p.ntitles; t++)
            already |= !strcmp(p.titles[t], title);
        if (!already && p.ntitles >= PRESET_MAX_TITLES)
            return fail(r, "%s already has %d games", name, PRESET_MAX_TITLES);
    }
    char names[WHEELPAD_CTL_MAX_PRESETS][PRESET_NAME_LEN];
    const int n = s->list(s->ctx, names, WHEELPAD_CTL_MAX_PRESETS);
    for (int i = 0; i < n; i++) {
        char path[64];
        preset_file(path, sizeof(path), names[i]);
        if (s->read(s->ctx, path, text, sizeof(text)) < 0)
            continue;
        const int removed = ctl_remove_title(text, title);
        if (!strcmp(names[i], name)) {
            if (add_title(text, title, out, sizeof(out)) || s->write(s->ctx, path, out))
                return fail(r, "could not save %s", path);
        } else if (removed && s->write(s->ctx, path, text)) {
            return fail(r, "could not save %s", path);
        }
    }
    s->changed(s->ctx);
    put(r, "OK\n");
    return finish(r);
}

static size_t do_set(const ctl_store *s, reply *r, const char *key, const char *value)
{
    if (strcmp(key, "preset"))
        return fail(r, "only \"SET preset\" is known");
    if (strcmp(value, "auto") && (!ctl_valid_name(value) || !exists(s, value)))
        return fail(r, "no preset called %s", value);
    if (set_conf_preset(s, value))
        return fail(r, "could not save wheelpad.conf");
    s->changed(s->ctx);
    put(r, "OK\n");
    return finish(r);
}

size_t wheelpad_ctl_handle(const ctl_store *s, const char *req, size_t len, char *out, size_t cap)
{
    reply r = {out, cap, 0};
    if (cap < 8)
        return 0;
    static char buf[WHEELPAD_CTL_MAX_REQUEST + 1];
    if (len > WHEELPAD_CTL_MAX_REQUEST)
        return fail(&r, "the request is too long");
    memcpy(buf, req, len);
    buf[len] = 0;
    if (strlen(buf) != len)
        return fail(&r, "the request has a zero byte");
    char *body = strchr(buf, '\n');
    if (body)
        *body++ = 0;
    else
        body = buf + len;
    char *cr = strchr(buf, '\r');
    if (cr)
        *cr = 0;

    char cmd[16] = "", a[64] = "", b[64] = "";
    const int nargs = sscanf(buf, "%15s %63s %63s", cmd, a, b);
    if (nargs < 1)
        return fail(&r, "empty request");
    if (!strcmp(cmd, "STATUS"))
        return do_status(s, &r);
    if (!strcmp(cmd, "INPUT"))
        return do_input(s, &r);
    if (!strcmp(cmd, "LIST"))
        return do_list(s, &r);
    if (!strcmp(cmd, "GET") && nargs >= 2) {
        if (!ctl_valid_name(a))
            return fail(&r, "no preset called %s", a);
        char path[64];
        preset_file(path, sizeof(path), a);
        put(&r, "OK\n");
        const int n = s->read(s->ctx, path, r.out + r.len, r.cap - r.len);
        if (n < 0)
            return fail(&r, "no preset called %s", a);
        r.len += (size_t)n;
        return finish(&r);
    }
    if (!strcmp(cmd, "PUT") && nargs >= 2)
        return do_put(s, &r, a, body);
    if (!strcmp(cmd, "DELETE") && nargs >= 2)
        return do_delete(s, &r, a);
    if (!strcmp(cmd, "RENAME") && nargs >= 3)
        return do_rename(s, &r, a, b);
    if (!strcmp(cmd, "ASSIGN") && nargs >= 3)
        return do_assign(s, &r, a, b);
    if (!strcmp(cmd, "SET") && nargs >= 3)
        return do_set(s, &r, a, b);
    if (!strcmp(cmd, "STOP")) {
        s->stop(s->ctx);
        put(&r, "OK\n");
        return finish(&r);
    }
    return fail(&r, "unknown request: %s", cmd);
}
