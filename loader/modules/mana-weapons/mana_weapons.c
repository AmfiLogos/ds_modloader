// Mana Weapons (mod id mana-weapons):
// Purely visual client-only Vanilla+ mod. When an in-world unit executes a skill whose
// RequiredEquipment is one of the 9 weapon/shield types and the unit does not currently have
// that ItemSubType equipped in the matching hand slot (e.g. with Inscription of Mastery),
// conjures the strongest obtainable weapon/shield of that type recolored into crystalline
// Mana Stone blue in the unit's hand, with 16-PPU pixel-art materialize-in and dissolve-out
// particle animations.
//
// Zero simulation or gameplay changes; zero UnityEngine.Random calls (deterministic local
// xorshift32 PRNG for particle scatter); 100% by-name IL2CPP lookups (Mac arm64 + Win x64).
#define DSL_PLUGIN_API 7
#include "dsl_sdk.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

DSL_PLUGIN();

static const DSLHost *H;
static DSLPlugin *ME;

typedef void *Obj;
typedef struct { uint64_t lo, hi; } Guid16;
typedef struct { float x, y; } V2;
typedef struct { float x, y, z; } V3;
typedef struct { float x, y, z, w; } Quat;
typedef struct { float x, y, w, h; } Rect;
typedef struct { float r, g, b, a; } Color;

#define AT(o, off, T) (*(T *)((char *)(o) + (off)))
#define AHDR 0x20                 /* il2cpp array header: klass, monitor, bounds, max_length */
#define UNIT_PPU 16.0f
#define FX_PAD_X 16               /* horizontal pixel margin around weapon canvas (burst + sparks never clip) */
#define FX_PAD_BOT 16             /* bottom pixel margin around weapon canvas */
#define FX_PAD_TOP 32             /* generous top headroom so rising bubbles and burst never clip */
#define MAX_BUBBLES 18            /* max rising evaporation bubbles per dissolve burst */
#define MAX_UNITS 256
#define MAT_LOCK_DUR 0.10         /* when baked UnitVisual locks in under peak appear flash (before 0.20s PlayTween lunges) */
#define MAT_DUR 0.38              /* materialize-in total energy burst duration (seconds) */
#define DISS_DUR 0.72             /* dissolve-out duration (seconds; bubble evaporation) */
#define FX_STEP_SEC 0.016         /* ~60 fps particle texture upload throttle */

/* ---- 9 weapon/shield archetypes ---- */
enum {
    MW_SWORD = 0,
    MW_GREATSWORD,
    MW_BLUNT,
    MW_SPEAR,
    MW_BOW,
    MW_FIRESTAFF,
    MW_WATERSTAFF,
    MW_NATURESTAFF,
    MW_SHIELD,
    MW_COUNT
};

typedef struct {
    const char *req_name;         /* SkillTableData.RequiredEquipment / ItemSubType enum name */
    const char *item_key;         /* UnitVisualDataManager.GetWeaponSprite key */
    const char *short_label;      /* log label */
    int32_t fallback_subtype;
    int is_shield;
    int32_t subtype;              /* resolved dynamically at init */
    int is_2h;                    /* resolved dynamically via ItemSubTypeExtension.IsTwoHanded */
} WeaponSpec;

static WeaponSpec W_SPEC[MW_COUNT] = {
    { "Equipment_Sword",       "ITEM_ArcronSword",                   "Sword",       101, 0, 101, 0 },
    { "Equipment_Greatsword",  "ITEM_ArcronGreatSword",              "Greatsword",  102, 0, 102, 1 },
    { "Equipment_Blunt",       "ITEM_ArcronMace",                    "Blunt",       104, 0, 104, 0 },
    { "Equipment_Spear",       "ITEM_ArcronSpear",                   "Spear",       106, 0, 106, 1 },
    { "Equipment_Bow",         "ITEM_ArcronBow",                     "Bow",         107, 0, 107, 1 },
    { "Equipment_FireStaff",   "ITEM_RedCrystalBlackCarapaceStaff",  "FireStaff",   108, 0, 108, 1 },
    { "Equipment_WaterStaff",  "ITEM_BlueCrystalBlackCarapaceStaff", "WaterStaff",  109, 0, 109, 1 },
    { "Equipment_NatureStaff", "ITEM_GreenCrystalBlackCarapaceStaff","NatureStaff", 110, 0, 110, 1 },
    { "Equipment_Shield",      "ITEM_ArcronShield",                  "Shield",      304, 1, 304, 0 },
};

/* 6-stop Mana Stone crystalline blue ramp (#1d2b44 -> #35374d -> #206990 -> #398ab7 -> #66d3e6 -> #b6fbff) */
static const uint8_t MANA_RAMP[6][3] = {
    { 0x1d, 0x2b, 0x44 },
    { 0x35, 0x37, 0x4d },
    { 0x20, 0x69, 0x90 },
    { 0x39, 0x8a, 0xb7 },
    { 0x66, 0xd3, 0xe6 },
    { 0xb6, 0xfb, 0xff },
};

/* ---- IL2CPP runtime exports ---- */
static struct {
    void *(*object_get_class)(Obj);
    void *(*class_get_parent)(void *);
    uint8_t (*class_is_assignable_from)(void *, void *);   /* T2: bool -> uint8_t */
    void *(*class_get_field_from_name)(void *, const char *);
    void (*field_static_get_value)(void *, void *);
    void *(*class_get_methods)(void *, void **);
    const char *(*method_get_name)(void *);
    uint32_t (*method_get_param_count)(void *);
    void *(*method_get_param)(void *, uint32_t);
    char *(*type_get_name)(void *);
    const void *(*class_get_type)(void *);
    Obj (*type_get_object)(const void *);
    void (*il_free)(void *);
    Obj (*object_new)(void *);
    Obj (*array_new)(void *, uintptr_t);
    Obj (*string_new)(const char *);
    const uint16_t *(*string_chars)(Obj);
    int32_t (*string_length)(Obj);
    Obj (*runtime_invoke)(const void *, Obj, void **, Obj *);
    void *(*object_unbox)(Obj);
    uintptr_t (*gch_new)(Obj, uint8_t);
    uintptr_t (*gch_weak)(Obj, uint8_t);
    Obj (*gch_target)(uintptr_t);
    void (*gch_free)(uintptr_t);
} I;

/* ---- Resolved classes ---- */
static struct {
    void *object, *comp, *go, *tr, *renderer, *sr;
    void *texture, *tex2d, *sprite, *color32, *time_cls;
    void *uv, *uv_dm, *parts_dict, *bp_str_dict;
    void *unit_entity, *skill_base, *active_skill, *exec_ctx;
    void *skill_data, *item_data, *ds_mgr, *item_sheet, *subtype_ext;
    void *combat_data, *combat_applier, *uv_presenter;
    void *tick_applier, *combat_beh_data;
    /* optional fallback for non-readable textures */
    void *rt, *graphics;
} K;

/* ---- Resolved field offsets (all by name, zero cross-platform hardcoding) ---- */
static struct {
    int32_t cached_ptr;
    int32_t uv_main_sr, uv_gen_main_spr, uv_body_renderers, uv_min_off;
    int32_t unit_guid;
    int32_t skill_data;
    int32_t sdata_is_basic, sdata_req_equip;
    int32_t ctx_user, ctx_use_item, ctx_publisher;
    int32_t combat_target, combat_state;
    int32_t cb_behaviour;
    int32_t dsm_item;
    int32_t item_subtype;
} O;

/* ---- Resolved MethodInfo* handles ---- */
static struct {
    void *obj_hide, *obj_name, *obj_destroy;
    void *comp_go, *comp_tr;
    void *go_ctor_str, *go_add_comp, *go_set_active, *go_active_hier, *go_tr;
    void *go_get_layer, *go_set_layer;
    void *tr_set_parent, *tr_get_pos, *tr_inv_pt, *tr_set_lpos, *tr_set_lrot, *tr_set_lscale;
    void *rend_get_en, *rend_set_en, *rend_get_layer, *rend_set_layer, *rend_get_order, *rend_set_order;
    void *sr_get_spr, *sr_set_spr, *sr_get_color;
    void *tex_w, *tex_h, *tex_filter, *tex_wrap, *tex_readable;
    void *tex2d_ctor, *tex2d_getpx, *tex2d_setpx32, *tex2d_apply2, *tex2d_readpx;
    void *spr_get_tex, *spr_get_rect, *spr_get_pivot, *spr_get_ppu, *spr_create;
    void *time_get_time;
    void *uv_paint_all;
    void *uvdm_instance, *uvdm_get_weapon;
    void *dsm_instance, *item_sheet_get;
    void *subtype_is_2h;
    void *unit_is_dead;
    void *pdict_contains, *pdict_get;
    void *sdict_contains, *sdict_get;
    /* optional RT fallback */
    void *rt_get_temp, *rt_rel_temp, *rt_get_active, *rt_set_active, *gfx_blit;
} M;

/* ---- Resolved enum constants ---- */
static struct {
    int32_t rgba32, point, clamp, keep;
    int32_t bp_sec, bp_prim, bp_carry;
    int32_t combat_unawared;
} E;

/* ---- Cached Mana Stone weapon sprite + compact CPU pixel table ---- */
typedef struct {
    int state;                    /* 0 = uncached, 1 = ready, -1 = failed */
    int w, h;
    float pivot_x, pivot_y;
    float ppu;
    int n_opaque;
    uint16_t *op_xy;              /* (x | (y << 8)) */
    uint32_t *op_rgba;            /* packed R | G<<8 | B<<16 | A<<24 */
    uint32_t *op_seed;            /* deterministic per-pixel scatter seed */
    float cx, cy, max_r;
    uintptr_t h_tex;              /* strong GC handle */
    uintptr_t h_spr;              /* strong GC handle */
} ManaWeaponAsset;

static ManaWeaponAsset g_assets[MW_COUNT];

/* ---- Per-slot particle overlay ---- */
enum { FX_NONE = 0, FX_MAT = 1, FX_DISS = 2 };

typedef struct {
    float x0, y0;                 /* spawn pixel inside weapon silhouette */
    float delay;                  /* staggered birth delay (s) */
    float life;                   /* bubble lifetime (s) */
    float rise_spd;               /* buoyant upward velocity (px/s, always positive) */
    float sway_amp;               /* gentle horizontal sine-wave wobble amplitude (px) */
    float sway_freq;              /* horizontal wobble angular frequency (rad/s) */
    float sway_phase;             /* initial wobble phase (rad) */
    uint8_t size_cls;             /* 2 = 3x3 hollow, 1 = 2x2 small, 0 = 1x1 micro-mote */
} ManaBubble;

typedef struct {
    int active;
    int mode;                     /* FX_MAT or FX_DISS */
    int weapon_idx;               /* 0..8 */
    int is_secondary;             /* 0 = primary, 1 = secondary (both bursts +1, bubbles +2) */
    int needs_start;              /* 1 = start/position on next frame */
    double t0;                    /* < 0 means stamp now on first frame */
    double dur;
    double last_upload;
    uint32_t seed;
    int cw, ch;
    int bubbles_init;
    int n_bubbles;
    ManaBubble bubbles[MAX_BUBBLES];
    uintptr_t h_go;               /* weak GC handle */
    uintptr_t h_tr;               /* weak GC handle */
    uintptr_t h_sr;               /* weak GC handle */
    uintptr_t h_tex;              /* strong GC handle (explicitly Destroyed + freed on cleanup) */
    uintptr_t h_spr;              /* strong GC handle */
    uintptr_t h_px_arr;           /* strong GC handle to reusable Color32[cw*ch] */
} OverlayFx;

/* ---- Per-unit mana weapon state ---- */
enum { PHASE_NONE = 0, PHASE_MAT_IN = 1, PHASE_HELD = 2 };

typedef struct {
    int used;
    uint32_t epoch;
    Guid16 guid;
    uintptr_t h_uv;               /* weak GC handle to UnitVisual */
    uintptr_t h_unit;             /* weak GC handle to UnitEntity */

    int32_t real_primary;         /* real equipped ItemSubType in primary hand, -1 if none */
    int32_t real_secondary;       /* real equipped ItemSubType in secondary hand, -1 if none */
    int carrying;                 /* 1 if carrying an item (Hand_CarryItem) */
    int in_world;                 /* 1 = seen via UnitVisualViewPresenter.RefreshEquipVisual */

    int prim_weapon;              /* -1 = none, else 0..7 */
    int prim_phase;               /* PHASE_NONE / PHASE_MAT_IN / PHASE_HELD */
    double prim_anim_t0;          /* < 0 = stamp now on next frame */
    double prim_expire;           /* < 0 = stamp now + duration on next frame */

    int sec_active;               /* 0 or 1 (MW_SHIELD) */
    int sec_phase;                /* PHASE_NONE / PHASE_MAT_IN / PHASE_HELD */
    double sec_anim_t0;           /* < 0 = stamp now on next frame */
    double sec_expire;            /* < 0 = stamp now + duration on next frame */

    int dirty_paint;              /* 1 = call UnitVisual.PaintAll on next frame */

    OverlayFx fx_prim_mat;
    OverlayFx fx_prim_diss;
    OverlayFx fx_sec_mat;
    OverlayFx fx_sec_diss;
} UnitManaState;

static UnitManaState g_units[MAX_UNITS];
static int g_active_count;        /* count of units with active mana weapon, shield, dirty paint, or fx */
static uint32_t g_world_epoch = 1;
static int g_duration_sec = 10;
static int g_prewarm_done;
static double g_prewarm_next_try;
static int g_prewarm_tries;
static uint32_t g_prng = 0x5A17C93Du;
static int g_in_paint_all;

/* Transient same-call-stack context during UnitVisualViewPresenter.RefreshEquipVisual */
static int g_ctx_in_refresh;
static Guid16 g_ctx_guid;
static Obj g_ctx_unit;

/* Rate-limited diagnostic counters */
static unsigned g_log_conjures, g_log_dissolves, g_log_swaps, g_log_returns;

