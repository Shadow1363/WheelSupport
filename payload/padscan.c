/* SPDX-License-Identifier: GPL-3.0-or-later */
/* padscan: READ-ONLY. Finds the running game(s) and reports which libScePad functions each one
 * imports, where its import slots are, and whether they are already bound. Nothing in the game is
 * written. This tells us what wheelbridge must hook (milestone A in G29-ALL-GAMES-PLAN.md).
 *
 * Two independent methods:
 *  1. Relocation tables: walk the game's loaded-object list (the rtld layout PoorDS4 uses on
 *     6.02..12.40), read each app module's PLT / GLOB_DAT relocations and match the symbol NIDs.
 *     Every pointer is sanity-checked first; if the layout looks wrong on 13.60 the walk stops.
 *  2. Value scan: read the game modules' memory and look for 8-byte values equal to libScePad's
 *     exported function addresses (bound import slots). Needs no kernel structure layout.
 *
 * Output: /data/wheelprobe/padscan.txt (log) and /data/wheelprobe/padscan-<TITLE>.txt per game.
 * Create /data/wheelprobe/nortld to skip method 1. */
#include <elf.h>
#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/mdbg.h>
#include <ps5/nid.h>

#include "padscan_logic.h"
#include "probe_common.h"

/* ---------------------------------------------------------------- what we look for */

static const char *const PAD_FUNCS[] = {
    /* input reads: the ones wheelbridge would hook */
    "scePadRead", "scePadReadExt", "scePadReadState", "scePadReadStateExt", "scePadGetDataInternal",
    "scePadReadForTracker", "scePadReadBlasterForTracker", "scePadReadHistory",
    /* controller identity */
    "scePadOpen", "scePadOpenExt", "scePadOpenExt2", "scePadClose", "scePadGetHandle", "scePadInit",
    "scePadGetControllerInformation", "scePadGetExtControllerInformation", "scePadGetControllerType",
    "scePadGetDeviceInfo", "scePadGetDeviceId", "scePadGetLicenseControllerInformation", "scePadIsDS",
    "scePadGetCapability", "scePadGetInfo", "scePadGetInfoByPortType",
    /* wheels and other special devices */
    "scePadDeviceClassParseData", "scePadDeviceClassGetExtendedInformation", "scePadGetExtensionUnitInfo",
    /* output: rumble / force feedback hooks later */
    "scePadSetVibration", "scePadSetVibrationMode", "scePadSetTriggerEffect", "scePadGetTriggerEffectState",
    "scePadOutputReport", "scePadSetFeatureReport", "scePadSetLightBar", "scePadResetLightBar",
    /* motion / misc */
    "scePadSetMotionSensorState", "scePadSetTiltCorrectionState", "scePadSetAngularVelocityDeadbandState",
    "scePadResetOrientation", "scePadSetProcessFocus", "scePadSetProcessPrivilege", "scePadSetLoginUserNumber",
    "scePadIsControllerUpdateRequired", "scePadGetIdleCount",
};
#define NFUNCS (sizeof(PAD_FUNCS) / sizeof(PAD_FUNCS[0]))
#define N_READ_FUNCS 8 /* the first 8 above */

/* sceKernelGetAppInfo layout (as used by PoorDS4) */
typedef struct {
    uint32_t app_id;
    uint64_t unknown1;
    char title_id[14];
    char unknown2[0x3c];
} app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

