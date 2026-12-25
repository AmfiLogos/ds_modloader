// Slim fonts: the game's fonts bundle without the big letter pictures no text needs yet. Included once, by dsl_fastboot.c.
//
// fonts_shared holds 83 pictures (1217 MB in graphics memory). The fonts of every language hang on each other's fallback
// lists, so the game's LoadFont step loads all of them at each start, in every language. Here the game gets
// <log dir>/slimfonts.bundle instead: the same bundle, made from the player's own file, where each letter picture of
// SF_BIG and up is SF_W x (its number + 1) empty pixels. The letter tables stay, so text width and HasCharacter are the
// same. When a text first uses a font whose picture was left out, the real one is read from the game's file and put into
// the same texture object, before the text is drawn (about 20 ms, once per picture): TMPro.MaterialReference.
// AddMaterialReference(material, font asset, ...) is called for every font a text really found a letter in, on screen
// and in the world, never for a font that was only searched.
// The game's own file is served (as without this) when: DSL_FB_FONTS=0, the file has not passed the game's CRC check
// before (fast boot's list: the first start after an install or an update), the saved language is Korean, Chinese or
// Japanese (most pictures are needed there), its layout is not the one read here, the slim file cannot be written, or the
// engine refuses it (same start).
// The slim file is compared with what the game's file gives, byte by byte, at every start: no key, never stale.
#include "ds_i18n.h"
#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

#define SF_W 4
#define SF_BIG (4u << 20)
#define SF_MAX 250
/* the middle dot of the Latin fonts (combat log, item texts), body and title: used in every language, so never left out */
static const char *const SF_KEEP[] = { "SourceHanSerifTC-Regular_SDF_Sub8 Atlas", "NotoSerifSC-Regular_SDF_Sub4 Atlas" };

typedef struct { uint64_t u, c; uint32_t un, cn; uint16_t fl; } SfBlk;    /* place in the unpacked data / in the file, sizes */
static struct {
    FILE *f; long hdr; uint32_t info_fl; char head[200];                /* the header up to its size field */
    SfBlk *b; uint32_t nb; uint64_t total, res; char node[2][80]; uint32_t node_fl[2];   /* res = where the pictures start */
    struct { uint64_t off; uint32_t w, h; } pic[SF_MAX]; int npic;       /* the pictures left out */
} sf;
static int sf_on, sf_served, sf_fills, sf_bad;                          /* sf_served: 1 = the game runs on the slim file */
static int32_t sf_off_tex = -1, sf_off_ptr = -1;                       /* TMP_FontAsset.m_AtlasTextures, Object.m_CachedPtr */
static int32_t (*sf_width)(void *), (*sf_height)(void *);
static _Bool (*sf_reinit)(void *, int32_t, int32_t), (*sf_raw)(void *, const void *, uint64_t);
static void (*sf_apply)(void *, _Bool, _Bool);
static int32_t (*o_addref)(Obj, Obj, void *, Obj, const void *);
static Obj (*sf_str)(const char *);

static uint32_t sf_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t sf_be64(const uint8_t *p) { return (uint64_t)sf_be32(p) << 32 | sf_be32(p + 4); }
static uint8_t *sf_put(uint8_t *p, uint64_t v, int n) { while (n--) *p++ = (uint8_t)(v >> (8 * n)); return p; }
static uint32_t sf_u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }     /* the asset data is little-endian, as both CPUs */
static uint64_t sf_u64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

