// Recruit Passives & Icons (mod id recruit-passives):
// 1. Shows each candidate's passive sub-skill trees on Recruitment candidate cards (SubUI_CandidateCard) in full-size
//    framed slots, with an optional (default-ON, live-toggleable) compact row of smaller framed Active weapon slots
//    aligned directly underneath — keeping both Active and Passive rows intact on the right-hand detail panel.
// 2. Fixes passive sub-skill tree display order (SkillTreeDisplayOrder.CopyOrderedSubSkillTrees) so Update 4's new
//    trees (Wildfire, Ranger, Frost, Evergreen, Repel) sort in exact weapon-family order matching Active trees
//    (Sword -> Greatsword -> Shield -> Blunt -> Spear -> Bow -> Fire -> Water -> Nature), and pairs matching weapon
//    families into the same vertical columns on Recruitment cards so every passive sits directly above its weapon.
// 3. Replaces all 17 passive sub-skill tree icons (12x12) and all 17 passive-tree Inscription badges (24x24 green
//    Uncommon diamonds) across the entire game: clean bright parent icons for the 9 original passive trees (no grey
//    dimming or circle overlay), and custom pixel-art icons matching the game's palette for the 8 new passive trees
//    (including straight 45-degree Spear Wall for Repel). Maps build 25846389's Unbreakable -> Fortitude.
// Standalone client-only Vanilla+ mod: zero simulation or save changes; all lookups by il2cpp name (Mac & Windows).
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
typedef struct { float r, g, b, a; } Color;

#define AT(o, off, T) (*(T *)((char *)(o) + (off)))
#define AHDR 0x20                                        /* il2cpp array header: klass, monitor, bounds, max_length */
#define VANILLA_PPU 16.0f                                /* stock SKILLTREE_* and AFFECTER_*Inscription Sprite PPU */
#define MAX_CARDS 64
#define MAX_ENUM 64

static struct {
    void *(*object_get_class)(Obj);
    void *(*class_get_parent)(void *);
    void *(*class_get_field_from_name)(void *, const char *);
    size_t (*field_get_offset)(void *);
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
    void (*wbarrier)(Obj, void **, Obj);
} I;

static struct {
    void *object, *comp, *go, *tr, *rt, *img, *graphic, *hlg, *rectoff;
    void *tex, *texture, *sprite, *color32;
    void *card, *holder, *slot, *order, *loader;
} K;

static struct {
    int32_t cached_ptr, card_holder, card_price;
    int32_t holder_main, holder_sub, holder_ord_main, holder_ord_sub;
    int32_t slot_icon;
    int32_t list_items, list_size;
} O;

static struct {
    void *tex_ctor, *tex_set, *tex_apply, *tex_filter, *tex_wrap, *spr_create;
    void *obj_hide, *obj_name, *obj_inst, *obj_destroy;
    void *comp_go, *comp_tr, *comp_get, *go_active, *go_tr;
    void *tr_parent, *tr_find, *tr_count, *tr_child;
    void *rt_setpos, *rt_setsize;
    void *gr_color, *hlg_spacing, *hlg_padding, *ro_left;
    void *slot_set;
} M;

static struct {
    int32_t rgba32, point, clamp, keep;
} E;

/* ---- dynamic enum-to-family & canonical-order tables (build-agnostic: 25846389 + 27316807) ---- */
static int32_t main_fam[MAX_ENUM];
static int32_t main_rank[MAX_ENUM];
static const char *main_name[MAX_ENUM];
static int32_t sub_fam[MAX_ENUM];
static int32_t sub_rank[MAX_ENUM];
static const char *sub_name[MAX_ENUM];

static uintptr_t h_st_sprites[RP_ST_COUNT];
static uintptr_t h_insc_sprites[RP_INSC_COUNT];
static uintptr_t h_cards[MAX_CARDS];
static uintptr_t h_card_act_arrs[MAX_CARDS];
static int n_cards;
static unsigned n_card_swaps, n_card_pairs, n_order_fixes, n_st_hits, n_insc_hits;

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
static int is_slot(Obj o) { return o && I.object_get_class(o) == K.slot && alive(o); }
static uintptr_t arr_len(Obj a) { return a ? AT(a, 0x18, uintptr_t) : 0; }
static void wset(Obj owner, int32_t off, Obj val) {
    I.wbarrier(owner, (void **)((char *)owner + off), val);
}

