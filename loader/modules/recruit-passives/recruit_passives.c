// Recruit Passives & Icons (mod id recruit-passives):
// 1. Shows each candidate's passive sub-skill trees on the left-hand Recruitment candidate cards (SubUI_CandidateCard)
//    instead of active weapon trees, keeping both Active and Passive rows intact on the right-hand detail panel.
// 2. Replaces all 17 passive sub-skill tree icons (12x12) and all 17 passive-tree Inscription badges (24x24 green
//    Uncommon diamonds) everywhere in the game: the 9 original passive trees use their clean parent weapon/magic icon
//    (no dimming or circle overlay), and the 8 second/new passive trees use custom pixel-art icons matching the game's
//    exact palette and style. Also maps build 25846389's "Unbreakable" / "AFFECTER_UnbreakableInscription" to Fortitude.
// Client-only (Vanilla+): zero simulation or save changes; every class, field, and method resolved by il2cpp name.
#include "dsl_sdk.h"
#include "icons_data.h"
#include <stdint.h>
#include <string.h>

DSL_PLUGIN();

static const DSLHost *H;
static DSLPlugin *ME;
typedef void *Obj;
typedef struct { float x, y; } V2;
typedef struct { float x, y, w, h; } Rect;

#define AT(o, off, T) (*(T *)((char *)(o) + (off)))
#define AHDR 0x20                                        /* il2cpp array header: klass, monitor, bounds, max_length */
#define VANILLA_PPU 16.0f                                /* stock SKILLTREE_* and AFFECTER_*Inscription Sprite PPU */

static struct {
    void *(*class_get_parent)(void *);
    void *(*class_get_field_from_name)(void *, const char *);
    size_t (*field_get_offset)(void *);
    void (*field_static_get_value)(void *, void *);
    void *(*class_get_methods)(void *, void **);
    const char *(*method_get_name)(void *);
    uint32_t (*method_get_param_count)(void *);
    void *(*method_get_param)(void *, uint32_t);
    char *(*type_get_name)(void *);
    void (*il_free)(void *);
    Obj (*object_new)(void *);
    Obj (*array_new)(void *, uintptr_t);
    Obj (*string_new)(const char *);
    const uint16_t *(*string_chars)(Obj);
    int32_t (*string_length)(Obj);
    Obj (*runtime_invoke)(const void *, Obj, void **, Obj *);
    uintptr_t (*gch_new)(Obj, uint8_t);
    Obj (*gch_target)(uintptr_t);
    void (*gch_free)(uintptr_t);
} I;

static struct {
    void *object, *tex, *texture, *sprite, *color32;
    void *card, *holder, *slot, *loader;
} K;

static struct {
    int32_t cached_ptr, card_holder, holder_main, holder_sub;
} O;

static struct {
    void *tex_ctor, *tex_set, *tex_apply, *tex_filter, *tex_wrap, *spr_create, *obj_hide, *obj_name;
} M;

static struct {
    int32_t rgba32, point, clamp, keep;
} E;

static uintptr_t h_st_sprites[RP_ST_COUNT];
static uintptr_t h_insc_sprites[RP_INSC_COUNT];
static uintptr_t h_empty_slots;
static unsigned n_card_swaps, n_st_hits, n_insc_hits;

/* ---- il2cpp lookup helpers ---- */
static int32_t foff(void *k, const char *name) {
    for (void *c = k; c; c = I.class_get_parent(c)) {
        void *f = I.class_get_field_from_name(c, name);
        if (f) return (int32_t)I.field_get_offset(f);
    }
    H->log(ME, "field %s not found", name);
    return -1;
}

static int32_t enum_v(const char *ns, const char *cls, const char *name, int32_t fallback) {
    void *k = H->find_class(ns, cls), *f = k ? I.class_get_field_from_name(k, name) : NULL;
    int32_t v = fallback;
    if (f) I.field_static_get_value(f, &v);
    return v;
}

static int type_short_match(const char *full, const char *want, size_t want_len) {
    if (!full) return 0;
    const char *p = full;
    for (const char *q = full; *q; q++) if (*q == '.' || *q == '+') p = q + 1;
    return strlen(p) == want_len && !memcmp(p, want, want_len);
}