/* rtld loaded-object list (PoorDS4 GameBridgeDynlib*Prefix; proc + 0x3e8 -> list head) */
#define PROC_DYNLIB_OFFSET 0x3e8
typedef struct {
    uint64_t next;
    uint64_t path;
    uint64_t unknown0[2];
    uint32_t refcount;
    uint32_t alignment0;
    uint64_t handle;
    uint64_t mapbase;
    uint64_t mapsize;
    uint64_t sections;
    uint64_t section_count;
    uint64_t unknown1;
    uint8_t reserved_to_dynsec[0x148u - 0x58u];
    uint64_t dynsec;
} rtld_object_t;
typedef struct {
    uint64_t list_next, list_prev, sysvec;
    uint32_t refcount, alignment0;
    uint64_t size;
    uint64_t symtab, symtab_size, strtab, strtab_size;
    uint64_t plt_rela, plt_rela_size, rela, rela_size;
} rtld_dynsec_t;
_Static_assert(offsetof(rtld_object_t, dynsec) == 0x148, "rtld object layout");
_Static_assert(offsetof(rtld_dynsec_t, rela_size) == 0x60, "rtld dynsec layout");

/* ---------------------------------------------------------------- per-game state */

#define MAX_MODULES 16
#define MAX_SLOTS 64

typedef struct {
    uint64_t address, value;
    int func;   /* index into PAD_FUNCS */
    int bound;  /* value == libScePad's export */
    int source; /* 1 relocation table, 2 value scan, 3 both */
    int prot;   /* page protection of the slot (1 read, 2 write, 4 exec), -1 unknown */
    char kind[10];
} slot_t;

typedef struct {
    pid_t pid;
    char title[16];
    FILE *out;
    uint32_t libpad;
    uint64_t libpad_base;
    uint64_t addr[NFUNCS];
    char nid[NFUNCS][12];
    struct {
        uint64_t base, size;
        char path[96];
    } mod[MAX_MODULES];
    int nmod;
    slot_t slot[MAX_SLOTS];
    int nslot;
    unsigned imports_total, scanned_mib;
} game_t;

static void R(game_t *g, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void R(game_t *g, const char *fmt, ...)
{
    if (!g->out)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g->out, fmt, ap);
    va_end(ap);
    fflush(g->out);
}

static void add_slot(game_t *g, uint64_t address, uint64_t value, int func, int source, const char *kind)
{
    for (int i = 0; i < g->nslot; i++)
        if (g->slot[i].address == address) {
            g->slot[i].source |= source;
            return;
        }
    if (g->nslot >= MAX_SLOTS)
        return;
    slot_t *s = &g->slot[g->nslot++];
    s->address = address;
    s->value = value;
    s->func = func;
    s->bound = g->addr[func] && value == g->addr[func];
    s->source = source;
    s->prot = -1;
    snprintf(s->kind, sizeof(s->kind), "%s", kind);
}

/* rtld metadata may live in kernel memory or in the game's own memory */
static int read_meta(pid_t pid, uint64_t addr, void *buf, size_t len)
{
    if (padscan_is_kernel_ptr(addr) && padscan_is_kernel_ptr(addr + len - 1))
        return kernel_copyout((intptr_t)addr, buf, len) == 0 ? 0 : -1;
    if (padscan_is_user_ptr(addr) && padscan_is_user_ptr(addr + len - 1))
        return mdbg_copyout(pid, (intptr_t)addr, buf, len) == 0 ? 0 : -1;
    return -1;
}

/* ---------------------------------------------------------------- method 1: relocation tables */