/* ---- Deterministic local PRNG (zero UnityEngine.Random calls) ---- */
static uint32_t rng_next(uint32_t *state) {
    uint32_t x = *state;
    if (!x) x = 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static float rng_f01(uint32_t *state) {
    return (float)(rng_next(state) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
}

/* ---- Helpers ---- */
static int guid_eq(Guid16 a, Guid16 b) { return a.lo == b.lo && a.hi == b.hi; }
static int guid_zero(Guid16 a) { return a.lo == 0 && a.hi == 0; }
static int alive(Obj o) { return o && AT(o, O.cached_ptr, void *) != NULL; }
static uintptr_t arr_len(Obj a) { return a ? AT(a, 0x18, uintptr_t) : 0; }

static Obj invoke(void *mi, Obj self, void **args) {
    if (!mi) return NULL;
    Obj exc = NULL;
    Obj r = I.runtime_invoke(mi, self, args, &exc);
    return exc ? NULL : r;
}

static Obj type_of(void *k) { return k ? I.type_get_object(I.class_get_type(k)) : NULL; }

static int32_t enum_v(const char *ns, const char *cls, const char *name, int32_t fallback) {
    void *k = H->find_class(ns, cls);
    void *f = k ? I.class_get_field_from_name(k, name) : NULL;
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

static double game_time_now(void) {
    Obj r = invoke(M.time_get_time, NULL, NULL);
    return r ? (double)(*(float *)I.object_unbox(r)) : 0.0;
}

/* ---- Unity wrapper helpers ---- */
static Obj comp_go(Obj c) { return alive(c) ? invoke(M.comp_go, c, NULL) : NULL; }
static Obj comp_tr(Obj c) { return alive(c) ? invoke(M.comp_tr, c, NULL) : NULL; }
static Obj go_tr(Obj g) { return alive(g) ? invoke(M.go_tr, g, NULL) : NULL; }

static void go_set_active(Obj g, int on) {
    if (!alive(g)) return;
    uint8_t b = on ? 1 : 0;
    void *a[1] = { &b };
    invoke(M.go_set_active, g, a);
}

static uint8_t go_active_in_hierarchy(Obj g) {
    if (!alive(g)) return 0;
    Obj r = invoke(M.go_active_hier, g, NULL);
    return r ? *(uint8_t *)I.object_unbox(r) : 0;
}

static int32_t go_get_layer(Obj g) {
    if (!alive(g) || !M.go_get_layer) return 0;
    Obj r = invoke(M.go_get_layer, g, NULL);
    return r ? *(int32_t *)I.object_unbox(r) : 0;
}

static void go_set_layer(Obj g, int32_t layer) {
    if (!alive(g) || !M.go_set_layer) return;
    void *a[1] = { &layer };
    invoke(M.go_set_layer, g, a);
}

static void obj_destroy(Obj o) {
    if (!alive(o)) return;
    void *a[1] = { o };
    invoke(M.obj_destroy, NULL, a);
}

static void obj_set_hide(Obj o, int32_t flags) {
    if (!alive(o)) return;
    void *a[1] = { &flags };
    invoke(M.obj_hide, o, a);
}

static void obj_set_name(Obj o, const char *name) {
    if (!alive(o) || !name || !M.obj_name) return;
    Obj s = I.string_new(name);
    if (s) { void *a[1] = { s }; invoke(M.obj_name, o, a); }
}

static Obj sr_get_sprite(Obj sr) { return alive(sr) ? invoke(M.sr_get_spr, sr, NULL) : NULL; }

static void sr_set_sprite(Obj sr, Obj spr) {
    if (!alive(sr)) return;
    void *a[1] = { spr };
    invoke(M.sr_set_spr, sr, a);
}

static uint8_t rend_get_enabled(Obj r) {
    if (!alive(r)) return 0;
    Obj res = invoke(M.rend_get_en, r, NULL);
    return res ? *(uint8_t *)I.object_unbox(res) : 0;
}

static void rend_set_enabled(Obj r, uint8_t on) {
    if (!alive(r)) return;
    void *a[1] = { &on };
    invoke(M.rend_set_en, r, a);
}

static int32_t rend_get_sorting_layer(Obj r) {
    if (!alive(r)) return 0;
    Obj res = invoke(M.rend_get_layer, r, NULL);
    return res ? *(int32_t *)I.object_unbox(res) : 0;
}

static void rend_set_sorting_layer(Obj r, int32_t id) {
    if (!alive(r)) return;
    void *a[1] = { &id };
    invoke(M.rend_set_layer, r, a);
}

static int32_t rend_get_sorting_order(Obj r) {
    if (!alive(r)) return 0;
    Obj res = invoke(M.rend_get_order, r, NULL);
    return res ? *(int32_t *)I.object_unbox(res) : 0;
}

static void rend_set_sorting_order(Obj r, int32_t order) {
    if (!alive(r)) return;
    void *a[1] = { &order };
    invoke(M.rend_set_order, r, a);
}

static V3 tr_get_position(Obj tr) {
    V3 z = { 0.0f, 0.0f, 0.0f };
    if (!alive(tr)) return z;
    Obj r = invoke(M.tr_get_pos, tr, NULL);
    return r ? *(V3 *)I.object_unbox(r) : z;
}

static V3 tr_inv_transform_point(Obj tr, V3 world_pt) {
    V3 z = { 0.0f, 0.0f, 0.0f };
    if (!alive(tr) || !M.tr_inv_pt) return z;
    void *a[1] = { &world_pt };
    Obj r = invoke(M.tr_inv_pt, tr, a);
    return r ? *(V3 *)I.object_unbox(r) : z;
}

static void tr_set_local_pos(Obj tr, V3 p) {
    if (!alive(tr)) return;
    void *a[1] = { &p };
    invoke(M.tr_set_lpos, tr, a);
}

static void tr_set_local_rot(Obj tr, Quat q) {
    if (!alive(tr)) return;
    void *a[1] = { &q };
    invoke(M.tr_set_lrot, tr, a);
}

static void tr_set_local_scale(Obj tr, V3 s) {
    if (!alive(tr)) return;
    void *a[1] = { &s };
    invoke(M.tr_set_lscale, tr, a);
}

static void tr_set_parent(Obj tr, Obj parent, uint8_t world_stays) {
    if (!alive(tr)) return;
    void *a[2] = { parent, &world_stays };
    invoke(M.tr_set_parent, tr, a);
}

/* ---- Dictionary helpers (generic-safe via concrete MethodInfo* from PartsRendererDict / BodyPartsStringDictionary) ---- */
static Obj parts_dict_get(Obj uv, int32_t part) {
    if (!alive(uv)) return NULL;
    Obj dict = AT(uv, O.uv_body_renderers, Obj);
    if (!dict) return NULL;
    void *a[1] = { &part };
    Obj has = invoke(M.pdict_contains, dict, a);
    if (!has || !(*(uint8_t *)I.object_unbox(has))) return NULL;
    return invoke(M.pdict_get, dict, a);
}

static Obj str_dict_get(Obj dict, int32_t part) {
    if (!dict) return NULL;
    void *a[1] = { &part };
    Obj has = invoke(M.sdict_contains, dict, a);
    if (!has || !(*(uint8_t *)I.object_unbox(has))) return NULL;
    return invoke(M.sdict_get, dict, a);
}

/* ---- Item key -> ItemSubType lookup via DataSheetManager.Instance._item.GetData(key) ---- */
static int is_nonempty_key(Obj s) {
    if (!s) return 0;
    int32_t n = I.string_length(s);
    if (n <= 0) return 0;
    if (n == 4) {
        const uint16_t *ch = I.string_chars(s);
        if (ch && ch[0] == 'N' && ch[1] == 'U' && ch[2] == 'L' && ch[3] == 'L') return 0;
    }
    return 1;
}

static int32_t item_key_to_subtype(Obj item_key_str) {
    if (!is_nonempty_key(item_key_str)) return -1;
    Obj dsm = invoke(M.dsm_instance, NULL, NULL);
    if (!alive(dsm)) return -1;
    Obj sheet = AT(dsm, O.dsm_item, Obj);
    if (!sheet) return -1;
    void *a[1] = { item_key_str };
    Obj data = invoke(M.item_sheet_get, sheet, a);
    if (!data) return -1;
    return AT(data, O.item_subtype, int32_t);
}

static uint8_t unit_is_dead(Obj unit) {
    if (!unit) return 0;
    Obj r = invoke(M.unit_is_dead, unit, NULL);
    return r ? *(uint8_t *)I.object_unbox(r) : 0;
}

static int mw_index_from_req(const char *req) {
    if (!req || !*req || strcmp(req, "NULL") == 0) return -1;
    for (int i = 0; i < MW_COUNT; i++) {
        if (strcmp(req, W_SPEC[i].req_name) == 0) return i;
    }
    return -1;
}

/* ---- Mana Stone 6-stop palette mapping ---- */
static void mana_ramp_sample(float t, uint8_t *r, uint8_t *g, uint8_t *b) {
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    float s = t * 5.0f;
    int i = (int)s;
    if (i >= 5) {
        *r = MANA_RAMP[5][0]; *g = MANA_RAMP[5][1]; *b = MANA_RAMP[5][2];
        return;
    }
    float f = s - (float)i;
    *r = (uint8_t)(MANA_RAMP[i][0] + (MANA_RAMP[i + 1][0] - MANA_RAMP[i][0]) * f + 0.5f);
    *g = (uint8_t)(MANA_RAMP[i][1] + (MANA_RAMP[i + 1][1] - MANA_RAMP[i][1]) * f + 0.5f);
    *b = (uint8_t)(MANA_RAMP[i][2] + (MANA_RAMP[i + 1][2] - MANA_RAMP[i][2]) * f + 0.5f);
}

/* ---- Build & cache Mana Stone blue Sprite from UnitVisualDataManager.Instance.GetWeaponSprite ---- */
static int build_mana_weapon_asset(int idx) {
    if (idx < 0 || idx >= MW_COUNT) return 0;
    ManaWeaponAsset *A = &g_assets[idx];
    if (A->state == 1) {
        Obj spr = A->h_spr ? I.gch_target(A->h_spr) : NULL;
        Obj tex = A->h_tex ? I.gch_target(A->h_tex) : NULL;
        if (alive(spr) && alive(tex)) return 1;
        /* Texture/Sprite unexpectedly unloaded: rebuild cleanly */
        if (A->h_spr) { I.gch_free(A->h_spr); A->h_spr = 0; }
        if (A->h_tex) { I.gch_free(A->h_tex); A->h_tex = 0; }
        A->state = 0;
    }

    Obj mgr = invoke(M.uvdm_instance, NULL, NULL);
    if (!alive(mgr)) return 0;
    Obj key_str = I.string_new(W_SPEC[idx].item_key);
    if (!key_str) return 0;
    void *a_key[1] = { key_str };
    Obj src_spr = invoke(M.uvdm_get_weapon, mgr, a_key);
    if (!alive(src_spr)) {
        H->log(ME, "mana-weapons: GetWeaponSprite(%s) returned null", W_SPEC[idx].item_key);
        return 0;
    }

    Obj src_tex = invoke(M.spr_get_tex, src_spr, NULL);
    Obj r_box   = invoke(M.spr_get_rect, src_spr, NULL);
    Obj p_box   = invoke(M.spr_get_pivot, src_spr, NULL);
    Obj ppu_box = invoke(M.spr_get_ppu, src_spr, NULL);
    if (!alive(src_tex) || !r_box || !p_box || !ppu_box) return 0;

    Rect sr = *(Rect *)I.object_unbox(r_box);
    V2 piv  = *(V2 *)I.object_unbox(p_box);
    float ppu = *(float *)I.object_unbox(ppu_box);
    if (ppu <= 0.0f) ppu = UNIT_PPU;

    int rx = (int)floorf(sr.x + 0.5f);
    int ry = (int)floorf(sr.y + 0.5f);
    int rw = (int)floorf(sr.w + 0.5f);
    int rh = (int)floorf(sr.h + 0.5f);
    if (rw <= 0 || rh <= 0 || rw > 128 || rh > 128) {
        H->log(ME, "mana-weapons: unexpected sprite size %dx%d for %s", rw, rh, W_SPEC[idx].item_key);
        A->state = -1;
        return 0;
    }

    Obj tw_box = invoke(M.tex_w, src_tex, NULL);
    Obj th_box = invoke(M.tex_h, src_tex, NULL);
    int32_t tex_w = tw_box ? *(int32_t *)I.object_unbox(tw_box) : 0;
    int32_t tex_h = th_box ? *(int32_t *)I.object_unbox(th_box) : 0;
    if (rx < 0 || ry < 0 || rx + rw > tex_w || ry + rh > tex_h) {
        H->log(ME, "mana-weapons: rect (%d,%d,%d,%d) out of tex (%dx%d) for %s",
               rx, ry, rw, rh, tex_w, tex_h, W_SPEC[idx].item_key);
        A->state = -1;
        return 0;
    }

    /* Check readability (UnitVisual.CopySprite uses GetPixel, so weapon textures are readable;
       keep a RenderTexture.Blit + ReadPixels fallback just in case a build packs one non-readable). */
    Obj rd_box = invoke(M.tex_readable, src_tex, NULL);
    uint8_t is_readable = rd_box ? *(uint8_t *)I.object_unbox(rd_box) : 0;
    Obj read_tex = src_tex;
    Obj temp_tex = NULL;
    int read_x = rx, read_y = ry;

    if (!is_readable && K.rt && K.graphics && M.rt_get_temp && M.rt_rel_temp
        && M.rt_get_active && M.rt_set_active && M.gfx_blit && M.tex2d_readpx) {
        int32_t depth = 0;
        void *a_rt[3] = { &tex_w, &tex_h, &depth };
        Obj rt = invoke(M.rt_get_temp, NULL, a_rt);
        if (alive(rt)) {
            void *a_bl[2] = { src_tex, rt };
            invoke(M.gfx_blit, NULL, a_bl);
            Obj prev_rt = invoke(M.rt_get_active, NULL, NULL);
            void *a_sa[1] = { rt };
            invoke(M.rt_set_active, NULL, a_sa);
            temp_tex = I.object_new(K.tex2d);
            if (temp_tex) {
                int32_t wi = rw, hi = rh, fmt = E.rgba32;
                uint8_t mip = 0;
                void *a_ct[4] = { &wi, &hi, &fmt, &mip };
                invoke(M.tex2d_ctor, temp_tex, a_ct);
                if (alive(temp_tex)) {
                    Rect rrc = { (float)rx, (float)(tex_h - ry - rh), (float)rw, (float)rh };
                    int32_t dx = 0, dy = 0;
                    void *a_rp[3] = { &rrc, &dx, &dy };
                    invoke(M.tex2d_readpx, temp_tex, a_rp);
                    read_tex = temp_tex;
                    read_x = 0; read_y = 0;
                }
            }
            void *a_pr[1] = { prev_rt };
            invoke(M.rt_set_active, NULL, a_pr);
            void *a_rel[1] = { rt };
            invoke(M.rt_rel_temp, NULL, a_rel);
        }
    }

    int32_t gx = read_x, gy = read_y, gw = rw, gh = rh;
    void *a_gp[4] = { &gx, &gy, &gw, &gh };
    Obj col_arr = invoke(M.tex2d_getpx, read_tex, a_gp);
    if (alive(temp_tex)) obj_destroy(temp_tex);
    if (!col_arr || arr_len(col_arr) < (uintptr_t)(rw * rh)) {
        H->log(ME, "mana-weapons: GetPixels failed for %s (readable=%u)", W_SPEC[idx].item_key, is_readable);
        return 0;
    }

    /* Pass 1: find darkest outline luminance & interior luminance range strictly above outline */
    const float *src_c = (const float *)((const char *)col_arr + AHDR);
    int npix = rw * rh;
    int min_l = 255, max_l = 0, n_op = 0;
    for (int i = 0; i < npix; i++) {
        float af = src_c[i * 4 + 3];
        if (af < 0.5f) continue;
        int rr = (int)(src_c[i * 4 + 0] * 255.0f + 0.5f);
        int gg = (int)(src_c[i * 4 + 1] * 255.0f + 0.5f);
        int bb = (int)(src_c[i * 4 + 2] * 255.0f + 0.5f);
        if (rr < 0) rr = 0; else if (rr > 255) rr = 255;
        if (gg < 0) gg = 0; else if (gg > 255) gg = 255;
        if (bb < 0) bb = 0; else if (bb > 255) bb = 255;
        int lum = (77 * rr + 150 * gg + 29 * bb) >> 8;
        if (lum < min_l) min_l = lum;
        if (lum > max_l) max_l = lum;
        n_op++;
    }
    if (n_op == 0) {
        H->log(ME, "mana-weapons: 0 opaque pixels in %s", W_SPEC[idx].item_key);
        A->state = -1;
        return 0;
    }
    int int_min = 255, int_max = 0;
    for (int i = 0; i < npix; i++) {
        if (src_c[i * 4 + 3] < 0.5f) continue;
        int rr = (int)(src_c[i * 4 + 0] * 255.0f + 0.5f);
        int gg = (int)(src_c[i * 4 + 1] * 255.0f + 0.5f);
        int bb = (int)(src_c[i * 4 + 2] * 255.0f + 0.5f);
        if (rr < 0) rr = 0; else if (rr > 255) rr = 255;
        if (gg < 0) gg = 0; else if (gg > 255) gg = 255;
        if (bb < 0) bb = 0; else if (bb > 255) bb = 255;
        int lum = (77 * rr + 150 * gg + 29 * bb) >> 8;
        if (lum > min_l + 4) {
            if (lum < int_min) int_min = lum;
            if (lum > int_max) int_max = lum;
        }
    }
    if (int_min > int_max) { int_min = min_l; int_max = max_l; }
    int span = int_max - int_min;
    if (span < 24) span = 24;

    /* Create managed Color32[] for new readable Texture2D + compact CPU opaque pixel table */
    Obj dst_arr = I.array_new(K.color32, (uintptr_t)npix);
    if (!dst_arr) return 0;
    uint8_t *dst = (uint8_t *)dst_arr + AHDR;

    free(A->op_xy); free(A->op_rgba); free(A->op_seed);
    A->op_xy   = (uint16_t *)malloc((size_t)n_op * sizeof(uint16_t));
    A->op_rgba = (uint32_t *)malloc((size_t)n_op * sizeof(uint32_t));
    A->op_seed = (uint32_t *)malloc((size_t)n_op * sizeof(uint32_t));
    if (!A->op_xy || !A->op_rgba || !A->op_seed) return 0;

    int oi = 0;
    float sum_x = 0.0f, sum_y = 0.0f;
    uint32_t pseed = 0x13579BDFu ^ ((uint32_t)idx * 2654435761u);
    for (int y = 0; y < rh; y++) {
        for (int x = 0; x < rw; x++) {
            int i = y * rw + x;
            float af = src_c[i * 4 + 3];
            if (af < 0.5f) {
                dst[i * 4 + 0] = 0; dst[i * 4 + 1] = 0; dst[i * 4 + 2] = 0; dst[i * 4 + 3] = 0;
                continue;
            }
            int rr = (int)(src_c[i * 4 + 0] * 255.0f + 0.5f);
            int gg = (int)(src_c[i * 4 + 1] * 255.0f + 0.5f);
            int bb = (int)(src_c[i * 4 + 2] * 255.0f + 0.5f);
            if (rr < 0) rr = 0; else if (rr > 255) rr = 255;
            if (gg < 0) gg = 0; else if (gg > 255) gg = 255;
            if (bb < 0) bb = 0; else if (bb > 255) bb = 255;
            int lum = (77 * rr + 150 * gg + 29 * bb) >> 8;
            uint8_t mr, mg, mb;
            if (lum <= min_l + 4) {
                /* Crisp 1px pixel-art border outline -> dark Mana Stone navy (#1d2b44) */
                mr = MANA_RAMP[0][0]; mg = MANA_RAMP[0][1]; mb = MANA_RAMP[0][2];
            } else {
                /* Perceptual lift over interior range -> vibrant Mana Stone stops 2..5 (#206990..#b6fbff) */
                float t = (float)(lum - int_min) / (float)span;
                if (t < 0.0f) t = 0.0f;
                if (t > 1.0f) t = 1.0f;
                float u = 0.35f * t + 0.65f * sqrtf(t);
                mana_ramp_sample(0.40f + 0.60f * u, &mr, &mg, &mb);
            }
            dst[i * 4 + 0] = mr;
            dst[i * 4 + 1] = mg;
            dst[i * 4 + 2] = mb;
            dst[i * 4 + 3] = 255;

            if (oi < n_op) {
                A->op_xy[oi]   = (uint16_t)((x & 0xFF) | ((y & 0xFF) << 8));
                A->op_rgba[oi] = (uint32_t)mr | ((uint32_t)mg << 8) | ((uint32_t)mb << 16) | (255u << 24);
                A->op_seed[oi] = rng_next(&pseed);
                oi++;
                sum_x += (float)x;
                sum_y += (float)y;
            }
        }
    }

    Obj new_tex = I.object_new(K.tex2d);
    if (!new_tex) return 0;
    int32_t wi = rw, hi = rh, fmt = E.rgba32;
    uint8_t mip = 0;
    void *a_ct[4] = { &wi, &hi, &fmt, &mip };
    invoke(M.tex2d_ctor, new_tex, a_ct);
    if (!alive(new_tex)) return 0;

    void *a_sp[1] = { dst_arr };
    invoke(M.tex2d_setpx32, new_tex, a_sp);
    int32_t flt = E.point, wrp = E.clamp;
    void *a_fl[1] = { &flt };
    void *a_wr[1] = { &wrp };
    invoke(M.tex_filter, new_tex, a_fl);
    invoke(M.tex_wrap, new_tex, a_wr);
    /* Apply(updateMipmaps=false, makeNoLongerReadable=false): MUST stay readable for UnitVisual.CopySprite! */
    uint8_t u_mip = 0, no_read = 0;
    void *a_ap[2] = { &u_mip, &no_read };
    invoke(M.tex2d_apply2, new_tex, a_ap);

    Rect new_rc = { 0.0f, 0.0f, (float)rw, (float)rh };
    V2 norm_piv = { piv.x / (float)rw, piv.y / (float)rh };
    void *a_cr[4] = { new_tex, &new_rc, &norm_piv, &ppu };
    Obj new_spr = invoke(M.spr_create, NULL, a_cr);
    if (!alive(new_spr)) {
        obj_destroy(new_tex);
        return 0;
    }

    obj_set_hide(new_tex, E.keep);
    obj_set_hide(new_spr, E.keep);
    char sname[64];
    snprintf(sname, sizeof sname, "MW_%s", W_SPEC[idx].short_label);
    obj_set_name(new_spr, sname);

    A->w = rw; A->h = rh;
    A->pivot_x = piv.x; A->pivot_y = piv.y;
    A->ppu = ppu;
    A->n_opaque = oi;
    A->cx = oi > 0 ? sum_x / (float)oi : (float)rw * 0.5f;
    A->cy = oi > 0 ? sum_y / (float)oi : (float)rh * 0.5f;
    float mr2 = 1.0f;
    for (int k = 0; k < oi; k++) {
        float dx = (float)(A->op_xy[k] & 0xFF) - A->cx;
        float dy = (float)(A->op_xy[k] >> 8) - A->cy;
        float d2 = dx * dx + dy * dy;
        if (d2 > mr2) mr2 = d2;
    }
    A->max_r = sqrtf(mr2);
    A->h_tex = I.gch_new(new_tex, 0);
    A->h_spr = I.gch_new(new_spr, 0);
    A->state = 1;
    return 1;
}

static Obj get_mana_sprite(int idx) {
    if (idx < 0 || idx >= MW_COUNT) return NULL;
    if (!build_mana_weapon_asset(idx)) return NULL;
    Obj s = g_assets[idx].h_spr ? I.gch_target(g_assets[idx].h_spr) : NULL;
    return alive(s) ? s : NULL;
}

static void prewarm_assets_if_needed(double now) {
    if (g_prewarm_done) return;
    if (now < g_prewarm_next_try) return;
    Obj mgr = invoke(M.uvdm_instance, NULL, NULL);
    if (!alive(mgr)) {
        g_prewarm_next_try = now + 1.0;
        if (++g_prewarm_tries >= 15) g_prewarm_done = 1;
        return;
    }
    int ok = 0;
    for (int i = 0; i < MW_COUNT; i++) {
        if (build_mana_weapon_asset(i)) ok++;
    }
    g_prewarm_done = 1;
    H->log(ME, "mana-weapons: cached %d/%d Mana Stone weapon sprites (2H: GS=%d Spear=%d Bow=%d Staves=%d/%d/%d)",
           ok, MW_COUNT, W_SPEC[MW_GREATSWORD].is_2h, W_SPEC[MW_SPEAR].is_2h, W_SPEC[MW_BOW].is_2h,
           W_SPEC[MW_FIRESTAFF].is_2h, W_SPEC[MW_WATERSTAFF].is_2h, W_SPEC[MW_NATURESTAFF].is_2h);
}

/* ---- Particle Overlay management ---- */
static void fx_destroy_resources(OverlayFx *fx) {
    if (fx->h_go) {
        Obj go = I.gch_target(fx->h_go);
        if (alive(go)) obj_destroy(go);
        I.gch_free(fx->h_go);
        fx->h_go = 0;
    }
    if (fx->h_tr) { I.gch_free(fx->h_tr); fx->h_tr = 0; }
    if (fx->h_sr) { I.gch_free(fx->h_sr); fx->h_sr = 0; }
    if (fx->h_spr) {
        Obj spr = I.gch_target(fx->h_spr);
        if (alive(spr)) obj_destroy(spr);
        I.gch_free(fx->h_spr);
        fx->h_spr = 0;
    }
    if (fx->h_tex) {
        Obj tex = I.gch_target(fx->h_tex);
        if (alive(tex)) obj_destroy(tex);
        I.gch_free(fx->h_tex);
        fx->h_tex = 0;
    }
    if (fx->h_px_arr) { I.gch_free(fx->h_px_arr); fx->h_px_arr = 0; }
    fx->active = 0;
    fx->needs_start = 0;
    fx->mode = FX_NONE;
    fx->cw = fx->ch = 0;
}

static void fx_hide(OverlayFx *fx) {
    fx->active = 0;
    fx->needs_start = 0;
    fx->mode = FX_NONE;
    if (fx->h_go) {
        Obj go = I.gch_target(fx->h_go);
        if (alive(go)) go_set_active(go, 0);
    }
}

static int fx_ensure_objects(OverlayFx *fx, Obj main_sr, int cw, int ch, float ppu) {
    Obj main_tr = comp_tr(main_sr);
    Obj main_go = comp_go(main_sr);
    if (!alive(main_tr) || !alive(main_go)) return 0;

    Obj go = fx->h_go ? I.gch_target(fx->h_go) : NULL;
    Obj sr = fx->h_sr ? I.gch_target(fx->h_sr) : NULL;
    Obj tr = fx->h_tr ? I.gch_target(fx->h_tr) : NULL;
    int sr_recreated = 0;

    if (!alive(go) || !alive(sr) || !alive(tr)) {
        if (fx->h_go) { I.gch_free(fx->h_go); fx->h_go = 0; }
        if (fx->h_tr) { I.gch_free(fx->h_tr); fx->h_tr = 0; }
        if (fx->h_sr) { I.gch_free(fx->h_sr); fx->h_sr = 0; }

        go = I.object_new(K.go);
        if (!go) return 0;
        Obj nm = I.string_new(fx->is_secondary ? "MW_FxSec" : "MW_FxPrim");
        if (!nm) return 0;
        void *a_ct[1] = { nm };
        invoke(M.go_ctor_str, go, a_ct);
        if (!alive(go)) return 0;

        tr = go_tr(go);
        Obj sr_ty = type_of(K.sr);
        void *a_ac[1] = { sr_ty };
        sr = invoke(M.go_add_comp, go, a_ac);
        if (!alive(tr) || !alive(sr)) {
            obj_destroy(go);
            return 0;
        }
        tr_set_parent(tr, main_tr, 0);
        fx->h_go = I.gch_weak(go, 0);
        fx->h_tr = I.gch_weak(tr, 0);
        fx->h_sr = I.gch_weak(sr, 0);
        sr_recreated = 1;
    }

    /* Ensure dynamic Texture2D + Sprite + reusable Color32[] match canvas dimensions */
    Obj tex = fx->h_tex ? I.gch_target(fx->h_tex) : NULL;
    Obj spr = fx->h_spr ? I.gch_target(fx->h_spr) : NULL;
    Obj arr = fx->h_px_arr ? I.gch_target(fx->h_px_arr) : NULL;

    if (!alive(tex) || !alive(spr) || !arr || fx->cw != cw || fx->ch != ch) {
        if (fx->h_spr) { if (alive(spr)) obj_destroy(spr); I.gch_free(fx->h_spr); fx->h_spr = 0; }
        if (fx->h_tex) { if (alive(tex)) obj_destroy(tex); I.gch_free(fx->h_tex); fx->h_tex = 0; }
        if (fx->h_px_arr) { I.gch_free(fx->h_px_arr); fx->h_px_arr = 0; }

        tex = I.object_new(K.tex2d);
        if (!tex) return 0;
        int32_t wi = cw, hi = ch, fmt = E.rgba32;
        uint8_t mip = 0;
        void *a_t[4] = { &wi, &hi, &fmt, &mip };
        invoke(M.tex2d_ctor, tex, a_t);
        if (!alive(tex)) return 0;

        int32_t flt = E.point, wrp = E.clamp;
        void *a_fl[1] = { &flt };
        void *a_wr[1] = { &wrp };
        invoke(M.tex_filter, tex, a_fl);
        invoke(M.tex_wrap, tex, a_wr);

        arr = I.array_new(K.color32, (uintptr_t)(cw * ch));
        if (!arr) { obj_destroy(tex); return 0; }
        memset((uint8_t *)arr + AHDR, 0, (size_t)(cw * ch * 4));
        void *a_sp[1] = { arr };
        invoke(M.tex2d_setpx32, tex, a_sp);
        uint8_t u_mip = 0, no_read = 0;
        void *a_ap[2] = { &u_mip, &no_read };
        invoke(M.tex2d_apply2, tex, a_ap);

        /* Pivot at pixel (FX_PAD_X, FX_PAD_BOT) = weapon pixel (0, 0) for exact 16-PPU alignment */
        Rect rc = { 0.0f, 0.0f, (float)cw, (float)ch };
        V2 pv = { (float)FX_PAD_X / (float)cw, (float)FX_PAD_BOT / (float)ch };
        float use_ppu = ppu > 0.0f ? ppu : UNIT_PPU;
        void *a_cr[4] = { tex, &rc, &pv, &use_ppu };
        spr = invoke(M.spr_create, NULL, a_cr);
        if (!alive(spr)) { obj_destroy(tex); return 0; }

        fx->h_tex    = I.gch_new(tex, 0);
        fx->h_spr    = I.gch_new(spr, 0);
        fx->h_px_arr = I.gch_new(arr, 0);
        fx->cw = cw; fx->ch = ch;
        sr_recreated = 1;
    }

    if (sr_recreated && alive(spr)) {
        sr_set_sprite(sr, spr);
    }

    go_set_layer(go, go_get_layer(main_go));
    return 1;
}

static void fx_sync_transform_and_sorting(OverlayFx *fx, Obj uv, Obj main_sr, const ManaWeaponAsset *A) {
    Obj tr = fx->h_tr ? I.gch_target(fx->h_tr) : NULL;
    Obj sr = fx->h_sr ? I.gch_target(fx->h_sr) : NULL;
    if (!alive(tr) || !alive(sr) || !alive(main_sr)) return;

    /* Sync sortingLayerID, sortingOrder (+1 appear burst, +2 dissolve bubbles for both hands), and fog-of-war visibility */
    int32_t layer_id = rend_get_sorting_layer(main_sr);
    int32_t order    = rend_get_sorting_order(main_sr);
    int32_t order_off = (fx->mode == FX_DISS) ? 2 : 1;
    rend_set_sorting_layer(sr, layer_id);
    rend_set_sorting_order(sr, order + order_off);
    uint8_t vis = rend_get_enabled(main_sr);
    if (vis && M.sr_get_color) {
        Obj cbox = invoke(M.sr_get_color, main_sr, NULL);
        if (cbox) {
            Color mc = *(Color *)I.object_unbox(cbox);
            if (mc.a < 0.05f) vis = 0;
        }
    }
    rend_set_enabled(sr, vis);

    /* Compute exact 16-PPU local offset matching UnitVisual.GetOffset + Sprite.get_pivot.
       Use main_tr.InverseTransformPoint(rpos) so Y=180 deg left-facing rotation stays exact even if hand X shifts. */
    Obj main_spr = sr_get_sprite(main_sr);
    if (!alive(main_spr)) main_spr = AT(uv, O.uv_gen_main_spr, Obj);
    Obj part_sr  = parts_dict_get(uv, fx->is_secondary ? E.bp_sec : E.bp_prim);
    Obj main_tr  = comp_tr(main_sr);
    Obj part_tr  = comp_tr(part_sr);
    if (!alive(main_spr) || !alive(main_tr) || !alive(part_tr)) return;

    Obj mp_box = invoke(M.spr_get_pivot, main_spr, NULL);
    if (!mp_box) return;
    V2 main_piv = *(V2 *)I.object_unbox(mp_box);
    V3 rpos     = tr_get_position(part_tr);
    V3 rel;
    if (M.tr_inv_pt) {
        rel = tr_inv_transform_point(main_tr, rpos);
    } else {
        V3 origin = tr_get_position(main_tr);
        rel.x = rpos.x - origin.x;
        rel.y = rpos.y - origin.y;
        rel.z = 0.0f;
    }
    V2 min_off  = AT(uv, O.uv_min_off, V2);

    float dx = rel.x - (A->pivot_x / UNIT_PPU) - min_off.x;
    float dy = rel.y - (A->pivot_y / UNIT_PPU) - min_off.y;
    int off_x = (int)floorf(dx * UNIT_PPU + 0.5f);
    int off_y = (int)floorf(dy * UNIT_PPU + 0.5f);

    V3 lpos = { ((float)off_x - main_piv.x) / UNIT_PPU, ((float)off_y - main_piv.y) / UNIT_PPU, 0.0f };
    Quat id_rot = { 0.0f, 0.0f, 0.0f, 1.0f };
    V3 one_sc   = { 1.0f, 1.0f, 1.0f };
    tr_set_local_pos(tr, lpos);
    tr_set_local_rot(tr, id_rot);
    tr_set_local_scale(tr, one_sc);
}

/* Pure-polynomial sine/cosine approximations (zero libm/UCRT math dependency, identical Mac & Win) */
static float fast_sin(float x) {
    const float TWO_PI = 6.2831853f;
    const float PI = 3.14159265f;
    const float INV_TWO_PI = 0.15915494f;
    x -= floorf((x + PI) * INV_TWO_PI) * TWO_PI;   /* wrap to [-PI, PI] */
    float y = 1.27323954f * x - 0.405284735f * x * fabsf(x);
    return 0.225f * (y * fabsf(y) - y) + y;
}

static float fast_cos(float x) {
    return fast_sin(x + 1.5707963f);
}

/* Porter-Duff src-over blend so translucent bursts and bubbles composite cleanly */
static inline void plot_blend(uint8_t *buf, int cw, int ch, int x, int y,
                              uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (x < 0 || x >= cw || y < 0 || y >= ch || a == 0) return;
    uint8_t *p = buf + ((y * cw + x) << 2);
    uint8_t da = p[3];
    if (da == 0 || a == 255) {
        p[0] = r; p[1] = g; p[2] = b; p[3] = a;
        return;
    }
    int inv_a = 255 - (int)a;
    int out_a = (int)a + ((int)da * inv_a + 127) / 255;
    if (out_a <= 0) return;
    int nr = ((int)r * (int)a * 255 + (int)p[0] * (int)da * inv_a + (out_a * 127)) / (out_a * 255);
    int ng = ((int)g * (int)a * 255 + (int)p[1] * (int)da * inv_a + (out_a * 127)) / (out_a * 255);
    int nb = ((int)b * (int)a * 255 + (int)p[2] * (int)da * inv_a + (out_a * 127)) / (out_a * 255);
    p[0] = (uint8_t)(nr > 255 ? 255 : nr);
    p[1] = (uint8_t)(ng > 255 ? 255 : ng);
    p[2] = (uint8_t)(nb > 255 ? 255 : nb);
    p[3] = (uint8_t)(out_a > 255 ? 255 : out_a);
}

static void draw_mana_bubble(uint8_t *buf, int cw, int ch, int bx, int by, int sz, float amul) {
    if (amul <= 0.02f) return;
    if (amul > 1.0f) amul = 1.0f;
    if (sz >= 2) {
        /* 3x3 hollow rounded pixel-art Mana bubble (top-left #b6fbff glint, #66d3e6/#398ab7 rim, #206990 center) */
        static const struct { int8_t dx, dy; uint8_t r, g, b, a; } B3[9] = {
            { -1,  1, 0xb6, 0xfb, 0xff, 245 }, {  0,  1, 0x66, 0xd3, 0xe6, 235 }, {  1,  1, 0x39, 0x8a, 0xb7, 155 },
            { -1,  0, 0x66, 0xd3, 0xe6, 230 }, {  0,  0, 0x20, 0x69, 0x90, 105 }, {  1,  0, 0x39, 0x8a, 0xb7, 220 },
            { -1, -1, 0x39, 0x8a, 0xb7, 155 }, {  0, -1, 0x39, 0x8a, 0xb7, 215 }, {  1, -1, 0x20, 0x69, 0x90, 130 },
        };
        for (int k = 0; k < 9; k++) {
            uint8_t a = (uint8_t)((float)B3[k].a * amul + 0.5f);
            plot_blend(buf, cw, ch, bx + B3[k].dx, by + B3[k].dy, B3[k].r, B3[k].g, B3[k].b, a);
        }
    } else if (sz == 1) {
        /* 2x2 small Mana bubble with crisp #b6fbff specular highlight */
        static const struct { int8_t dx, dy; uint8_t r, g, b, a; } B2[4] = {
            { 0, 1, 0xb6, 0xfb, 0xff, 250 }, { 1, 1, 0x66, 0xd3, 0xe6, 225 },
            { 0, 0, 0x66, 0xd3, 0xe6, 210 }, { 1, 0, 0x39, 0x8a, 0xb7, 190 },
        };
        for (int k = 0; k < 4; k++) {
            uint8_t a = (uint8_t)((float)B2[k].a * amul + 0.5f);
            plot_blend(buf, cw, ch, bx + B2[k].dx, by + B2[k].dy, B2[k].r, B2[k].g, B2[k].b, a);
        }
    } else {
        /* 1x1 luminous micro-mote */
        uint8_t a = (uint8_t)(245.0f * amul + 0.5f);
        plot_blend(buf, cw, ch, bx, by, 0xb6, 0xfb, 0xff, a);
    }
}

static void fx_init_bubbles(OverlayFx *fx, const ManaWeaponAsset *A) {
    fx->bubbles_init = 1;
    fx->n_bubbles = 0;
    if (!A || A->n_opaque <= 0 || !A->op_xy) return;

    int nb = 8 + A->n_opaque / 10;
    if (nb < 10) nb = 10;
    if (nb > MAX_BUBBLES) nb = MAX_BUBBLES;

    uint32_t s = fx->seed ^ 0xA53C9E21u;
    for (int i = 0; i < nb; i++) {
        /* Stratified spawn picks across occupied weapon pixels so bubbles stream evenly across the whole weapon */
        int lo = (i * A->n_opaque) / nb;
        int hi = ((i + 1) * A->n_opaque) / nb;
        if (hi <= lo) hi = lo + 1;
        int pick = lo + (int)(rng_next(&s) % (uint32_t)(hi - lo));
        if (pick >= A->n_opaque) pick = A->n_opaque - 1;

        ManaBubble *b = &fx->bubbles[i];
        b->x0 = (float)(A->op_xy[pick] & 0xFF);
        b->y0 = (float)(A->op_xy[pick] >> 8);
        b->delay = 0.02f + rng_f01(&s) * 0.22f;
        float rem_life = (float)fx->dur - b->delay;
        float want_life = 0.36f + rng_f01(&s) * 0.16f;
        b->life = want_life < rem_life ? want_life : rem_life;
        if (b->life < 0.18f) b->life = 0.18f;
        b->rise_spd = 28.0f + rng_f01(&s) * 20.0f;    /* buoyant gentle upward float (never falls) */
        b->sway_amp = 1.0f + rng_f01(&s) * 1.6f;
        b->sway_freq = 6.5f + rng_f01(&s) * 4.5f;
        b->sway_phase = rng_f01(&s) * 6.2831853f;
        float rv = rng_f01(&s);
        b->size_cls = rv < 0.48f ? 2 : (rv < 0.82f ? 1 : 0);
    }
    fx->n_bubbles = nb;
}

static void fx_render_frame(OverlayFx *fx, double now) {
    if (!fx->active || fx->weapon_idx < 0 || fx->weapon_idx >= MW_COUNT) return;
    const ManaWeaponAsset *A = &g_assets[fx->weapon_idx];
    if (A->state != 1 || !A->op_xy) return;

    Obj tex = fx->h_tex ? I.gch_target(fx->h_tex) : NULL;
    Obj arr = fx->h_px_arr ? I.gch_target(fx->h_px_arr) : NULL;
    if (!alive(tex) || !arr) return;

    int cw = fx->cw, ch = fx->ch;
    uint8_t *buf = (uint8_t *)arr + AHDR;
    memset(buf, 0, (size_t)(cw * ch * 4));

    float el = (float)(now - fx->t0);
    if (el < 0.0f) el = 0.0f;

    if (fx->mode == FX_MAT) {
        /* Materialize-in (0.38s): bold pure Mana Stone blue energy burst (ZERO green).
           Instant #b6fbff/#66d3e6 diamond core + 8-point arcane star flare, organic Chebyshev-rippled
           crescent shockwave breaking into wispy arcs, 8 outward-flinging radial Mana comet sparks,
           and center-outward weapon ignition seamlessly handing off into baked UnitVisual at 0.14s. */
        float ccx = (float)FX_PAD_X + A->cx;
        float ccy = (float)FX_PAD_BOT + A->cy;
        float safe_l = ccx - 2.5f;
        float safe_r = (float)(cw - 1) - ccx - 2.5f;
        float safe_b = ccy - 2.5f;
        float safe_t = (float)(ch - 1) - ccy - 2.5f;
        float safe_lim = safe_l < safe_r ? safe_l : safe_r;
        if (safe_b < safe_lim) safe_lim = safe_b;
        if (safe_t < safe_lim) safe_lim = safe_t;

        float burst_max = A->max_r * 0.72f + 5.0f;
        if (burst_max < 9.5f) burst_max = 9.5f;
        if (burst_max > 14.5f) burst_max = 14.5f;
        if (burst_max > safe_lim) burst_max = safe_lim;

        uint32_t bs = fx->seed ^ 0x6D2B79F5u;
        float seed_ang = rng_f01(&bs) * 6.2831853f;
        float ca = fast_cos(seed_ang);
        float sa = fast_sin(seed_ang);

        /* Layer 1 (0.03 .. 0.15s): center-outward weapon flash handing off cleanly over 0.10s PaintAll bake */
        if (el >= 0.03f && el <= 0.15f) {
            float wf = (el - 0.03f) / 0.07f;
            if (wf > 1.0f) wf = 1.0f;
            float fade = 1.0f;
            if (el > (float)MAT_LOCK_DUR) {
                fade = 1.0f - (el - (float)MAT_LOCK_DUR) / 0.05f;
                if (fade < 0.0f) fade = 0.0f;
            }
            float rev_rad = wf * (A->max_r + 3.0f);
            float flash_amt = (1.0f - wf) * 0.88f + 0.16f;
            if (flash_amt > 1.0f) flash_amt = 1.0f;
            for (int i = 0; i < A->n_opaque; i++) {
                int px = A->op_xy[i] & 0xFF;
                int py = A->op_xy[i] >> 8;
                float dx = (float)px - A->cx;
                float dy = (float)py - A->cy;
                float d = sqrtf(dx * dx + dy * dy);
                if (d <= rev_rad) {
                    uint32_t col = A->op_rgba[i];
                    uint8_t mr = (uint8_t)(col & 0xFFu);
                    uint8_t mg = (uint8_t)((col >> 8) & 0xFFu);
                    uint8_t mb = (uint8_t)((col >> 16) & 0xFFu);
                    float edge = 1.0f - (rev_rad - d) / 3.5f;
                    if (edge < 0.0f) edge = 0.0f;
                    float f = flash_amt + edge * 0.55f;
                    if (f > 1.0f) f = 1.0f;
                    uint8_t rr = (uint8_t)(mr + (0xb6 - mr) * f);
                    uint8_t gg = (uint8_t)(mg + (0xfb - mg) * f);
                    uint8_t bb = (uint8_t)(mb + (0xff - mb) * f);
                    uint8_t aa = (uint8_t)(255.0f * fade + 0.5f);
                    plot_blend(buf, cw, ch, FX_PAD_X + px, FX_PAD_BOT + py, rr, gg, bb, aa);
                }
            }
        }

        /* Layers 2 & 3: organic Chebyshev-rippled crescent shockwave (0.01..0.34s) + 8-point arcane star flare (0.00..0.22s) */
        int ring_on = (el >= 0.01f && el <= 0.34f);
        int core_on = (el <= 0.22f);
        float rt = 0.0f, r_base = 0.0f, ring_half = 0.0f, ring_alpha = 0.0f, gap_thresh = 0.0f;
        if (ring_on) {
            rt = (el - 0.01f) / 0.33f;
            float inv_rt = 1.0f - rt;
            float ease = 1.0f - inv_rt * inv_rt * inv_rt;
            r_base = 2.0f + ease * (burst_max - 2.0f);
            ring_half = inv_rt * 1.95f + 0.72f;
            float rf = rt < 0.10f ? (0.45f + 0.55f * (rt / 0.10f)) : (1.0f - (rt - 0.10f) / 0.90f);
            ring_alpha = rf * (0.35f + 0.65f * rf);
            gap_thresh = rt > 0.32f ? ((rt - 0.32f) / 0.68f) * 0.72f : 0.0f;
        }
        float cf = 0.0f, core_i = 0.0f, star_arm = 0.0f, core_rad = 0.0f;
        if (core_on) {
            cf = el < 0.04f ? (0.82f + 0.18f * (el / 0.04f)) : (1.0f - (el - 0.04f) / 0.18f);
            core_i = el < 0.04f ? cf : (cf * cf);
            float sf = el < 0.06f ? (el / 0.06f) : (1.0f - (el - 0.06f) / 0.16f);
            if (sf < 0.0f) sf = 0.0f;
            star_arm = 4.2f + sf * 4.8f;
            core_rad = 3.0f + cf * 2.4f;
        }

        if (ring_on || core_on) {
            float r_need = ring_on ? (r_base + ring_half + 2.5f) : 0.0f;
            float s_need = core_on ? (star_arm + 1.5f) : 0.0f;
            int scan_r = (int)ceilf(r_need > s_need ? r_need : s_need);
            int x0 = (int)floorf(ccx) - scan_r; if (x0 < 0) x0 = 0;
            int x1 = (int)ceilf(ccx) + scan_r;  if (x1 >= cw) x1 = cw - 1;
            int y0 = (int)floorf(ccy) - scan_r; if (y0 < 0) y0 = 0;
            int y1 = (int)ceilf(ccy) + scan_r;  if (y1 >= ch) y1 = ch - 1;

            for (int y = y0; y <= y1; y++) {
                float dy = (float)y - ccy;
                float ay = fabsf(dy);
                for (int x = x0; x <= x1; x++) {
                    float dx = (float)x - ccx;
                    float ax = fabsf(dx);
                    float d2 = dx * dx + dy * dy;

                    if (ring_on && d2 > 0.25f) {
                        float d = sqrtf(d2);
                        if (fabsf(d - r_base) <= ring_half + 2.2f) {
                            float inv_d = 1.0f / d;
                            float ux0 = dx * inv_d, uy0 = dy * inv_d;
                            float c1 = ux0 * ca - uy0 * sa;
                            float s1 = ux0 * sa + uy0 * ca;
                            float c2 = 2.0f * c1 * c1 - 1.0f;
                            float s2 = 2.0f * s1 * c1;
                            float c3 = 2.0f * c1 * c2 - c1;
                            float s3 = 2.0f * c1 * s2 - s1;
                            float c4 = 2.0f * c2 * c2 - 1.0f;

                            float r_loc = r_base + (0.65f * s2 + 0.50f * c3 + 0.32f * s3) * (0.45f + 0.55f * rt);
                            float arc_mod = 0.55f + 0.30f * c2 + 0.25f * s3 + 0.22f * c4;
                            float arc_vis = (arc_mod - gap_thresh) / (1.0f - gap_thresh * 0.5f);
                            float w_loc = ring_half * (0.55f + 0.55f * (arc_mod > 0.0f ? arc_mod : 0.0f));
                            float dr = fabsf(d - r_loc);
                            if (arc_vis > 0.05f && dr < w_loc) {
                                float av = arc_vis > 1.0f ? 1.0f : arc_vis;
                                float rv = (1.0f - dr / w_loc) * av * ring_alpha;
                                if (rv > 0.03f) {
                                    uint8_t rr, gg, bb;
                                    if (rv > 0.66f)      { rr = 0xb6; gg = 0xfb; bb = 0xff; }
                                    else if (rv > 0.36f) { rr = 0x66; gg = 0xd3; bb = 0xe6; }
                                    else if (rv > 0.15f) { rr = 0x39; gg = 0x8a; bb = 0xb7; }
                                    else                 { rr = 0x20; gg = 0x69; bb = 0x90; }
                                    float af = rv * 255.0f;
                                    uint8_t ra = af > 255.0f ? 255 : (uint8_t)(af + 0.5f);
                                    plot_blend(buf, cw, ch, x, y, rr, gg, bb, ra);
                                }
                            }
                        }
                    }

                    if (core_on) {
                        float cv = 0.0f;
                        float diam = ax + ay;
                        if (diam < core_rad * 1.25f) {
                            float v = 1.0f - diam / (core_rad * 1.25f);
                            if (v > cv) cv = v;
                        }
                        float along = ax > ay ? ax : ay;
                        float perp  = ax > ay ? ay : ax;
                        if (along <= star_arm) {
                            float w_cr = 1.10f * (1.0f - along / star_arm) + 0.45f;
                            if (perp <= w_cr) {
                                float v = (1.0f - along / star_arm) * (1.0f - perp / w_cr) * 1.15f;
                                if (v > cv) cv = v;
                            }
                        }
                        float diag_arm = star_arm * 0.62f;
                        float d_sum = (ax + ay) * 0.7071068f;
                        float d_dif = fabsf(ax - ay) * 0.7071068f;
                        if (d_sum <= diag_arm) {
                            float w_dg = 0.85f * (1.0f - d_sum / diag_arm) + 0.35f;
                            if (d_dif <= w_dg) {
                                float v = (1.0f - d_sum / diag_arm) * (1.0f - d_dif / w_dg) * 0.92f;
                                if (v > cv) cv = v;
                            }
                        }
                        cv *= core_i;
                        if (cv > 0.04f) {
                            if (cv > 1.0f) cv = 1.0f;
                            uint8_t rr, gg, bb;
                            if (cv > 0.58f)      { rr = 0xb6; gg = 0xfb; bb = 0xff; }
                            else if (cv > 0.28f) { rr = 0x66; gg = 0xd3; bb = 0xe6; }
                            else                 { rr = 0x39; gg = 0x8a; bb = 0xb7; }
                            uint8_t ca_u = (uint8_t)(cv * 255.0f + 0.5f);
                            plot_blend(buf, cw, ch, x, y, rr, gg, bb, ca_u);
                        }
                    }
                }
            }
        }

        /* Layer 4 (0.02 .. 0.38s): 8 staggered radial outward-flinging Mana energy sparks with comet tails */
        for (int i = 0; i < 8; i++) {
            float ang   = seed_ang + (float)i * (6.2831853f / 8.0f) + (rng_f01(&bs) - 0.5f) * 0.42f;
            float delay = 0.02f + rng_f01(&bs) * 0.07f;
            float life  = 0.22f + rng_f01(&bs) * 0.09f;
            if (delay + life > (float)MAT_DUR) life = (float)MAT_DUR - delay;
            float r_end = burst_max * (0.84f + rng_f01(&bs) * 0.24f);
            if (r_end > safe_lim) r_end = safe_lim;
            int big = (rng_f01(&bs) < 0.55f);

            if (el < delay || el > delay + life) continue;
            float st_u = (el - delay) / life;
            float sease = 1.0f - (1.0f - st_u) * (1.0f - st_u);
            float sr_pos = 2.0f + sease * (r_end - 2.0f);
            float ca_s = fast_cos(ang), sa_s = fast_sin(ang);
            float sx = ccx + ca_s * sr_pos;
            float sy = ccy + sa_s * sr_pos;

            float sa_f = st_u < 0.15f ? (st_u / 0.15f) : (1.0f - (st_u - 0.15f) / 0.85f);
            uint8_t ha = (uint8_t)(250.0f * sa_f + 0.5f);
            int hx = (int)floorf(sx + 0.5f);
            int hy = (int)floorf(sy + 0.5f);
            plot_blend(buf, cw, ch, hx, hy, 0xb6, 0xfb, 0xff, ha);
            if (big && sa_f > 0.25f) {
                plot_blend(buf, cw, ch, hx + (ca_s >= 0.0f ? 0 : -1), hy + (sa_s >= 0.0f ? 0 : -1),
                           0x66, 0xd3, 0xe6, (uint8_t)((float)ha * 0.72f));
            }
            int tx1 = (int)floorf(sx - ca_s * 1.4f + 0.5f);
            int ty1 = (int)floorf(sy - sa_s * 1.4f + 0.5f);
            plot_blend(buf, cw, ch, tx1, ty1, 0x66, 0xd3, 0xe6, (uint8_t)((float)ha * 0.78f));
            int tx2 = (int)floorf(sx - ca_s * 2.7f + 0.5f);
            int ty2 = (int)floorf(sy - sa_s * 2.7f + 0.5f);
            plot_blend(buf, cw, ch, tx2, ty2, 0x39, 0x8a, 0xb7, (uint8_t)((float)ha * 0.45f));
        }
    } else if (fx->mode == FX_DISS) {
        /* Dissolve-out (~0.72s): evaporate upward into small buoyant rising Mana Stone blue bubbles. */
        if (!fx->bubbles_init) fx_init_bubbles(fx, A);

        /* Phase A (0.00 .. 0.24s): smooth upward mist erosion of the mana weapon silhouette */
        if (el < 0.25f) {
            float inv_h = A->h > 1 ? 1.0f / (float)(A->h - 1) : 0.0f;
            for (int i = 0; i < A->n_opaque; i++) {
                int px = A->op_xy[i] & 0xFF;
                int py = A->op_xy[i] >> 8;
                uint32_t col = A->op_rgba[i];
                uint32_t s = A->op_seed[i] ^ fx->seed;
                float r1 = (float)(s & 0xFFu) * (1.0f / 255.0f);

                float st = (1.0f - (float)py * inv_h) * 0.07f + r1 * 0.06f;
                const float evap_dur = 0.11f;
                uint8_t mr = (uint8_t)(col & 0xFFu);
                uint8_t mg = (uint8_t)((col >> 8) & 0xFFu);
                uint8_t mb = (uint8_t)((col >> 16) & 0xFFu);

                if (el < st) {
                    plot_blend(buf, cw, ch, FX_PAD_X + px, FX_PAD_BOT + py, mr, mg, mb, 245);
                } else if (el < st + evap_dur) {
                    float f = (el - st) / evap_dur;
                    uint8_t rr = (uint8_t)(mr + (0x66 - mr) * f * 0.72f);
                    uint8_t gg = (uint8_t)(mg + (0xd3 - mg) * f * 0.72f);
                    uint8_t bb = (uint8_t)(mb + (0xe6 - mb) * f * 0.72f);
                    uint8_t aa = (uint8_t)(245.0f * (1.0f - f) * (1.0f - f));
                    int dy = (int)(f * 2.5f);
                    plot_blend(buf, cw, ch, FX_PAD_X + px, FX_PAD_BOT + py + dy, rr, gg, bb, aa);
                }
            }
        }

        /* Phase B (0.02 .. 0.72s): small rising pixel-art Mana bubbles with sine wobble & pop sparkle */
        for (int i = 0; i < fx->n_bubbles; i++) {
            const ManaBubble *b = &fx->bubbles[i];
            if (el < b->delay || el >= b->delay + b->life) continue;
            float t = el - b->delay;
            float age = t / b->life;
            /* Buoyant upward rise (always upward, gentle ease-out) + soft horizontal sine wobble */
            float dy = b->rise_spd * (t - 0.16f * t * age);
            float dx = fast_sin(t * b->sway_freq + b->sway_phase) * b->sway_amp;
            int bx = FX_PAD_X + (int)floorf(b->x0 + dx + 0.5f);
            int by = FX_PAD_BOT + (int)floorf(b->y0 + dy + 0.5f);

            if (age < 0.12f) {
                float amul = age / 0.12f;
                int sz = b->size_cls > 0 ? (int)b->size_cls - 1 : 0;
                draw_mana_bubble(buf, cw, ch, bx, by, sz, amul);
            } else if (age < 0.78f) {
                draw_mana_bubble(buf, cw, ch, bx, by, (int)b->size_cls, 1.0f);
            } else if (age < 0.90f) {
                int sz = b->size_cls > 0 ? (int)b->size_cls - 1 : 0;
                draw_mana_bubble(buf, cw, ch, bx, by, sz, 0.92f);
            } else {
                /* Brief #b6fbff 1x1 pop sparkle before vanishing */
                float amul = (1.0f - age) / 0.10f;
                plot_blend(buf, cw, ch, bx, by, 0xb6, 0xfb, 0xff, (uint8_t)(255.0f * amul));
            }
        }
    }

    void *a_sp[1] = { arr };
    invoke(M.tex2d_setpx32, tex, a_sp);
    uint8_t u_mip = 0, no_read = 0;
    void *a_ap[2] = { &u_mip, &no_read };
    invoke(M.tex2d_apply2, tex, a_ap);
    fx->last_upload = now;
}

static void fx_queue(OverlayFx *fx, int weapon_idx, int is_secondary, int mode, double dur) {
    fx->active = 1;
    fx->mode = mode;
    fx->weapon_idx = weapon_idx;
    fx->is_secondary = is_secondary;
    fx->needs_start = 1;
    fx->t0 = -1.0;
    fx->dur = dur;
    fx->last_upload = -1.0;
    fx->seed = rng_next(&g_prng);
    fx->bubbles_init = 0;
    fx->n_bubbles = 0;
}

static int fx_tick(OverlayFx *fx, Obj uv, Obj main_sr, double now) {
    if (!fx->active) return 0;
    if (fx->weapon_idx < 0 || fx->weapon_idx >= MW_COUNT) { fx_hide(fx); return 0; }
    if (!build_mana_weapon_asset(fx->weapon_idx)) { fx_hide(fx); return 0; }
    const ManaWeaponAsset *A = &g_assets[fx->weapon_idx];

    if (fx->t0 < 0.0) fx->t0 = now;
    if (now < fx->t0) fx->t0 = now; /* clock reset guard */
    if (now - fx->t0 >= fx->dur) {
        fx_hide(fx);
        return 0;
    }

    if (fx->needs_start) {
        int cw = A->w + 2 * FX_PAD_X;
        int ch = A->h + FX_PAD_BOT + FX_PAD_TOP;
        if (!fx_ensure_objects(fx, main_sr, cw, ch, A->ppu)) {
            fx_hide(fx);
            return 0;
        }
        fx_sync_transform_and_sorting(fx, uv, main_sr, A);
        Obj go = fx->h_go ? I.gch_target(fx->h_go) : NULL;
        if (alive(go)) go_set_active(go, 1);
        fx->needs_start = 0;
        fx_render_frame(fx, now);
        return 1;
    }

    /* Keep sortingOrder synced while unit moves vertically & throttle pixel upload to ~60fps */
    if (fx->last_upload < 0.0 || now - fx->last_upload >= FX_STEP_SEC) {
        if (now != fx->last_upload) {
            fx_sync_transform_and_sorting(fx, uv, main_sr, A);
            fx_render_frame(fx, now);
        }
    }
    return 1;
}

/* ---- Unit table management ---- */
static int unit_is_active_work(const UnitManaState *u) {
    return u->used && (u->prim_weapon >= 0 || u->sec_active || u->dirty_paint
                       || u->fx_prim_mat.active || u->fx_prim_diss.active
                       || u->fx_sec_mat.active || u->fx_sec_diss.active);
}

static void recount_active(void) {
    int c = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (unit_is_active_work(&g_units[i])) c++;
    }
    g_active_count = c;
}

static void clear_unit_slot(UnitManaState *u) {
    fx_destroy_resources(&u->fx_prim_mat);
    fx_destroy_resources(&u->fx_prim_diss);
    fx_destroy_resources(&u->fx_sec_mat);
    fx_destroy_resources(&u->fx_sec_diss);
    if (u->h_uv) { I.gch_free(u->h_uv); u->h_uv = 0; }
    if (u->h_unit) { I.gch_free(u->h_unit); u->h_unit = 0; }
    memset(u, 0, sizeof *u);
    u->real_primary = -1;
    u->real_secondary = -1;
    u->prim_weapon = -1;
}

static void clear_all_units(void) {
    for (int i = 0; i < MAX_UNITS; i++) {
        if (g_units[i].used) clear_unit_slot(&g_units[i]);
    }
    g_active_count = 0;
    g_world_epoch++;
}

static UnitManaState *find_unit_by_guid(Guid16 g) {
    if (guid_zero(g)) return NULL;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (g_units[i].used && g_units[i].epoch == g_world_epoch && guid_eq(g_units[i].guid, g)) {
            return &g_units[i];
        }
    }
    return NULL;
}

static UnitManaState *find_unit_by_uv(Obj uv) {
    if (!uv) return NULL;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (!g_units[i].used || g_units[i].epoch != g_world_epoch || !g_units[i].h_uv) continue;
        if (I.gch_target(g_units[i].h_uv) == uv) return &g_units[i];
    }
    return NULL;
}