static void *msig(void *k, const char *name, int argc, const char *sig) {
    for (void *c = k; c; c = I.class_get_parent(c)) {
        void *it = NULL, *m;
        while ((m = I.class_get_methods(c, &it)) != NULL) {
            if (strcmp(I.method_get_name(m), name) != 0) continue;
            if ((int)I.method_get_param_count(m) != argc) continue;
            if (!sig) return m;
            const char *s = sig;
            int ok = 1;
            for (int i = 0; i < argc && ok; i++) {
                const char *comma = strchr(s, ',');
                size_t n = comma ? (size_t)(comma - s) : strlen(s);
                char *tn = I.type_get_name(I.method_get_param(m, (uint32_t)i));
                ok = type_short_match(tn, s, n);
                if (tn) I.il_free(tn);
                s = comma ? comma + 1 : s + n;
            }
            if (ok) return m;
        }
    }
    H->log(ME, "method %s(%s) not found", name, sig ? sig : "");
    return NULL;
}

static int alive(Obj o) { return o && AT(o, O.cached_ptr, void *) != NULL; }
static uintptr_t arr_len(Obj a) { return a ? AT(a, 0x18, uintptr_t) : 0; }

static Obj invoke(void *mi, Obj self, void **args) {
    Obj exc = NULL;
    Obj r = I.runtime_invoke(mi, self, args, &exc);
    return exc ? NULL : r;
}

/* ---- fast ASCII decode of Il2CppString ---- */
static int ilstr_ascii(Obj s, char *out, size_t cap) {
    if (!s || cap == 0) return -1;
    int32_t n = I.string_length(s);
    if (n < 0 || (size_t)n >= cap) return -1;
    const uint16_t *ch = I.string_chars(s);
    if (!ch) return -1;
    for (int32_t i = 0; i < n; i++) {
        if (ch[i] > 127) return -1;
        out[i] = (char)ch[i];
    }
    out[n] = '\0';
    return (int)n;
}

/* ---- cached crisp Point-filtered Sprite creation ---- */
static Obj build_sprite(const char *name, int w, int h, const uint8_t *px_idx) {
    Obj tex = I.object_new(K.tex);
    if (!tex) return NULL;
    int32_t wi = w, hi = h, fmt = E.rgba32;
    uint8_t mip = 0;
    void *a_ctor[4] = { &wi, &hi, &fmt, &mip };
    Obj exc = NULL;
    I.runtime_invoke(M.tex_ctor, tex, a_ctor, &exc);
    if (exc || !alive(tex)) return NULL;

    Obj arr = I.array_new(K.color32, (uintptr_t)(w * h));
    if (!arr) return NULL;
    uint8_t *dst = (uint8_t *)arr + AHDR;
    for (int i = 0; i < w * h; i++) {
        const uint8_t *c = RP_PAL[px_idx[i]];
        dst[i * 4 + 0] = c[0];
        dst[i * 4 + 1] = c[1];
        dst[i * 4 + 2] = c[2];
        dst[i * 4 + 3] = c[3];
    }
    void *a_set[1] = { arr };
    if (I.runtime_invoke(M.tex_set, tex, a_set, &exc), exc) return NULL;
    int32_t flt = E.point, wrp = E.clamp;
    void *a_flt[1] = { &flt };
    void *a_wrp[1] = { &wrp };
    I.runtime_invoke(M.tex_filter, tex, a_flt, &exc);
    I.runtime_invoke(M.tex_wrap, tex, a_wrp, &exc);
    I.runtime_invoke(M.tex_apply, tex, NULL, &exc);
    if (exc) return NULL;

    Rect rect = { 0.0f, 0.0f, (float)w, (float)h };
    V2 pivot = { 0.5f, 0.5f };
    float ppu = VANILLA_PPU;
    void *a_spr[4] = { tex, &rect, &pivot, &ppu };
    Obj spr = invoke(M.spr_create, NULL, a_spr);
    if (!alive(spr)) return NULL;

    int32_t keep = E.keep;
    void *a_keep[1] = { &keep };
    invoke(M.obj_hide, tex, a_keep);
    invoke(M.obj_hide, spr, a_keep);
    if (M.obj_name && name) {
        Obj ns = I.string_new(name);
        if (ns) { void *a_nm[1] = { ns }; invoke(M.obj_name, spr, a_nm); }
    }
    return spr;
}