static void scan_relocations(game_t *g, const rtld_object_t *o, int mi)
{
    rtld_dynsec_t ds;
    if (!padscan_is_kernel_ptr(o->dynsec) || read_meta(g->pid, o->dynsec, &ds, sizeof(ds)) != 0) {
        R(g, "  module %d: dynsec %#llx unreadable\n", mi, (unsigned long long)o->dynsec);
        return;
    }
    R(g, "  module %d: symtab %#llx (%llu B) strtab %#llx (%llu B) plt %#llx (%llu B) rela %#llx (%llu B)\n", mi,
      (unsigned long long)ds.symtab, (unsigned long long)ds.symtab_size, (unsigned long long)ds.strtab,
      (unsigned long long)ds.strtab_size, (unsigned long long)ds.plt_rela, (unsigned long long)ds.plt_rela_size,
      (unsigned long long)ds.rela, (unsigned long long)ds.rela_size);
    if (ds.symtab_size < sizeof(Elf64_Sym) || ds.symtab_size > 0x2000000 || !ds.strtab_size ||
        ds.strtab_size > 0x2000000) {
        R(g, "  module %d: symbol table sizes implausible, skipped\n", mi);
        return;
    }
    const uint64_t nsym = ds.symtab_size / sizeof(Elf64_Sym);
    const uint64_t tables[2] = {ds.plt_rela, ds.rela};
    const uint64_t sizes[2] = {ds.plt_rela_size, ds.rela_size};
    const unsigned want[2] = {R_X86_64_JMP_SLOT, R_X86_64_GLOB_DAT};
    for (int t = 0; t < 2; t++) {
        if (!sizes[t] || sizes[t] > 0x2000000 || sizes[t] % sizeof(Elf64_Rela))
            continue;
        const uint64_t n = sizes[t] / sizeof(Elf64_Rela);
        Elf64_Rela win[64];
        for (uint64_t i = 0; i < n; i++) {
            if (i % 64 == 0) {
                const uint64_t cnt = n - i < 64 ? n - i : 64;
                if (read_meta(g->pid, tables[t] + i * sizeof(Elf64_Rela), win, (size_t)cnt * sizeof(Elf64_Rela))) {
                    R(g, "  module %d: %s table unreadable at entry %llu\n", mi, t ? "rela" : "plt",
                      (unsigned long long)i);
                    break;
                }
            }
            const Elf64_Rela r = win[i % 64];
            if (ELF64_R_TYPE(r.r_info) != want[t])
                continue;
            const uint64_t si = ELF64_R_SYM(r.r_info);
            if (si >= nsym)
                continue;
            Elf64_Sym sym;
            if (read_meta(g->pid, ds.symtab + si * sizeof(sym), &sym, sizeof(sym)) || sym.st_shndx != SHN_UNDEF ||
                sym.st_name >= ds.strtab_size)
                continue;
            g->imports_total++;
            char name[64];
            memset(name, 0, sizeof(name));
            uint64_t nl = ds.strtab_size - sym.st_name;
            if (nl > sizeof(name) - 1)
                nl = sizeof(name) - 1;
            if (read_meta(g->pid, ds.strtab + sym.st_name, name, (size_t)nl))
                continue;
            const int f = padscan_match_symbol(name, (const char(*)[12])g->nid, PAD_FUNCS, NFUNCS);
            if (f < 0)
                continue;
            const uint64_t slot = o->mapbase + r.r_offset;
            uint64_t value = 0;
            (void)mdbg_copyout(g->pid, (intptr_t)slot, &value, sizeof(value));
            add_slot(g, slot, value, f, 1, t ? "GLOB_DAT" : "JMP_SLOT");
        }
    }
}

/* 1 if the object looks like a real rtld object (guards against a changed layout on this firmware) */
static int object_plausible(const rtld_object_t *o)
{
    return padscan_is_user_ptr(o->mapbase) && o->mapsize && o->mapsize < UINT64_C(0x100000000) &&
           o->handle < 0x10000 && (padscan_is_kernel_ptr(o->path) || padscan_is_user_ptr(o->path)) &&
           (!o->next || padscan_is_kernel_ptr(o->next));
}

