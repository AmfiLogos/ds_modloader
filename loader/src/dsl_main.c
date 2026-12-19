// The loader core, the same C on every OS (Mac: dsload.dylib, Windows: inside the baselib.dll proxy). The OS start
// part (dsl_os.h: start/mac, start/win) owns the process entry and calls, in order:
//   dsl_core_log_open; dsl_core_start (before GameAssembly is mapped):
//   1. game build from the start part (Mac: the GameAssembly file's arm64 LC_UUID; Windows: PE stamp) + launcher pin;
//      unknown build -> nothing loads;
//   2. scan <mods>/<id>/mod.json, keep enabled code modules for this build + platform, check sha256, requires,
//      conflicts, per-build tables; order = dependencies first, then profile order;
//   3. open each module (dlopen / LoadLibrary), call dsl_module_load.
//   dsl_core_ga_mapped (none of GameAssembly's code has run): engine init, il2cpp_init hook, dsl_module_early.
// il2cpp_init returned: dsl_plugin_init of every module, then new hooks go to the late stub page.
// Crash guard per module and phase: <state dir>/<id>.pending left over at the next start = it crashed there.
#define DSI_IMPLEMENTATION                    /* ds_i18n.h: the string tables live in this file (one per binary) */
#include "dsl_internal.h"
#include "dsl_menu.h"
#include "dsl_stub.h"
#include "dsl_os.h"
#include "../sdk/dsl_sdk.h"
#include "dsl_bie.h"
#include "dsl_ml.h"
#include "dsl_deps.h"
#include "dsl_native_fixes.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdarg.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <pthread.h>

uintptr_t dsl_ga_base;
uint64_t dsl_text_lo, dsl_text_hi, dsl_image_end;
const char *dsl_build_id;
static char ga_path_s[1024];

static FILE *lf;
static pthread_mutex_t loglock = PTHREAD_MUTEX_INITIALIZER;
static char logdir[1024], statedir[1100], modsdir[1024], profile_path[1100], self_path[1024];
char dsl_core_self_utf8[1024];

#define MAXP 32
#define MAXT 512
typedef struct { char name[64]; uintptr_t rva; } TabEnt;
struct DSLPlugin {
    char id[64], version[32], dir[1100], file[1200], sig[64], ndir[1100];
    int idx, state;                       /* 0 listed, 1 active, 2 failed, 3 skipped */
    int api, order_key, ordered, gameplay;
    int fit;                              /* loadable here (build, platform, files, table) before the dependency rule */
    int crash_off;                        /* state 3 by the crash guard (it stopped the game while starting last time) */
    char dep_off[64];                     /* state 3: it requires this mod, which did not start (cascade, idea 3a) */
    int boot_off;                         /* state 3 by the boot guard: this start runs with mods off (idea 4) */
    int in_init, nmiss, names_off;        /* name check (kit 0.1.32): misses of dsl_need_* during dsl_plugin_init */
    char miss[200];                       /* the first missing name */
    void *h;
    JNode *mf;                            /* parsed mod.json */
    TabEnt *tab; int ntab;
    dsl_module_load_fn load; dsl_module_early_fn early; dsl_plugin_init_fn init;
    double ms_open, ms_load, ms_early, ms_init;   /* start times (wall clock, ms): dlopen, dsl_module_load / early / init */
};
static struct DSLPlugin P[MAXP];
static int np;
static struct DSLPlugin *ORDER[MAXP];
static int norder;
static DSLHost host;
static char provided[64][64]; static int nprovided;   /* enabled non-code mods (data / patch / builtin) */
/* every installed mod for the dependency rule (dsl_deps.h): this process's verdict, the Mods window's reasons */
#define MAXD (MAXP * 2 + 64)
static DslDep DEPS[MAXD]; static int ndeps;

/* ------------------------------------------------------------------ log */
void dsl_log(const char *fmt, ...) {
    if (!lf) return;
    pthread_mutex_lock(&loglock);
    struct timeval tv; gettimeofday(&tv, NULL);
    time_t sec = tv.tv_sec;                         /* tv_sec is a long on Windows (32 bit), time_t 64 bit */
    char ts[32]; strftime(ts, sizeof ts, "%H:%M:%S", localtime(&sec));
    fprintf(lf, "%s.%03d ", ts, (int)(tv.tv_usec / 1000));
    va_list ap; va_start(ap, fmt); vfprintf(lf, fmt, ap); va_end(ap);
    fputc('\n', lf); fflush(lf);
    pthread_mutex_unlock(&loglock);
}
const char *dsl_owner_name(int owner) {
    if (owner == DSL_OWNER_LOADER) return "the loader";
    return (owner >= 0 && owner < np) ? P[owner].id : "?";
}

/* ------------------------------------------------------------------ files */
static char *read_file(const char *path, size_t max) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    char *b = malloc(max + 1); size_t n = fread(b, 1, max, f); fclose(f);
    b[n] = 0; return b;
}
static int write_file(const char *path, const char *text) {
    char tmp[1300]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb"); if (!f) return -1;   /* "wb": text mode on Windows writes CRLF and read_file ("rb") then never matched a crash guard signature */
    fputs(text, f); fflush(f); fsync(fileno(f)); fclose(f);
    return rename(tmp, path);
}
static void mkdirs(const char *p) {
    char b[1100]; snprintf(b, sizeof b, "%s", p);
    for (char *s = b + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(b, 0755); *s = '/'; }
    mkdir(b, 0755);
}
static void file_sig(const char *path, char *out, size_t n) {
    struct stat st;
    if (stat(path, &st)) { snprintf(out, n, "missing"); return; }
    snprintf(out, n, "%lld:%ld", (long long)st.st_size, (long)st.st_mtime);
}
static int sha256_file(const char *path, char out[65]) { return dsl_os_sha256_file(path, out); }

/* ------------------------------------------------------------------ crash guard (same rules as dsmods loader 1.0) */
static void guard_path(char *out, size_t n, const char *id, const char *ext) { snprintf(out, n, "%s/%s.%s", statedir, id, ext); }
static int guard_check(const char *id, const char *sig, const char *what) {
    char pend[1200], dis[1200]; guard_path(pend, sizeof pend, id, "pending"); guard_path(dis, sizeof dis, id, "disabled");
    char *p = read_file(pend, 4096);
    if (p) {
        char txt[700]; snprintf(txt, sizeof txt, "%s\nthe game stopped during: %s\n", sig, p[0] ? p : "?");
        write_file(dis, txt); unlink(pend);
        dsl_log("CRASH GUARD: the game stopped last time while %s ran (%s). %s is now OFF. It is tried again when its file changes, "
                "or when you delete %s", what, p, id, dis);
        free(p);
    }
    char *d = read_file(dis, 4096);
    if (!d) return 0;
    char *nl = strchr(d, '\n'); if (nl) *nl = 0;
    int same = strcmp(d, sig) == 0; free(d);
    if (same) { dsl_log("%s is OFF by the crash guard (file %s)", what, dis); return 1; }
    unlink(dis);
    dsl_log("%s: file changed since the crash; crash guard reset, trying again", what);
    return 0;
}
static void guard_enter(const char *id, const char *phase) { char p[1200]; guard_path(p, sizeof p, id, "pending"); write_file(p, phase); }
static void guard_leave(const char *id) { char p[1200]; guard_path(p, sizeof p, id, "pending"); unlink(p); }
static int codepatch_marked;
static char loader_sig[64];
void dsl_mark_codepatch(void) {
    if (codepatch_marked) return;
    codepatch_marked = 1; guard_enter("_codepatch", "runtime code patching (hook stubs)");
}

/* ------------------------------------------------------------------ boot guard (tModLoader study idea 4)
   Two starts in a row that died AFTER the modules started and BEFORE the title (a mod's hook crashes the boot; the
   per-module guard above covers only the load / early / init calls): the next start runs with mods off, says why at the
   title and opens the Mods window. dsload_state/_boot.pending = the modules started in this process; removed at the
   first idle title and at a normal quit (atexit). A start that finds it adds one to _boot.count; the title resets the
   count. Off in test copies (-batchmode, DSRIG_CTL / DSRIG_PORT) and in a soft restart B (a prewarmed B that A drops
   dies on purpose); DSL_BOOTGUARD=1 forces it on, =0 off. */
static int boot_hatch, boot_marked;
static int boot_guard_on(void) {
    const char *e = getenv("DSL_BOOTGUARD");
    if (e && *e) return strcmp(e, "0") != 0;
    return !dsl_os_batchmode() && !getenv("DSRIG_CTL") && !getenv("DSRIG_PORT") && !dsl_soft_wanted();
}
static void boot_clear(int title) {
    char p[1200];
    if (boot_marked) { guard_path(p, sizeof p, "_boot", "pending"); unlink(p); boot_marked = 0; }
    if (title) { guard_path(p, sizeof p, "_boot", "count"); unlink(p); }
}
static void boot_at_exit(void) { boot_clear(0); }
static void boot_check(void) {
    if (!boot_guard_on()) return;
    char pend[1200], cnt[1200]; guard_path(pend, sizeof pend, "_boot", "pending"); guard_path(cnt, sizeof cnt, "_boot", "count");
    char *c = read_file(cnt, 64); int n = c ? atoi(c) : 0; free(c);
    char *p = read_file(pend, 256);
    if (p) {
        free(p); unlink(pend); n++;
        char b[16]; snprintf(b, sizeof b, "%d\n", n); write_file(cnt, b);
        dsl_log("BOOT GUARD: the last start ended after the mods started and before the title (%d start(s) in a row)", n);
    }
    if (n < 2) return;
    boot_hatch = 1; unlink(cnt);
    dsl_log("BOOT GUARD: %d starts in a row ended before the title: this start runs with mods off; the Mods window opens at the title", n);
}
/* the modules started: from here to the title, a death counts */
static void boot_mark(void) {
    if (boot_hatch || boot_marked || !boot_guard_on()) return;
    int any = 0; for (int i = 0; i < norder; i++) if (ORDER[i]->state == 1) any = 1;
    if (!any) return;
    char p[1200]; guard_path(p, sizeof p, "_boot", "pending");
    if (write_file(p, "modules started, title not reached\n")) return;
    boot_marked = 1; atexit(boot_at_exit);
}