static Obj get_st_sprite(int idx) {
    if (idx < 0 || idx >= RP_ST_COUNT) return NULL;
    Obj s = h_st_sprites[idx] ? I.gch_target(h_st_sprites[idx]) : NULL;
    if (alive(s)) return s;
    if (h_st_sprites[idx]) { I.gch_free(h_st_sprites[idx]); h_st_sprites[idx] = 0; }
    s = build_sprite(RP_ST_NAMES[idx], 12, 12, RP_ST_PX[idx]);
    if (alive(s)) h_st_sprites[idx] = I.gch_new(s, 0);
    return s;
}

static Obj get_insc_sprite(int idx) {
    if (idx < 0 || idx >= RP_INSC_COUNT) return NULL;
    Obj s = h_insc_sprites[idx] ? I.gch_target(h_insc_sprites[idx]) : NULL;
    if (alive(s)) return s;
    if (h_insc_sprites[idx]) { I.gch_free(h_insc_sprites[idx]); h_insc_sprites[idx] = 0; }
    s = build_sprite(RP_INSC_NAMES[idx], 24, 24, RP_INSC_PX[idx]);
    if (alive(s)) h_insc_sprites[idx] = I.gch_new(s, 0);
    return s;
}

static int find_st_key(const char *key) {
    if (!key || !*key) return -1;
    if (!strncmp(key, "SKILLTREE_", 10)) key += 10;
    if (!strcmp(key, "Unbreakable")) return 0;           /* build 25846389 alias -> Fortitude */
    for (int i = 0; i < RP_ST_COUNT; i++) {
        if (!strcmp(key, RP_ST_NAMES[i])) return i;
    }
    return -1;
}

static int find_insc_key(const char *key) {
    if (!key || !*key) return -1;
    if (!strcmp(key, "AFFECTER_UnbreakableInscription")) return 0;  /* build 25846389 alias -> FortitudeInscription */
    for (int i = 0; i < RP_INSC_COUNT; i++) {
        if (!strcmp(key, RP_INSC_NAMES[i])) return i;
    }
    return -1;
}

static Obj empty_slots_array(void) {
    Obj a = h_empty_slots ? I.gch_target(h_empty_slots) : NULL;
    if (a) return a;
    if (h_empty_slots) { I.gch_free(h_empty_slots); h_empty_slots = 0; }
    a = I.array_new(K.slot, 0);
    if (a) h_empty_slots = I.gch_new(a, 0);
    return a;
}

/* ---- runtime hooks ---- */
static void (*o_card_set)(Obj self, Obj candidate, const void *mi);
static void h_card_set(Obj self, Obj candidate, const void *mi) {
    if (self) {
        Obj holder = AT(self, O.card_holder, Obj);
        if (alive(holder)) {
            Obj main_arr = AT(holder, O.holder_main, Obj);
            Obj sub_arr = AT(holder, O.holder_sub, Obj);
            if (main_arr && arr_len(main_arr) > 0 && (!sub_arr || arr_len(sub_arr) == 0)) {
                Obj empty = empty_slots_array();
                if (empty) {
                    AT(holder, O.holder_sub, Obj) = main_arr;
                    AT(holder, O.holder_main, Obj) = empty;
                    if (++n_card_swaps <= 3) {
                        H->log(ME, "candidate card slot holder routed to passive sub-skill trees (%llu slots, #%u)",
                               (unsigned long long)arr_len(main_arr), n_card_swaps);
                    }
                }
            }
        }
    }
    o_card_set(self, candidate, mi);
}

