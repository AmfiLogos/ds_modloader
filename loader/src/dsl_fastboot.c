// Fast boot (lane fastboot, owner go 2026-10-17): Addressables bundles skip Unity's CRC check when the same file
// already passed it.
//
// The catalog gives every bundle a CRC-32 of its uncompressed data, so AssetBundle.LoadFromFileAsync(path, crc)
// unpacks and checksums the whole file before it loads (fonts_shared: 1168 MB, 3.6-8.9 s on one thread at boot).
// Here a load with a CRC is let through as is the first time; when its request ends with a bundle (the CRC matched),
// the file's size + modification time + that CRC are written to <log dir>/fastboot_crc_<build>.tsv. A later load
// of a file inside the game's own StreamingAssets with the same CRC, size and modification time passes CRC 0.
// Any difference (another file, a mod's replaced bundle, a new game build) = the game's normal CRC check.
// Off: DSL_FASTBOOT=0, an unknown game build, or other first bytes at the hooked methods than this build's.
// Two hooks, neither on AssetBundle.LoadFromFileAsync_Internal, so a mod can hook that one (Hell difficulty swaps the
// table bundle's path there) and both run, in any load order:
//   inner: the engine call UnityEngine.AssetBundle::LoadFromFileAsync_Internal_Injected (inlined into _Internal, so
//          replaced through il2cpp_add_internal_call before its first use; it gets the path a mod may have swapped): CRC 0
//          for a recorded unchanged file, else the game's check, noted for the outer hook;
//   outer: LoadFromFileAsync(path, crc) (what Addressables calls): its request is watched when the inner one noted a
//          check, and recorded once it ends with a bundle. A mod hooking one of these two makes fast boot step back.
#include "dsl_internal.h"
#include "dsl_os.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void *Obj;
#define AT(o, off, T) (*(T *)((char *)(o) + (off)))

static const struct { const char *build, *plat, *outer; } SITE[] = {          /* AssetBundle.LoadFromFileAsync(string, uint) */
    { "25846389", "mac", "020080d24affff17" },
    { "25846389", "win", "66904533c94533c0e9" },
    { "27316807", "mac", "020080d24affff17" },
    { "27498443", "mac", "020080d24affff17" },
    { "27498443", "win", "66904533c94533c0e9" },
    { "27594528", "mac", "020080d24affff17" },
};
#define ICALL "UnityEngine.AssetBundle::LoadFromFileAsync_Internal_Injected"
#ifdef _WIN32
#define PLAT "win"
#else
#define PLAT "mac"
#endif

typedef struct { char rel[160]; uint32_t crc; long long size, mtime; } Rec;
static Rec *recs; static int nrec, caprec;
static char tsv[1400], sa[1100]; static size_t sa_n;               /* record file; StreamingAssets prefix ('/' only) */
static int on, skipped, checked, yielded;
static void *site_out;                                                /* the hooked LoadFromFileAsync(string, uint) */
typedef struct { const uint16_t *begin; int32_t length; } SpanW;      /* ManagedSpanWrapper (UTF-16 path) */
static void *(*o_inj)(SpanW *, uint32_t, uint64_t);                 /* the engine's own icall */
static Obj (*o_load2)(Obj, uint32_t, const void *);
static int noted; static Rec noted_r;                                 /* inner -> outer, same call (main thread) */
static uintptr_t (*gc_new)(Obj, int); static Obj (*gc_get)(uintptr_t); static void (*gc_free)(uintptr_t);   /* Unity 6: pointer-size handles */
static _Bool (*is_done)(Obj, const void *); static Obj (*get_bundle)(Obj, const void *);
#define NPEND 64
static struct { uintptr_t h; Rec r; } pend[NPEND]; static int npend;