static UnitManaState *get_or_create_unit(Guid16 g, Obj uv, Obj unit_ent) {
    /* If another slot held this pooled UnitVisual under an old guid, detach it first */
    for (int i = 0; i < MAX_UNITS; i++) {
        if (g_units[i].used && g_units[i].h_uv && I.gch_target(g_units[i].h_uv) == uv
            && !guid_eq(g_units[i].guid, g)) {
            clear_unit_slot(&g_units[i]);
        }
    }

    UnitManaState *st = find_unit_by_guid(g);
    if (!st) {
        int slot = -1, dead_slot = -1, idle_slot = -1;
        for (int i = 0; i < MAX_UNITS; i++) {
            if (!g_units[i].used || g_units[i].epoch != g_world_epoch) { slot = i; break; }
            Obj old_uv = g_units[i].h_uv ? I.gch_target(g_units[i].h_uv) : NULL;
            if (!alive(old_uv) && dead_slot < 0) dead_slot = i;
            if (!unit_is_active_work(&g_units[i]) && idle_slot < 0) idle_slot = i;
        }
        if (slot < 0) slot = dead_slot >= 0 ? dead_slot : idle_slot;
        if (slot < 0) return NULL;
        if (g_units[slot].used) clear_unit_slot(&g_units[slot]);
        st = &g_units[slot];
        st->used = 1;
        st->epoch = g_world_epoch;
        st->guid = g;
        st->real_primary = -1;
        st->real_secondary = -1;
        st->prim_weapon = -1;
    }

    Obj cur_uv = st->h_uv ? I.gch_target(st->h_uv) : NULL;
    if (cur_uv != uv) {
        fx_destroy_resources(&st->fx_prim_mat);
        fx_destroy_resources(&st->fx_prim_diss);
        fx_destroy_resources(&st->fx_sec_mat);
        fx_destroy_resources(&st->fx_sec_diss);
        if (st->h_uv) I.gch_free(st->h_uv);
        st->h_uv = uv ? I.gch_weak(uv, 0) : 0;
    }
    if (unit_ent) {
        Obj cur_u = st->h_unit ? I.gch_target(st->h_unit) : NULL;
        if (cur_u != unit_ent) {
            if (st->h_unit) I.gch_free(st->h_unit);
            st->h_unit = I.gch_weak(unit_ent, 0);
        }
    }
    st->in_world = 1;
    return st;
}