/* ------------------------------------------------------------------ build guard */
/* Build guard: the game build must be the pinned one, else no module starts and no hook / patch is written.
   Pinned = the launcher's build for this world (DSML_BUILD, or "build" in the DSML_SESSION file) when given,
   and always one of the builds this loader was made for (dsl_builds.h). The reason goes to dsload.log, stderr,
   <log dir>/dsload_status.json (for the launcher) and, in a normal (not -batchmode) start, one system notice. */
static char status_why[2048];                         /* a translated sentence or three (UTF-8, Cyrillic: 2 bytes a letter) */
static void json_esc(char *out, size_t n, const char *s) {
    size_t k = 0;
    for (; s && *s && k + 7 < n; s++) {
        if (*s == '"' || *s == '\\') { out[k++] = '\\'; out[k++] = *s; }
        else if ((unsigned char)*s < 0x20) k += (size_t)snprintf(out + k, n - k, "\\u%04x", *s);
        else out[k++] = *s;
    }
    out[k] = 0;
}
static void write_status(int active, const char *reason, const char *uuid, const char *found, const char *pinned) {
    if (!logdir[0]) return;
    char known[512], w[4200], e[5200];
    snprintf(known, sizeof known, "%s", dsl_os_build_list());
    json_esc(w, sizeof w, status_why);
    snprintf(e, sizeof e, "{\"loader\":\"%s\",\"api\":\"%s\",\"active\":%s,\"reason\":\"%s\",\"uuid\":\"%s\",\"found_build\":\"%s\",\"pinned_build\":\"%s\",\"loader_builds\":[%s],\"message\":\"%s\"}\n",
             DSL_RELEASE, DSL_LOADER_VERSION, active ? "true" : "false", reason, uuid ? uuid : "", found ? found : "", pinned ? pinned : "", known, w);
    char path[1200]; snprintf(path, sizeof path, "%s/dsload_status.json", logdir);
    write_file(path, e);
}
/* mods off this session: the notice also says which worlds the Load list will not show (dsl_saves.c). Windows: no
   save-folder redirect, the game lists its own saves, the modded worlds are hidden; Mac copy: the game saves are.
   And, before any world is opened (nothing can refuse a load in this session), which of the listed worlds a turned-off
   save_dependent mod marks as its own (Hell: worlds on Hell), in that mod's words (dsl_saves_off_marked; nvboot 2). */
static void hidden_note(void) {
    char n[900], w[1200]; int win = 0;
#ifdef _WIN32
    win = 1;
#endif
    dsl_saves_off_note(win, n, sizeof n);
    dsl_saves_off_marked(win, w, sizeof w);
    size_t k = strlen(status_why);
    if (n[0]) { snprintf(status_why + k, sizeof status_why - k, "%s%s", k ? "\n\n" : "", n); k = strlen(status_why); }
    if (w[0]) snprintf(status_why + k, sizeof status_why - k, "%s%s", k ? "\n\n" : "", w);
    dsi_utf8_fix_end(status_why);
}
static void build_refused(const char *reason, const char *uuid, const char *found, const char *pinned) {
    dsl_build_id = NULL;
    hidden_note();
    dsl_log("GAME BUILD CHECK FAILED (%s): %s", reason, status_why);
    dsl_log("no mod starts, no hook and no code patch is written; the game runs unmodded");
    fprintf(stderr, "dsload: %s\n", status_why);
    write_status(0, reason, uuid, found, pinned);
    if (dsl_os_batchmode() || getenv("DSL_NO_ALERT")) return;
    dsl_os_notice(TR("Dungeon Settlers: mods are off"), status_why);
}
/* the launcher's pinned build for this start, or NULL */
static const char *launcher_pin(void) {
    static char pin[64];
    const char *e = getenv("DSML_BUILD");
    if (e && *e) { snprintf(pin, sizeof pin, "%s", e); return pin; }
    const char *sp = getenv("DSML_SESSION");
    char *txt = sp ? read_file(sp, 8 << 20) : NULL;
    JNode *j = txt ? json_parse(txt) : NULL; free(txt);
    const char *b = json_str(j, "build");
    if (b && *b) snprintf(pin, sizeof pin, "%s", b);
    json_free(j);
    return pin[0] ? pin : NULL;
}

/* ------------------------------------------------------------------ host API */
static void h_log(DSLPlugin *self, const char *fmt, ...) {
    char buf[1024]; va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    dsl_log("[%s] %s", self ? self->id : "?", buf);
}
static const char *h_plugin_id(DSLPlugin *self) { return self ? self->id : ""; }
static void *h_rva(uintptr_t r) { return dsl_ga_base ? (void*)(dsl_ga_base + r) : NULL; }
static int h_ready(void) { return dsl_ready; }
static int mod_hook(DSLPlugin *self, void *t, void *r, void **o, const char *who, const char *method) {
    dsl_fastboot_yield(t, who);                 /* the loader's fast boot gives its method to a mod that hooks it (Hell tables) */
    return dsl_hook_m(self->idx, t, r, o, who, method);
}
static int h_hook(DSLPlugin *self, void *t, void *r, void **o) {
    if (!self || self->state != 1) return -1;
    return mod_hook(self, t, r, o, self->id, NULL);
}
static int h_hook_method(DSLPlugin *self, const char *ns, const char *k, const char *m, int argc, void *r, void **o) {
    if (!self || self->state != 1) return -1;
    void *a = dsl_find_method_address(ns, k, m, argc);
    if (!a) { dsl_log("[%s] hook %s.%s refused: method not found", self->id, k, m); return -1; }
    char who[160], key[200]; snprintf(who, sizeof who, "%s %s.%s", self->id, k, m);
    snprintf(key, sizeof key, "%s.%s.%s/%d", ns ? ns : "", k, m, argc);
    if (m && (!strcmp(m, "Update") || !strcmp(m, "LateUpdate") || !strcmp(m, "FixedUpdate")))   /* FRAME RULE (loader/NOTES.md) */
        dsl_log("[%s] hooks %s.%s: for a frame tick use dsl_on_event(DSL_EV_FRAME) (loader events, SDK API 7)", self->id, k, m);
#ifdef _WIN32
    int stub = dsl_x64_ret_stub((const uint8_t *)a);                 /* SHARED STUB RULE (dsl_stub.h) */
    if (stub) {
        dsl_log("[%s] hook %s.%s refused: on Windows its code is a %d-byte stub (\"ret\") that many other methods share (rva %#llx); "
                "the hook would run for all of them. Hook a method that calls it instead.", self->id, k, m, stub,
                (unsigned long long)((uintptr_t)a - dsl_ga_base));
        return -1;
    }
#endif
    return mod_hook(self, a, r, o, who, key);
}
static int h_unhook(DSLPlugin *self, void *t) { return self ? dsl_unhook(self->idx, t, self->id) : -1; }
static int h_hook_rva(DSLPlugin *self, uintptr_t rva, void *r, void **o, const char *name) {
    if (!self || self->state != 1 || !dsl_ga_base) return -1;
    char who[160]; snprintf(who, sizeof who, "%s %s", self->id, name ? name : "");
    return mod_hook(self, (void*)(dsl_ga_base + rva), r, o, who, NULL);
}
static void *h_table(DSLPlugin *self, const char *name) {
    if (!self || !name || !dsl_ga_base) return NULL;
    for (int i = 0; i < self->ntab; i++) if (!strcmp(self->tab[i].name, name)) return (void*)(dsl_ga_base + self->tab[i].rva);
    return NULL;
}
/* paths handed to modules: in the form their own fopen opens (dsl_os_native_path) */
static const char *h_module_dir(DSLPlugin *self) {
    if (!self) return "";
    if (!self->ndir[0]) dsl_os_native_path(self->dir, self->ndir, sizeof self->ndir);
    return self->ndir;
}
static const char *h_ga_path(void) {
    static char n[1024];
    if (!dsl_ga_base) return NULL;
    if (!n[0]) dsl_os_native_path(ga_path_s, n, sizeof n);
    return n;
}
static int h_patch_rva(DSLPlugin *self, uintptr_t rva, const void *old, const void *neu, size_t n, const char *name) {
    if (!self || self->state != 1 || !dsl_ga_base) return -1;
    char who[160]; snprintf(who, sizeof who, "%s %s", self->id, name ? name : "");
    return dsl_patch(self->idx, (void*)(dsl_ga_base + rva), old, neu, n, who);
}
static char *modset_json;                       /* built after the modules started (write_modset) */
static size_t h_gameplay_mods(char *buf, size_t n) {
    size_t need = modset_json ? strlen(modset_json) : 2;
    if (buf && n) snprintf(buf, n, "%s", modset_json ? modset_json : "{}");
    return need;
}
static int h_module_loaded(const char *id) {
    for (int i = 0; i < np; i++) if (!strcmp(P[i].id, id)) return P[i].state == 1;
    return 0;
}
static struct DSLPlugin *find_mod_early(const char *id) { for (int i = 0; i < np; i++) if (!strcmp(P[i].id, id)) return &P[i]; return NULL; }
/* for dsl_reg.c (API 3 services) */
const char *dsl_mods_dir(void) { return modsdir; }
const char *dsl_profile_file(void) { return profile_path; }
const char *dsl_log_dir(void) { return logdir; }
int dsl_plugin_index(DSLPlugin *self) { return self ? self->idx : -1; }
const char *dsl_plugin_name(DSLPlugin *self) { return self ? self->id : "loader"; }
int dsl_plugin_running(DSLPlugin *self) { return self && self->state == 1; }
/* dsl_reg.c: an installed mod's name as the Mods window shows it (current language), NULL = not installed / not read yet */
__attribute__((weak)) const char *dsl_mod_name_of(const char *id) { (void)id; return NULL; }
/* the dependency reason (dsl_deps.h text, current language) of a switched-on mod this process does not run; 0 = none.
   UX L6: the needed mod by its name in the list ("Locked Slots", "Gesperrte Plätze"), not its folder id; turned off: what to do */