static void utf8_of(Obj s, char *out, size_t n) {                          /* System.String (UTF-16) -> UTF-8, '\\' -> '/' */
    dsl_util_utf8_of(s, out, n);
    for (char *p = out; *p; p++) if (*p == '\\') *p = '/';
}
static Rec *find(const char *rel) { for (int i = 0; i < nrec; i++) if (!strcmp(recs[i].rel, rel)) return &recs[i]; return NULL; }
static void save(void) {
    char tmp[1420]; snprintf(tmp, sizeof tmp, "%s.tmp", tsv);
    FILE *f = fopen(tmp, "w"); if (!f) return;
    fprintf(f, "# bundles that passed the game's own CRC check: path in StreamingAssets, crc, size, modification time\n");
    for (int i = 0; i < nrec; i++) fprintf(f, "%s\t%08x\t%lld\t%lld\n", recs[i].rel, recs[i].crc, recs[i].size, recs[i].mtime);
    fclose(f); dsl_os_replace(tmp, tsv);
}
static void put(const Rec *r) {
    Rec *e = find(r->rel);
    if (!e) { if (nrec == caprec) { caprec = caprec ? caprec * 2 : 32; recs = realloc(recs, caprec * sizeof *recs); } e = &recs[nrec++]; }
    *e = *r; save();
}

static void utf8_span(const SpanW *sp, char *out, size_t n) {              /* same as utf8_of, from a span */
    size_t k = 0;
    for (int32_t i = 0; sp && sp->begin && i < sp->length && k + 4 < n; i++) {
        uint32_t u = sp->begin[i];
        if (u >= 0xD800 && u < 0xDC00 && i + 1 < sp->length) { u = 0x10000 + ((u - 0xD800) << 10) + (sp->begin[i + 1] - 0xDC00); i++; }
        if (u == '\\') u = '/';
        if (u < 0x80) out[k++] = (char)u;
        else if (u < 0x800) { out[k++] = (char)(0xC0 | u >> 6); out[k++] = (char)(0x80 | (u & 63)); }
        else if (u < 0x10000) { out[k++] = (char)(0xE0 | u >> 12); out[k++] = (char)(0x80 | (u >> 6 & 63)); out[k++] = (char)(0x80 | (u & 63)); }
        else { out[k++] = (char)(0xF0 | u >> 18); out[k++] = (char)(0x80 | (u >> 12 & 63)); out[k++] = (char)(0x80 | (u >> 6 & 63)); out[k++] = (char)(0x80 | (u & 63)); }
    }
    out[k] = 0;
}
#include "dsl_slimfonts.h"
static void *my_inj(SpanW *path, uint32_t crc, uint64_t offset) {
    char p[1100]; Rec r; memset(&r, 0, sizeof r);
    if (!crc || offset || !path || yielded) return o_inj(path, crc, offset);
    utf8_span(path, p, sizeof p);
    if (strncmp(p, sa, sa_n) || p[sa_n] != '/' || strstr(p + sa_n, "/../") || strlen(p + sa_n + 1) >= sizeof r.rel)
        return o_inj(path, crc, offset);                                 /* not one of the game's own bundles */
    snprintf(r.rel, sizeof r.rel, "%s", p + sa_n + 1); r.crc = crc;
    if (dsl_os_file_stamp(p, &r.size, &r.mtime)) return o_inj(path, crc, offset);
    Rec *e = find(r.rel);
    if (e && e->crc == crc && e->size == r.size && e->mtime == r.mtime) {
        skipped++; dsl_log("fastboot: %s: CRC check skipped (passed before, file unchanged)", r.rel);
        Obj s = sf_path(p, r.rel); SpanW slim;                           /* the fonts bundle: the slim one (dsl_slimfonts.h) */
        if (s) { slim.begin = &AT(s, 0x14, uint16_t); slim.length = AT(s, 0x10, int32_t); path = &slim; }
        return o_inj(path, 0, offset);
    }
    if (e) dsl_log("fastboot: %s changed since its last check (crc %08x/%08x size %lld/%lld): the game checks it", r.rel, e->crc, crc, e->size, r.size);
    noted = 1; noted_r = r; checked++;
    return o_inj(path, crc, offset);
}
static Obj my_load2(Obj path, uint32_t crc, const void *mi) {
    noted = 0; int slim = sf_served;
    Obj req = o_load2(path, crc, mi);
    if (sf_served > slim && (!req || !get_bundle(req, NULL))) {           /* waits for the open (a few ms), not for the pictures */
        sf_served = 0; dsl_log("fastboot: fonts: the engine refused the slim file: the game's own file");
        req = o_load2(path, crc, mi);
    }
    if (noted && req && npend < NPEND) { pend[npend].h = gc_new(req, 0); pend[npend].r = noted_r; npend++; }
    noted = 0;
    return req;
}