/* Pure C state transitions (safe to call from simulation hooks with zero Unity/IL2CPP invokes!) */
static void state_dissolve_primary(UnitManaState *st, int with_particles) {
    if (st->prim_weapon < 0) return;
    int old_w = st->prim_weapon;
    st->prim_weapon = -1;
    st->prim_phase = PHASE_NONE;
    st->prim_anim_t0 = 0.0;
    st->prim_expire = 0.0;
    st->fx_prim_mat.active = 0;
    st->fx_prim_mat.needs_start = 0;
    if (with_particles) {
        fx_queue(&st->fx_prim_diss, old_w, 0, FX_DISS, DISS_DUR);
    }
    st->dirty_paint = 1;
    recount_active();
}

static void state_dissolve_secondary(UnitManaState *st, int with_particles) {
    if (!st->sec_active) return;
    st->sec_active = 0;
    st->sec_phase = PHASE_NONE;
    st->sec_anim_t0 = 0.0;
    st->sec_expire = 0.0;
    st->fx_sec_mat.active = 0;
    st->fx_sec_mat.needs_start = 0;
    if (with_particles) {
        fx_queue(&st->fx_sec_diss, MW_SHIELD, 1, FX_DISS, DISS_DUR);
    }
    st->dirty_paint = 1;
    recount_active();
}