static Obj (*o_load_icon)(Obj self, Obj path, Obj default_icon, const void *mi);
static Obj h_load_icon(Obj self, Obj path, Obj default_icon, const void *mi) {
    char buf[160];
    int n = ilstr_ascii(path, buf, sizeof buf);
    if (n > 0) {
        static const char ST_PFX[] = "UI/Icon/SkillTree/";
        static const char AF_PFX[] = "Sprite/Icon/Affecter/";
        if ((size_t)n > sizeof(ST_PFX) - 1 && !memcmp(buf, ST_PFX, sizeof(ST_PFX) - 1)) {
            int idx = find_st_key(buf + sizeof(ST_PFX) - 1);
            if (idx >= 0) {
                Obj spr = get_st_sprite(idx);
                if (alive(spr)) {
                    if (++n_st_hits <= 5) H->log(ME, "skill tree icon override: %s (#%u)", buf + sizeof(ST_PFX) - 1, n_st_hits);
                    return spr;
                }
            }
        } else if ((size_t)n > sizeof(AF_PFX) - 1 && !memcmp(buf, AF_PFX, sizeof(AF_PFX) - 1)) {
            int idx = find_insc_key(buf + sizeof(AF_PFX) - 1);
            if (idx >= 0) {
                Obj spr = get_insc_sprite(idx);
                if (alive(spr)) {
                    if (++n_insc_hits <= 5) H->log(ME, "inscription icon override (LoadIcon): %s (#%u)", buf + sizeof(AF_PFX) - 1, n_insc_hits);
                    return spr;
                }
            }
        }
    }
    return o_load_icon(self, path, default_icon, mi);
}

static Obj (*o_load_affecter)(Obj self, Obj key, const void *mi);
static Obj h_load_affecter(Obj self, Obj key, const void *mi) {
    char buf[128];
    if (ilstr_ascii(key, buf, sizeof buf) > 0) {
        int idx = find_insc_key(buf);
        if (idx >= 0) {
            Obj spr = get_insc_sprite(idx);
            if (alive(spr)) {
                if (++n_insc_hits <= 5) H->log(ME, "inscription icon override (Affecter): %s (#%u)", buf, n_insc_hits);
                return spr;
            }
        }
    }
    return o_load_affecter(self, key, mi);
}

static Obj (*o_load_affecter_skill)(Obj self, Obj key, const void *mi);
static Obj h_load_affecter_skill(Obj self, Obj key, const void *mi) {
    char buf[128];
    if (ilstr_ascii(key, buf, sizeof buf) > 0) {
        int idx = find_insc_key(buf);
        if (idx >= 0) {
            Obj spr = get_insc_sprite(idx);
            if (alive(spr)) {
                if (++n_insc_hits <= 5) H->log(ME, "inscription icon override (AffecterWithSkill): %s (#%u)", buf, n_insc_hits);
                return spr;
            }
        }
    }
    return o_load_affecter_skill(self, key, mi);
}