/* every frame (main thread): a checked load that ended with a bundle is recorded */
void dsl_fastboot_tick(void) {
    for (int i = 0; on && i < npend; ) {
        Obj q = gc_get(pend[i].h);
        if (q && !is_done(q, NULL)) { i++; continue; }
        if (q && get_bundle(q, NULL)) { put(&pend[i].r); dsl_log("fastboot: %s passed the game's CRC check: recorded", pend[i].r.rel); }
        else dsl_log("fastboot: %s: no bundle after the CRC check: not recorded", pend[i].r.rel);
        gc_free(pend[i].h); pend[i] = pend[--npend];
    }
}

static int hexeq(const unsigned char *a, const char *hex) {
    for (size_t i = 0; hex[2 * i]; i++) { unsigned v; if (sscanf(hex + 2 * i, "%2x", &v) != 1 || a[i] != v) return 0; }
    return 1;
}

/* Boot speed-up parts, each on or off by its own variable (a tester bisects without a rebuild): DSL_FB_CRC (this file's
   bundle CRC skip), DSL_FB_SPLASH (startup splash cancelled, its logos drawn over the boot), DSL_FB_FPS (frames uncapped
   until the title), DSL_FB_BLP (loading priority High until the title); dsl_soft.c reads the last three. "1" = on,
   "0" = off; unset = DSL_FASTBOOT ("1" all on, "0" all off), unset too = the platform default: on everywhere (owner
   2026-10-17 evening: back on on Windows now that A's splash calls no SplashScreen.Begin / SetTime; a tester's PC had
   frozen at start with a D3D11 present deadlock, v0.1.9-v0.1.11). DSL_PREWARM (hidden prewarm B, dsl_reg.c) and
   DSL_FB_FONTS (slim fonts bundle, dsl_slimfonts.h; never run on Windows) keep their own default: off on Windows, on on
   the Mac. */
#ifndef DSL_FB_DEFAULT
#define DSL_FB_DEFAULT 1
#endif
#ifndef DSL_PREWARM_DEFAULT
#ifdef _WIN32
#define DSL_PREWARM_DEFAULT 0
#else
#define DSL_PREWARM_DEFAULT 1
#endif
#endif
#ifndef DSL_FONTS_DEFAULT
#ifdef _WIN32
#define DSL_FONTS_DEFAULT 0
#else
#define DSL_FONTS_DEFAULT 1
#endif
#endif
int dsl_fastboot_part(const char *env) {
    const char *v = getenv(env);
    if (v && (*v == '0' || *v == '1')) return *v == '1';
    v = getenv("DSL_FASTBOOT");
    if (v && (*v == '0' || *v == '1')) return *v == '1';
    if (!strcmp(env, "DSL_FB_FONTS")) return DSL_FONTS_DEFAULT;
    return strcmp(env, "DSL_PREWARM") ? DSL_FB_DEFAULT : DSL_PREWARM_DEFAULT;
}