/* ---- Hooks ---- */

/* Shared pure-C skill cast/execution handler (zero Unity calls inside sim/tick hooks, T11 + T12 safe).
   Called from TickEventApplier.Apply (allow_basic_return=0: conjures immediately on cast commitment
   before the unit walks into range!) AND ActiveSkill_Base.GenerateExecution (allow_basic_return=1:
   refreshes timer on execution with zero double burst & handles basic-attack return to real weapon). */
static void handle_skill_event(Obj skill, Obj context, int allow_basic_return) {
    if (!skill || !context) return;

    /* Ignore consumable item uses (UseItem.OnStart / UseItemToOther.OnStart) */
    if (AT(context, O.ctx_use_item, Obj) != NULL) return;

    Obj user = AT(context, O.ctx_user, Obj);
    if (!user) return;
    void *ucls = I.object_get_class(user);
    if (!ucls || !I.class_is_assignable_from(K.unit_entity, ucls)) return;

    Guid16 g;
    memcpy(&g, (const char *)user + O.unit_guid, sizeof g);
    UnitManaState *st = find_unit_by_guid(g);
    if (!st || !st->in_world || st->carrying) return;

    Obj sdata = AT(skill, O.skill_data, Obj);
    if (!sdata) return;
    uint8_t is_basic = AT(sdata, O.sdata_is_basic, uint8_t);
    Obj req_str = AT(sdata, O.sdata_req_equip, Obj);

    char req_buf[64];
    int w = -1;
    if (req_str && ilstr_ascii(req_str, req_buf, sizeof req_buf) > 0) {
        w = mw_index_from_req(req_buf);
    }

    if (w < 0) {
        /* No weapon RequiredEquipment: basic attack restores real weapon on execution (not on AI queue) */
        if (allow_basic_return && is_basic && st->prim_weapon >= 0) {
            if (++g_log_returns <= 20) {
                H->log(ME, "mana-weapons: basic attack -> dissolve %s (restore real weapon, #%u)",
                       W_SPEC[st->prim_weapon].short_label, g_log_returns);
            }
            state_dissolve_primary(st, 1);
        }
        return;
    }

    if (w == MW_SHIELD) {
        if (st->real_secondary == W_SPEC[MW_SHIELD].subtype) {
            /* Unit already equips a real shield */
            return;
        }
        if (!st->sec_active) {
            st->sec_active = 1;
            st->sec_phase = PHASE_MAT_IN;
            st->sec_anim_t0 = -1.0;
            st->sec_expire = -1.0;
            st->fx_sec_diss.active = 0;
            st->fx_sec_diss.needs_start = 0;
            fx_queue(&st->fx_sec_mat, MW_SHIELD, 1, FX_MAT, MAT_DUR);
            st->dirty_paint = 1;
            recount_active();
            if (++g_log_conjures <= 25) {
                H->log(ME, "mana-weapons: conjure Mana Shield (real_prim=%d, dur=%ds, src=%s, #%u)",
                       st->real_primary, g_duration_sec, allow_basic_return ? "exec" : "cast", g_log_conjures);
            }
        } else {
            /* Already active: refresh independent timer cleanly with zero double burst */
            st->sec_expire = -1.0;
        }
        return;
    }

    /* Primary weapon skill (0..7) */
    if (st->real_primary == W_SPEC[w].subtype) {
        /* Skill matches unit's real equipped primary weapon -> return to real weapon immediately */
        if (st->prim_weapon >= 0) {
            if (++g_log_returns <= 20) {
                H->log(ME, "mana-weapons: real-weapon skill %s -> dissolve %s (src=%s, #%u)",
                       W_SPEC[w].short_label, W_SPEC[st->prim_weapon].short_label,
                       allow_basic_return ? "exec" : "cast", g_log_returns);
            }
            state_dissolve_primary(st, 1);
        }
        return;
    }

    /* Off-weapon primary skill */
    if (st->prim_weapon == w) {
        /* Same mana weapon already active: refresh timer cleanly with zero double burst */
        st->prim_expire = -1.0;
        return;
    }

    if (st->prim_weapon >= 0) {
        /* Mana-to-Mana swap: skip rising bubbles (save bubbles for return to normal / timeout / combat end),
           cancel any active dissolve overlay and play ONLY the blue energy burst for the new weapon */
        int old_w = st->prim_weapon;
        if (++g_log_swaps <= 20) {
            H->log(ME, "mana-weapons: swap %s -> %s (2H=%d, no bubbles, src=%s, #%u)",
                   W_SPEC[old_w].short_label, W_SPEC[w].short_label, W_SPEC[w].is_2h,
                   allow_basic_return ? "exec" : "cast", g_log_swaps);
        }
    } else if (++g_log_conjures <= 25) {
        H->log(ME, "mana-weapons: conjure Mana %s (2H=%d, real_prim=%d, real_sec=%d, dur=%ds, src=%s, #%u)",
               W_SPEC[w].short_label, W_SPEC[w].is_2h, st->real_primary, st->real_secondary,
               g_duration_sec, allow_basic_return ? "exec" : "cast", g_log_conjures);
    }

    st->prim_weapon = w;
    st->prim_phase = PHASE_MAT_IN;
    st->prim_anim_t0 = -1.0;
    st->prim_expire = -1.0;
    st->fx_prim_diss.active = 0;
    st->fx_prim_diss.needs_start = 0;
    fx_queue(&st->fx_prim_mat, w, 0, FX_MAT, MAT_DUR);
    st->dirty_paint = 1;
    recount_active();
}