int dsl_mod_dep_text(const char *id, char *out, size_t cap) {
    struct DSLPlugin *cp = find_mod_early(id);
    if (cp && cp->state == 3 && cp->dep_off[0]) {                    /* cascade (idea 3a): its required mod did not start */
        const char *nm = dsl_mod_name_of(cp->dep_off);
        snprintf(out, cap, TR("needs %s, which cannot run"), nm && *nm ? nm : cp->dep_off); dsi_utf8_fix_end(out);
        return 1;
    }
    DslDep *x = dsl_dep_find(DEPS, ndeps, id);
    if (!x || !x->on || x->ok || x->why == DSL_DEP_OK) return 0;
    DslDep y = *x; size_t n = strcspn(x->arg, "<>=! ");
    char need[64]; snprintf(need, sizeof need, "%.*s", (int)n, x->arg);
    const char *nm = dsl_mod_name_of(need);
    if (nm && *nm) snprintf(y.arg, sizeof y.arg, "%s%s", nm, x->arg + n);
    dsl_dep_text(&y, out, cap);
    if (x->why == DSL_DEP_OFF && out[0]) { char t[600]; snprintf(t, sizeof t, TR("%s. Turn it on."), out); snprintf(out, cap, "%s", t); dsi_utf8_fix_end(out); }
    return 1;
}
int dsl_mod_state(const char *id, const char **why) {
    struct DSLPlugin *p = find_mod_early(id);
    if (why) *why = !p || p->names_off ? TR_NOOP("not loaded: not made for this game version or this computer") : p->state == 2 ? TR_NOOP("it crashed while starting")
                  : p->state == 3 && p->boot_off ? TR_NOOP("off for this start: the game closed twice in a row while starting with mods")
                  : p->state == 3 && p->crash_off ? TR_NOOP("it stopped the game while starting last time, so it stays off until it is updated")
                  : p->state == 3 ? TR_NOOP("not loaded: it needs another mod, clashes with one, or crashed last time") : "";   /* keys: the Mods window translates */
    return p ? p->state : 0;
}

/* ------------------------------------------------------------------ manifests */
#define split_req dsl_dep_split                       /* dsl_deps.h: the one rule for every part */
static struct DSLPlugin *find_mod(const char *id) {
    for (int i = 0; i < np; i++) if (!strcmp(P[i].id, id)) return &P[i];
    return NULL;
}
static int is_provided(const char *id) { for (int i = 0; i < nprovided; i++) if (!strcmp(provided[i], id)) return 1; return 0; }
/* the dependency rule for a set the Mods window is about to start (ids in profile order): ok[i] for ids[i]. Every
   installed mod's mod.json is read again (a mod package may have arrived while the game runs); a code module that
   cannot load here (build, platform, files) counts as off; the launcher's own mods stay. */
void dsl_deps_for_set(const char *const *ids, int n, int *ok) {
    static DslDep D[MAXD]; int nd = 0;
    JNode *keep[MAXD]; int nk = 0;
    DIR *d = opendir(modsdir);
    char names[MAXD][256]; int nn = 0;
    struct dirent *e;
    while (d && (e = readdir(d)) && nn < MAXD) if (e->d_name[0] != '.') snprintf(names[nn++], 256, "%s", e->d_name);
    if (d) closedir(d);
    qsort(names, (size_t)nn, 256, (int (*)(const void*, const void*))strcmp);
    for (int k = 0; k < nn && nk < MAXD; k++) {
        char mp[1400]; snprintf(mp, sizeof mp, "%s/%s/mod.json", modsdir, names[k]);
        char *t = read_file(mp, 1 << 20); JNode *m = t ? json_parse(t) : NULL; free(t);
        const char *id = json_str(m, "id");
        DslDep *x = id && !strcmp(id, names[k]) ? dsl_dep_add(D, &nd, MAXD, id, m, NULL, NULL, k) : NULL;
        if (!x) { json_free(m); continue; }
        keep[nk++] = m;
        x->on = 0;
        for (int i = 0; i < n; i++) if (!strcmp(ids[i], id)) { x->on = 1; x->order = i; }
        struct DSLPlugin *p = find_mod(id);
        if (p && !p->fit) x->on = 0;
    }
    for (int i = 0; i < ndeps; i++) if (DEPS[i].fixed) { DslDep *x = dsl_dep_add(D, &nd, MAXD, DEPS[i].id, NULL, NULL, NULL, 0); if (x) x->fixed = x->on = 1; }
    dsl_deps_resolve(D, nd, DSL_LOADER_VERSION, NULL);
    for (int i = 0; i < n; i++) { DslDep *x = dsl_dep_find(D, nd, ids[i]); ok[i] = !x || x->ok; }
    for (int i = 0; i < nk; i++) json_free(keep[i]);
}

/* the Mods window's switch rule (dsl_deps.h dsl_deps_turn_on / _off) over the installed mods: on_ids = the switches
   after the click (a mod that is not a switch, hidden or a custom difficulty, counts as on). out = the ids to switch too
   (on: to turn on; off: on mods that need it); missing = required entries no installed mod answers. Returns how many ids. */
int dsl_deps_switch(const char *id, const char *const *on_ids, int n_on, char (*out)[64], int max, char (*missing)[96], int *nmiss, int maxmiss) {
    static DslDep D[MAXD]; int nd = 0, na = 0, on_click = 0;
    JNode *keep[MAXD]; int nk = 0;
    if (nmiss) *nmiss = 0;
    DIR *d = opendir(modsdir);
    static char names[MAXD][256]; int nn = 0;
    struct dirent *e;
    while (d && (e = readdir(d)) && nn < MAXD) if (e->d_name[0] != '.') snprintf(names[nn++], 256, "%s", e->d_name);
    if (d) closedir(d);
    qsort(names, (size_t)nn, 256, (int (*)(const void*, const void*))strcmp);
    for (int k = 0; k < nn && nk < MAXD; k++) {
        char mp[1400]; snprintf(mp, sizeof mp, "%s/%s/mod.json", modsdir, names[k]);
        char *t = read_file(mp, 1 << 20); JNode *m = t ? json_parse(t) : NULL; free(t);
        const char *mid = json_str(m, "id");
        DslDep *x = mid && !strcmp(mid, names[k]) ? dsl_dep_add(D, &nd, MAXD, mid, m, NULL, NULL, k) : NULL;
        if (!x) { json_free(m); continue; }
        keep[nk++] = m;
        x->on = dsl_mf_difficulty(m) != 0;
        for (int i = 0; i < n_on; i++) if (!strcmp(on_ids[i], mid)) x->on = 1;
    }
    for (int i = 0; i < ndeps; i++) if (DEPS[i].fixed) { DslDep *x = dsl_dep_add(D, &nd, MAXD, DEPS[i].id, NULL, NULL, NULL, 0); if (x) x->fixed = x->on = 1; }
    for (int i = 0; i < nprovided; i++) { DslDep *x = dsl_dep_add(D, &nd, MAXD, provided[i], NULL, NULL, NULL, 0); if (x) x->fixed = x->on = 1; }
    DslDep *me = dsl_dep_find(D, nd, id);
    if (me) {
        static int add[MAXD]; on_click = me->on;
        int c = on_click ? dsl_deps_turn_on(D, nd, (int)(me - D), add, missing, nmiss, maxmiss) : dsl_deps_turn_off(D, nd, (int)(me - D), add);
        for (int k = 0; k < nd && c > 0 && na < max; k++) if (add[k]) snprintf(out[na++], 64, "%s", D[k].id);
    }
    dsl_log("deps: %s %s: %d other switch(es)%s", id, on_click ? "on" : "off", na, nmiss && *nmiss ? ", something required is not installed" : "");
    for (int i = 0; i < nk; i++) json_free(keep[i]);
    return na;
}

static int str_in(const JNode *arr, const char *s) {
    if (!arr) return -1;
    if (arr->t == JN_STR) return !strcmp(arr->str, s) || !strcmp(arr->str, "*");
    if (arr->t != JN_ARR) return -1;
    int i = 0;
    for (JNode *c = arr->child; c; c = c->next, i++) if (c->t == JN_STR && (!strcmp(c->str, s) || !strcmp(c->str, "*"))) return 1;
    return 0;
}
static int list_pos(const JNode *arr, const char *s) {
    int i = 0;
    if (arr && arr->t == JN_ARR) for (JNode *c = arr->child; c; c = c->next, i++) if (c->t == JN_STR && !strcmp(c->str, s)) return i;
    return -1;
}

static int safe_rel(const char *s, int allow_slash) {
    if (!s || !*s || s[0] == '/' || s[0] == '\\' || strchr(s, '\\') || strchr(s, ':') || strstr(s, "..")) return 0;
    if (!allow_slash && strchr(s, '/')) return 0;
    return 1;
}

static int load_table(struct DSLPlugin *p, const char *rel) {
    if (!safe_rel(rel, 1)) { dsl_log("%s: per-build table path '%s' refused", p->id, rel ? rel : ""); return -1; }
    char path[1400]; snprintf(path, sizeof path, "%s/%s", p->dir, rel);
    char *t = read_file(path, 1 << 20);
    if (!t) { dsl_log("%s: per-build table %s not found", p->id, rel); return -1; }
    p->tab = calloc(MAXT, sizeof *p->tab);
    if (!p->tab) { free(t); return -1; }
    char *sv = NULL;
    for (char *line = strtok_r(t, "\r\n", &sv); line && p->ntab < MAXT; line = strtok_r(NULL, "\r\n", &sv)) {
        if (line[0] == '#' || !line[0]) continue;
        char name[64]; char rv[40];
        if (sscanf(line, "%63s %39s", name, rv) != 2) continue;
        p->tab[p->ntab].rva = (uintptr_t)strtoull(rv, NULL, 0);
        snprintf(p->tab[p->ntab].name, sizeof p->tab[p->ntab].name, "%s", name);
        p->ntab++;
    }
    free(t);
    dsl_log("%s: per-build table %s: %d entries", p->id, rel, p->ntab);
    return 0;
}