/* LZ4 block (as modules/hell-difficulty/hell_data.c); 0 = ok, exactly dn bytes out */
static int sf_lz4(const uint8_t *s, size_t sn, uint8_t *d, size_t dn) {
    size_t i = 0, o = 0;
    while (i < sn) {
        unsigned tok = s[i++], b; size_t n = tok >> 4;
        if (n == 15) do { if (i >= sn) return -1; b = s[i++]; n += b; } while (b == 255);
        if (n > sn - i || n > dn - o) return -1;
        if (n <= 16 && sn - i >= 16 && dn - o >= 16) memcpy(d + o, s + i, 16); else memcpy(d + o, s + i, n);
        i += n; o += n;
        if (i >= sn) break;                                            /* last sequence: literals only */
        if (sn - i < 2) return -1;
        size_t off = s[i] | (size_t)s[i + 1] << 8; i += 2;
        n = (tok & 15) + 4;
        if ((tok & 15) == 15) do { if (i >= sn) return -1; b = s[i++]; n += b; } while (b == 255);
        if (!off || off > o || n > dn - o) return -1;
        if (off >= 8 && dn - o >= n + 8) for (size_t k = 0; k < n; k += 8) memcpy(d + o + k, d + o - off + k, 8);
        else if (off == 1) memset(d + o, d[o - 1], n);
        else for (size_t k = 0; k < n; k++) d[o + k] = d[o - off + k];
        o += n;
    }
    return o == dn ? 0 : -1;
}
/* n bytes of the bundle's unpacked data; 0 = ok */
static int sf_read(uint64_t off, uint64_t n, uint8_t *out) {
    static uint8_t *cb, *ub; static uint32_t cap;
    uint32_t i = 0; if (off > sf.total || n > sf.total - off) return -1;
    while (i < sf.nb && sf.b[i].u + sf.b[i].un <= off) i++;
    for (; n && i < sf.nb; i++) {
        const SfBlk *b = &sf.b[i]; uint32_t big = b->un > b->cn ? b->un : b->cn, k = b->fl & 0x3F;
        if (big > cap) { free(cb); free(ub); cb = malloc(big); ub = malloc(big); cap = cb && ub ? big : 0; if (!cap) return -1; }
        if (fseek(sf.f, (long)b->c, SEEK_SET) || fread(cb, 1, b->cn, sf.f) != b->cn) return -1;
        if (k == 0 ? b->cn != b->un : (k != 2 && k != 3) || sf_lz4(cb, b->cn, ub, b->un)) return -1;
        uint64_t a = off - b->u, m = b->un - a; if (m > n) m = n;
        memcpy(out, (k ? ub : cb) + a, m); out += m; off += m; n -= m;
    }
    return n ? -1 : 0;
}

/* the bundle's header and block list; NULL = ok, else why not */
static const char *sf_open(const char *path) {
    char np[1200]; uint8_t h[256], *ci = NULL, *in = NULL; const char *why = "bad header";
    sf.f = fopen(dsl_os_native_path(path, np, sizeof np), "rb"); if (!sf.f) return "cannot open it";
    if (fread(h, 1, sizeof h, sf.f) != sizeof h || memcmp(h, "UnityFS", 8) || sf_be32(h + 8) != 8) return why;
    size_t p = 12; for (int i = 0; i < 2; i++) { while (p < 100 && h[p]) p++; p++; }
    if (p >= 100) return why;
    memcpy(sf.head, h, p); sf.hdr = (long)p;
    uint64_t fsz = sf_be64(h + p); uint32_t cn = sf_be32(h + p + 8), un = sf_be32(h + p + 12); sf.info_fl = sf_be32(h + p + 16);
    long at = ((long)p + 20 + 15) & ~15L;
    if (fseek(sf.f, 0, SEEK_END) || (uint64_t)ftell(sf.f) != fsz || fsz > 0x7fffffff) return "the file's size is not the header's";
    if ((sf.info_fl & 0xC0) != 0x40 || ((sf.info_fl & 0x3F) != 2 && (sf.info_fl & 0x3F) != 3) || cn > fsz || un < 24 || un > (64u << 20)) return "another block list";
    ci = malloc(cn); in = malloc(un + 1); why = "bad block list";
    if (!ci || !in || fseek(sf.f, at, SEEK_SET) || fread(ci, 1, cn, sf.f) != cn || sf_lz4(ci, cn, in, un)) goto out;
    in[un] = 0; sf.nb = sf_be32(in + 16); if (sf.nb > (un - 24) / 10 || !(sf.b = calloc(sf.nb + 1, sizeof *sf.b))) goto out;
    uint64_t c = (uint64_t)at + cn, u = 0; if (sf.info_fl & 0x200) c = (c + 15) & ~15ull;
    for (uint32_t i = 0; i < sf.nb; i++) {
        const uint8_t *e = in + 20 + 10 * i; sf.b[i] = (SfBlk){ u, c, sf_be32(e), sf_be32(e + 4), (uint16_t)(e[8] << 8 | e[9]) };
        u += sf.b[i].un; c += sf.b[i].cn;
    }
    sf.total = u; if (c != fsz) goto out;
    const uint8_t *q = in + 20 + 10 * sf.nb, *end = in + un; uint64_t o[2], n[2];
    if (sf_be32(q) != 2) { why = "not two files inside"; goto out; }
    q += 4;
    for (int i = 0; i < 2; i++) {
        if (end - q < 22) goto out;
        o[i] = sf_be64(q); n[i] = sf_be64(q + 8); sf.node_fl[i] = sf_be32(q + 16); q += 20;
        if (snprintf(sf.node[i], sizeof sf.node[i], "%s", (const char *)q) >= (int)sizeof sf.node[i]) goto out;
        q += strlen((const char *)q) + 1;
    }
    if (o[0] || o[1] != n[0] || o[1] + n[1] != u || n[0] > (256u << 20)) goto out;
    sf.res = n[0]; why = NULL;
out:
    free(ci); free(in); return why;
}