static int walk_modules(game_t *g, int with_relocs)
{
    const uint64_t proc = (uint64_t)kernel_get_proc(g->pid);
    uint64_t head = 0, obj = 0;
    if (!padscan_is_kernel_ptr(proc) || kernel_copyout((intptr_t)(proc + PROC_DYNLIB_OFFSET), &head, 8) ||
        !padscan_is_kernel_ptr(head) || kernel_copyout((intptr_t)head, &obj, 8) || !padscan_is_kernel_ptr(obj)) {
        R(g, "rtld: object list not found (proc %#llx head %#llx first %#llx) - layout differs on this firmware\n",
          (unsigned long long)proc, (unsigned long long)head, (unsigned long long)obj);
        return -1;
    }
    int count = 0, saw_libpad = 0;
    R(g, "\nLoaded modules:\n");
    while (obj && count < 512) {
        rtld_object_t o;
        if (!padscan_is_kernel_ptr(obj) || kernel_copyout((intptr_t)obj, &o, sizeof(o)) != 0)
            break;
        if (!object_plausible(&o)) {
            R(g, "rtld: object %d at %#llx does not look like a loaded module - stopping the walk\n", count,
              (unsigned long long)obj);
            if (!count)
                return -1;
            break;
        }
        char path[96];
        memset(path, 0, sizeof(path));
        (void)read_meta(g->pid, o.path, path, sizeof(path) - 1);
        const int is_libpad = o.mapbase == g->libpad_base;
        saw_libpad |= is_libpad;
        const int is_app = o.handle == 0 || ((strstr(path, "/app0") || strstr(path, "app0/")) &&
                                             !strstr(path, "/system") && !strstr(path, "fakelib"));
        R(g, "  %-3d handle %#-6llx base %#014llx size %#010llx %-6s %s\n", count, (unsigned long long)o.handle,
          (unsigned long long)o.mapbase, (unsigned long long)o.mapsize, is_app ? "APP" : is_libpad ? "PAD" : "",
          path);
        if (is_app && g->nmod < MAX_MODULES) {
            g->mod[g->nmod].base = o.mapbase;
            g->mod[g->nmod].size = o.mapsize;
            snprintf(g->mod[g->nmod].path, sizeof(g->mod[g->nmod].path), "%s", path);
            g->nmod++;
            if (with_relocs)
                scan_relocations(g, &o, count);
        }
        obj = o.next;
        count++;
    }
    R(g, "rtld: %d modules, libScePad %s in the list (cross-check with the SDK)\n", count,
      saw_libpad ? "found" : "NOT found");
    return count;
}

/* ---------------------------------------------------------------- method 2: value scan */

static void on_hit(void *ctx, uint64_t address, size_t index)
{
    game_t *g = ctx;
    add_slot(g, address, g->addr[index], (int)index, 2, "value");
}

static void scan_range(game_t *g, uint64_t base, uint64_t size)
{
    static uint8_t buf[0x1000];
    if (size > UINT64_C(0x20000000))
        size = UINT64_C(0x20000000); /* 512 MiB per module at most */
    /* page by page: a read that crosses into an unmapped page can fail or come back partial, and a
     * stale buffer must never be scanned again (that produced phantom slots 64 KiB apart) */
    for (uint64_t off = 0; off < size; off += 0x1000) {
        const size_t n = (size_t)(size - off < 0x1000 ? size - off : 0x1000);
        memset(buf, 0, n);
        if (mdbg_copyout(g->pid, (intptr_t)(base + off), buf, n) != 0)
            continue; /* unmapped / no access: skip */
        padscan_scan_qwords(buf, n, base + off, g->addr, NFUNCS, on_hit, g);
        g->scanned_mib = (unsigned)(g->scanned_mib + n / 1024);
    }
}

/* without the rtld list: the game's small read-write mappings from the VM map */
static void scan_vmmap(game_t *g)
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, g->pid};
    size_t len = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || !len) {
        R(g, "vmmap: unavailable (errno %d)\n", errno);
        return;
    }
    len += len / 4;
    uint8_t *b = malloc(len);
    if (!b || sysctl(mib, 4, b, &len, NULL, 0) != 0) {
        R(g, "vmmap: read failed (errno %d)\n", errno);
        free(b);
        return;
    }
    uint64_t total = 0;
    for (size_t off = 0; off + sizeof(int) <= len;) {
        const struct kinfo_vmentry *e = (const struct kinfo_vmentry *)(b + off);
        if (e->kve_structsize <= 0)
            break;
        const uint64_t sz = e->kve_end - e->kve_start;
        if ((e->kve_protection & 3) == 3 && sz <= UINT64_C(0x1000000) && total < UINT64_C(0x40000000)) {
            scan_range(g, e->kve_start, sz);
            total += sz;
        }
        off += (size_t)e->kve_structsize;
    }
    R(g, "vmmap: scanned %llu MiB of read-write mappings\n", (unsigned long long)(total >> 20));
    free(b);
}