/* read every <mods>/<id>/mod.json; keep enabled code modules that fit this build */
static void scan_mods(const char *build) {
    char *prof_txt = read_file(profile_path, 1 << 20);
    JNode *prof = prof_txt ? json_parse(prof_txt) : NULL;
    free(prof_txt);
    if (prof_txt && !prof) dsl_log("profile %s: not valid JSON: every installed mod is enabled", profile_path);
    if (!prof) dsl_log("no profile (%s): every installed mod is enabled", profile_path);
    JNode *enabled = json_get(prof, "enabled"), *order = json_get(prof, "order"), *prov = json_get(prof, "provided");
    JNode *keep[MAXD]; int nkeep = 0;                           /* non-code mod.json trees, alive until the rule ran */

    DIR *d = opendir(modsdir);
    if (!d) { dsl_log("mods folder %s not found: no modules", modsdir); json_free(prof); return; }
    struct dirent *e;
    char names[MAXP * 2][256]; int nn = 0;
    while ((e = readdir(d)) && nn < MAXP * 2) if (e->d_name[0] != '.') snprintf(names[nn++], 256, "%s", e->d_name);
    closedir(d);
    qsort(names, (size_t)nn, 256, (int (*)(const void*, const void*))strcmp);
    for (int k = 0; k < nn && np < MAXP; k++) {
        char dir[1100], mp[1200]; snprintf(dir, sizeof dir, "%s/%s", modsdir, names[k]); snprintf(mp, sizeof mp, "%s/mod.json", dir);
        char *txt = read_file(mp, 1 << 20);
        if (!txt) continue;
        JNode *m = json_parse(txt); free(txt);
        if (!m || m->t != JN_OBJ) { dsl_log("%s: mod.json is not valid JSON: skipped", names[k]); json_free(m); continue; }
        const char *id = json_str(m, "id"), *kind = json_str(m, "kind");
        if (!kind) kind = json_str(m, "type");
        if (!id || strcmp(id, names[k])) { dsl_log("%s: mod.json id '%s' does not match the folder: skipped", names[k], id ? id : ""); json_free(m); continue; }
        DslDep *dp = dsl_dep_add(DEPS, &ndeps, MAXD, id, m, enabled, order, k);
        if (enabled && str_in(enabled, id) == 0 && dsl_mf_difficulty(m)) dsl_log("%s: custom difficulty: runs whenever installed (only worlds on level %d use it)", id, dsl_mf_difficulty(m));
        else if (enabled && str_in(enabled, id) == 0) { dsl_log("%s: not enabled in the profile", id); if (dp) dp->mf = NULL; json_free(m); continue; }
        if (!kind || strcmp(kind, "code")) {                       /* data / patch / builtin: applied to the copy by the launcher;
                                                                       bepinex / melon: run by the OS start part */
            if (dp && nkeep < MAXD) keep[nkeep++] = m; else { if (dp) dp->mf = NULL; json_free(m); }
            continue;
        }
        struct DSLPlugin *p = &P[np]; memset(p, 0, sizeof *p);
        snprintf(p->id, sizeof p->id, "%s", id); snprintf(p->dir, sizeof p->dir, "%s", dir);
        snprintf(p->version, sizeof p->version, "%s", json_str(m, "version") ? json_str(m, "version") : "?");
        p->mf = m; p->idx = np; p->state = 0;
        const char *scope = json_str(m, "scope");
        p->gameplay = !(scope && !strcmp(scope, "client"));          /* default: gameplay (launcher model.rs) */
        { const char *ca = json_str(m, "category");                 /* launcher features: never in the gameplay set (dsl_reg.c set_lines) */
          if (ca ? !strcmp(ca, "feature") : (!strcmp(id, "multiplayer") || !strcmp(id, "custom-modes"))) p->gameplay = 0; }
        JNode *api = json_get(m, "api"); p->api = api && api->t == JN_NUM ? (int)api->num : 1;
        int pos = list_pos(order, id); if (pos < 0) pos = list_pos(enabled, id);
        p->order_key = pos < 0 ? 1000 + np : pos;
        np++;
        /* build */
        if (dsl_fix_native_in_build(id, build)) { p->state = 3; dsl_log("%s: fixed natively in game build %s: not loaded", id, build); continue; }
        JNode *gb = json_get(m, "game_builds"); if (!gb) gb = json_get(m, "game_build");
        if (str_in(gb, build) == 0) { p->state = 3; dsl_log("%s: made for game build(s) other than %s: not loaded", id, build); continue; }
        if (p->api < 1 || p->api > DSL_API_VERSION) { p->state = 3; dsl_log("%s: module API %d, loader API %d: not loaded", id, p->api, DSL_API_VERSION); continue; }
        /* platform files */
        JNode *plat = json_get(json_get(m, "platforms"), DSL_PLATFORM);
        const char *entry = plat ? json_str(plat, "entry") : NULL;
        char defname[80]; snprintf(defname, sizeof defname, "%s" DSL_MODULE_EXT, id);
        if (json_get(m, "platforms") && !plat) { p->state = 3; dsl_log("%s: no " DSL_PLATFORM " build: not loaded", id); continue; }
        if (entry && !safe_rel(entry, 1)) { p->state = 3; dsl_log("%s: entry path '%s' refused: not loaded", id, entry); continue; }
        snprintf(p->file, sizeof p->file, "%s/%s", dir, entry ? entry : defname);
        JNode *files = plat ? json_get(plat, "files") : NULL;
        int bad = 0;
        if (files && files->t == JN_OBJ) for (JNode *f = files->child; f; f = f->next) {
            if (f->t != JN_STR) continue;
            if (!safe_rel(f->key, 0)) { dsl_log("%s: file path '%s' refused", id, f->key ? f->key : ""); bad = 1; break; }
            char fp[1400], h[65]; snprintf(fp, sizeof fp, "%s/%s", dir, f->key);
            if (sha256_file(fp, h)) { dsl_log("%s: file %s missing", id, f->key); bad = 1; }
            else if (strcasecmp(h, f->str)) { dsl_log("%s: file %s sha256 %s, mod.json says %s", id, f->key, h, f->str); bad = 1; }
        }
        if (bad) { p->state = 3; dsl_log("%s: files do not match mod.json: not loaded", id); continue; }
        /* per-build table: "tables" (or the plan's "hooks") -> build -> platform -> file */
        JNode *tb = json_get(m, "tables"); if (!tb) tb = json_get(m, "hooks");
        if (tb && tb->t == JN_OBJ) {
            const char *rel = json_str(json_get(tb, build), DSL_PLATFORM);
            if (!rel) { p->state = 3; dsl_log("%s: no " DSL_PLATFORM " table for game build %s: not loaded", id, build); continue; }
            if (load_table(p, rel)) { p->state = 3; continue; }
        }
    }
    /* the launcher's own mods (profile "provided"): any version */
    if (prov && prov->t == JN_ARR) for (JNode *c = prov->child; c; c = c->next) if (c->t == JN_STR) {
        DslDep *x = dsl_dep_add(DEPS, &ndeps, MAXD, c->str, NULL, NULL, NULL, 0);
        if (x) x->fixed = x->on = 1;
        if (nprovided < 64 && !is_provided(c->str)) snprintf(provided[nprovided++], 64, "%s", c->str);
    }
    json_free(prof);
    /* requires / optional / conflicts of code modules and BepInEx plugins (dsl_deps.h; the starters decided the
       BepInEx set the same way): a code module that cannot load counts as off */
    for (int i = 0; i < np; i++) { P[i].fit = P[i].state == 0; DslDep *x = dsl_dep_find(DEPS, ndeps, P[i].id); if (x) x->on = x->on && P[i].fit; }
    dsl_deps_resolve(DEPS, ndeps, DSL_LOADER_VERSION, dsl_log);
    for (int i = 0; i < np; i++) { DslDep *x = dsl_dep_find(DEPS, ndeps, P[i].id); if (x && P[i].state == 0 && !x->ok) P[i].state = 3; }
    for (int i = 0; i < ndeps; i++)                             /* after the launcher's ones: the enabled non-code mods that run */
        if (!DEPS[i].fixed && DEPS[i].ok && strcmp(DEPS[i].kind, "code") && nprovided < 64 && !is_provided(DEPS[i].id))
            snprintf(provided[nprovided++], 64, "%s", DEPS[i].id);
    for (int i = 0; i < ndeps; i++) { int code = !strcmp(DEPS[i].kind, "code"); if (!code) DEPS[i].mf = NULL; }   /* freed below */
    for (int i = 0; i < nkeep; i++) json_free(keep[i]);
    /* order: dependencies first, ties by profile order (Kahn) */
    for (;;) {
        struct DSLPlugin *best = NULL;
        for (int i = 0; i < np; i++) {
            if (P[i].state != 0 || P[i].ordered) continue;
            int ready = 1;
            for (int opt = 0; opt < 2; opt++) {                    /* an optional one, when it loads, goes first too */
                JNode *rq = json_get(P[i].mf, opt ? "optional" : "requires");
                if (rq && rq->t == JN_ARR) for (JNode *c = rq->child; c; c = c->next) {
                    char rid[64], op[3], ver[32]; if (c->t != JN_STR) continue; split_req(c->str, rid, sizeof rid, op, ver);
                    struct DSLPlugin *o = find_mod(rid);
                    if (o && o->state == 0 && !o->ordered) ready = 0;
                }
            }
            if (ready && (!best || P[i].order_key < best->order_key)) best = &P[i];
        }
        if (!best) break;
        best->ordered = 1; ORDER[norder++] = best;
    }
    for (int i = 0; i < np; i++) if (P[i].state == 0 && !P[i].ordered) { P[i].state = 3; dsl_log("%s: dependency cycle: not loaded", P[i].id); }
    char ol[1024] = ""; for (int i = 0; i < norder; i++) { strlcat(ol, i ? ", " : "", sizeof ol); strlcat(ol, ORDER[i]->id, sizeof ol); }
    dsl_log("load order: %s", norder ? ol : "(none)");
}

/* ------------------------------------------------------------------ start times (tModLoader study idea 8)
   Each module's dlopen, dsl_module_load, dsl_module_early and dsl_plugin_init are timed (wall clock). After the last
   init one line in EVERY dsload.log (players' bug reports too): "start times: <id> <ms> ms (open a, load b, early c,
   init d), ... ; slowest <id> <ms> ms; modules <ms> ms in all" (slowest first; the module's own time = load + early +
   init, dlopen is the system's file checks). Test copies: a module whose own time passes START_SLOW_MS logs
   "SLOW-MOD <id> <ms> start (...)" (dsl_start_times_check, first event frame); the tests fail on it. */