static Obj invoke(void *mi, Obj self, void **args) {
    if (!mi) return NULL;
    Obj exc = NULL;
    Obj r = I.runtime_invoke(mi, self, args, &exc);
    return exc ? NULL : r;
}

static Obj type_of(void *k) { return k ? I.type_get_object(I.class_get_type(k)) : NULL; }
static Obj comp_go(Obj c) { return alive(c) ? invoke(M.comp_go, c, NULL) : NULL; }
static Obj comp_tr(Obj c) { return alive(c) ? invoke(M.comp_tr, c, NULL) : NULL; }
static Obj go_tr(Obj g) { return alive(g) ? invoke(M.go_tr, g, NULL) : NULL; }
static Obj get_comp(Obj c, void *k) {
    if (!alive(c) || !k) return NULL;
    Obj ty = type_of(k);
    if (!ty) return NULL;
    void *a[1] = { ty };
    return invoke(M.comp_get, c, a);
}
static void set_go_active(Obj g, int on) {
    if (!alive(g)) return;
    uint8_t b = on ? 1 : 0;
    void *a[1] = { &b };
    invoke(M.go_active, g, a);
}
static void set_rt_pos(Obj rt, float x, float y) {
    if (!alive(rt)) return;
    V2 p = { x, y };
    void *a[1] = { &p };
    invoke(M.rt_setpos, rt, a);
}
static void set_rt_size(Obj rt, float w, float h) {
    if (!alive(rt)) return;
    V2 s = { w, h };
    void *a[1] = { &s };
    invoke(M.rt_setsize, rt, a);
}
static void set_gr_color(Obj gr, float r, float g, float b, float al) {
    if (!alive(gr)) return;
    Color col = { r, g, b, al };
    void *a[1] = { &col };
    invoke(M.gr_color, gr, a);
}
static Obj tr_find(Obj tr, const char *name) {
    if (!alive(tr) || !name) return NULL;
    Obj s = I.string_new(name);
    if (!s) return NULL;
    void *a[1] = { s };
    return invoke(M.tr_find, tr, a);
}

static void init_list_offsets(Obj list) {
    if (O.list_items >= 0 && O.list_size >= 0) return;
    if (!list) return;
    void *kl = I.object_get_class(list);
    if (!kl) return;
    O.list_items = foff(kl, "_items");
    O.list_size  = foff(kl, "_size");
}

static void init_tree_tables(void) {
    for (int i = 0; i < MAX_ENUM; i++) {
        main_fam[i] = -1; main_rank[i] = 1000 + i; main_name[i] = NULL;
        sub_fam[i]  = -1; sub_rank[i]  = 1000 + i; sub_name[i]  = NULL;
    }
    /* Weapon family order follows MainSkillTreeType canonically */
    static const struct { const char *name; int fam; int rank; } MAIN_SPEC[] = {
        { "Sword",       0,  0 },
        { "Greatsword",  1,  1 },
        { "Dagger",      2,  2 },
        { "Shield",      3,  3 },
        { "Blunt",       4,  4 },
        { "Axe",         5,  5 },
        { "Spear",       6,  6 },
        { "Bow",         7,  7 },
        { "Crossbow",    8,  8 },
        { "FireMagic",   9,  9 },
        { "WaterMagic", 10, 10 },
        { "NatureMagic",11, 11 },
    };
    for (size_t i = 0; i < sizeof(MAIN_SPEC) / sizeof(MAIN_SPEC[0]); i++) {
        int32_t v = enum_v("Refactor", "MainSkillTreeType", MAIN_SPEC[i].name, -1);
        if (v >= 0 && v < MAX_ENUM) {
            main_fam[v]  = MAIN_SPEC[i].fam;
            main_rank[v] = MAIN_SPEC[i].rank;
            main_name[v] = MAIN_SPEC[i].name;
        }
    }
    /* Passive sub-skill trees mapped to the EXACT weapon family order above */
    static const struct { const char *name; int fam; int rank; } SUB_SPEC[] = {
        { "Logging",      -1,  0 },
        { "Mining",       -1,  1 },
        { "Cooking",      -1,  2 },
        { "Crafting",     -1,  3 },
        { "Construction", -1,  4 },
        { "Research",     -1,  5 },
        { "Warrior",       0,  6 },
        { "Fortitude",     0,  7 },
        { "Unbreakable",   0,  7 },  /* build 25846389 name for Fortitude */
        { "Execution",     1,  8 },
        { "Berserker",     1,  9 },
        { "Guardian",      3, 10 },
        { "Fortress",      4, 11 },
        { "Concussion",    4, 12 },
        { "Stake",         6, 13 },
        { "Repel",         6, 14 },
        { "Blitz",         7, 15 },
        { "Ranger",        7, 16 },
        { "Burst",         9, 17 },
        { "Wildfire",      9, 18 },
        { "Tide",         10, 19 },
        { "Frost",        10, 20 },
        { "Harmony",      11, 21 },
        { "Evergreen",    11, 22 },
    };
    for (size_t i = 0; i < sizeof(SUB_SPEC) / sizeof(SUB_SPEC[0]); i++) {
        int32_t v = enum_v("Refactor", "SubSkillTreeType", SUB_SPEC[i].name, -1);
        if (v >= 0 && v < MAX_ENUM) {
            sub_fam[v]  = SUB_SPEC[i].fam;
            sub_rank[v] = SUB_SPEC[i].rank;
            sub_name[v] = SUB_SPEC[i].name;
        }
    }
}