/* one chunk of the slim file: compared with the file there (cmp), else written; 0 = ok */
static int sf_chunk(FILE *f, int cmp, const void *d, size_t n) {
    static uint8_t t[1 << 16]; const uint8_t *p = d;
    if (!cmp) return fwrite(d, 1, n, f) != n;
    while (n) { size_t k = n < sizeof t ? n : sizeof t; if (fread(t, 1, k, f) != k || memcmp(t, p, k)) return -1; p += k; n -= k; }
    return 0;
}
/* the slim file for the bundle at <path>, made or checked; NULL = ready at <out>, else why not */
static const char *sf_make(const char *path, const char *out) {
    const char *why = sf_open(path); if (why) return why;
    uint8_t *ser = malloc(sf.res + 16 + SF_W * SF_MAX), *keep = calloc(sf.nb + 1, 1), *info = malloc(300 + 10ull * sf.nb), *cb = NULL;
    uint32_t *kept = NULL, nk = 0; char nd[200]; int nn = snprintf(nd, sizeof nd, "archive:/%s/%s", sf.node[0], sf.node[1]);
    why = "cannot read it"; if (!ser || !keep || !info || sf_read(0, sf.res, ser)) goto end;
    /* every streamed picture ends with { u64 offset, u32 size, string path }; the fields before it have fixed places when the
       two byte lists and the group name are empty (checked). Anything else with that path only gets its new offset. */
    kept = malloc(4 * (sf.res / 64 + 1)); if (!kept) goto end;
    for (uint64_t q = 112; q + (uint64_t)nn <= sf.res; q += 4) {
        if (sf_u32(ser + q) != 0x68637261 /* "arch" */ || memcmp(ser + q, nd, (size_t)nn) || sf_u32(ser + q - 4) != (uint32_t)nn) continue;
        uint8_t *e = ser + q; uint64_t off = sf_u64(e - 16); uint32_t n = sf_u32(e - 8), w = sf_u32(e - 104), h = sf_u32(e - 100);
        if (off > sf.total - sf.res || n > sf.total - sf.res - off) { why = "a picture past the end"; goto end; }
        int slim = n >= SF_BIG && w <= 16384 && h <= 16384 && (uint64_t)w * h == n && sf_u32(e - 96) == n && !sf_u32(e - 92)   /* complete size, mips stripped */
            && sf_u32(e - 88) == 1 && sf_u32(e - 84) == 1 && !e[-80] && !sf_u32(e - 76) && !sf_u32(e - 72)                    /* Alpha8, one mip, not readable, no group, no mip streaming */
            && sf_u32(e - 64) == 1 && sf_u32(e - 60) == 2 && !sf_u32(e - 24) && !sf_u32(e - 20) && sf.npic < SF_MAX;           /* one 2D image, no blob, no data inside */
        for (size_t k = 0; slim && k < sizeof SF_KEEP / sizeof SF_KEEP[0]; k++) {
            uint32_t L = (uint32_t)strlen(SF_KEEP[k]), P = (L + 3) & ~3u;                                                    /* its name, just before */
            if (q >= 112 + P && sf_u32(e - 112 - P) == L && !memcmp(e - 108 - P, SF_KEEP[k], L)) slim = 0;
        }
        if (slim) {
            sf.pic[sf.npic].off = off; sf.pic[sf.npic].w = w; sf.pic[sf.npic].h = h; h = (uint32_t)++sf.npic; w = SF_W; n = w * h; off = 0;
            memcpy(e - 104, &w, 4); memcpy(e - 100, &h, 4); memcpy(e - 96, &n, 4); e[-80] = 1; memcpy(e - 16, &off, 8); memcpy(e - 8, &n, 4);
        } else {
            if (nk < sf.res / 64) kept[nk++] = (uint32_t)q;
            for (uint32_t i = 0; n && i < sf.nb; i++) if (sf.b[i].u < sf.res + off + n && sf.b[i].u + sf.b[i].un > sf.res + off) keep[i] = 1;
        }
    }
    why = "no big letter pictures as expected"; if (!sf.npic) goto end;
    /* new data: the asset data + the empty pixels (one plain block), then the blocks that hold a kept picture, as they are */
    uint64_t z = SF_W * SF_MAX; while ((sf.res + z) & 15) z++;
    memset(ser + sf.res, 0, z);
    uint64_t u = sf.res + z, fsz; uint32_t nb = 1; uint8_t *p = info; memset(p, 0, 20); p = sf_put(p + 20, u, 4); p = sf_put(p, u, 4); p = sf_put(p, 0, 2);
    uint64_t *nu = malloc(8 * (sf.nb + 1ull)), cs = u; uint32_t big = 0; why = "out of memory"; if (!nu) goto end;
    for (uint32_t i = 0; i < sf.nb; i++) if (keep[i]) {
        nu[i] = u; u += sf.b[i].un; cs += sf.b[i].cn; nb++; if (sf.b[i].cn > big) big = sf.b[i].cn;
        p = sf_put(p, sf.b[i].un, 4); p = sf_put(p, sf.b[i].cn, 4); p = sf_put(p, sf.b[i].fl, 2);
    }
    sf_put(info + 16, nb, 4); p = sf_put(p, 2, 4);
    for (int i = 0; i < 2; i++) { p = sf_put(p, i ? sf.res : 0, 8); p = sf_put(p, i ? u - sf.res : sf.res, 8); p = sf_put(p, sf.node_fl[i], 4);
        size_t L = strlen(sf.node[i]) + 1; memcpy(p, sf.node[i], L); p += L; }
    for (uint32_t k = 0; k < nk; k++) {
        uint8_t *e = ser + kept[k]; uint64_t a = sf.res + sf_u64(e - 16); if (!sf_u32(e - 8)) continue;
        uint32_t i = 0; while (sf.b[i].u + sf.b[i].un <= a) i++;
        a = nu[i] + (a - sf.b[i].u) - sf.res; memcpy(e - 16, &a, 8);
    }
    free(nu);
    uint8_t h[256] = { 0 }; size_t in = (size_t)(p - info), hn = ((size_t)sf.hdr + 20 + 15) & ~(size_t)15, pad = sf.info_fl & 0x200 ? -(hn + in) & 15 : 0;
    fsz = hn + in + pad + cs;
    memcpy(h, sf.head, (size_t)sf.hdr); p = sf_put(h + sf.hdr, fsz, 8); p = sf_put(p, in, 4); p = sf_put(p, in, 4); sf_put(p, sf.info_fl & ~0x3Fu, 4);
    memset(info + in, 0, pad);
    char tmp[1450], nt[1500], no[1500]; snprintf(tmp, sizeof tmp, "%s.tmp-%d", out, (int)getpid());
    cb = malloc(big ? big : 1); if (!cb) goto end;
    for (int cmp = 1; cmp >= 0; cmp--) {                                  /* the file of an earlier start, else a new one */
        FILE *f = fopen(cmp ? dsl_os_native_path(out, no, sizeof no) : dsl_os_native_path(tmp, nt, sizeof nt), cmp ? "rb" : "wb"); why = "cannot write the slim file";
        if (!f) continue;
        int bad = sf_chunk(f, cmp, h, hn) || sf_chunk(f, cmp, info, in + pad) || sf_chunk(f, cmp, ser, sf.res + z);
        for (uint32_t i = 0; !bad && i < sf.nb; i++) if (keep[i])
            bad = fseek(sf.f, (long)sf.b[i].c, SEEK_SET) || fread(cb, 1, sf.b[i].cn, sf.f) != sf.b[i].cn || sf_chunk(f, cmp, cb, sf.b[i].cn);
        if (!bad && cmp && fgetc(f) != EOF) bad = 1;
        if (fclose(f) && !cmp) bad = 1;
        if (!bad && !cmp && dsl_os_replace(tmp, out)) bad = 1;
        if (!bad) { why = NULL; dsl_log("fastboot: fonts: %s %s (%.1f MB, %d pictures left out)", out, cmp ? "checked" : "made", fsz / 1e6, sf.npic); break; }
        if (!cmp) remove(nt);
    }
end:
    free(ser); free(keep); free(info); free(kept); free(cb); return why;
}