#define START_SLOW_MS 2000.0
static double ms_now(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static double own_ms(const struct DSLPlugin *p) { return p->ms_load + p->ms_early + p->ms_init; }
static void start_times_log(void) {
    struct DSLPlugin *s[MAXP]; int n = 0; double all = 0;
    for (int i = 0; i < norder; i++) if (ORDER[i]->h) { s[n++] = ORDER[i]; all += own_ms(ORDER[i]) + ORDER[i]->ms_open; }
    if (!n) return;
    for (int i = 1; i < n; i++) for (int j = i; j > 0 && own_ms(s[j]) > own_ms(s[j - 1]); j--) { struct DSLPlugin *t = s[j]; s[j] = s[j - 1]; s[j - 1] = t; }
    char b[1600]; size_t o = 0; b[0] = 0;
    for (int i = 0; i < n && o + 120 < sizeof b; i++)
        o += (size_t)snprintf(b + o, sizeof b - o, "%s%s %.1f ms (open %.1f, load %.1f, early %.1f, init %.1f)", i ? ", " : "", s[i]->id,
                              own_ms(s[i]), s[i]->ms_open, s[i]->ms_load, s[i]->ms_early, s[i]->ms_init);
    dsl_log("start times: %s; slowest %s %.1f ms; modules %.1f ms in all (open included)", b, s[0]->id, own_ms(s[0]), all);
}
void dsl_start_times_check(void) {
    for (int i = 0; i < norder; i++) {
        struct DSLPlugin *p = ORDER[i];
        if (p->h && own_ms(p) > START_SLOW_MS)
            dsl_log("SLOW-MOD %s %.0f start (ms of its own start: load %.0f, early %.0f, init %.0f; limit %.0f; dlopen %.0f not counted): "
                    "a start this slow delays every player's game; do the work later or on another thread",
                    p->id, own_ms(p), p->ms_load, p->ms_early, p->ms_init, START_SLOW_MS, p->ms_open);
    }
}

/* ------------------------------------------------------------------ phases */
/* CASCADE (tModLoader study idea 3a; tML ModLoader.cs CollectEnabledDependents with includeWeak false): a code mod that
   did not start (failed load / early / init, no binary, the crash guard) takes every code mod that REQUIRES it off too,
   recursively; one already opened loses its hooks like a failed one. "optional" never cascades. ORDER has the needed
   mods first, so a dependent is off before its own phase runs. */
static int requires_id(const struct DSLPlugin *q, const char *id) {
    JNode *rq = json_get(q->mf, "requires");
    if (rq && rq->t == JN_ARR) for (JNode *c = rq->child; c; c = c->next) {
        char rid[64], op[3], ver[32]; if (c->t != JN_STR) continue; split_req(c->str, rid, sizeof rid, op, ver);
        if (!strcmp(rid, id)) return 1;
    }
    return 0;
}
static void cascade_off(const struct DSLPlugin *p) {
    for (int i = 0; i < norder; i++) {
        struct DSLPlugin *q = ORDER[i];
        if (q == p || (q->state != 0 && q->state != 1) || !requires_id(q, p->id)) continue;
        int n = q->state == 1 ? dsl_unhook_owner(q->idx) : 0;
        q->state = 3; snprintf(q->dep_off, sizeof q->dep_off, "%s", p->id);
        dsl_log("%s: OFF this session: it requires %s, which did not start; %d hook(s) removed", q->id, p->id, n);
        cascade_off(q);
    }
}
static int fail(struct DSLPlugin *p, const char *phase, int r) {
    int n = dsl_unhook_owner(p->idx); p->state = 2;
    dsl_log("%s: FAILED: %s returned %d; %d hook(s) removed; off for this session", p->id, phase, r, n);
    cascade_off(p);
    return -1;
}

/* name check (kit 0.1.32, tModLoader idea 9; ../NOTES.md "Name check"): host->need = the dsl_need_* lookups. A miss
   while the module's dsl_plugin_init runs is kept; run_init turns the module off when init returns. Later = log only. */
static void *h_need(DSLPlugin *self, int kind, const char *ns, const char *klass, const char *member, int argc) {
    const char *id = self ? self->id : "?";
    if (!dsl_ready) { dsl_log("NAME-RULE %s early %s.%s: game names work only from dsl_plugin_init", id, klass ? klass : "?", member ? member : ""); return NULL; }
    void *k = klass ? dsl_find_class(ns, klass) : NULL, *r = NULL, *m = NULL;
    if (k) switch (kind) {
    case DSL_NEED_CLASS: r = k; break;
    case DSL_NEED_METHOD: r = member ? dsl_find_method(k, member, argc) : NULL; break;
    case DSL_NEED_CODE: m = member ? dsl_find_method(k, member, argc) : NULL; r = dsl_method_address(m); break;
    case DSL_NEED_FIELD: { int32_t o = member ? dsl_field_offset(k, member) : -1; r = o >= 0 ? (void *)(uintptr_t)(o + 1) : NULL; break; }
    default: break;
    }
    if (r) return r;
    char nm[200];
    if (!k) snprintf(nm, sizeof nm, "%s%s%s", ns && *ns ? ns : "", ns && *ns ? "." : "", klass ? klass : "?");
    else if (kind == DSL_NEED_FIELD) snprintf(nm, sizeof nm, "%s.%s", klass, member ? member : "?");
    else if (kind == DSL_NEED_CLASS) snprintf(nm, sizeof nm, "%s", klass);
    else snprintf(nm, sizeof nm, "%s.%s(%d args)%s", klass, member ? member : "?", argc, m ? " has no code" : "");
    if (self && self->in_init) {
        if (!self->nmiss++) snprintf(self->miss, sizeof self->miss, "%s", nm);
        dsl_log("NAME-MISS %s %s", id, nm);
    } else dsl_log("NAME-RULE %s late %s: missing; look game names up in dsl_plugin_init (dsl_need_*)", id, nm);
    return NULL;
}

static void open_modules(void) {
    for (int i = 0; i < norder; i++) {
        struct DSLPlugin *p = ORDER[i];
        if (p->state) continue;                                       /* off by the cascade (a mod it requires did not start) */
        file_sig(p->file, p->sig, sizeof p->sig);
        char what[128]; snprintf(what, sizeof what, "module %s", p->id);
        if (guard_check(p->id, p->sig, what)) { p->state = 3; p->crash_off = 1; cascade_off(p); continue; }
        guard_enter(p->id, "loading the dylib");
        double t0 = ms_now();
        p->h = dsl_os_dlopen(p->file);
        p->ms_open = ms_now() - t0;
        if (!p->h) { guard_leave(p->id); p->state = 2; dsl_log("%s: FAILED to load: %s", p->id, dsl_os_dlerror()); cascade_off(p); continue; }
        const uint32_t *api = dsl_os_dlsym(p->h, "dsl_plugin_api_version");
        p->load = (dsl_module_load_fn)dsl_os_dlsym(p->h, "dsl_module_load");
        p->early = (dsl_module_early_fn)dsl_os_dlsym(p->h, "dsl_module_early");
        p->init = (dsl_plugin_init_fn)dsl_os_dlsym(p->h, "dsl_plugin_init");
        if (!api || *api < 1 || *api > DSL_API_VERSION || !(p->load || p->early || p->init)) {
            guard_leave(p->id); p->state = 2;
            dsl_log("%s: FAILED: %s (loader API %d)", p->id, !api ? "no dsl_plugin_api_version (DSL_PLUGIN() missing)" :
                    (*api < 1 || *api > DSL_API_VERSION) ? "API version not supported" : "no entry point", DSL_API_VERSION);
            cascade_off(p);
            continue;
        }
        p->state = 1;
        if (p->load) {
            guard_enter(p->id, "dsl_module_load");
            double t1 = ms_now();
            int r = p->load(&host, p);
            p->ms_load = ms_now() - t1;
            guard_leave(p->id);
            if (r) { fail(p, "dsl_module_load", r); continue; }
        } else guard_leave(p->id);
        dsl_log("%s %s: opened (API %u; entry points:%s%s%s)", p->id, p->version, *api, p->load ? " load" : "", p->early ? " early" : "", p->init ? " init" : "");
    }
}

static void run_init(void) {
    int ok = 0, n = 0;
    for (int i = 0; i < norder; i++) {
        struct DSLPlugin *p = ORDER[i];
        if (p->state != 1) continue;
        n++;
        if (p->init) {
            guard_enter(p->id, "dsl_plugin_init");
            double t1 = ms_now();
            p->in_init = 1; int r = p->init(&host, p); p->in_init = 0;
            p->ms_init = ms_now() - t1;
            guard_leave(p->id);
            if (p->nmiss) {                       /* name check: off at start, not broken later in play */
                p->names_off = 1;
                dsl_log("%s: not for this game version: %s missing (%d game name(s) missing, NAME-MISS lines above)", p->id, p->miss, p->nmiss);
                fail(p, "dsl_plugin_init (name check)", r ? r : -1); continue;
            }
            if (r) { fail(p, "dsl_plugin_init", r); continue; }
        }
        ok++; dsl_log("%s %s: loaded (%d hook(s))", p->id, p->version, dsl_hook_count(p->idx));
    }
    dsl_log("modules: %d loaded of %d opened; %d hook(s) active in the process", ok, n, dsl_hook_count(-2));
    start_times_log();
}

/* dsload_modset.json: what really runs, for the multiplayer join check (scope gameplay = every player needs it).
   Each code module: id, version, sha256 of its folder's files named in mod.json (else its dylib). Compared with the
   launcher's session lines (<id>@<version>:<sha>,...): a difference is logged, never fatal. */
typedef struct { char *p; size_t n, cap; } SB;
static void sb(SB *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void sb(SB *b, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); int k = vsnprintf(NULL, 0, fmt, ap); va_end(ap);
    if (b->n + (size_t)k + 1 > b->cap) { b->cap = (b->n + (size_t)k + 1) * 2; b->p = realloc(b->p, b->cap); }
    va_start(ap, fmt); vsnprintf(b->p + b->n, (size_t)k + 1, fmt, ap); va_end(ap); b->n += (size_t)k;
}
/* Cross-platform mod-set hashes: the sha256s listed in mod.json for EVERY platform ("platforms": {key: {"files":
   {name: sha256}}}, keys sorted, "any" = BepInEx plugins), so Mac and Windows give the same line for the same mod.
   Writes "<platform>/<name>":"<sha>" JSON members (json != 0) or the sorted shas joined by ',' into out. 0 = none listed. */
static int cmp_s(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }
static int listed_hashes(const JNode *mf, char *out, size_t cap, int json) {
    const char *ent[128]; int n = 0; static char buf[128][200];
    JNode *pl = json_get(mf, "platforms");
    if (pl && pl->t == JN_OBJ) for (JNode *k = pl->child; k; k = k->next) {
        JNode *fs = json_get(k, "files");
        if (fs && fs->t == JN_OBJ) for (JNode *f = fs->child; f && n < 128; f = f->next) if (f->t == JN_STR && f->key) {
            if (json) snprintf(buf[n], sizeof buf[n], "\"%s/%s\":\"%s\"", k->key ? k->key : "", f->key, f->str);
            else snprintf(buf[n], sizeof buf[n], "%s", f->str);
            for (char *c = buf[n]; *c && !json; c++) *c = (char)tolower((unsigned char)*c);
            ent[n] = buf[n]; n++;
        }
    }
    qsort(ent, (size_t)n, sizeof *ent, cmp_s);
    out[0] = 0;
    for (int i = 0; i < n; i++) { if (i) strlcat(out, ",", cap); strlcat(out, ent[i], cap); }
    return n;
}
/* .NET mod hosts for dsl_reg.c (src/dsl_ml.h): BepInEx (dsl_bie_*) or MelonLoader (dsl_ml_*), one per mod set */
int dsl_net_kind(const char *kind) { return !kind ? 0 : !strcmp(kind, "bepinex") ? DSL_NET_BIE : !strcmp(kind, "melon") ? DSL_NET_ML : 0; }
const char *dsl_net_name(int k) { return k == DSL_NET_ML ? "MelonLoader" : "BepInEx"; }
const char *dsl_net_size(int k) {
#ifdef _WIN32
    return k == DSL_NET_ML ? "20 MB" : "30 MB";
#else
    return k == DSL_NET_ML ? "52 MB" : "31 MB";
#endif
}
int dsl_net_check(const char *const *kinds, int n, char *why, size_t cap) {
    int b = 0, m = 0;
    for (int i = 0; i < n; i++) { int k = dsl_net_kind(kinds[i]); b |= k == DSL_NET_BIE; m |= k == DSL_NET_ML; }
    if (b && m) {
        if (why && cap) snprintf(why, cap, "%s", TR("BepInEx mods and MelonLoader mods cannot run together. Turn off the mods of one of them."));
        return -1;
    }
    return b ? DSL_NET_BIE : m ? DSL_NET_ML : 0;
}
int dsl_net_state(int k) { return k == DSL_NET_ML ? dsl_ml_state() : dsl_bie_state(); }
int dsl_net_env(int k, const char *const *dirs, int n, char *out, size_t cap) {
    return k == DSL_NET_ML ? dsl_ml_env(dirs, n, out, cap) : dsl_bie_env(dirs, k ? n : 0, out, cap);
}
int dsl_net_install_start(int k) { return k == DSL_NET_ML ? dsl_ml_install_start() : dsl_bie_install_start(); }
int dsl_net_install_poll(int k, char *why, size_t cap) { return k == DSL_NET_ML ? dsl_ml_install_poll(why, cap) : dsl_bie_install_poll(why, cap); }
int dsl_net_running_dir(int k, const char *d) { return k == DSL_NET_ML ? dsl_ml_running_dir(d) : k == DSL_NET_BIE ? dsl_bie_running_dir(d) : 0; }
void dsl_net_mark_ready(void) { dsl_bie_mark_ready(); dsl_ml_mark_ready(); }

/* for dsl_reg.c: "<sorted shas>" of a mod folder's mod.json (every platform); "" when it lists none */
int dsl_mod_hashes(const char *id, char *out, size_t cap) {
    char mp[1300]; snprintf(mp, sizeof mp, "%s/%s/mod.json", modsdir, id);
    char *t = read_file(mp, 1 << 20); JNode *m = t ? json_parse(t) : NULL; free(t);
    int n = m ? listed_hashes(m, out, cap, 0) : 0; if (!m && cap) out[0] = 0;
    json_free(m); return n;
}
static void write_modset(void) {
    char *stxt = NULL; const char *sp = getenv("DSML_SESSION");
    if (sp) stxt = read_file(sp, 8 << 20);
    JNode *sess = stxt ? json_parse(stxt) : NULL; free(stxt);
    JNode *lines = json_get(sess, "modset_lines");
    SB b = {0};
    sb(&b, "{\"build\":\"%s\",\"loader\":\"%s\",\"api\":\"%s\",\"session_modset\":\"%s\",\"gameplay\":[", dsl_build_id ? dsl_build_id : "",
       DSL_RELEASE, DSL_LOADER_VERSION, getenv("DSML_MODSET") ? getenv("DSML_MODSET") : (json_str(sess, "modset") ? json_str(sess, "modset") : ""));
    int first = 1, diffs = 0;
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) { sb(&b, "],\"client\":["); first = 1; }
        for (int i = 0; i < norder; i++) {
            struct DSLPlugin *p = ORDER[i];
            if (p->state != 1 || p->gameplay != (pass == 0)) continue;
            if (pass == 0 && !strcmp(p->id, "multiplayer")) continue;      /* not part of the set: its HELLO checks build + protocol */
            sb(&b, "%s{\"id\":\"%s\",\"version\":\"%s\",\"files\":{", first ? "" : ",", p->id, p->version); first = 0;
            JNode *files = json_get(json_get(json_get(p->mf, "platforms"), DSL_PLATFORM), "files");
            char shas[16][65]; int ns = 0;
            static char all[16384];
            if (listed_hashes(p->mf, all, sizeof all, 1)) {                   /* every platform's listed files */
                sb(&b, "%s", all);
                if (files && files->t == JN_OBJ) for (JNode *f = files->child; f && ns < 16; f = f->next) if (f->t == JN_STR) snprintf(shas[ns++], 65, "%s", f->str);
            } else if (files && files->t == JN_OBJ && files->child) {
                for (JNode *f = files->child; f && ns < 16; f = f->next) {
                    char fp[1400]; snprintf(fp, sizeof fp, "%s/%s", p->dir, f->key);
                    if (sha256_file(fp, shas[ns])) continue;
                    sb(&b, "%s\"%s\":\"%s\"", ns ? "," : "", f->key, shas[ns]); ns++;
                }
            } else if (!sha256_file(p->file, shas[0])) { const char *bn = strrchr(p->file, '/'); sb(&b, "\"%s\":\"%s\"", bn ? bn + 1 : p->file, shas[0]); ns = 1; }
            sb(&b, "}}");
            if (pass == 0 && lines && lines->t == JN_ARR) {           /* compare with the launcher's line for this mod */
                char key[128]; snprintf(key, sizeof key, "%s@%s", p->id, p->version);
                JNode *hit = NULL;
                for (JNode *l = lines->child; l; l = l->next) if (l->t == JN_STR && !strncmp(l->str, key, strlen(key)) && (l->str[strlen(key)] == ':' || !l->str[strlen(key)])) hit = l;
                if (!hit) { diffs++; dsl_log("mod set: %s runs here but is not in the launcher's gameplay list", key); }
                else for (int k = 0; k < ns; k++) if (!strcasestr(hit->str, shas[k])) { diffs++; dsl_log("mod set: %s file sha256 %s is not in the launcher's line '%s'", key, shas[k], hit->str); }
            }
        }
    }
    if (lines && lines->t == JN_ARR) for (JNode *l = lines->child; l; l = l->next) {
        if (l->t != JN_STR) continue;
        char id[64]; size_t k = 0; while (l->str[k] && l->str[k] != '@' && k < 63) { id[k] = l->str[k]; k++; } id[k] = 0;
        struct DSLPlugin *o = find_mod(id);
        if (o && o->state != 1) { diffs++; dsl_log("mod set: the launcher lists %s but it is not running (%s)", l->str, o->state == 2 ? "failed" : "skipped"); }
    }
    /* BepInEx plugins and MelonLoader mods (mod.json kind "bepinex" / "melon"; started outside dlopen: start/win,
       the Mac launcher) that the profile enables: in the set like a code module, with the same every-platform hashes */
    for (int pass = 0; pass < 2; pass++) {
        sb(&b, "%s", pass ? "],\"melon\":[" : "],\"bepinex\":[");
        int f1 = 1;
        for (int i = 0; i < nprovided; i++) {
            char mp[1300]; snprintf(mp, sizeof mp, "%s/%s/mod.json", modsdir, provided[i]);
            char *t = read_file(mp, 1 << 20); JNode *m = t ? json_parse(t) : NULL; free(t);
            const char *k = json_str(m, "kind");
            if (k && !strcmp(k, pass ? "melon" : "bepinex")) {
                static char all[16384]; listed_hashes(m, all, sizeof all, 1);
                const char *sc = json_str(m, "scope");
                sb(&b, "%s{\"id\":\"%s\",\"version\":\"%s\",\"scope\":\"%s\",\"files\":{%s}}", f1 ? "" : ",", provided[i],
                   json_str(m, "version") ? json_str(m, "version") : "", sc && !strcmp(sc, "client") ? "client" : "gameplay", all);
                f1 = 0;
            }
            json_free(m);
        }
    }
    sb(&b, "],\"provided\":[");
    for (int i = 0; i < nprovided; i++) sb(&b, "%s\"%s\"", i ? "," : "", provided[i]);
    sb(&b, "],\"data_fingerprint\":\"%s\"", dsl_moddata_fp_start());          /* mod data sync files at start (dsl_moddata.c) */
    sb(&b, ",\"check\":\"%s\",\"differences\":%d,\"world_refusals\":0}", !sess ? "no session" : (lines ? (diffs ? "differs" : "ok") : "no modset_lines"), diffs);
    json_free(sess);
    modset_json = b.p;
    char path[1200]; snprintf(path, sizeof path, "%s/dsload_modset.json", logdir);
    write_file(path, modset_json);
    dsl_log("mod set written to %s (check: %s, %d difference(s))", path, !sp ? "no session" : (diffs ? "differs" : "ok"), diffs);
}