/* ---------------------------------------------------------------- one game */

static void scan_game(pid_t pid, const char *title)
{
    static game_t g;
    memset(&g, 0, sizeof(g));
    g.pid = pid;
    snprintf(g.title, sizeof(g.title), "%s", title);
    char path[128];
    snprintf(path, sizeof(path), PROBE_DIR "/padscan-%s.txt", title);
    g.out = fopen(path, "w");
    probe_log("scan: %s pid %d -> %s\n", title, pid, path);
    R(&g, "# padscan %s pid %d firmware %#x\n", title, pid, kernel_get_fw_version());

    if (kernel_dynlib_handle(pid, "libScePad.sprx", &g.libpad) != 0 || !g.libpad)
        (void)kernel_dynlib_handle(pid, "libScePad", &g.libpad);
    if (!g.libpad) {
        R(&g, "libScePad is not loaded in this process: the game reads no pads through it.\n");
        probe_notify("padscan %s: libScePad not loaded", title);
        if (g.out)
            fclose(g.out);
        return;
    }
    g.libpad_base = (uint64_t)kernel_dynlib_mapbase_addr(pid, g.libpad);
    R(&g, "libScePad: handle %#x base %#llx\n\nExports resolved in this process:\n", g.libpad,
      (unsigned long long)g.libpad_base);
    for (size_t i = 0; i < NFUNCS; i++) {
        nid_encode(PAD_FUNCS[i], g.nid[i]);
        g.addr[i] = (uint64_t)kernel_dynlib_dlsym(pid, g.libpad, PAD_FUNCS[i]);
        if (!g.addr[i])
            g.addr[i] = (uint64_t)kernel_dynlib_resolve(pid, g.libpad, g.nid[i]);
        R(&g, "  %-42s nid %.11s  %#llx\n", PAD_FUNCS[i], g.nid[i], (unsigned long long)g.addr[i]);
    }

    const int rtld_ok = walk_modules(&g, !probe_flag_exists("nortld")) > 0;
    R(&g, "\nValue scan:\n");
    if (rtld_ok && g.nmod) {
        for (int i = 0; i < g.nmod; i++)
            scan_range(&g, g.mod[i].base, g.mod[i].size);
        R(&g, "  scanned %u MiB of %d app module(s)\n", g.scanned_mib / 1024, g.nmod);
    } else {
        scan_vmmap(&g);
    }

    /* ---- summary */
    R(&g, "\nImport slots found (%u imports read from the relocation tables):\n", g.imports_total);
    R(&g, "  %-30s %-10s %-14s %-14s %-6s %-5s %s\n", "function", "kind", "slot", "value", "bound", "prot", "found by");
    for (int i = 0; i < g.nslot; i++)
        g.slot[i].prot = kernel_get_vmem_protection(g.pid, (intptr_t)g.slot[i].address, 8);
    char reads[512];
    size_t rk = 0;
    reads[0] = 0;
    for (size_t f = 0; f < NFUNCS; f++) {
        int n = 0, nb = 0;
        for (int i = 0; i < g.nslot; i++) {
            const slot_t *s = &g.slot[i];
            if (s->func != (int)f)
                continue;
            n++;
            nb += s->bound;
            char prot[8];
            if (s->prot < 0)
                snprintf(prot, sizeof(prot), "?");
            else
                snprintf(prot, sizeof(prot), "%c%c%c", s->prot & 1 ? 'r' : '-', s->prot & 2 ? 'w' : '-',
                         s->prot & 4 ? 'x' : '-');
            R(&g, "  %-30s %-10s %#-14llx %#-14llx %-6s %-5s %s\n", PAD_FUNCS[f], s->kind,
              (unsigned long long)s->address, (unsigned long long)s->value, s->bound ? "yes" : "NO", prot,
              s->source == 3 ? "both" : s->source == 1 ? "relocation" : "value scan");
        }
        if (n && f < N_READ_FUNCS && rk < sizeof(reads) - 48)
            rk += (size_t)snprintf(reads + rk, sizeof(reads) - rk, "%s%s(%d%s)", rk ? " " : "", PAD_FUNCS[f] + 6, n,
                                   nb == n ? "" : " unbound");
    }
    if (!g.nslot)
        R(&g, "  none\n");
    R(&g, "\nInput read functions used: %s\n", rk ? reads : "none found");
    probe_log("scan: %s reads: %s\n", title, rk ? reads : "none found");
    probe_notify("padscan %s: %s", title, rk ? reads : "no pad read imports found - send the report");
    if (g.out)
        fclose(g.out);
}