/* ---- entry point ---- */
DSL_EXPORT int dsl_plugin_init(const DSLHost *host, DSLPlugin *self) {
    H = host; ME = self;
#define FN(v, n) *(void **)&I.v = H->il2cpp_fn(n)
    FN(class_get_parent, "il2cpp_class_get_parent");
    FN(class_get_field_from_name, "il2cpp_class_get_field_from_name");
    FN(field_get_offset, "il2cpp_field_get_offset");
    FN(field_static_get_value, "il2cpp_field_static_get_value");
    FN(class_get_methods, "il2cpp_class_get_methods");
    FN(method_get_name, "il2cpp_method_get_name");
    FN(method_get_param_count, "il2cpp_method_get_param_count");
    FN(method_get_param, "il2cpp_method_get_param");
    FN(type_get_name, "il2cpp_type_get_name");
    FN(il_free, "il2cpp_free");
    FN(object_new, "il2cpp_object_new");
    FN(array_new, "il2cpp_array_new");
    FN(string_new, "il2cpp_string_new");
    FN(string_chars, "il2cpp_string_chars");
    FN(string_length, "il2cpp_string_length");
    FN(runtime_invoke, "il2cpp_runtime_invoke");
    FN(gch_new, "il2cpp_gchandle_new");
    FN(gch_target, "il2cpp_gchandle_get_target");
    FN(gch_free, "il2cpp_gchandle_free");
#undef FN
    for (void **f = (void **)&I; f < (void **)(&I + 1); f++) {
        if (!*f) { H->log(ME, "an il2cpp export is missing"); return 2; }
    }

    K.object  = H->find_class("UnityEngine", "Object");
    K.tex     = H->find_class("UnityEngine", "Texture2D");
    K.texture = H->find_class("UnityEngine", "Texture");
    K.sprite  = H->find_class("UnityEngine", "Sprite");
    K.color32 = H->find_class("UnityEngine", "Color32");
    K.card    = H->find_class("Refactor.UI", "SubUI_CandidateCard");
    K.holder  = H->find_class("Refactor.UI", "SubUI_RecruitSkillTreeHolder");
    K.slot    = H->find_class("Refactor.UI", "SkillTreeSlot");
    K.loader  = H->find_class("Refactor.Addressable", "GameResourceLoader");
    if (!K.object || !K.tex || !K.texture || !K.sprite || !K.color32 || !K.card || !K.holder || !K.slot || !K.loader) {
        H->log(ME, "a required game class was not found");
        return 3;
    }

    O.cached_ptr  = foff(K.object, "m_CachedPtr");
    O.card_holder = foff(K.card, "_skillTreeHolder");
    O.holder_main = foff(K.holder, "_mainSkillTreeSlots");
    O.holder_sub  = foff(K.holder, "_subSkillTreeSlots");
    if (O.cached_ptr < 0 || O.card_holder < 0 || O.holder_main < 0 || O.holder_sub < 0) return 4;

    M.tex_ctor   = msig(K.tex, ".ctor", 4, "Int32,Int32,TextureFormat,Boolean");
    M.tex_set    = msig(K.tex, "SetPixels32", 1, "Color32[]");
    M.tex_apply  = msig(K.tex, "Apply", 0, NULL);
    M.tex_filter = msig(K.texture, "set_filterMode", 1, NULL);
    M.tex_wrap   = msig(K.texture, "set_wrapMode", 1, NULL);
    M.spr_create = msig(K.sprite, "Create", 4, "Texture2D,Rect,Vector2,Single");
    M.obj_hide   = msig(K.object, "set_hideFlags", 1, NULL);
    M.obj_name   = msig(K.object, "set_name", 1, "String");
    if (!M.tex_ctor || !M.tex_set || !M.tex_apply || !M.tex_filter || !M.tex_wrap || !M.spr_create || !M.obj_hide) {
        return 5;
    }

    E.rgba32 = enum_v("UnityEngine", "TextureFormat", "RGBA32", 4);
    E.point  = enum_v("UnityEngine", "FilterMode", "Point", 0);
    E.clamp  = enum_v("UnityEngine", "TextureWrapMode", "Clamp", 1);
    E.keep   = enum_v("UnityEngine", "HideFlags", "DontUnloadUnusedAsset", 32);

    int r = H->hook_method(ME, "Refactor.UI", "SubUI_CandidateCard", "SetCard", 1,
                           (void *)h_card_set, (void **)&o_card_set);
    if (r) { H->log(ME, "hook SubUI_CandidateCard.SetCard failed (%d)", r); return 6; }

    r = H->hook_method(ME, "Refactor.Addressable", "GameResourceLoader", "LoadIcon", 2,
                       (void *)h_load_icon, (void **)&o_load_icon);
    if (r) { H->log(ME, "hook GameResourceLoader.LoadIcon failed (%d)", r); return 7; }

    r = H->hook_method(ME, "Refactor.Addressable", "GameResourceLoader", "LoadAffecterIcon", 1,
                       (void *)h_load_affecter, (void **)&o_load_affecter);
    if (r) { H->log(ME, "hook GameResourceLoader.LoadAffecterIcon failed (%d)", r); return 8; }

    r = H->hook_method(ME, "Refactor.Addressable", "GameResourceLoader", "LoadAffecterIconWithSkill", 1,
                       (void *)h_load_affecter_skill, (void **)&o_load_affecter_skill);
    if (r) { H->log(ME, "hook GameResourceLoader.LoadAffecterIconWithSkill failed (%d)", r); return 9; }

    H->log(ME, "recruit-passives ready (4 hooks: 17 passive icons + 17 inscription badges + Recruit cards show passives)");
    return 0;
}