int dsl_module_syms(const char *name, void **out, int max) {
    int k = 0;
    for (int i = 0; i < norder && k < max; i++) if (ORDER[i]->state == 1 && ORDER[i]->h) { void *f = dsl_os_dlsym(ORDER[i]->h, name); if (f) out[k++] = f; }
    return k;
}

void dsl_world_install(void **modules, int n);
static void world_install(void) {
    void *hs[MAXP]; int k = 0;
    for (int i = 0; i < norder; i++) if (ORDER[i]->state == 1) hs[k++] = ORDER[i]->h;
    dsl_world_install(hs, k);
}

static int (*orig_init)(const char *);
static int (*orig_init_utf16)(const void *);
static void on_il2cpp_ready(const char *via) {
    if (dsl_ready) return;
    dsl_ready = 1;
    guard_leave("_codepatch");
    dsl_log("il2cpp_init%s returned: runtime code patching works", via);
    if (dsl_il2cpp_bind()) dsl_log("il2cpp exports missing: name lookups will fail");
    dsl_soft_install();
    dsl_reg_ready(&host);                                            /* kit, rows, title "Mods": before the modules' init */
    dsl_saves_install();                                             /* the game's own saves in the Load list, played in place */
    dsl_cloud_install(&host);                                        /* modded-only saves: Steam Cloud backup */
    dsl_events_install();                                            /* loader events: view hooks before the modules listen */
    run_init();
    boot_mark();
    dsl_reg_after_init();
    write_modset();
    world_install();
    dsl_engine_set_late();
}
static int my_il2cpp_init(const char *domain) { int r = orig_init(domain); on_il2cpp_ready(""); return r; }
static int my_il2cpp_init_utf16(const void *domain) { int r = orig_init_utf16(domain); on_il2cpp_ready("_utf16"); return r; }