static int32_t rank_of_sub(int32_t v) { return (v >= 0 && v < MAX_ENUM) ? sub_rank[v] : 2000 + v; }
static int32_t fam_of_sub(int32_t v)  { return (v >= 0 && v < MAX_ENUM) ? sub_fam[v] : -1; }
static int32_t fam_of_main(int32_t v) { return (v >= 0 && v < MAX_ENUM) ? main_fam[v] : -1; }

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

static int show_actives_on(void) {
    return dsl_get_bool(H, ME, "show_actives", 1) != 0;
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

/* ---- Option A card layout + 1-to-1 weapon-family column matching ---- */
static void set_strong_handle(uintptr_t *h, Obj o) {
    if (*h) {
        if (o && I.gch_target(*h) == o) return;
        I.gch_free(*h);
        *h = 0;
    }
    if (o) *h = I.gch_new(o, 0);
}

static void track_card(Obj card, Obj act_arr) {
    if (!alive(card)) return;
    int found = -1, free_slot = -1;
    for (int i = 0; i < n_cards; i++) {
        Obj c = h_cards[i] ? I.gch_target(h_cards[i]) : NULL;
        if (c == card) {
            found = i;
        } else if (!alive(c)) {
            if (h_cards[i]) { I.gch_free(h_cards[i]); h_cards[i] = 0; }
            if (h_card_act_arrs[i]) { I.gch_free(h_card_act_arrs[i]); h_card_act_arrs[i] = 0; }
            if (free_slot < 0) free_slot = i;
        }
    }
    if (found >= 0) {
        if (act_arr) set_strong_handle(&h_card_act_arrs[found], act_arr);
        return;
    }
    int slot = free_slot >= 0 ? free_slot : (n_cards < MAX_CARDS ? n_cards++ : -1);
    if (slot >= 0) {
        h_cards[slot] = I.gch_weak(card, 0);
        set_strong_handle(&h_card_act_arrs[slot], act_arr);
    }
}

static void set_slot_name(Obj slot, const char *name) {
    if (!is_slot(slot)) return;
    Obj s = name ? I.string_new(name) : NULL;
    void *a[1] = { s };
    invoke(M.slot_set, slot, a);
}

static void align_card_columns(Obj card, int show_act, int force) {
    if (!alive(card)) return;
    Obj holder = AT(card, O.card_holder, Obj);
    if (!alive(holder)) return;
    Obj main_list = AT(holder, O.holder_ord_main, Obj);
    Obj sub_list  = AT(holder, O.holder_ord_sub, Obj);
    Obj main_slots = AT(holder, O.holder_main, Obj);
    Obj sub_slots  = AT(holder, O.holder_sub, Obj);
    if (!main_list || !sub_list || !main_slots || !sub_slots) return;

    init_list_offsets(main_list);
    if (O.list_items < 0 || O.list_size < 0) return;

    int32_t nm = AT(main_list, O.list_size, int32_t);
    int32_t ns = AT(sub_list, O.list_size, int32_t);
    Obj m_arr = AT(main_list, O.list_items, Obj);
    Obj s_arr = AT(sub_list, O.list_items, Obj);
    if (!m_arr || !s_arr) return;
    if (nm < 0) nm = 0;
    if (ns < 0) ns = 0;
    if ((uintptr_t)nm > arr_len(m_arr)) nm = (int32_t)arr_len(m_arr);
    if ((uintptr_t)ns > arr_len(s_arr)) ns = (int32_t)arr_len(s_arr);

    int max_m = (int)arr_len(main_slots);
    int max_s = (int)arr_len(sub_slots);
    if (max_m > 8) max_m = 8;
    if (max_s > 8) max_s = 8;
    if (nm > max_m) nm = max_m;
    if (ns > max_s) ns = max_s;

    int32_t mv[8], sv[8];
    for (int i = 0; i < nm; i++) mv[i] = AT(m_arr, AHDR + i * 4, int32_t);
    for (int i = 0; i < ns; i++) sv[i] = AT(s_arr, AHDR + i * 4, int32_t);

    int32_t om[8], os[8];
    int nm_out = 0, ns_out = 0;
    if (!show_act) {
        /* When actives are hidden, show passives in pure canonical weapon-family order */
        for (int i = 0; i < nm; i++) om[nm_out++] = mv[i];
        for (int i = 0; i < ns; i++) os[ns_out++] = sv[i];
    } else {
        /* Pair matching weapon families into the same vertical column first (in canonical weapon-family order),
           then place any remaining unmatched actives and passives in canonical order to the right. */
        int used_m[8] = {0}, used_s[8] = {0};
        for (int i = 0; i < nm; i++) {
            int32_t mf = fam_of_main(mv[i]);
            if (mf < 0) continue;
            for (int j = 0; j < ns; j++) {
                if (!used_s[j] && fam_of_sub(sv[j]) == mf) {
                    used_m[i] = 1; used_s[j] = 1;
                    om[nm_out++] = mv[i];
                    os[ns_out++] = sv[j];
                    break;
                }
            }
        }
        for (int i = 0; i < nm; i++) if (!used_m[i]) om[nm_out++] = mv[i];
        for (int j = 0; j < ns; j++) if (!used_s[j]) os[ns_out++] = sv[j];
    }

    int changed = force;
    for (int i = 0; i < nm_out; i++) if (om[i] != mv[i]) changed = 1;
    for (int i = 0; i < ns_out; i++) if (os[i] != sv[i]) changed = 1;
    if (!changed) return;

    /* Verify every enum name is known before rewriting slots so we never drop an unknown future tree */
    for (int i = 0; i < nm_out; i++) if (om[i] < 0 || om[i] >= MAX_ENUM || !main_name[om[i]]) return;
    for (int i = 0; i < ns_out; i++) if (os[i] < 0 || os[i] >= MAX_ENUM || !sub_name[os[i]]) return;

    for (int i = 0; i < max_s; i++) {
        Obj slot = AT(sub_slots, AHDR + i * (int)sizeof(Obj), Obj);
        set_slot_name(slot, i < ns_out ? sub_name[os[i]] : NULL);
    }
    for (int i = 0; i < max_m; i++) {
        Obj slot = AT(main_slots, AHDR + i * (int)sizeof(Obj), Obj);
        set_slot_name(slot, i < nm_out ? main_name[om[i]] : NULL);
    }
    if (++n_card_pairs <= 5) {
        H->log(ME, "card columns paired (%d passives / %d actives, #%u)", ns_out, nm_out, n_card_pairs);
    }
}

static void apply_card_layout(Obj card, int show_act) {
    if (!alive(card)) return;
    Obj holder = AT(card, O.card_holder, Obj);
    Obj ctr = comp_tr(card);
    if (!alive(holder) || !alive(ctr)) return;

    Obj htr = comp_tr(holder);
    Obj act_tr = tr_find(ctr, "RP_ActiveHolder");
    Obj price_icon_tr = tr_find(ctr, "Img_PriceIcon");
    Obj price_txt = AT(card, O.card_price, Obj);
    Obj price_txt_tr = alive(price_txt) ? comp_tr(price_txt) : tr_find(ctr, "Txt_PriceValue");

    if (show_act) {
        /* Option A: keep exact 96px card height, nudge price +6px up, Passives full 32x32, Actives 22x22 below */
        set_rt_pos(price_icon_tr, 136.0f, 33.0f);
        set_rt_pos(price_txt_tr, 192.9f, -17.0f);
        set_rt_pos(htr, 189.0f, -1.0f);
        if (alive(act_tr)) {
            set_rt_pos(act_tr, 189.0f, -32.0f);
            set_go_active(comp_go(act_tr), 1);
        }
    } else {
        /* Passives only: restore exact vanilla positions and hide active mini-row */
        set_rt_pos(price_icon_tr, 136.0f, 27.0f);
        set_rt_pos(price_txt_tr, 192.9f, -23.0f);
        set_rt_pos(htr, 189.0f, -18.0f);
        if (alive(act_tr)) set_go_active(comp_go(act_tr), 0);
    }
}

static int valid_slot_arr(Obj arr) {
    if (!arr) return 0;
    uintptr_t n = arr_len(arr);
    if (n == 0 || n > 8) return 0;
    for (uintptr_t i = 0; i < n; i++) {
        Obj s = AT(arr, AHDR + i * sizeof(Obj), Obj);
        if (!is_slot(s)) return 0;
    }
    return 1;
}

static Obj build_act_arr_from_tr(Obj atr, int style_slots) {
    if (!alive(atr)) return NULL;
    Obj cnt_box = invoke(M.tr_count, atr, NULL);
    int32_t nch = cnt_box ? *(int32_t *)I.object_unbox(cnt_box) : 0;
    Obj slots[8];
    int ns = 0;
    for (int32_t i = 0; i < nch && ns < 8; i++) {
        int32_t idx = i;
        void *a_ch[1] = { &idx };
        Obj ch_tr = invoke(M.tr_child, atr, a_ch);
        Obj st = get_comp(ch_tr, K.slot);
        if (!is_slot(st)) continue;
        if (style_slots) {
            set_rt_size(ch_tr, 22.0f, 22.0f);
            Obj bg_img = get_comp(ch_tr, K.img);
            if (alive(bg_img)) set_gr_color(bg_img, 0.84f, 0.80f, 0.86f, 0.96f);
            Obj ic_img = AT(st, O.slot_icon, Obj);
            if (alive(ic_img)) {
                set_rt_size(comp_tr(ic_img), 16.0f, 16.0f);
                set_gr_color(ic_img, 0.95f, 0.95f, 0.95f, 1.0f);
            }
        }
        slots[ns++] = st;
    }
    if (ns <= 0) return NULL;
    Obj act_arr = I.array_new(K.slot, (uintptr_t)ns);
    if (act_arr) {
        for (int i = 0; i < ns; i++) wset(act_arr, AHDR + i * (int32_t)sizeof(Obj), slots[i]);
    }
    return act_arr;
}

static Obj setup_card_slots(Obj card) {
    Obj holder = AT(card, O.card_holder, Obj);
    if (!alive(holder)) return NULL;
    Obj main_arr = AT(holder, O.holder_main, Obj);
    Obj sub_arr = AT(holder, O.holder_sub, Obj);
    if (sub_arr && arr_len(sub_arr) > 0) {
        int same_arr_cls = main_arr && I.object_get_class(main_arr) == I.object_get_class(sub_arr);
        if (same_arr_cls && (arr_len(main_arr) == 0 || valid_slot_arr(main_arr))) {
            return main_arr;
        }
        /* Defensive recovery if _mainSkillTreeSlots ever lost a valid SkillTreeSlot[] */
        Obj ctr = comp_tr(card);
        Obj atr = alive(ctr) ? tr_find(ctr, "RP_ActiveHolder") : NULL;
        Obj act_arr = alive(atr) ? build_act_arr_from_tr(atr, 0) : NULL;
        if (!act_arr) act_arr = I.array_new(K.slot, 0);
        if (act_arr) wset(holder, O.holder_main, act_arr);
        H->log(ME, "candidate card active slots recovered (%llu slots)", (unsigned long long)arr_len(act_arr));
        return act_arr;
    }
    if (!main_arr || arr_len(main_arr) == 0) return NULL;

    /* 1. Route the original 3 full-size slots (32x32, icon 24x24) to Passive sub-skill trees */
    wset(holder, O.holder_sub, main_arr);

    /* 2. Clone holder GameObject as sibling RP_ActiveHolder with 3 smaller framed slots (22x22, icon 16x16) */
    Obj ctr = comp_tr(card);
    Obj hgo = comp_go(holder);
    Obj act_arr = NULL;
    if (alive(ctr)) {
        Obj atr = tr_find(ctr, "RP_ActiveHolder");
        if (!alive(atr) && alive(hgo)) {
            void *a_inst[2] = { hgo, ctr };
            Obj ago = invoke(M.obj_inst, NULL, a_inst);
            if (alive(ago)) {
                Obj aname = I.string_new("RP_ActiveHolder");
                if (aname) { void *a_nm[1] = { aname }; invoke(M.obj_name, ago, a_nm); }
                atr = go_tr(ago);
                Obj dup_holder = get_comp(atr, K.holder);
                if (alive(dup_holder)) {
                    void *a_d[1] = { dup_holder };
                    invoke(M.obj_destroy, NULL, a_d);
                }
                /* Exact x-center alignment under the 32x32 passive slots (centers at 16, 54, 92):
                   22x22 slots with padding.left=5 and spacing=16 -> centers at 16, 54, 92! */
                set_rt_size(atr, 116.6f, 22.0f);
                Obj hlg = get_comp(atr, K.hlg);
                if (alive(hlg)) {
                    float sp = 16.0f;
                    void *a_sp[1] = { &sp };
                    invoke(M.hlg_spacing, hlg, a_sp);
                    Obj pad = invoke(M.hlg_padding, hlg, NULL);
                    if (pad) {
                        int32_t pl = 5;
                        void *a_pl[1] = { &pl };
                        invoke(M.ro_left, pad, a_pl);
                    }
                }
                act_arr = build_act_arr_from_tr(atr, 1);
            }
        } else if (alive(atr)) {
            act_arr = build_act_arr_from_tr(atr, 0);
        }
    }
    if (!act_arr) act_arr = I.array_new(K.slot, 0);
    if (act_arr) wset(holder, O.holder_main, act_arr);

    if (++n_card_swaps <= 3) {
        H->log(ME, "candidate card configured: %llu passive slots + %llu mini active slots (#%u)",
               (unsigned long long)arr_len(main_arr), (unsigned long long)arr_len(act_arr), n_card_swaps);
    }
    return act_arr;
}

static void on_setting_changed(void *ud, const char *id) {
    (void)ud;
    if (id && strcmp(id, "show_actives") != 0) return;
    int show = show_actives_on();
    for (int i = 0; i < n_cards; i++) {
        Obj c = h_cards[i] ? I.gch_target(h_cards[i]) : NULL;
        if (alive(c)) {
            apply_card_layout(c, show);
            align_card_columns(c, show, 1);
        }
    }
    H->log(ME, "setting show_actives -> %d (updated active candidate cards)", show);
}

/* ---- runtime hooks ---- */
static void (*o_copy_sub)(Obj self, Obj source, Obj destination, const void *mi);
static void h_copy_sub(Obj self, Obj source, Obj destination, const void *mi) {
    o_copy_sub(self, source, destination, mi);
    if (!destination) return;
    init_list_offsets(destination);
    if (O.list_items < 0 || O.list_size < 0) return;
    int32_t n = AT(destination, O.list_size, int32_t);
    Obj items = AT(destination, O.list_items, Obj);
    if (!items || n <= 1 || (uintptr_t)n > arr_len(items)) return;
    /* Insertion sort in-place by exact weapon-family canonical rank (fixes Repel/Ranger/Wildfire/Frost/Evergreen order) */
    int32_t *a = (int32_t *)((char *)items + AHDR);
    int moved = 0;
    for (int32_t i = 1; i < n; i++) {
        int32_t key = a[i], rk = rank_of_sub(key);
        int32_t j = i - 1;
        while (j >= 0 && rank_of_sub(a[j]) > rk) {
            a[j + 1] = a[j];
            j--;
            moved = 1;
        }
        a[j + 1] = key;
    }
    if (moved && ++n_order_fixes <= 5) {
        H->log(ME, "fixed passive skill tree display order (%d trees, #%u)", n, n_order_fixes);
    }
}

static void (*o_card_set)(Obj self, Obj candidate, const void *mi);
static void h_card_set(Obj self, Obj candidate, const void *mi) {
    int show = show_actives_on();
    if (alive(self)) {
        Obj act_arr = setup_card_slots(self);
        track_card(self, act_arr);
        apply_card_layout(self, show);
    }
    o_card_set(self, candidate, mi);
    if (alive(self)) align_card_columns(self, show, 0);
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
    O.list_items = -1;
    O.list_size  = -1;
#define FN(v, n) *(void **)&I.v = H->il2cpp_fn(n)
    FN(object_get_class, "il2cpp_object_get_class");
    FN(class_get_parent, "il2cpp_class_get_parent");
    FN(class_get_field_from_name, "il2cpp_class_get_field_from_name");
    FN(field_get_offset, "il2cpp_field_get_offset");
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
    FN(wbarrier, "il2cpp_gc_wbarrier_set_field");
#undef FN
    for (void **f = (void **)&I; f < (void **)(&I + 1); f++) {
        if (!*f) { H->log(ME, "an il2cpp export is missing"); return 2; }
    }

    K.object  = H->find_class("UnityEngine", "Object");
    K.comp    = H->find_class("UnityEngine", "Component");
    K.go      = H->find_class("UnityEngine", "GameObject");
    K.tr      = H->find_class("UnityEngine", "Transform");
    K.rt      = H->find_class("UnityEngine", "RectTransform");
    K.img     = H->find_class("UnityEngine.UI", "Image");
    K.graphic = H->find_class("UnityEngine.UI", "Graphic");
    K.hlg     = H->find_class("UnityEngine.UI", "HorizontalLayoutGroup");
    K.rectoff = H->find_class("UnityEngine", "RectOffset");
    K.tex     = H->find_class("UnityEngine", "Texture2D");
    K.texture = H->find_class("UnityEngine", "Texture");
    K.sprite  = H->find_class("UnityEngine", "Sprite");
    K.color32 = H->find_class("UnityEngine", "Color32");
    K.card    = H->find_class("Refactor.UI", "SubUI_CandidateCard");
    K.holder  = H->find_class("Refactor.UI", "SubUI_RecruitSkillTreeHolder");
    K.slot    = H->find_class("Refactor.UI", "SkillTreeSlot");
    K.order   = H->find_class("Refactor.UI", "SkillTreeDisplayOrder");
    K.loader  = H->find_class("Refactor.Addressable", "GameResourceLoader");
    if (!K.object || !K.comp || !K.go || !K.tr || !K.rt || !K.img || !K.graphic || !K.hlg || !K.rectoff
        || !K.tex || !K.texture || !K.sprite || !K.color32 || !K.card || !K.holder || !K.slot || !K.order || !K.loader) {
        H->log(ME, "a required game class was not found");
        return 3;
    }

    O.cached_ptr      = foff(K.object, "m_CachedPtr");
    O.card_holder     = foff(K.card, "_skillTreeHolder");
    O.card_price      = foff(K.card, "_recruitPrice");
    O.holder_main     = foff(K.holder, "_mainSkillTreeSlots");
    O.holder_sub      = foff(K.holder, "_subSkillTreeSlots");
    O.holder_ord_main = foff(K.holder, "_orderedMainSkillTrees");
    O.holder_ord_sub  = foff(K.holder, "_orderedSubSkillTrees");
    O.slot_icon       = foff(K.slot, "_imgSkillTreeIcon");
    if (O.cached_ptr < 0 || O.card_holder < 0 || O.card_price < 0 || O.holder_main < 0 || O.holder_sub < 0
        || O.holder_ord_main < 0 || O.holder_ord_sub < 0 || O.slot_icon < 0) return 4;

    M.tex_ctor    = msig(K.tex, ".ctor", 4, "Int32,Int32,TextureFormat,Boolean");
    M.tex_set     = msig(K.tex, "SetPixels32", 1, "Color32[]");
    M.tex_apply   = msig(K.tex, "Apply", 0, NULL);
    M.tex_filter  = msig(K.texture, "set_filterMode", 1, NULL);
    M.tex_wrap    = msig(K.texture, "set_wrapMode", 1, NULL);
    M.spr_create  = msig(K.sprite, "Create", 4, "Texture2D,Rect,Vector2,Single");
    M.obj_hide    = msig(K.object, "set_hideFlags", 1, NULL);
    M.obj_name    = msig(K.object, "set_name", 1, "String");
    M.obj_inst    = msig(K.object, "Instantiate", 2, "Object,Transform");
    M.obj_destroy = msig(K.object, "Destroy", 1, "Object");
    M.comp_go     = msig(K.comp, "get_gameObject", 0, NULL);
    M.comp_tr     = msig(K.comp, "get_transform", 0, NULL);
    M.comp_get    = msig(K.comp, "GetComponent", 1, "Type");
    M.go_active   = msig(K.go, "SetActive", 1, "Boolean");
    M.go_tr       = msig(K.go, "get_transform", 0, NULL);
    M.tr_parent   = msig(K.tr, "get_parent", 0, NULL);
    M.tr_find     = msig(K.tr, "Find", 1, "String");
    M.tr_count    = msig(K.tr, "get_childCount", 0, NULL);
    M.tr_child    = msig(K.tr, "GetChild", 1, "Int32");
    M.rt_setpos   = msig(K.rt, "set_anchoredPosition", 1, "Vector2");
    M.rt_setsize  = msig(K.rt, "set_sizeDelta", 1, "Vector2");
    M.gr_color    = msig(K.graphic, "set_color", 1, "Color");
    M.hlg_spacing = msig(K.hlg, "set_spacing", 1, "Single");
    M.hlg_padding = msig(K.hlg, "get_padding", 0, NULL);
    M.ro_left     = msig(K.rectoff, "set_left", 1, "Int32");
    M.slot_set    = msig(K.slot, "SetSkillTree", 1, "String");
    if (!M.tex_ctor || !M.tex_set || !M.tex_apply || !M.tex_filter || !M.tex_wrap || !M.spr_create || !M.obj_hide
        || !M.obj_inst || !M.obj_destroy || !M.comp_go || !M.comp_tr || !M.comp_get || !M.go_active || !M.go_tr
        || !M.tr_find || !M.tr_count || !M.tr_child || !M.rt_setpos || !M.rt_setsize || !M.gr_color
        || !M.hlg_spacing || !M.hlg_padding || !M.ro_left || !M.slot_set) {
        return 5;
    }

    E.rgba32 = enum_v("UnityEngine", "TextureFormat", "RGBA32", 4);
    E.point  = enum_v("UnityEngine", "FilterMode", "Point", 0);
    E.clamp  = enum_v("UnityEngine", "TextureWrapMode", "Clamp", 1);
    E.keep   = enum_v("UnityEngine", "HideFlags", "DontUnloadUnusedAsset", 32);
    init_tree_tables();

    int r = H->hook_method(ME, "Refactor.UI", "SkillTreeDisplayOrder", "CopyOrderedSubSkillTrees", 2,
                           (void *)h_copy_sub, (void **)&o_copy_sub);
    if (r) { H->log(ME, "hook SkillTreeDisplayOrder.CopyOrderedSubSkillTrees failed (%d)", r); return 6; }

    r = H->hook_method(ME, "Refactor.UI", "SubUI_CandidateCard", "SetCard", 1,
                       (void *)h_card_set, (void **)&o_card_set);
    if (r) { H->log(ME, "hook SubUI_CandidateCard.SetCard failed (%d)", r); return 7; }

    r = H->hook_method(ME, "Refactor.Addressable", "GameResourceLoader", "LoadIcon", 2,
                       (void *)h_load_icon, (void **)&o_load_icon);
    if (r) { H->log(ME, "hook GameResourceLoader.LoadIcon failed (%d)", r); return 8; }

    r = H->hook_method(ME, "Refactor.Addressable", "GameResourceLoader", "LoadAffecterIcon", 1,
                       (void *)h_load_affecter, (void **)&o_load_affecter);
    if (r) { H->log(ME, "hook GameResourceLoader.LoadAffecterIcon failed (%d)", r); return 9; }

    r = H->hook_method(ME, "Refactor.Addressable", "GameResourceLoader", "LoadAffecterIconWithSkill", 1,
                       (void *)h_load_affecter_skill, (void **)&o_load_affecter_skill);
    if (r) { H->log(ME, "hook GameResourceLoader.LoadAffecterIconWithSkill failed (%d)", r); return 10; }

    if (DSL_HAS(H, settings_on_change)) H->settings_on_change(ME, on_setting_changed, NULL);

    H->log(ME, "recruit-passives ready (5 hooks: 17 passive icons + 17 inscription badges + Option A paired Recruit cards, show_actives=%d)",
           show_actives_on());
    return 0;
}