/* 1. ActiveSkill_Base.GenerateExecution(ExecutionBuilder, IInMapDataSupplier, ExecutionContext)
   Pure C state updates only — zero Unity calls inside the combat tick (T11 + T12 safe). */
static Obj (*o_gen_exec)(Obj self, Obj builder, Obj inMapData, Obj context, const void *mi);
static Obj h_gen_exec(Obj self, Obj builder, Obj inMapData, Obj context, const void *mi) {
    Obj ret = o_gen_exec(self, builder, inMapData, context, mi);
    if (!ret) return ret;
    handle_skill_event(self, context, 1);
    return ret;
}

/* 2. UnitVisualViewPresenter.RefreshEquipVisual(UnitEntity unit)
   Only runs for in-world units (never Title/UI previews). Tags nested RefreshAllEquipment call. */
static void (*o_presenter_refresh)(Obj self, Obj unit, const void *mi);
static void h_presenter_refresh(Obj self, Obj unit, const void *mi) {
    if (!unit) { o_presenter_refresh(self, unit, mi); return; }
    int prev_on = g_ctx_in_refresh;
    Guid16 prev_g = g_ctx_guid;
    Obj prev_u = g_ctx_unit;

    g_ctx_in_refresh = 1;
    memcpy(&g_ctx_guid, (const char *)unit + O.unit_guid, sizeof g_ctx_guid);
    g_ctx_unit = unit;

    o_presenter_refresh(self, unit, mi);

    g_ctx_in_refresh = prev_on;
    g_ctx_guid = prev_g;
    g_ctx_unit = prev_u;
}

/* 3. UnitVisual.RefreshAllEquipment(BodyPartsStringDictionary equipInfo) */
static void (*o_uv_refresh_equip)(Obj self, Obj equipInfo, const void *mi);
static void h_uv_refresh_equip(Obj self, Obj equipInfo, const void *mi) {
    o_uv_refresh_equip(self, equipInfo, mi);
    if (!g_ctx_in_refresh || !alive(self)) return;

    UnitManaState *st = get_or_create_unit(g_ctx_guid, self, g_ctx_unit);
    if (!st) return;

    Obj key_prim  = str_dict_get(equipInfo, E.bp_prim);
    Obj key_sec   = str_dict_get(equipInfo, E.bp_sec);
    Obj key_carry = str_dict_get(equipInfo, E.bp_carry);

    int32_t rp = item_key_to_subtype(key_prim);
    int32_t rs = item_key_to_subtype(key_sec);
    int carrying = is_nonempty_key(key_carry);

    st->real_primary = rp;
    st->real_secondary = rs;
    st->carrying = carrying;

    if (carrying) {
        if (st->prim_weapon >= 0) state_dissolve_primary(st, 1);
        if (st->sec_active) state_dissolve_secondary(st, 1);
    } else {
        if (st->prim_weapon >= 0 && rp == W_SPEC[st->prim_weapon].subtype) {
            state_dissolve_primary(st, 1);
        }
        if (st->sec_active && rs == W_SPEC[MW_SHIELD].subtype) {
            state_dissolve_secondary(st, 1);
        }
    }
}

/* 4. UnitVisual.PaintAll()
   Temporarily substitutes mana weapon/shield into _bodyRenderers[11]/[0] around orig_PaintAll,
   and ALWAYS restores the exact original sprite & enabled state so real equipment is never mutated. */
static void (*o_uv_paint_all)(Obj self, const void *mi);
static void h_uv_paint_all(Obj self, const void *mi) {
    if (g_in_paint_all || g_active_count == 0 || !alive(self)) {
        o_uv_paint_all(self, mi);
        return;
    }

    UnitManaState *st = find_unit_by_uv(self);
    if (!st || !st->in_world || st->carrying || (st->prim_weapon < 0 && !st->sec_active)) {
        o_uv_paint_all(self, mi);
        return;
    }

    /* Extra safety check: never override if carry renderer currently holds a sprite */
    Obj r_carry = parts_dict_get(self, E.bp_carry);
    if (alive(r_carry) && alive(sr_get_sprite(r_carry))) {
        o_uv_paint_all(self, mi);
        return;
    }

    Obj r_prim = parts_dict_get(self, E.bp_prim);
    Obj r_sec  = parts_dict_get(self, E.bp_sec);

    Obj orig_p_spr = NULL, orig_s_spr = NULL;
    uint8_t orig_p_en = 0, orig_s_en = 0;
    int saved_p = 0, saved_s = 0;

    if (alive(r_prim) && st->prim_weapon >= 0) {
        orig_p_spr = sr_get_sprite(r_prim);
        orig_p_en  = rend_get_enabled(r_prim);
        saved_p = 1;
        if (st->prim_phase == PHASE_MAT_IN) {
            /* Hide real primary weapon while materialize-in particles converge */
            rend_set_enabled(r_prim, 0);
        } else if (st->prim_phase == PHASE_HELD) {
            Obj mspr = get_mana_sprite(st->prim_weapon);
            if (alive(mspr)) {
                sr_set_sprite(r_prim, mspr);
                rend_set_enabled(r_prim, 1);
            }
        }
    }

    if (alive(r_sec)) {
        if (st->sec_active) {
            orig_s_spr = sr_get_sprite(r_sec);
            orig_s_en  = rend_get_enabled(r_sec);
            saved_s = 1;
            if (st->sec_phase == PHASE_MAT_IN) {
                rend_set_enabled(r_sec, 0);
            } else if (st->sec_phase == PHASE_HELD) {
                Obj mspr = get_mana_sprite(MW_SHIELD);
                if (alive(mspr)) {
                    sr_set_sprite(r_sec, mspr);
                    rend_set_enabled(r_sec, 1);
                }
            }
        } else if (st->prim_weapon >= 0 && W_SPEC[st->prim_weapon].is_2h) {
            /* Hide real equipped shield while a 2-handed mana weapon is active */
            orig_s_spr = sr_get_sprite(r_sec);
            orig_s_en  = rend_get_enabled(r_sec);
            saved_s = 1;
            rend_set_enabled(r_sec, 0);
        }
    }

    g_in_paint_all = 1;
    o_uv_paint_all(self, mi);
    g_in_paint_all = 0;

    if (saved_p && alive(r_prim)) {
        sr_set_sprite(r_prim, orig_p_spr);
        rend_set_enabled(r_prim, orig_p_en);
    }
    if (saved_s && alive(r_sec)) {
        sr_set_sprite(r_sec, orig_s_spr);
        rend_set_enabled(r_sec, orig_s_en);
    }
}