int (*dsl_core_prereq)(char *why, size_t n);
/* the start part's condition failed: modules opened by dsl_core_start go off before any of their hooks (as a failed
   dsl_module_load), no il2cpp_init hook, so no dsl_module_early / dsl_plugin_init; status file + one notice */
static void mods_off(const char *reason, const char *why) {
    int n = 0;
    for (int i = 0; i < norder; i++) if (ORDER[i]->state == 1) { dsl_unhook_owner(ORDER[i]->idx); ORDER[i]->state = 2; n++; }
    snprintf(status_why, sizeof status_why, "%s", why);
    hidden_note();
    dsl_log("START CONDITION FAILED (%s): %s", reason, status_why);
    dsl_log("%d module(s) off this session; no module hook, the game runs unmodded", n);
    write_status(0, reason, NULL, dsl_build_id, NULL);
    if (dsl_os_batchmode() || getenv("DSL_NO_ALERT")) return;
    dsl_os_notice(TR("Dungeon Settlers: mods are off"), status_why);
}

/* GameAssembly mapped (start part: Mac add-image callback, Windows DllMain), none of its code ran yet. The start part
   has checked that the mapped image is the build of dsl_core_start and set dsl_text_lo / hi, dsl_image_end and
   dsl_ga_sym. 0 = modules started (or nothing to do). */
int dsl_core_ga_mapped(uintptr_t base, const char *ga_path) {
    if (dsl_ga_base || !dsl_build_id) return -1;
    dsl_ga_base = base;
    snprintf(ga_path_s, sizeof ga_path_s, "%s", ga_path ? ga_path : "");
    host.ga_base = dsl_ga_base; host.game_build = dsl_build_id;
    dsl_log("GameAssembly build %s mapped at %p (code %#llx-%#llx, image end %#llx)", dsl_build_id, (void*)dsl_ga_base,
            (unsigned long long)dsl_text_lo, (unsigned long long)dsl_text_hi, (unsigned long long)dsl_image_end);
    int any = 0, want_init = 0;
    for (int i = 0; i < norder; i++) if (ORDER[i]->state == 1) { any = 1; if (ORDER[i]->init) want_init = 1; }
    if (getenv("DSML_SESSION") || getenv("DSL_PROFILE")) want_init = any = 1;   /* world check, Mods window: after il2cpp_init */
    if (dsl_soft_wanted()) any = 1;                                  /* B of a soft restart, even with no code mod */
    if (boot_hatch) any = 1;                                         /* boot guard: no module, but the Mods window at the title */
    if (any) want_init = 1;                                          /* soft restart (dsl_soft.c) needs il2cpp names */
    if (!any) return 0;
    if (guard_check("_codepatch", loader_sig, "runtime code patching")) {
        dsl_codepatch_ok = 0; dsl_log("code patching off this session: modules not started");
        snprintf(status_why, sizeof status_why, "%s", TR("The game stopped while the mod loader was starting last time, so mods stay off "
                                                         "until the mod loader is updated."));
        size_t k = strlen(status_why); hidden_note();                 /* a notice only when worlds are hidden (before: silent) */
        if (strlen(status_why) > k && !dsl_os_batchmode() && !getenv("DSL_NO_ALERT")) dsl_os_notice(TR("Dungeon Settlers: mods are off"), status_why);
        if (strlen(status_why) > k) dsl_log("crash guard: %s", status_why);
        return -1;
    }
    if (dsl_engine_init()) return -1;
    dsl_engine_batch(1);                                             /* until the early starts are done: none of GameAssembly runs */
    if (dsl_core_prereq) {
        char why[sizeof status_why] = "";
        if (dsl_core_prereq(why, sizeof why)) { mods_off("start_condition_failed", why); dsl_engine_batch(0); return -1; }
    }
    if (want_init) {
        void *ii = dsl_ga_sym("il2cpp_init"), *iu = dsl_ga_sym("il2cpp_init_utf16");
        int a = ii ? dsl_hook(DSL_OWNER_LOADER, ii, (void*)my_il2cpp_init, (void**)&orig_init, "loader il2cpp_init") : -1;
        int c = iu ? dsl_hook(DSL_OWNER_LOADER, iu, (void*)my_il2cpp_init_utf16, (void**)&orig_init_utf16, "loader il2cpp_init_utf16") : -1;
        if (a && c) dsl_log("could not hook il2cpp_init: dsl_plugin_init will not be called");
    }
    for (int i = 0; i < norder; i++) {
        struct DSLPlugin *p = ORDER[i];
        if (p->state != 1 || !p->early) continue;
        guard_enter(p->id, "dsl_module_early");
        double t1 = ms_now();
        int r = p->early(&host, p);
        p->ms_early = ms_now() - t1;
        guard_leave(p->id);
        if (r) { fail(p, "dsl_module_early", r); continue; }
        dsl_log("%s: early start done (%d hook(s))", p->id, dsl_hook_count(p->idx));
    }
    dsl_engine_batch(0);
    if (!want_init) { guard_leave("_codepatch"); run_init(); boot_mark(); write_modset(); dsl_engine_set_late(); }
    return 0;
}

/* At the first idle title (dsl_reg.c frame list, main thread): the title resets the boot guard; then, when no other
   notice or window shows: the boot guard's mods-off start opens the Mods window BY ITSELF with the reason on its status
   line (owner 2026-11-02, "Ok" to "the Mods window should open by itself, with the message shown on it"; no box before
   it, so one Escape closes the window), or ONE notice names the mods the crash guard turned off at this start
   (tModLoader study idea 3b; button "Mods" opens the Mods window). Log line SAFETY-NOTICE <kind> for tests; -batchmode /
   DSL_NO_ALERT: no crash-guard box (log only). test/safety_test.py starts without DSL_NO_ALERT to see the box. */
int dsl_ui_title_shown(void);
int dsl_ui_notice_shown(void);
void dsl_win_open_note(const char *tab_id, const char *note);         /* ui/dsl_win.c (weak default in dsl_reg.c) */
static void open_mods_cb(void *ud, DSLObj w) { (void)ud; (void)w; if (dsl_win_open) dsl_win_open(NULL); }
void dsl_safety_frame(void) {
    static int titled, done; static struct timeval since;
    if (done) return;
    int sc = dsl_reg_scene();
    if (!titled && sc == 2) { titled = 1; boot_clear(1); }            /* a world reached (a start straight into a world): the boot is over */
    if (!(sc == 1 && dsl_soft_title_idle() && dsl_ui_title_shown())) { since.tv_sec = 0; return; }
    if (!titled) { titled = 1; boot_clear(1); }
    struct timeval now; gettimeofday(&now, NULL);
    if (!since.tv_sec) { since = now; return; }
    if ((now.tv_sec - since.tv_sec) * 1000 + (now.tv_usec - since.tv_usec) / 1000 < 1000) return;
    if (dsl_ui_notice_shown() || (dsl_win_is_open && dsl_win_is_open())) return;   /* one box at a time */
    done = 1;
    char names[600] = ""; int nc = 0;
    for (int i = 0; i < np; i++) if (P[i].crash_off) {
        const char *nm = dsl_mod_name_of(P[i].id);
        if (nc++) strlcat(names, ", ", sizeof names);
        strlcat(names, nm && *nm ? nm : P[i].id, sizeof names);
    }
    if (!boot_hatch && !nc) return;
    char t[1400];
    if (boot_hatch) snprintf(t, sizeof t, "%s", TR("The game closed twice in a row while starting with mods, so this start runs without mods. "
                                                   "Turn off the mod that causes it, then press Apply."));   /* short: the status line has 3 lines */
    else snprintf(t, sizeof t, TR("%s stopped the game while it was starting last time. It stays off until it is updated."), names);
    dsi_utf8_fix_end(t);
    dsl_log("SAFETY-NOTICE %s: %s", boot_hatch ? "boot-guard" : "crash-guard", boot_hatch ? "mods off this start" : names);
    if (boot_hatch) { dsl_win_open_note(NULL, t); return; }           /* the window itself, players and tests alike */
    if (dsl_os_batchmode() || getenv("DSL_NO_ALERT")) return;         /* tests: no box (gate tests set DSL_NO_ALERT; a player's start never does) */
    const DSLUi *u = dsl_ui_kit(); if (!u || !u->notice) return;
    u->notice(t, TR("Mods"), TR("OK"), open_mods_cb, NULL, NULL);
}