/* ---------------------------------------------------------------- find games */

/* Any "ABCD12345" title ID: retail games (PPSA, CUSA) and homebrew/emulators with their own IDs.
 * System apps (NPXS...) are left out. */
static int looks_like_title(const char *t)
{
    if (!strncmp(t, "NPXS", 4))
        return 0;
    for (int i = 0; i < 4; i++)
        if (t[i] < 'A' || t[i] > 'Z')
            return 0;
    for (int i = 4; i < 9; i++)
        if (t[i] < '0' || t[i] > '9')
            return 0;
    return 1;
}

static int find_games(pid_t *pids, char (*titles)[16], int max, int verbose)
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t len = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || !len)
        return 0;
    len += len / 4;
    uint8_t *b = malloc(len);
    if (!b || sysctl(mib, 4, b, &len, NULL, 0) != 0) {
        free(b);
        return 0;
    }
    int n = 0;
    for (size_t off = 0; off + sizeof(int) <= len;) {
        const struct kinfo_proc *p = (const struct kinfo_proc *)(b + off);
        if (p->ki_structsize <= 0)
            break;
        off += (size_t)p->ki_structsize;
        if (p->ki_pid <= 1 || p->ki_pid == getpid())
            continue;
        app_info_t info;
        memset(&info, 0, sizeof(info));
        if (sceKernelGetAppInfo(p->ki_pid, &info) != 0 || !info.title_id[0])
            continue;
        info.title_id[sizeof(info.title_id) - 1] = 0;
        const int game = looks_like_title(info.title_id);
        if (verbose)
            probe_log("app: pid %d %-12s %s %s\n", p->ki_pid, info.title_id, p->ki_comm, game ? "<- game" : "");
        if (game && n < max) {
            pids[n] = p->ki_pid;
            snprintf(titles[n], 16, "%s", info.title_id);
            n++;
        }
    }
    free(b);
    return n;
}

int main(void)
{
    probe_log_open("padscan.txt");
    probe_log("padscan (read-only) starting, pid %d, firmware %#x\n", getpid(), kernel_get_fw_version());
    probe_raise_rights();
    unlink(PROBE_DIR "/stop");

    pid_t pids[8];
    char titles[8][16];
    int n = find_games(pids, titles, 8, 1);
    if (!n) {
        probe_notify("padscan: no game running. Start one (get in-game) within 2 minutes");
        for (int i = 0; i < 60 && !n && !probe_stop_requested(); i++) {
            sleep(2);
            n = find_games(pids, titles, 8, 0);
        }
        if (n) {
            probe_notify("padscan: found %s, scanning in 20 s (get into gameplay)", titles[0]);
            sleep(20);
        }
    }
    if (!n) {
        probe_notify("padscan: no game found");
        return 1;
    }
    for (int i = 0; i < n; i++)
        scan_game(pids[i], titles[i]);
    probe_log("padscan done\n");
    return 0;
}