void dsl_fastboot_install(const char *logdir) {
    if (!dsl_fastboot_part("DSL_FB_CRC")) { dsl_log("fastboot: off (bundle CRC skip: DSL_FB_CRC / DSL_FASTBOOT, or the default on %s)", PLAT); return; }
    const char *want2 = NULL;
    for (size_t i = 0; i < sizeof SITE / sizeof SITE[0]; i++)
        if (dsl_build_id && !strcmp(SITE[i].build, dsl_build_id) && !strcmp(SITE[i].plat, PLAT)) want2 = SITE[i].outer;
    void *(*resolve)(const char *) = dsl_ga_sym("il2cpp_resolve_icall"); void (*add)(const char *, const void *) = dsl_ga_sym("il2cpp_add_internal_call");
    void *a = resolve ? resolve(ICALL) : NULL;
    void *a2 = dsl_find_method_address("UnityEngine", "AssetBundle", "LoadFromFileAsync", 2);
    void *done = dsl_find_method_address("UnityEngine", "AsyncOperation", "get_isDone", 0);
    void *bun = dsl_find_method_address("UnityEngine", "AssetBundleCreateRequest", "get_assetBundle", 0);
    Obj (*sap)(const void *) = dsl_find_method_address("UnityEngine", "Application", "get_streamingAssetsPath", 0);
    gc_new = dsl_ga_sym("il2cpp_gchandle_new"); gc_get = dsl_ga_sym("il2cpp_gchandle_get_target"); gc_free = dsl_ga_sym("il2cpp_gchandle_free");
    if (!want2) { dsl_log("fastboot: off (no known code for game build %s on %s)", dsl_build_id ? dsl_build_id : "?", PLAT); return; }
    if (!a || !add) { dsl_log("fastboot: off (engine call %s not found)", ICALL); return; }
    if (!a2 || !hexeq(a2, want2)) { dsl_log("fastboot: off (AssetBundle.LoadFromFileAsync(string, uint) %s: not the expected code of build %s)", a2 ? "differs" : "not found", dsl_build_id); return; }
    if (!done || !bun || !sap || !gc_new || !gc_get || !gc_free) { dsl_log("fastboot: off (game functions missing)"); return; }
    is_done = done; get_bundle = bun;
    utf8_of(sap(NULL), sa, sizeof sa); sa_n = strlen(sa);
    while (sa_n && sa[sa_n - 1] == '/') sa[--sa_n] = 0;
    if (!sa_n) { dsl_log("fastboot: off (no StreamingAssets path)"); return; }
    snprintf(tsv, sizeof tsv, "%s/fastboot_crc_%s.tsv", logdir, dsl_build_id);
    FILE *f = fopen(tsv, "r"); char l[600];
    while (f && fgets(l, sizeof l, f)) {
        Rec r; memset(&r, 0, sizeof r); char rel[200];
        if (l[0] == '#' || sscanf(l, "%199[^\t]\t%x\t%lld\t%lld", rel, &r.crc, &r.size, &r.mtime) != 4 || strlen(rel) >= sizeof r.rel) continue;
        snprintf(r.rel, sizeof r.rel, "%s", rel);
        if (nrec == caprec) { caprec = caprec ? caprec * 2 : 32; recs = realloc(recs, caprec * sizeof *recs); }
        recs[nrec++] = r;
    }
    if (f) fclose(f);
    if (dsl_hook(DSL_OWNER_LOADER, a2, (void *)my_load2, (void **)&o_load2, "loader fastboot AssetBundle.LoadFromFileAsync")) {
        dsl_log("fastboot: off (hook refused)"); return;
    }
    o_inj = a; add(ICALL, (const void *)my_inj);               /* before the game's first bundle load resolves it */
    on = 1; site_out = a2;
    void *ar = sf_find();                                      /* slim fonts (dsl_slimfonts.h) */
    if (ar) sf_on = !dsl_hook(DSL_OWNER_LOADER, ar, (void *)my_addref, (void **)&o_addref, "loader fastboot MaterialReference.AddMaterialReference");
    dsl_log("fastboot: bundle CRC skip on (%d bundle(s) checked before, %s)", nrec, tsv);
}
/* a module is about to hook <target>: when it is fast boot's method, fast boot unhooks and steps back so the module's hook
   is armed there (one hook per method). AssetBundle.LoadFromFileAsync_Internal itself is free for mods (Hell difficulty). */
void dsl_fastboot_yield(void *target, const char *who) {
    if (!on || yielded || !target || target != site_out) return;
    dsl_unhook(DSL_OWNER_LOADER, site_out, "loader fastboot AssetBundle.LoadFromFileAsync");     /* the engine call: my_inj passes through */
    yielded = 1;
    dsl_log("fastboot: off for this start: %s hooks a method fast boot uses (every bundle gets the game's CRC check)", who);
}
int dsl_fastboot_stats(int *n_skipped, int *n_checked) { if (n_skipped) *n_skipped = skipped; if (n_checked) *n_checked = checked; return on && !yielded; }