/* The mapped GameAssembly is not the file the build came from (start part's check): mods stay off. */
void dsl_core_ga_differs(const char *ga_id, const char *found_build) {
    dsl_log("mapped GameAssembly %s differs from the one checked at start (build %s)", ga_id, dsl_build_id ? dsl_build_id : "?");
    snprintf(status_why, sizeof status_why, "%s", TR("The game files changed after the start check. Mods stay off. Restart the game."));
    build_refused("mapped_image_differs", ga_id, found_build, dsl_build_id);
}

/* log folder: DSL_LOG_DIR, else DSRIG_DIR, else the start part's default (the game's data folder) */
int dsl_core_log_open(const char *logdir_default, const char *self) {
    const char *ld = getenv("DSL_LOG_DIR"), *rd = getenv("DSRIG_DIR");
    if (ld && *ld) snprintf(logdir, sizeof logdir, "%s", ld);
    else if (rd && *rd) snprintf(logdir, sizeof logdir, "%s", rd);
    else if (logdir_default && *logdir_default) snprintf(logdir, sizeof logdir, "%s", logdir_default);
    else return -1;
    snprintf(self_path, sizeof self_path, "%s", self ? self : "");
    snprintf(statedir, sizeof statedir, "%s/dsload_state", logdir);
    mkdirs(statedir);
    char lp[1200], pp[1200];
    snprintf(lp, sizeof lp, "%s/dsload.log", logdir); snprintf(pp, sizeof pp, "%s/dsload.prev.log", logdir);
    remove(pp);
    if (rename(lp, pp) && !access(lp, 0))                /* Windows: a running game (soft restart A) still has it open */
        snprintf(lp, sizeof lp, "%s/dsload.%d.log", logdir, (int)getpid());
    lf = fopen(lp, "w");
    file_sig(self_path, loader_sig, sizeof loader_sig);
    dsl_log("dsload %s (module API %d, %s) pid %d: %s", DSL_RELEASE, DSL_API_VERSION, DSL_PLATFORM, (int)getpid(), self_path);
    return 0;
}
const char *dsl_core_logdir(void) { return logdir; }

/* ------------------------------------------------------------------ language (ds_i18n.h)
   Texts: <folder of this binary>/lang/<code>.json (Mac ROOT/loader/lang, Windows ROOT\game\lang). Before il2cpp: the
   saved choice in <data>/UserSetting.json (GeneralSettingData.SaveCurrentLanguageType), for the start notices; then the
   game's own Refactor.Setting.LanguageSetting.GetCurrentLanguage() once per frame (it can change at the title, Options). */
static int lang_early_done;
void dsl_lang_early(void) {
    if (lang_early_done) return; lang_early_done = 1;
    char d[1100]; snprintf(d, sizeof d, "%s", dsl_core_self_utf8[0] ? dsl_core_self_utf8 : self_path);   /* UTF-8 for dsi_set_dir */
    char *sl = strrchr(d, '/'), *bs = strrchr(d, '\\'); if (bs > sl) sl = bs;
    if (sl) { snprintf(sl, sizeof d - (size_t)(sl - d), "/lang"); dsi_set_dir(d); } else d[0] = 0;
    const char *dd = getenv("DSML_DATA"), *rd = getenv("DSRIG_DIR");
    char c[4][1200]; int nc = 0;
    if (dd && *dd) snprintf(c[nc++], sizeof c[0], "%s/UserSetting.json", dd);
    if (rd && *rd) snprintf(c[nc++], sizeof c[0], "%s/data/UserSetting.json", rd);
    if (logdir[0]) snprintf(c[nc++], sizeof c[0], "%s/UserSetting.json", logdir);
    int lang = 0, k;
    for (k = 0; k < nc; k++) { char *t = read_file(c[k], 1 << 22); if (!t) continue; lang = dsi_lang_from_usersetting(t); free(t); break; }
    dsi_set_lang(lang);
    dsl_log("language %d (%s) from %s; texts %s: %d loaded, %d dropped", lang, dsi_code(), k < nc ? c[k] : "no UserSetting.json",
            d[0] ? d : "(none)", dsi_loaded(), dsi_dropped());
}
int dsl_reg_scene(void);                                         /* dsl_reg.c: MainFlow scene, 1 title, 2 world, -1 none */
int dsl_lang_poll(void) {
    static int32_t (*get)(const void *); static int tried;
    if (!dsl_ready || dsl_reg_scene() < 1) return 0;               /* during the boot the static is not loaded yet (0) */
    if (!tried) {
        tried = 1;
        get = (int32_t (*)(const void *))dsl_find_method_address("Refactor.Setting", "LanguageSetting", "GetCurrentLanguage", 0);
        dsl_log("language: LanguageSetting.GetCurrentLanguage %s", get ? "found" : "NOT found: the start language stays");
    }
    if (!get) return 0;
    int v = get(NULL);
    if (!dsi_set_lang(v)) return 0;
    dsl_log("language: the game's language is now %d (%s): %d texts, %d dropped", dsi_lang(), dsi_code(), dsi_loaded(), dsi_dropped());
    return 1;
}

/* Before GameAssembly is mapped. build = the start part's build for the GameAssembly file (NULL = unknown),
   ga_id = what it read (Mac arm64 LC_UUID, Windows PE stamp) for the logs and the status file, modsdir_default =
   the mods folder when DSL_MODS_DIR is not set. 0 = modules opened, the start part goes on to dsl_core_ga_mapped. */
int dsl_core_start(const char *build, const char *ga_id, const char *modsdir_default) {
    const char *md = getenv("DSL_MODS_DIR"), *pf = getenv("DSL_PROFILE");
    if (md && *md) snprintf(modsdir, sizeof modsdir, "%s", md);
    else if (modsdir_default) snprintf(modsdir, sizeof modsdir, "%s", modsdir_default);
    snprintf(profile_path, sizeof profile_path, "%s", (pf && *pf) ? pf : "");
    if (!profile_path[0]) snprintf(profile_path, sizeof profile_path, "%s/profile.json", modsdir);
    dsl_lang_early();                                                /* the notices below speak the game's language */
    dsl_moddata_start();                                             /* before any module / .NET runtime: env DSML_MOD_DATA,
                                                                        own files back after a game that died as a guest */
    dsl_saves_tutorial_import();                                     /* before the game reads OutGame.json (any build: a file) */
    dsl_build_id = build;
    const char *pin = launcher_pin();
    if (!dsl_build_id) {
        /* the next step: a newer kit may support this build (the kit check below runs with mods off too) */
        snprintf(status_why, sizeof status_why, "%s", dsl_update_will_install()
                 ? TR("The game was updated. Mods stay off until they are updated for this game version. Dungeon Settlers Modded "
                      "checks for that update each time you start it and installs it at the next start.")
                 : TR("The game was updated. Mods stay off until they are updated for this game version. Auto-update is off: "
                      "download the new version from github.com/AmfiLogos/ds_modloader/releases."));
        dsl_log("unknown GameAssembly build (%s%s%s): loader inactive, the game runs without code mods", ga_id, pin ? "; the launcher pinned build " : "", pin ? pin : "");
        build_refused("unknown_build", ga_id, NULL, pin);
        dsl_update_start_kit_only();
        return -1;
    }
    if (pin && strcmp(pin, dsl_build_id)) {
        snprintf(status_why, sizeof status_why, TR("This game is build %s, but the launcher started this world for build %s. "
                 "Mods stay off. Start the world from the launcher again."), dsl_build_id, pin);
        build_refused("not_pinned_build", ga_id, dsl_build_id, pin);
        dsl_update_start_kit_only();
        return -1;
    }
    snprintf(status_why, sizeof status_why, "build %s%s", dsl_build_id, pin ? " (launcher pin)" : "");
    write_status(1, "ok", ga_id, dsl_build_id, pin ? pin : dsl_build_id);
    dsl_log("game build %s (%s); mods %s; profile %s", dsl_build_id, ga_id, modsdir, profile_path);

    host = (DSLHost){ .api_version = DSL_API_VERSION, .size = sizeof(DSLHost), .game_build = dsl_build_id, .ga_base = 0,
        .log = h_log, .plugin_id = h_plugin_id, .rva = h_rva, .il2cpp_ready = h_ready,
        .il2cpp_fn = dsl_il2cpp_fn, .find_class = dsl_find_class, .find_method = dsl_find_method,
        .method_address = dsl_method_address, .find_method_address = dsl_find_method_address, .field_offset = dsl_field_offset,
        .hook = h_hook, .hook_method = h_hook_method, .unhook = h_unhook,
        .hook_rva = h_hook_rva, .table = h_table, .module_dir = h_module_dir, .ga_path = h_ga_path, .module_loaded = h_module_loaded,
        .patch_rva = h_patch_rva, .gameplay_mods = h_gameplay_mods, .soft_restart = dsl_soft_apply };
    dsl_reg_host(&host);
    dsl_settings_host(&host); dsl_settings_init();                    /* mod settings: readable from dsl_module_load on */
    dsl_moddata_host(&host);                                         /* data folder per mod (API 6) */
    dsl_events_host(&host);                                          /* loader events (API 7) */
    host.need = h_need;                                              /* name check (kit 0.1.32) */
    scan_mods(dsl_build_id);
    boot_check();
    if (boot_hatch) for (int i = 0; i < norder; i++) if (ORDER[i]->state == 0) { ORDER[i]->state = 3; ORDER[i]->boot_off = 1; }
    if (!norder && !getenv("DSML_SESSION") && !getenv("DSL_PROFILE") && !dsl_soft_wanted()) { dsl_log("no module to load"); return 1; }
    open_modules();
    return 0;
}