/* the real picture into the texture a text needs now (main thread) */
static void sf_fill(void *t, int i) {
    uint64_t n = (uint64_t)sf.pic[i].w * sf.pic[i].h; uint8_t *px = sf_bad < 20 ? malloc(n) : NULL;
    if (!px) return;
    if (sf_read(sf.res + sf.pic[i].off, n, px)) { sf_bad++; dsl_log("fastboot: fonts: picture %d: cannot read the game's file", i); }
    else if (!sf_reinit(t, (int32_t)sf.pic[i].w, (int32_t)sf.pic[i].h) || !sf_raw(t, px, n)) { sf_bad++; dsl_log("fastboot: fonts: picture %d: the engine refused it", i); }
    else { sf_apply(t, 0, 1); sf_fills++; dsl_log("fastboot: fonts: picture %d loaded, a text needs it (%d of %d)", i, sf_fills, sf.npic); }
    free(px);
}
static int32_t my_addref(Obj mat, Obj font, void *refs, Obj lut, const void *mi) {
    Obj a = sf_served && font ? AT(font, sf_off_tex, Obj) : NULL;                            /* Texture2D[]: count at 0x18, items from 0x20 */
    for (uintptr_t i = 0, n = a ? AT(a, 0x18, uintptr_t) : 0; i < n; i++) {
        Obj t = AT(a, 0x20 + 8 * i, Obj); void *p = t ? AT(t, sf_off_ptr, void *) : NULL;
        if (!p || sf_width(p) != SF_W) continue;
        int k = sf_height(p) - 1; if (k >= 0 && k < sf.npic) sf_fill(p, k);
    }
    return o_addref(mat, font, refs, lut, mi);
}