/* 5. CombatStateApplier.Apply(CombatStateApplyData data, List<IApplyData> deriveDatas)
   Pure C state updates only: dissolve immediately when CombatState returns to Unawared (0),
   keeping pre-combat conjures intact across the Unawared (0) -> Awaring (1) -> InCombat (2) transition. */
static void (*o_combat_apply)(Obj self, Obj data, Obj deriveDatas, const void *mi);
static void h_combat_apply(Obj self, Obj data, Obj deriveDatas, const void *mi) {
    o_combat_apply(self, data, deriveDatas, mi);
    if (!data || g_active_count == 0) return;

    int32_t state = AT(data, O.combat_state, int32_t);
    if (state != E.combat_unawared) return;

    Obj target = AT(data, O.combat_target, Obj);
    if (!target) return;
    void *tcls = I.object_get_class(target);
    if (!tcls || !I.class_is_assignable_from(K.unit_entity, tcls)) return;

    Guid16 g;
    memcpy(&g, (const char *)target + O.unit_guid, sizeof g);
    UnitManaState *st = find_unit_by_guid(g);
    if (!st) return;

    if (st->prim_weapon >= 0 || st->sec_active) {
        if (++g_log_dissolves <= 25) {
            H->log(ME, "mana-weapons: combat end (state=%d) -> dissolve (prim=%d, sec=%d, #%u)",
                   state, st->prim_weapon, st->sec_active, g_log_dissolves);
        }
        state_dissolve_primary(st, 1);
        state_dissolve_secondary(st, 1);
    }
}

/* 6. TickEventApplier.Apply(IApplyData data, List<IApplyData> deriveDatas)
   Virtual Slot 4, ICF=1, 2-pointer ABI, clean Mac/Win prologues. Pure C state updates only.
   Fires immediately after ActiveSkill_Base.CheckForActivate succeeds and BEFORE SetSkillMoveTarget
   begins walking, so conjured Mana weapons appear the moment the skill is cast (even from afar!). */
static void (*o_tick_event_apply)(Obj self, Obj data, Obj deriveDatas, const void *mi);
static void h_tick_event_apply(Obj self, Obj data, Obj deriveDatas, const void *mi) {
    o_tick_event_apply(self, data, deriveDatas, mi);
    if (!data) return;
    if (I.object_get_class(data) != K.combat_beh_data) return;

    Obj ctx = AT(data, O.cb_behaviour, Obj);
    if (!ctx) return;
    Obj pub = AT(ctx, O.ctx_publisher, Obj);
    if (!pub) return;
    void *pcls = I.object_get_class(pub);
    if (!pcls || !I.class_is_assignable_from(K.active_skill, pcls)) return;

    handle_skill_event(pub, ctx, 0);
}

/* ---- Loader event callbacks (API 7: DSL_EV_FRAME / WORLD / SCENE) ---- */
static void on_world_frame(void *ud, const DSLEvent *ev) {
    (void)ud;
    if (!ev || ev->loading) return;

    /* Fast path: 0.00ms when prewarmed and no unit has any active mana weapon or animation */
    if (g_prewarm_done && g_active_count == 0) return;

    double now = game_time_now();
    if (!g_prewarm_done) prewarm_assets_if_needed(now);
    if (g_active_count == 0) return;

    int any_active = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        UnitManaState *st = &g_units[i];
        if (!unit_is_active_work(st)) continue;

        Obj uv = st->h_uv ? I.gch_target(st->h_uv) : NULL;
        if (!alive(uv)) {
            clear_unit_slot(st);
            continue;
        }
        Obj main_sr = AT(uv, O.uv_main_sr, Obj);
        Obj main_go = alive(main_sr) ? comp_go(main_sr) : NULL;
        if (!alive(main_sr) || !alive(main_go) || !go_active_in_hierarchy(main_go)) {
            /* Unit unfocused, pooled, or inactive: restore real baked sprite if a mana weapon was painted */
            int had = (st->prim_weapon >= 0 || st->sec_active);
            st->prim_weapon = -1; st->prim_phase = PHASE_NONE;
            st->sec_active = 0;   st->sec_phase = PHASE_NONE;
            st->dirty_paint = 0;
            fx_hide(&st->fx_prim_mat);
            fx_hide(&st->fx_prim_diss);
            fx_hide(&st->fx_sec_mat);
            fx_hide(&st->fx_sec_diss);
            if (had) invoke(M.uv_paint_all, uv, NULL);
            continue;
        }

        /* Check death every frame for active units (cheap) */
        Obj unit_ent = st->h_unit ? I.gch_target(st->h_unit) : NULL;
        if (unit_ent && unit_is_dead(unit_ent)) {
            if (st->prim_weapon >= 0) state_dissolve_primary(st, 1);
            if (st->sec_active) state_dissolve_secondary(st, 1);
        }

        /* Stamp deferred timestamps set during simulation hooks */
        if (st->prim_weapon >= 0) {
            if (st->prim_anim_t0 < 0.0) st->prim_anim_t0 = now;
            if (st->prim_expire < 0.0)  st->prim_expire  = now + (double)g_duration_sec;
            if (st->prim_phase == PHASE_MAT_IN && (now - st->prim_anim_t0 >= MAT_LOCK_DUR || now < st->prim_anim_t0)) {
                st->prim_phase = PHASE_HELD;
                st->dirty_paint = 1;
            }
            if (now >= st->prim_expire) {
                if (++g_log_dissolves <= 25) {
                    H->log(ME, "mana-weapons: timeout (%ds) -> dissolve primary %s (#%u)",
                           g_duration_sec, W_SPEC[st->prim_weapon].short_label, g_log_dissolves);
                }
                state_dissolve_primary(st, 1);
            }
        }
        if (!st->fx_prim_mat.active && st->fx_prim_mat.mode != FX_NONE) {
            fx_hide(&st->fx_prim_mat);
        }
        if (!st->fx_prim_diss.active && st->fx_prim_diss.mode != FX_NONE) {
            fx_hide(&st->fx_prim_diss);
        }

        if (st->sec_active) {
            if (st->sec_anim_t0 < 0.0) st->sec_anim_t0 = now;
            if (st->sec_expire < 0.0)  st->sec_expire  = now + (double)g_duration_sec;
            if (st->sec_phase == PHASE_MAT_IN && (now - st->sec_anim_t0 >= MAT_LOCK_DUR || now < st->sec_anim_t0)) {
                st->sec_phase = PHASE_HELD;
                st->dirty_paint = 1;
            }
            if (now >= st->sec_expire) {
                if (++g_log_dissolves <= 25) {
                    H->log(ME, "mana-weapons: timeout (%ds) -> dissolve Mana Shield (#%u)",
                           g_duration_sec, g_log_dissolves);
                }
                state_dissolve_secondary(st, 1);
            }
        }
        if (!st->fx_sec_mat.active && st->fx_sec_mat.mode != FX_NONE) {
            fx_hide(&st->fx_sec_mat);
        }
        if (!st->fx_sec_diss.active && st->fx_sec_diss.mode != FX_NONE) {
            fx_hide(&st->fx_sec_diss);
        }

        /* Re-bake UnitVisual BEFORE starting/updating overlays so _mainRenderer.sprite pivot is current */
        if (st->dirty_paint) {
            st->dirty_paint = 0;
            invoke(M.uv_paint_all, uv, NULL);
        }

        /* Advance active particle overlays */
        int fx_on = 0;
        fx_on |= fx_tick(&st->fx_prim_mat,  uv, main_sr, now);
        fx_on |= fx_tick(&st->fx_prim_diss, uv, main_sr, now);
        fx_on |= fx_tick(&st->fx_sec_mat,   uv, main_sr, now);
        fx_on |= fx_tick(&st->fx_sec_diss,  uv, main_sr, now);

        if (st->prim_weapon >= 0 || st->sec_active || st->dirty_paint || fx_on) {
            any_active++;
        }
    }
    g_active_count = any_active;
}

static void on_world_closed(void *ud, const DSLEvent *ev) {
    (void)ud; (void)ev;
    clear_all_units();
}

static void on_world_loaded(void *ud, const DSLEvent *ev) {
    (void)ud; (void)ev;
    /* Re-verify cached Mana sprites once world is loaded (do NOT clear units registered during load!) */
    g_prewarm_done = 0;
    g_prewarm_next_try = 0.0;
    g_prewarm_tries = 0;
}

static void on_scene_changed(void *ud, const DSLEvent *ev) {
    (void)ud;
    if (!ev) return;
    if (ev->scene != DSL_SCENE_WORLD) {
        clear_all_units();
    }
}

/* ---- Local setting live reload ---- */
static void read_duration_setting(void) {
    int v = dsl_get_int(H, ME, "duration_sec", 10);
    if (v < 1) v = 1;
    if (v > 60) v = 60;
    g_duration_sec = v;
}

static void on_setting_changed(void *ud, const char *id) {
    (void)ud;
    if (id && strcmp(id, "duration_sec") != 0) return;
    read_duration_setting();
    /* Clamp any active timers down if player shortened duration_sec */
    if (g_active_count > 0) {
        double max_exp = game_time_now() + (double)g_duration_sec;
        for (int i = 0; i < MAX_UNITS; i++) {
            if (!g_units[i].used) continue;
            if (g_units[i].prim_weapon >= 0 && g_units[i].prim_expire > max_exp) {
                g_units[i].prim_expire = max_exp;
            }
            if (g_units[i].sec_active && g_units[i].sec_expire > max_exp) {
                g_units[i].sec_expire = max_exp;
            }
        }
    }
    H->log(ME, "mana-weapons: setting duration_sec -> %d", g_duration_sec);
}