/* the path to load instead of the fonts bundle <p> (an il2cpp string), NULL = the game's own */
static Obj sf_path(const char *p, const char *rel) {
    static char out[1200]; const char *b = strrchr(rel, '/'); b = b ? b + 1 : rel;
    if (!sf_on || sf_served || strncmp(b, "fonts_shared_assets_all_", 24)) return NULL;
    int l = dsi_lang(); sf_on = 0;                                       /* one try per start */
    if (l == 1 || (l >= 5 && l <= 7)) { dsl_log("fastboot: fonts: the game's own file (language %s needs most of it)", dsi_code()); return NULL; }
    snprintf(out, sizeof out, "%s/slimfonts.bundle", dsl_core_logdir());
    const char *why = sf_make(p, out);
    if (why) { dsl_log("fastboot: fonts: the game's own file (%s)", why); return NULL; }
    sf_served = 1; return sf_str(out);
}
/* the method to hook with my_addref (dsl_fastboot.c does it: tools/hooks reads the .c files), NULL = no slim fonts (said why) */
static void *sf_find(void) {
    if (!dsl_fastboot_part("DSL_FB_FONTS")) { dsl_log("fastboot: fonts: the game's own file (DSL_FB_FONTS / DSL_FASTBOOT, or the default on %s)", PLAT); return NULL; }
    void *(*icall)(const char *) = dsl_ga_sym("il2cpp_resolve_icall"), *(*ms)(void *, void **) = dsl_ga_sym("il2cpp_class_get_methods");
    const char *(*mn)(void *) = dsl_ga_sym("il2cpp_method_get_name"); void *(*mp)(void *, uint32_t) = dsl_ga_sym("il2cpp_method_get_param"); char *(*tn)(void *) = dsl_ga_sym("il2cpp_type_get_name");
    void *kr = dsl_find_class("TMPro", "MaterialReference"), *kf = dsl_find_class("TMPro", "TMP_FontAsset"), *ko = dsl_find_class("UnityEngine", "Object"), *it = NULL, *m, *add = NULL;
    while (kr && ms && mn && mp && tn && !add && (m = ms(kr, &it))) {      /* the overload with a font asset, not the sprite one */
        const char *t = strcmp(mn(m), "AddMaterialReference") ? NULL : tn(mp(m, 1));
        if (t && !strcmp(t, "TMPro.TMP_FontAsset")) add = dsl_method_address(m);
    }
    sf_off_tex = dsl_field_offset(kf, "m_AtlasTextures"); sf_off_ptr = dsl_field_offset(ko, "m_CachedPtr"); sf_str = dsl_ga_sym("il2cpp_string_new");
    if (icall) {
        sf_width = icall("UnityEngine.Texture::GetDataWidth_Injected"); sf_height = icall("UnityEngine.Texture::GetDataHeight_Injected");
        sf_reinit = icall("UnityEngine.Texture2D::ReinitializeImpl_Injected"); sf_raw = icall("UnityEngine.Texture2D::LoadRawTextureDataImpl_Injected");
        sf_apply = icall("UnityEngine.Texture2D::ApplyImpl_Injected");
    }
    if (!add || sf_off_tex <= 0 || sf_off_ptr <= 0 || !sf_str || !sf_width || !sf_height || !sf_reinit || !sf_raw || !sf_apply) { dsl_log("fastboot: fonts: the game's own file (game functions missing)"); return NULL; }
    return add;
}