/* ---- Entry point ---- */
DSL_EXPORT int dsl_plugin_init(const DSLHost *host, DSLPlugin *self) {
    H = host; ME = self;
    read_duration_setting();

#define FN(v, n) *(void **)&I.v = H->il2cpp_fn(n)
    FN(object_get_class, "il2cpp_object_get_class");
    FN(class_get_parent, "il2cpp_class_get_parent");
    FN(class_is_assignable_from, "il2cpp_class_is_assignable_from");
    FN(class_get_field_from_name, "il2cpp_class_get_field_from_name");
    FN(field_static_get_value, "il2cpp_field_static_get_value");
    FN(class_get_methods, "il2cpp_class_get_methods");
    FN(method_get_name, "il2cpp_method_get_name");
    FN(method_get_param_count, "il2cpp_method_get_param_count");
    FN(method_get_param, "il2cpp_method_get_param");
    FN(type_get_name, "il2cpp_type_get_name");
    FN(class_get_type, "il2cpp_class_get_type");
    FN(type_get_object, "il2cpp_type_get_object");
    FN(il_free, "il2cpp_free");
    FN(object_new, "il2cpp_object_new");
    FN(array_new, "il2cpp_array_new");
    FN(string_new, "il2cpp_string_new");
    FN(string_chars, "il2cpp_string_chars");
    FN(string_length, "il2cpp_string_length");
    FN(runtime_invoke, "il2cpp_runtime_invoke");
    FN(object_unbox, "il2cpp_object_unbox");
    FN(gch_new, "il2cpp_gchandle_new");
    FN(gch_weak, "il2cpp_gchandle_new_weakref");
    FN(gch_target, "il2cpp_gchandle_get_target");
    FN(gch_free, "il2cpp_gchandle_free");
#undef FN
    for (void **f = (void **)&I; f < (void **)(&I + 1); f++) {
        if (!*f) { H->log(ME, "mana-weapons: an il2cpp export is missing"); return 2; }
    }

    /* Required classes (NAME CHECK: any missing class turns the mod off cleanly at start) */
    K.object         = dsl_need_class(H, ME, "UnityEngine", "Object");
    K.comp           = dsl_need_class(H, ME, "UnityEngine", "Component");
    K.go             = dsl_need_class(H, ME, "UnityEngine", "GameObject");
    K.tr             = dsl_need_class(H, ME, "UnityEngine", "Transform");
    K.renderer       = dsl_need_class(H, ME, "UnityEngine", "Renderer");
    K.sr             = dsl_need_class(H, ME, "UnityEngine", "SpriteRenderer");
    K.texture        = dsl_need_class(H, ME, "UnityEngine", "Texture");
    K.tex2d          = dsl_need_class(H, ME, "UnityEngine", "Texture2D");
    K.sprite         = dsl_need_class(H, ME, "UnityEngine", "Sprite");
    K.color32        = dsl_need_class(H, ME, "UnityEngine", "Color32");
    K.time_cls       = dsl_need_class(H, ME, "UnityEngine", "Time");
    K.uv             = dsl_need_class(H, ME, "Refactor", "UnitVisual");
    K.uv_dm          = dsl_need_class(H, ME, "Refactor", "UnitVisualDataManager");
    K.parts_dict     = dsl_need_class(H, ME, "Refactor", "PartsRendererDict");
    K.bp_str_dict    = dsl_need_class(H, ME, "Refactor", "BodyPartsStringDictionary");
    K.unit_entity    = dsl_need_class(H, ME, "Refactor", "UnitEntity");
    K.skill_base     = dsl_need_class(H, ME, "Refactor", "Skill_Base");
    K.active_skill   = dsl_need_class(H, ME, "Refactor.Combat", "ActiveSkill_Base");
    K.exec_ctx       = dsl_need_class(H, ME, "Refactor.Combat", "ExecutionContext");
    K.skill_data     = dsl_need_class(H, ME, "Util.Sheet", "SkillTableData");
    K.item_data      = dsl_need_class(H, ME, "Util.Sheet", "ItemTableData");
    K.ds_mgr         = dsl_need_class(H, ME, "Refactor.Util", "DataSheetManager");
    K.item_sheet     = dsl_need_class(H, ME, "Refactor.Util", "ItemSheet");
    K.subtype_ext    = dsl_need_class(H, ME, "Refactor.Util", "ItemSubTypeExtension");
    K.combat_data    = dsl_need_class(H, ME, "Refactor", "CombatStateApplyData");
    K.combat_applier = dsl_need_class(H, ME, "Refactor.Tick.DataApply", "CombatStateApplier");
    K.uv_presenter   = dsl_need_class(H, ME, "Refactor.Main", "UnitVisualViewPresenter");
    K.tick_applier   = dsl_need_class(H, ME, "Refactor.Tick.DataApply", "TickEventApplier");
    K.combat_beh_data= dsl_need_class(H, ME, "Refactor", "CombatBehaviourApplyData");
    if (!K.object || !K.comp || !K.go || !K.tr || !K.renderer || !K.sr || !K.texture || !K.tex2d
        || !K.sprite || !K.color32 || !K.time_cls || !K.uv || !K.uv_dm || !K.parts_dict
        || !K.bp_str_dict || !K.unit_entity || !K.skill_base || !K.active_skill || !K.exec_ctx
        || !K.skill_data || !K.item_data || !K.ds_mgr || !K.item_sheet || !K.subtype_ext
        || !K.combat_data || !K.combat_applier || !K.uv_presenter || !K.tick_applier
        || !K.combat_beh_data) {
        return 3;
    }

    /* Optional RenderTexture fallback classes */
    K.rt       = H->find_class("UnityEngine", "RenderTexture");
    K.graphics = H->find_class("UnityEngine", "Graphics");

    /* Required fields (100% by name across all builds & platforms) */
    O.cached_ptr        = dsl_need_field(H, ME, "UnityEngine", "Object", "m_CachedPtr");
    O.uv_main_sr        = dsl_need_field(H, ME, "Refactor", "UnitVisual", "_mainRenderer");
    O.uv_gen_main_spr   = dsl_need_field(H, ME, "Refactor", "UnitVisual", "_generatedMainSprite");
    O.uv_body_renderers = dsl_need_field(H, ME, "Refactor", "UnitVisual", "_bodyRenderers");
    O.uv_min_off        = dsl_need_field(H, ME, "Refactor", "UnitVisual", "_minOffset");
    O.unit_guid         = dsl_need_field(H, ME, "Refactor", "UnitEntity", "<Guid>k__BackingField");
    O.skill_data        = dsl_need_field(H, ME, "Refactor", "Skill_Base", "<Data>k__BackingField");
    O.sdata_is_basic    = dsl_need_field(H, ME, "Util.Sheet", "SkillTableData", "IsBasicAttackSkill");
    O.sdata_req_equip   = dsl_need_field(H, ME, "Util.Sheet", "SkillTableData", "RequiredEquipment");
    O.ctx_user          = dsl_need_field(H, ME, "Refactor.Combat", "ExecutionContext", "<User>k__BackingField");
    O.ctx_use_item      = dsl_need_field(H, ME, "Refactor.Combat", "ExecutionContext", "<UseItem>k__BackingField");
    O.ctx_publisher     = dsl_need_field(H, ME, "Refactor.Combat", "ExecutionContext", "<Publisher>k__BackingField");
    O.combat_target     = dsl_need_field(H, ME, "Refactor", "CombatStateApplyData", "<Target>k__BackingField");
    O.combat_state      = dsl_need_field(H, ME, "Refactor", "CombatStateApplyData", "<State>k__BackingField");
    O.cb_behaviour      = dsl_need_field(H, ME, "Refactor", "CombatBehaviourApplyData", "Behaviour");
    O.dsm_item          = dsl_need_field(H, ME, "Refactor.Util", "DataSheetManager", "_item");
    O.item_subtype      = dsl_need_field(H, ME, "Util.Sheet", "ItemTableData", "ItemSubType");
    if (O.cached_ptr < 0 || O.uv_main_sr < 0 || O.uv_gen_main_spr < 0 || O.uv_body_renderers < 0
        || O.uv_min_off < 0 || O.unit_guid < 0 || O.skill_data < 0 || O.sdata_is_basic < 0
        || O.sdata_req_equip < 0 || O.ctx_user < 0 || O.ctx_use_item < 0 || O.ctx_publisher < 0
        || O.combat_target < 0 || O.combat_state < 0 || O.cb_behaviour < 0 || O.dsm_item < 0
        || O.item_subtype < 0) {
        return 4;
    }

    /* Required methods */
    M.obj_hide       = dsl_need_method(H, ME, "UnityEngine", "Object", "set_hideFlags", 1);
    M.obj_name       = dsl_need_method(H, ME, "UnityEngine", "Object", "set_name", 1);
    M.obj_destroy    = msig(K.object, "Destroy", 1, "Object");
    M.comp_go        = dsl_need_method(H, ME, "UnityEngine", "Component", "get_gameObject", 0);
    M.comp_tr        = dsl_need_method(H, ME, "UnityEngine", "Component", "get_transform", 0);
    M.go_ctor_str    = msig(K.go, ".ctor", 1, "String");
    M.go_add_comp    = msig(K.go, "AddComponent", 1, "Type");
    M.go_set_active  = dsl_need_method(H, ME, "UnityEngine", "GameObject", "SetActive", 1);
    M.go_active_hier = dsl_need_method(H, ME, "UnityEngine", "GameObject", "get_activeInHierarchy", 0);
    M.go_tr          = dsl_need_method(H, ME, "UnityEngine", "GameObject", "get_transform", 0);
    M.go_get_layer   = H->find_method(K.go, "get_layer", 0);
    M.go_set_layer   = H->find_method(K.go, "set_layer", 1);
    M.tr_set_parent  = msig(K.tr, "SetParent", 2, "Transform,Boolean");
    M.tr_get_pos     = dsl_need_method(H, ME, "UnityEngine", "Transform", "get_position", 0);
    M.tr_inv_pt      = msig(K.tr, "InverseTransformPoint", 1, "Vector3");
    M.tr_set_lpos    = dsl_need_method(H, ME, "UnityEngine", "Transform", "set_localPosition", 1);
    M.tr_set_lrot    = dsl_need_method(H, ME, "UnityEngine", "Transform", "set_localRotation", 1);
    M.tr_set_lscale  = dsl_need_method(H, ME, "UnityEngine", "Transform", "set_localScale", 1);
    M.rend_get_en    = dsl_need_method(H, ME, "UnityEngine", "Renderer", "get_enabled", 0);
    M.rend_set_en    = dsl_need_method(H, ME, "UnityEngine", "Renderer", "set_enabled", 1);
    M.rend_get_layer = dsl_need_method(H, ME, "UnityEngine", "Renderer", "get_sortingLayerID", 0);
    M.rend_set_layer = dsl_need_method(H, ME, "UnityEngine", "Renderer", "set_sortingLayerID", 1);
    M.rend_get_order = dsl_need_method(H, ME, "UnityEngine", "Renderer", "get_sortingOrder", 0);
    M.rend_set_order = dsl_need_method(H, ME, "UnityEngine", "Renderer", "set_sortingOrder", 1);
    M.sr_get_spr     = dsl_need_method(H, ME, "UnityEngine", "SpriteRenderer", "get_sprite", 0);
    M.sr_set_spr     = dsl_need_method(H, ME, "UnityEngine", "SpriteRenderer", "set_sprite", 1);
    M.sr_get_color   = H->find_method(K.sr, "get_color", 0);
    M.tex_w          = dsl_need_method(H, ME, "UnityEngine", "Texture", "get_width", 0);
    M.tex_h          = dsl_need_method(H, ME, "UnityEngine", "Texture", "get_height", 0);
    M.tex_filter     = dsl_need_method(H, ME, "UnityEngine", "Texture", "set_filterMode", 1);
    M.tex_wrap       = dsl_need_method(H, ME, "UnityEngine", "Texture", "set_wrapMode", 1);
    M.tex_readable   = dsl_need_method(H, ME, "UnityEngine", "Texture", "get_isReadable", 0);
    M.tex2d_ctor     = msig(K.tex2d, ".ctor", 4, "Int32,Int32,TextureFormat,Boolean");
    M.tex2d_getpx    = msig(K.tex2d, "GetPixels", 4, "Int32,Int32,Int32,Int32");
    M.tex2d_setpx32  = msig(K.tex2d, "SetPixels32", 1, "Color32[]");
    M.tex2d_apply2   = msig(K.tex2d, "Apply", 2, "Boolean,Boolean");
    M.tex2d_readpx   = msig(K.tex2d, "ReadPixels", 3, "Rect,Int32,Int32");
    M.spr_get_tex    = dsl_need_method(H, ME, "UnityEngine", "Sprite", "get_texture", 0);
    M.spr_get_rect   = dsl_need_method(H, ME, "UnityEngine", "Sprite", "get_rect", 0);
    M.spr_get_pivot  = dsl_need_method(H, ME, "UnityEngine", "Sprite", "get_pivot", 0);
    M.spr_get_ppu    = dsl_need_method(H, ME, "UnityEngine", "Sprite", "get_pixelsPerUnit", 0);
    M.spr_create     = msig(K.sprite, "Create", 4, "Texture2D,Rect,Vector2,Single");
    M.time_get_time  = dsl_need_method(H, ME, "UnityEngine", "Time", "get_time", 0);
    M.uv_paint_all   = dsl_need_method(H, ME, "Refactor", "UnitVisual", "PaintAll", 0);
    M.uvdm_instance  = msig(K.uv_dm, "get_Instance", 0, NULL);
    M.uvdm_get_weapon= dsl_need_method(H, ME, "Refactor", "UnitVisualDataManager", "GetWeaponSprite", 1);
    M.dsm_instance   = msig(K.ds_mgr, "get_Instance", 0, NULL);
    M.item_sheet_get = dsl_need_method(H, ME, "Refactor.Util", "ItemSheet", "GetData", 1);
    M.subtype_is_2h  = dsl_need_method(H, ME, "Refactor.Util", "ItemSubTypeExtension", "IsTwoHanded", 1);
    M.unit_is_dead   = dsl_need_method(H, ME, "Refactor", "UnitEntity", "get_IsDead", 0);
    M.pdict_contains = msig(K.parts_dict, "ContainsKey", 1, NULL);
    M.pdict_get      = msig(K.parts_dict, "get_Item", 1, NULL);
    M.sdict_contains = msig(K.bp_str_dict, "ContainsKey", 1, NULL);
    M.sdict_get      = msig(K.bp_str_dict, "get_Item", 1, NULL);

    if (!M.obj_hide || !M.obj_destroy || !M.comp_go || !M.comp_tr || !M.go_ctor_str || !M.go_add_comp
        || !M.go_set_active || !M.go_active_hier || !M.go_tr || !M.tr_set_parent || !M.tr_get_pos
        || !M.tr_set_lpos || !M.tr_set_lrot || !M.tr_set_lscale || !M.rend_get_en || !M.rend_set_en
        || !M.rend_get_layer || !M.rend_set_layer || !M.rend_get_order || !M.rend_set_order
        || !M.sr_get_spr || !M.sr_set_spr || !M.tex_w || !M.tex_h || !M.tex_filter || !M.tex_wrap
        || !M.tex_readable || !M.tex2d_ctor || !M.tex2d_getpx || !M.tex2d_setpx32 || !M.tex2d_apply2
        || !M.spr_get_tex || !M.spr_get_rect || !M.spr_get_pivot || !M.spr_get_ppu || !M.spr_create
        || !M.time_get_time || !M.uv_paint_all || !M.uvdm_instance || !M.uvdm_get_weapon
        || !M.dsm_instance || !M.item_sheet_get || !M.subtype_is_2h || !M.unit_is_dead
        || !M.pdict_contains || !M.pdict_get || !M.sdict_contains || !M.sdict_get) {
        return 5;
    }

    if (K.rt && K.graphics) {
        M.rt_get_temp   = msig(K.rt, "GetTemporary", 3, "Int32,Int32,Int32");
        M.rt_rel_temp   = H->find_method(K.rt, "ReleaseTemporary", 1);
        M.rt_get_active = H->find_method(K.rt, "get_active", 0);
        M.rt_set_active = H->find_method(K.rt, "set_active", 1);
        M.gfx_blit      = msig(K.graphics, "Blit", 2, "Texture,RenderTexture");
    }

    /* Resolve enum values & dynamic 2H flags per build */
    E.rgba32    = enum_v("UnityEngine", "TextureFormat", "RGBA32", 4);
    E.point     = enum_v("UnityEngine", "FilterMode", "Point", 0);
    E.clamp     = enum_v("UnityEngine", "TextureWrapMode", "Clamp", 1);
    E.keep      = enum_v("UnityEngine", "HideFlags", "DontUnloadUnusedAsset", 32);
    E.bp_sec    = enum_v("Refactor", "BodyPartsType", "Equipment_Hand_Secondary", 0);
    E.bp_prim   = enum_v("Refactor", "BodyPartsType", "Equipment_Hand_Primary", 11);
    E.bp_carry  = enum_v("Refactor", "BodyPartsType", "Hand_CarryItem", 13);
    E.combat_unawared = enum_v("Refactor", "CombatState", "Unawared", 0);

    for (int i = 0; i < MW_COUNT; i++) {
        W_SPEC[i].subtype = enum_v("Refactor", "ItemSubType", W_SPEC[i].req_name, W_SPEC[i].fallback_subtype);
        int32_t stv = W_SPEC[i].subtype;
        void *a[1] = { &stv };
        Obj r2h = invoke(M.subtype_is_2h, NULL, a);
        if (r2h) W_SPEC[i].is_2h = (*(uint8_t *)I.object_unbox(r2h)) ? 1 : 0;
    }

    /* Install 6 verified cross-platform hooks (all pointer-only ABI, ICF=1, non-inlined, clean Mac/Win prologues) */
    int r = H->hook_method(ME, "Refactor.Combat", "ActiveSkill_Base", "GenerateExecution", 3,
                           (void *)h_gen_exec, (void **)&o_gen_exec);
    if (r) { H->log(ME, "mana-weapons: hook ActiveSkill_Base.GenerateExecution failed (%d)", r); return 6; }

    r = H->hook_method(ME, "Refactor.Main", "UnitVisualViewPresenter", "RefreshEquipVisual", 1,
                       (void *)h_presenter_refresh, (void **)&o_presenter_refresh);
    if (r) { H->log(ME, "mana-weapons: hook UnitVisualViewPresenter.RefreshEquipVisual failed (%d)", r); return 7; }

    r = H->hook_method(ME, "Refactor", "UnitVisual", "RefreshAllEquipment", 1,
                       (void *)h_uv_refresh_equip, (void **)&o_uv_refresh_equip);
    if (r) { H->log(ME, "mana-weapons: hook UnitVisual.RefreshAllEquipment failed (%d)", r); return 8; }

    r = H->hook_method(ME, "Refactor", "UnitVisual", "PaintAll", 0,
                       (void *)h_uv_paint_all, (void **)&o_uv_paint_all);
    if (r) { H->log(ME, "mana-weapons: hook UnitVisual.PaintAll failed (%d)", r); return 9; }

    r = H->hook_method(ME, "Refactor.Tick.DataApply", "CombatStateApplier", "Apply", 2,
                       (void *)h_combat_apply, (void **)&o_combat_apply);
    if (r) { H->log(ME, "mana-weapons: hook CombatStateApplier.Apply failed (%d)", r); return 10; }

    r = H->hook_method(ME, "Refactor.Tick.DataApply", "TickEventApplier", "Apply", 2,
                       (void *)h_tick_event_apply, (void **)&o_tick_event_apply);
    if (r) { H->log(ME, "mana-weapons: hook TickEventApplier.Apply failed (%d)", r); return 11; }

    /* Subscribe to API 7 loader events & local setting change */
    if (dsl_on_event(H, ME, DSL_EV_FRAME, DSL_EVF_WORLD, NULL, on_world_frame, NULL) != 0) {
        H->log(ME, "mana-weapons: dsl_on_event(DSL_EV_FRAME) failed");
        return 12;
    }
    dsl_on_event(H, ME, DSL_EV_WORLD_LOADED, 0, NULL, on_world_loaded, NULL);
    dsl_on_event(H, ME, DSL_EV_WORLD_CLOSED, 0, NULL, on_world_closed, NULL);
    dsl_on_event(H, ME, DSL_EV_SCENE, 0, NULL, on_scene_changed, NULL);
    dsl_on_setting_change(H, ME, on_setting_changed, NULL);

    H->log(ME, "mana-weapons ready (6 hooks, duration_sec=%d, Spear2H=%d, build=%s)",
           g_duration_sec, W_SPEC[MW_SPEAR].is_2h, H->game_build ? H->game_build : "?");
    return 0;
}
