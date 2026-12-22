// Debug Spawner (mod id debug-spawner, v0.2.1):
// Personal in-game debug & item/monster/affecter spawner built on native dsl_ui (window_std
// DSL_WIN_PANEL | DSL_WIN_SIZE) across game builds 25846389, 27316807, 27498443, and 27594528 (Mac arm64 + Win x64):
//
// - Native yellow/gold square icon button docked seamlessly into the top-right FactionManagementStaticUI
//   yellow button group (right beside Guide & System Menu, extending the bronze bezel by 48px and shifting
//   the 5 white icons + settler portraits cleanly left with zero overlap), ON by default, live-toggleable,
//   plus configurable hotkey (F8 / F9 / Backquote) ignoring text input focus.
// - Automatic Units Laboratory test world detection (7e57f167-xxxx-0xxx-... GUID marker): updates the docked
//   button tooltip to "Debug Lab (F8)", tags the panel header with [Units Lab], and opens right-aligned.
// - Zero FindObjectOfType polling (SCAN-RULE clean): captures ItemControlProcessor, SelectProcessor,
//   and DataApplier via 3 tiny ICF=1 passive hooks that unconditionally chain orig (T1h compliant).
// - Lazy one-time indexing of DataSheetManager tables (_itemTable, _skillTable, _affecterTable,
//   _unitTable, _textKeyTable) on first panel open (< 0.005 ms/frame when closed, SLOW-MOD clean).
// - 4 compact tabs (rows capped at 80 matches):
//   0. Items:         Search + category filter + qty (1/5/10/99) -> Add to Selected Inventory or Drop Tile.
//   1. Skills:        Search + Add/Remove skill on selected unit + Reset Cooldowns + Toggle Equip Bypass.
//   2. Unit & Status: Works on ANY selected unit (settler or monster): Full Heal, 50%/1 HP, Full Energy,
//                     Kill, quick combat affecters (Stun/Break/Fracture/Poison/Burn/Clear WaitAppear),
//                     searchable Affecter browser, and collapsible live stats readout.
//   3. World & Spawn: Searchable UnitTable spawner (Enemy/Ally/Neutral, x1/x3/x5) near selected unit,
//                     Safe Teleport Selected -> Cursor, and Return Party -> Base.
#define DSL_PLUGIN_API 7
#include "dsl_sdk.h"
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

DSL_PLUGIN();

static const DSLHost *H;
static DSLPlugin *ME;

typedef void *Obj;
typedef struct { uint32_t w[4]; } Guid16;
typedef struct { uint8_t has_value; uint8_t _pad[3]; uint32_t w[4]; } NullableGuid20;
typedef struct { int32_t x, y; } V2I;
typedef struct { float x, y; } V2F;
typedef struct { float x, y, z; } V3F;
typedef struct { float x, y, w, h; } Rect4F;
typedef struct { float r, g, b, a; } Color4F;
typedef struct { uint8_t r, g, b, a; } Color32;

_Static_assert(sizeof(Guid16) == 16, "Guid16 size");
_Static_assert(sizeof(NullableGuid20) == 20, "NullableGuid20 size");
_Static_assert(sizeof(Color32) == 4, "Color32 size");

#define AT(o, off, T) (*(T *)((char *)(o) + (off)))
#define AHDR 0x20

enum {
    KEY_BACKQUOTE = 96,
    KEY_F8        = 289,
    KEY_F9        = 290
};

enum {
    MAP_BASE    = 0,
    MAP_DUNGEON = 1
};

enum {
    FACTION_NEUTRAL = 0,
    FACTION_PLAYER  = 1,
    FACTION_ALLY    = 2,
    FACTION_ENEMY   = 3
};

enum {
    ITEM_MISC       = 0,
    ITEM_RESOURCE   = 1,
    ITEM_EQUIPMENT  = 2,
    ITEM_FOOD       = 3,
    ITEM_CONSUMABLE = 4,
    ITEM_AMMO       = 5
};

enum {
    STAT_MAX_HP_HEAD = 7,
    STAT_MAX_HP_BODY = 8,
    STAT_HP_HEAD     = 13,
    STAT_HP_BODY     = 14,
    STAT_ENERGY      = 15,
    STAT_MAX_HP_TOT  = 22,
    STAT_PHYS_ATK    = 23,
    STAT_ATK_SPD     = 24,
    STAT_MAG_ATK     = 27,
    STAT_HIT         = 29,
    STAT_DODGE       = 30,
    STAT_PHYS_RES    = 38,
    STAT_MAG_RES     = 39,
    STAT_MAX_ENERGY  = 41
};

/* ---- Settings (local, live-reloaded) ---- */
static int g_hotkey_code    = KEY_F8;
static int g_show_corner    = 1;
static int g_in_units_lab   = 0;
static int g_corner_lab_tag = -1;

/* ---- IL2CPP runtime exports ---- */
static struct {
    void *(*object_get_class)(Obj);
    Obj (*object_new)(void *);
    void *(*class_get_parent)(void *);
    void *(*class_get_field_from_name)(void *, const char *);
    void (*field_static_get_value)(void *, void *);
    void *(*class_get_methods)(void *, void **);
    const char *(*method_get_name)(void *);
    uint32_t (*method_get_param_count)(void *);
    void *(*method_get_param)(void *, uint32_t);
    char *(*type_get_name)(void *);
    void (*il_free)(void *);
    void *(*class_get_element_class)(void *);
    int32_t (*class_array_element_size)(void *);
    void *(*object_get_virtual_method)(Obj, void *);
    void (*wbarrier)(Obj, void **, Obj);
    const uint16_t *(*string_chars)(Obj);
    int32_t (*string_length)(Obj);
    Obj (*string_new)(const char *);
    uintptr_t (*gch_weak)(Obj, uint8_t);
    uintptr_t (*gch_new)(Obj, uint8_t);
    Obj (*gch_target)(uintptr_t);
    void (*gch_free)(uintptr_t);
    void *(*class_get_type)(void *);
    Obj (*type_get_object)(void *);
    Obj (*array_new)(void *, uintptr_t);
} I;

/* ---- Resolved classes ---- */
static struct {
    void *item_ctrl;
    void *select_proc;
    void *data_applier;
    void *runtime_dungeon;
    void *lifecycle_helper;
    void *unit_spawner;
    void *dsm;
    void *item_tdata;
    void *skill_tdata;
    void *aff_tdata;
    void *unit_tdata;
    void *text_tdata;
    void *key_disp;
    void *unity_input;
    void *unity_camera;
    void *u_object;
    void *u_comp;
    void *u_tr;
    void *u_rt;
    void *u_graphic;
    void *u_image;
    void *u_texture;
    void *u_tex2d;
    void *u_sprite;
    void *u_color32;
    void *faction_view;
    void *shortcut_view;
    void *unit_entity;
    void *entity_comp;
    void *comp_list;
    void *skill_comp;
    void *status_comp;
    void *status_reader;
    void *aff_comp;
    void *aff_apply_data;
    void *move_apply_data;
    void *tp_apply_data;
    void *dead_apply_data;
    void *iselect_iface;
    void *inmap_iface;
    void *ientity_iface;
    void *istatus_iface;
} K;

/* ---- Resolved field offsets ---- */
static struct {
    int32_t ic_cur_map, ic_inmaps, ic_lifecycle;
    int32_t lh_spawner;
    int32_t sp_select_data;
    int32_t da_map_data;
    int32_t dsm_item, dsm_skill, dsm_aff, dsm_unit, dsm_text;
    int32_t itd_key, itd_dev1, itd_type, itd_sub, itd_dur, itd_maxstack;
    int32_t std_key, std_dev, std_type;
    int32_t atd_key, atd_dev1, atd_maxstack, atd_hasdur;
    int32_t utd_key, utd_dev1, utd_faction;
    int32_t ttd_key, ttd_en;
    int32_t unit_guid, unit_key;
    int32_t ec_comps;
    int32_t sk_cooldowns, sk_gcd, sk_bypass;
    int32_t mad_target, mad_pos, mad_force, mad_logical, mad_prev;
    int32_t fmv_sys_btn;
    void *ec_instance_fld;
    void *dsm_instance_fld;
} O;

/* ---- Resolved MethodInfo* & code pointers ---- */
static struct {
    void *input_keydown_mi, *input_keydown_fn;
    void *input_mouse_mi, *input_mouse_fn;
    void *cam_main_mi, *cam_main_fn;
    void *cam_s2w_mi, *cam_s2w_fn;
    void *key_text_focus_mi, *key_text_focus_fn;
    void *ic_try_add_mi, *ic_try_add_fn;
    int ic_try_add_argc;
    void *ic_drop_mi, *ic_drop_fn;
    int ic_drop_argc;
    void *spawner_npc_mi, *spawner_npc_fn;
    void *da_apply_mi, *da_apply_fn;
    void *aad_ctor_mi, *aad_ctor_fn;
    void *mad_ctor_mi, *mad_ctor_fn;
    void *tpd_ctor_mi, *tpd_ctor_fn;
    void *dad_ctor_mi, *dad_ctor_fn;
    void *clist_get_all_mi, *clist_get_all_fn;
    void *clist_try_reader_mi, *clist_try_reader_fn;
    void *sr_get_val_mi, *sr_get_val_fn;
    void *sk_add_mi, *sk_add_fn;
    void *sk_rem_mi, *sk_rem_fn;
    void *st_get_mi, *st_get_fn;
    void *aff_sub_mi, *aff_sub_fn;
    void *unit_is_dead_mi, *unit_is_dead_fn;
    void *unit_faction_mi, *unit_faction_fn;
    /* Interface MethodInfo* */
    void *isel_get_all_mi;
    void *inmap_all_players_mi;
    void *inmap_get_lpos_mi;
    void *inmap_near_mov_mi;
    void *inmap_is_mov_mi;
    void *ient_get_guid_mi;
    void *ist_get_val_mi;
    void *ist_set_val_mi;
    /* Unity UI docking methods */
    void *obj_alive_mi, *obj_alive_fn;
    void *obj_hide_mi, *obj_hide_fn;
    void *comp_tr_mi, *comp_tr_fn;
    void *comp_get_mi, *comp_get_fn;
    void *tr_parent_mi, *tr_parent_fn;
    void *tr_find_mi, *tr_find_fn;
    void *tr_setsib_mi, *tr_setsib_fn;
    void *tr_ccount_mi, *tr_ccount_fn;
    void *tr_child_mi, *tr_child_fn;
    void *rt_getpos_mi, *rt_getpos_fn;
    void *rt_setpos_mi, *rt_setpos_fn;
    void *rt_getsz_mi, *rt_getsz_fn;
    void *rt_setsz_mi, *rt_setsz_fn;
    void *rt_amin_mi, *rt_amin_fn;
    void *rt_amax_mi, *rt_amax_fn;
    void *rt_piv_mi, *rt_piv_fn;
    void *img_getspr_mi, *img_getspr_fn;
    void *img_setspr_mi, *img_setspr_fn;
    void *img_type_mi, *img_type_fn;
    void *gr_color_mi, *gr_raycast_mi;
    void *tex_filter_mi, *tex_filter_fn;
    void *tex_wrap_mi, *tex_wrap_fn;
    void *tex2d_ctor_mi, *tex2d_ctor_fn;
    void *tex2d_setpx_mi, *tex2d_setpx_fn;
    void *tex2d_apply_mi, *tex2d_apply_fn;
    void *spr_create_mi, *spr_create_fn;
} M;

/* ---- Hook trampolines (3 tiny passive capture hooks) ---- */
typedef void (*fn_ctor0_t)(Obj self, void *mi);
typedef void (*fn_select_t)(Obj self, Obj list, void *mi);
typedef void (*fn_da_inject_t)(Obj self, Obj tasks, Obj passives, Obj dbs, void *mi);

static fn_ctor0_t orig_item_ctrl_ctor;
static fn_select_t orig_select_proc;
static fn_da_inject_t orig_da_inject;

/* ---- Live DI service weak handles ---- */
static uintptr_t g_item_ctrl_h    = 0;
static uintptr_t g_select_proc_h  = 0;
static uintptr_t g_applier_base_h = 0;
static uintptr_t g_applier_dung_h = 0;
static uintptr_t g_faction_view_h = 0;
static uintptr_t g_shortcut_view_h = 0;

/* ---- Top-right yellow icon bar docking state (FactionManagementStaticUI) ---- */
static const float DOCK_SHIFT = 48.0f;
static int g_dock_fmv_done = 0;
static int g_dock_psc_done = 0;
static int g_dock_world_frames = 0;
static int g_dock_tip_lab = -1;
static V2F g_orig_bg_pos   = { 0.0f, 0.0f };
static V2F g_orig_info_pos = { -380.0f, -28.0f };
static V2F g_orig_opt_pos  = { -110.0f, -39.0f };
static V2F g_orig_opt_sz   = { 110.0f, 78.0f };
static V2F g_orig_psc_sz   = { 340.0f, 192.0f };
static DSLObj g_dock_btn = NULL;
static DSLObj g_dock_ext = NULL;
static uintptr_t g_bug_tex_h   = 0;
static uintptr_t g_bug_spr_h   = 0;
static uintptr_t g_bazel_tex_h = 0;
static uintptr_t g_bazel_spr_h = 0;

/* ---- Cached table indices (lazily populated ONCE on first panel open) ---- */
typedef struct {
    char key[64];
    char name[72];
    int32_t item_type;
    int32_t sub_type;
    int32_t durability;
    int32_t max_stack;
} ItemRec;

typedef struct {
    char key[64];
    char name[72];
    int32_t skill_type;
} SkillRec;

typedef struct {
    char key[64];
    char name[72];
    int32_t max_stack;
    int has_duration;
} AffRec;

typedef struct {
    char key[64];
    char name[72];
    int32_t faction;
} UnitRec;

static int g_tables_loaded = 0;
static ItemRec  *g_items   = NULL; static int g_items_n   = 0;
static SkillRec *g_skills  = NULL; static int g_skills_n  = 0;
static AffRec   *g_affs    = NULL; static int g_affs_n    = 0;
static UnitRec  *g_units   = NULL; static int g_units_n   = 0;

/* ---- UI state ---- */
enum { TAB_ITEMS = 0, TAB_SKILLS = 1, TAB_UNIT = 2, TAB_WORLD = 3 };

static int g_open = 0;
static int g_tab  = TAB_ITEMS;
static int g_item_cat = 0;  /* 0=All,1=Weapons,2=Armor,3=Consumables,4=Elixirs/Souls,5=Materials */
static int g_item_qty = 1;
static int g_spawn_faction = FACTION_ENEMY;
static int g_spawn_cnt = 1;
static char g_search[96] = "";
static char g_status_msg[160] = "Ready — select a unit and pick an action.";

static DSLObj g_win = NULL;
static DSLObj g_tab_btns[4] = { NULL, NULL, NULL, NULL };
static DSLObj g_body = NULL;
static DSLObj g_target_lbl = NULL;
static DSLObj g_status_lbl = NULL;
static DSLObj g_search_field = NULL;
static DSLObj g_list_wrap = NULL;
static DSLObj g_scroll_content = NULL;
static DSLObj g_stats_lbl = NULL;
static DSLObj g_corner_win = NULL;
static DSLObj g_corner_btn = NULL;
static float  g_list_y = 0.0f;

static uint64_t g_last_search_poll = 0;
static uint64_t g_last_stat_poll = 0;

/* ---- Helpers ---- */
static inline void *obj_class(Obj o) { return o ? I.object_get_class(o) : NULL; }
static inline void wset(Obj o, int32_t off, Obj v) {
    void **p = (void **)((char *)o + off);
    if (I.wbarrier) I.wbarrier(o, p, v);
    else *p = v;
}
static inline int32_t arr_len(Obj arr) { return arr ? (int32_t)AT(arr, 0x18, uintptr_t) : 0; }

static Obj weak_get(uintptr_t *slot) {
    if (!slot || !*slot) return NULL;
    Obj o = I.gch_target(*slot);
    if (!o) { I.gch_free(*slot); *slot = 0; }
    return o;
}
static void weak_set(uintptr_t *slot, Obj obj) {
    if (!slot) return;
    if (*slot) {
        if (I.gch_target(*slot) == obj) return;
        I.gch_free(*slot);
        *slot = 0;
    }
    if (obj) *slot = I.gch_weak(obj, 0);
}
static void weak_clear(uintptr_t *slot) {
    if (slot && *slot) { I.gch_free(*slot); *slot = 0; }
}

static void cs_str_to_utf8(Obj s, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!s) return;
    int32_t len = I.string_length(s);
    const uint16_t *ch = I.string_chars(s);
    if (len <= 0 || !ch) return;
    size_t pos = 0;
    for (int32_t i = 0; i < len && pos + 1 < cap; i++) {
        uint16_t c = ch[i];
        if (c < 0x80) out[pos++] = (char)c;
        else if (c < 0x800 && pos + 2 < cap) {
            out[pos++] = (char)(0xC0 | (c >> 6));
            out[pos++] = (char)(0x80 | (c & 0x3F));
        } else if (pos + 3 < cap) {
            out[pos++] = (char)(0xE0 | (c >> 12));
            out[pos++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[pos++] = (char)(0x80 | (c & 0x3F));
        } else break;
    }
    out[pos] = 0;
}

static int ci_contains(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return 1;
    if (!hay || !hay[0]) return 0;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nlen) return 1;
    }
    return 0;
}

static void format_key_label(const char *key, char *out, size_t cap) {
    const char *s = key;
    if (strncmp(s, "ITEM_", 5) == 0) s += 5;
    else if (strncmp(s, "SKILL_", 6) == 0) s += 6;
    else if (strncmp(s, "AFFECTER_", 9) == 0) s += 9;
    else if (strncmp(s, "UNIT_", 5) == 0) s += 5;
    size_t pos = 0;
    for (size_t i = 0; s[i] && pos + 2 < cap; i++) {
        char c = s[i];
        if (c == '_') {
            out[pos++] = ' ';
        } else {
            if (i > 0 && isupper((unsigned char)c) && islower((unsigned char)s[i - 1])) {
                out[pos++] = ' ';
            }
            out[pos++] = c;
        }
    }
    out[pos] = 0;
}

/* ---- Interface dispatch & generic List/Dict helpers ---- */
typedef struct { void *klass, *iface_mi, *vmi, *fn; } VDisp;
#define MAX_VDISP 32
static VDisp g_vdisp[MAX_VDISP];
static int g_vdisp_n = 0;

static void *resolve_iface_fn(Obj obj, void *iface_mi, void **out_vmi) {
    if (!obj || !iface_mi) return NULL;
    void *cls = obj_class(obj);
    if (!cls) return NULL;
    for (int i = 0; i < g_vdisp_n; i++) {
        if (g_vdisp[i].klass == cls && g_vdisp[i].iface_mi == iface_mi) {
            *out_vmi = g_vdisp[i].vmi;
            return g_vdisp[i].fn;
        }
    }
    void *vmi = I.object_get_virtual_method(obj, iface_mi);
    void *fn = vmi ? H->method_address(vmi) : NULL;
    if (fn && g_vdisp_n < MAX_VDISP) {
        g_vdisp[g_vdisp_n++] = (VDisp){ cls, iface_mi, vmi, fn };
    }
    *out_vmi = vmi;
    return fn;
}

typedef struct { void *klass; int32_t o_items, o_size; } ListLay;
#define MAX_LL 24
static ListLay g_ll[MAX_LL];
static int g_ll_n = 0;

static const ListLay *get_list_lay(Obj list) {
    void *cls = obj_class(list);
    if (!cls) return NULL;
    for (int i = 0; i < g_ll_n; i++) if (g_ll[i].klass == cls) return &g_ll[i];
    int32_t oi = H->field_offset(cls, "_items");
    int32_t os = H->field_offset(cls, "_size");
    if (oi < 0 || os < 0) return NULL;
    int s = g_ll_n < MAX_LL ? g_ll_n++ : MAX_LL - 1;
    g_ll[s] = (ListLay){ cls, oi, os };
    return &g_ll[s];
}

static int32_t list_count(Obj list) {
    const ListLay *ll = list ? get_list_lay(list) : NULL;
    if (!ll) return 0;
    Obj items = AT(list, ll->o_items, Obj);
    int32_t sz = AT(list, ll->o_size, int32_t);
    int32_t cap = arr_len(items);
    return (sz > cap) ? cap : (sz < 0 ? 0 : sz);
}

static Obj list_get_obj(Obj list, int32_t idx) {
    const ListLay *ll = list ? get_list_lay(list) : NULL;
    if (!ll || idx < 0) return NULL;
    Obj items = AT(list, ll->o_items, Obj);
    int32_t sz = AT(list, ll->o_size, int32_t);
    if (!items || idx >= sz || idx >= arr_len(items)) return NULL;
    return AT(items, AHDR + idx * (int32_t)sizeof(Obj), Obj);
}

static Obj find_component_list(Obj ent) {
    if (!ent || !O.ec_instance_fld) return NULL;
    Obj ec = NULL;
    I.field_static_get_value(O.ec_instance_fld, &ec);
    if (!ec) return NULL;
    Obj dict = AT(ec, O.ec_comps, Obj);
    if (!dict) return NULL;
    void *dc = obj_class(dict);
    void *try_mi = H->find_method(dc, "TryGetValue", 2);
    void *try_fn = try_mi ? H->method_address(try_mi) : NULL;
    if (!try_fn) return NULL;
    typedef uint8_t (*fn_try_t)(Obj d, Obj k, Obj *out_v, void *mi);
    Obj clist = NULL;
    if (!((fn_try_t)try_fn)(dict, ent, &clist, try_mi)) return NULL;
    return clist;
}

static Obj find_entity_component(Obj ent, void *target_comp_cls) {
    if (!ent || !target_comp_cls) return NULL;
    Obj clist = find_component_list(ent);
    if (!clist) return NULL;
    typedef Obj (*fn_obj0_t)(Obj self, void *mi);
    Obj list = ((fn_obj0_t)M.clist_get_all_fn)(clist, M.clist_get_all_mi);
    int32_t n = list_count(list);
    for (int32_t i = 0; i < n; i++) {
        Obj c = list_get_obj(list, i);
        if (c && obj_class(c) == target_comp_cls) return c;
    }
    return NULL;
}

static Obj find_status_reader(Obj ent) {
    if (!ent || !M.clist_try_reader_fn) return NULL;
    Obj clist = find_component_list(ent);
    if (!clist) return NULL;
    typedef uint8_t (*fn_tr_t)(Obj self, int32_t comp_type, Obj *out_reader, void *mi);
    Obj reader = NULL;
    if (!((fn_tr_t)M.clist_try_reader_fn)(clist, 0 /* ComponentType.Status */, &reader, M.clist_try_reader_mi)) {
        return NULL;
    }
    return (reader && obj_class(reader) == K.status_reader) ? reader : NULL;
}

static Guid16 entity_guid(Obj ent) {
    Guid16 z = {{ 0, 0, 0, 0 }};
    if (!ent) return z;
    if (obj_class(ent) == K.unit_entity) return AT(ent, O.unit_guid, Guid16);
    void *vmi = NULL;
    void *fn = resolve_iface_fn(ent, M.ient_get_guid_mi, &vmi);
    typedef Guid16 (*fn_gg_t)(Obj e, void *mi);
    return fn ? ((fn_gg_t)fn)(ent, vmi) : z;
}

/* ---- Live game context readers ---- */
static int32_t current_map_type(void) {
    Obj ic = weak_get(&g_item_ctrl_h);
    return ic ? AT(ic, O.ic_cur_map, int32_t) : MAP_BASE;
}

static Obj current_inmap(void) {
    Obj ic = weak_get(&g_item_ctrl_h);
    if (!ic) return NULL;
    int32_t map = AT(ic, O.ic_cur_map, int32_t);
    Obj dict = AT(ic, O.ic_inmaps, Obj);
    if (!dict) return NULL;
    void *dc = obj_class(dict);
    void *try_mi = H->find_method(dc, "TryGetValue", 2);
    void *try_fn = try_mi ? H->method_address(try_mi) : NULL;
    if (!try_fn) return NULL;
    typedef uint8_t (*fn_try_i32_t)(Obj d, int32_t k, Obj *out_v, void *mi);
    Obj res = NULL;
    if (((fn_try_i32_t)try_fn)(dict, map, &res, try_mi)) return res;
    return NULL;
}

static Obj current_unit_spawner(void) {
    Obj ic = weak_get(&g_item_ctrl_h);
    Obj lh = ic ? AT(ic, O.ic_lifecycle, Obj) : NULL;
    return lh ? AT(lh, O.lh_spawner, Obj) : NULL;
}

static Obj current_data_applier(void) {
    int32_t map = current_map_type();
    Obj da = (map == MAP_DUNGEON) ? weak_get(&g_applier_dung_h) : weak_get(&g_applier_base_h);
    if (!da) da = weak_get(&g_applier_base_h);
    if (!da) da = weak_get(&g_applier_dung_h);
    return da;
}

/* Returns first selected UnitEntity, or NULL */
static Obj get_selected_unit(void) {
    Obj sp = weak_get(&g_select_proc_h);
    Obj sr = sp ? AT(sp, O.sp_select_data, Obj) : NULL;
    if (!sr) return NULL;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(sr, M.isel_get_all_mi, &vmi);
    if (!fn) return NULL;
    typedef Obj (*fn_get_all_t)(Obj self, void *mi);
    Obj list = ((fn_get_all_t)fn)(sr, vmi);
    int32_t n = list_count(list);
    for (int32_t i = 0; i < n; i++) {
        Obj e = list_get_obj(list, i);
        if (e && obj_class(e) == K.unit_entity) return e;
    }
    return NULL;
}

/* Fallback: first alive player unit (used for dropping items / anchoring monster spawn if none selected) */
static Obj get_fallback_player_unit(void) {
    Obj u = get_selected_unit();
    if (u) return u;
    Obj inmap = current_inmap();
    if (!inmap) return NULL;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(inmap, M.inmap_all_players_mi, &vmi);
    if (!fn) return NULL;
    typedef Obj (*fn_players_t)(Obj im, uint8_t include_dead, void *mi);
    Obj list = ((fn_players_t)fn)(inmap, 0, vmi);
    return list_count(list) > 0 ? list_get_obj(list, 0) : NULL;
}

static V2I entity_logical_pos(Obj inmap, Obj ent) {
    V2I z = { 0, 0 };
    if (!inmap || !ent) return z;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(inmap, M.inmap_get_lpos_mi, &vmi);
    if (!fn) return z;
    typedef V2I (*fn_lpos_t)(Obj im, Guid16 g, void *mi);
    return ((fn_lpos_t)fn)(inmap, entity_guid(ent), vmi);
}

static V2I near_movable_pos(Obj inmap, V2I pos) {
    if (!inmap) return pos;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(inmap, M.inmap_near_mov_mi, &vmi);
    if (!fn) return pos;
    typedef V2I (*fn_nm_t)(Obj im, V2I p, void *mi);
    return ((fn_nm_t)fn)(inmap, pos, vmi);
}

static uint8_t is_pos_movable(Obj inmap, V2I pos) {
    if (!inmap) return 0;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(inmap, M.inmap_is_mov_mi, &vmi);
    if (!fn) return 0;
    typedef uint8_t (*fn_im_t)(Obj im, V2I p, void *mi);
    return ((fn_im_t)fn)(inmap, pos, vmi);
}

/* ---- Lazy One-Time Table Indexing (DataSheetManager.Instance) ---- */
typedef struct { char key[72]; char en[72]; } TextEntry;

static int cmp_text_entry(const void *a, const void *b) {
    return strcmp(((const TextEntry *)a)->key, ((const TextEntry *)b)->key);
}

static const char *lookup_text(const TextEntry *tbl, int n, const char *key) {
    if (!tbl || n <= 0 || !key || !key[0]) return NULL;
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(tbl[mid].key, key);
        if (c == 0) return tbl[mid].en[0] ? tbl[mid].en : NULL;
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

static void resolve_display_name(const TextEntry *tx, int tx_n, const char *key,
                                 const char *prefix_try, Obj dev_comment, char *out, size_t cap) {
    const char *hit = lookup_text(tx, tx_n, key);
    if (!hit && prefix_try) {
        char buf[96];
        snprintf(buf, sizeof(buf), "%s%s", prefix_try, key);
        hit = lookup_text(tx, tx_n, buf);
    }
    if (hit) {
        snprintf(out, cap, "%s", hit);
        return;
    }
    /* Strip clean formatted key as deterministic English label */
    format_key_label(key, out, cap);
    if (!out[0] && dev_comment) cs_str_to_utf8(dev_comment, out, cap);
    if (!out[0]) snprintf(out, cap, "%s", key);
}

static Obj get_table_rows(Obj dsm, int32_t table_off) {
    if (!dsm || table_off < 0) return NULL;
    Obj tab = AT(dsm, table_off, Obj);
    if (!tab) return NULL;
    int32_t o_rows = H->field_offset(obj_class(tab), "tableDatas");
    return (o_rows >= 0) ? AT(tab, o_rows, Obj) : NULL;
}

static void ensure_tables_loaded(void) {
    if (g_tables_loaded) return;
    if (!O.dsm_instance_fld) return;
    Obj dsm = NULL;
    I.field_static_get_value(O.dsm_instance_fld, &dsm);
    if (!dsm) return;

    /* 1. Build temporary sorted TextKeyTable index for English names */
    TextEntry *tx = NULL;
    int tx_n = 0;
    Obj tx_rows = get_table_rows(dsm, O.dsm_text);
    int32_t tn = list_count(tx_rows);
    if (tn > 0) {
        tx = (TextEntry *)calloc((size_t)tn, sizeof(TextEntry));
        if (tx) {
            for (int32_t i = 0; i < tn; i++) {
                Obj r = list_get_obj(tx_rows, i);
                if (!r) continue;
                cs_str_to_utf8(AT(r, O.ttd_key, Obj), tx[tx_n].key, sizeof(tx[tx_n].key));
                cs_str_to_utf8(AT(r, O.ttd_en, Obj),  tx[tx_n].en,  sizeof(tx[tx_n].en));
                if (tx[tx_n].key[0] && tx[tx_n].en[0]) tx_n++;
            }
            if (tx_n > 1) qsort(tx, (size_t)tx_n, sizeof(TextEntry), cmp_text_entry);
        }
    }

    /* 2. Items */
    Obj it_rows = get_table_rows(dsm, O.dsm_item);
    int32_t in = list_count(it_rows);
    if (in > 0) {
        g_items = (ItemRec *)calloc((size_t)in, sizeof(ItemRec));
        if (g_items) {
            for (int32_t i = 0; i < in; i++) {
                Obj r = list_get_obj(it_rows, i);
                if (!r) continue;
                ItemRec *rec = &g_items[g_items_n];
                cs_str_to_utf8(AT(r, O.itd_key, Obj), rec->key, sizeof(rec->key));
                if (!rec->key[0]) continue;
                resolve_display_name(tx, tx_n, rec->key, "NAME_", AT(r, O.itd_dev1, Obj), rec->name, sizeof(rec->name));
                rec->item_type  = AT(r, O.itd_type, int32_t);
                rec->sub_type   = AT(r, O.itd_sub, int32_t);
                rec->durability = AT(r, O.itd_dur, int32_t);
                rec->max_stack  = AT(r, O.itd_maxstack, int32_t);
                g_items_n++;
            }
        }
    }

    /* 3. Skills */
    Obj sk_rows = get_table_rows(dsm, O.dsm_skill);
    int32_t sn = list_count(sk_rows);
    if (sn > 0) {
        g_skills = (SkillRec *)calloc((size_t)sn, sizeof(SkillRec));
        if (g_skills) {
            for (int32_t i = 0; i < sn; i++) {
                Obj r = list_get_obj(sk_rows, i);
                if (!r) continue;
                SkillRec *rec = &g_skills[g_skills_n];
                cs_str_to_utf8(AT(r, O.std_key, Obj), rec->key, sizeof(rec->key));
                if (!rec->key[0]) continue;
                resolve_display_name(tx, tx_n, rec->key, "NAME_", AT(r, O.std_dev, Obj), rec->name, sizeof(rec->name));
                rec->skill_type = AT(r, O.std_type, int32_t);
                g_skills_n++;
            }
        }
    }

    /* 4. Affecters */
    Obj af_rows = get_table_rows(dsm, O.dsm_aff);
    int32_t an = list_count(af_rows);
    if (an > 0) {
        g_affs = (AffRec *)calloc((size_t)an, sizeof(AffRec));
        if (g_affs) {
            for (int32_t i = 0; i < an; i++) {
                Obj r = list_get_obj(af_rows, i);
                if (!r) continue;
                AffRec *rec = &g_affs[g_affs_n];
                cs_str_to_utf8(AT(r, O.atd_key, Obj), rec->key, sizeof(rec->key));
                if (!rec->key[0]) continue;
                resolve_display_name(tx, tx_n, rec->key, "NAME_", AT(r, O.atd_dev1, Obj), rec->name, sizeof(rec->name));
                rec->max_stack    = AT(r, O.atd_maxstack, int32_t);
                rec->has_duration = AT(r, O.atd_hasdur, uint8_t) ? 1 : 0;
                g_affs_n++;
            }
        }
    }

    /* 5. Units */
    Obj un_rows = get_table_rows(dsm, O.dsm_unit);
    int32_t un = list_count(un_rows);
    if (un > 0) {
        g_units = (UnitRec *)calloc((size_t)un, sizeof(UnitRec));
        if (g_units) {
            for (int32_t i = 0; i < un; i++) {
                Obj r = list_get_obj(un_rows, i);
                if (!r) continue;
                UnitRec *rec = &g_units[g_units_n];
                cs_str_to_utf8(AT(r, O.utd_key, Obj), rec->key, sizeof(rec->key));
                if (!rec->key[0]) continue;
                resolve_display_name(tx, tx_n, rec->key, "NAME_", AT(r, O.utd_dev1, Obj), rec->name, sizeof(rec->name));
                rec->faction = AT(r, O.utd_faction, int32_t);
                g_units_n++;
            }
        }
    }

    free(tx);
    g_tables_loaded = 1;
    H->log(ME, "debug-spawner: indexed tables (items=%d skills=%d affecters=%d units=%d)",
           g_items_n, g_skills_n, g_affs_n, g_units_n);
}

/* ============================================================================
 * GAME ACTIONS (Items, Skills, Vitals/Affecters, Monsters, Safe Teleport)
 * ============================================================================ */

static void set_status(const char *msg) {
    snprintf(g_status_msg, sizeof(g_status_msg), "%s", msg ? msg : "");
    const DSLUi *ui = dsl_ui(H);
    if (ui && g_status_lbl) ui->set_text(g_status_lbl, g_status_msg);
}

static void action_give_item(int idx, int to_inv) {
    if (idx < 0 || idx >= g_items_n) return;
    Obj ic = weak_get(&g_item_ctrl_h);
    if (!ic) { set_status("ItemControlProcessor not captured yet (enter a world)."); return; }

    const ItemRec *it = &g_items[idx];
    Obj kstr = I.string_new(it->key);
    if (!kstr) return;
    int32_t map = current_map_type();
    float dur = (it->durability > 0) ? (float)it->durability : 100.0f;
    Guid16 zguid = {{ 0, 0, 0, 0 }};

    if (to_inv) {
        Obj u = get_selected_unit();
        if (!u) { set_status("Select a settler first to add to inventory."); return; }
        int32_t amt = g_item_qty;
        if (M.ic_try_add_argc == 10) {
            typedef void (*fn_add10_t)(Obj self, int32_t map, Obj ent, Obj key, Obj tags, int32_t *amt,
                                       float dur, uint8_t autofix, uint8_t ign_wt, uint8_t notice, Guid16 src, void *mi);
            ((fn_add10_t)M.ic_try_add_fn)(ic, map, u, kstr, NULL, &amt, dur, 0, 1, 0, zguid, M.ic_try_add_mi);
        } else {
            typedef void (*fn_add9_t)(Obj self, int32_t map, Obj ent, Obj key, Obj tags, int32_t *amt,
                                      float dur, uint8_t autofix, uint8_t ign_wt, uint8_t notice, void *mi);
            ((fn_add9_t)M.ic_try_add_fn)(ic, map, u, kstr, NULL, &amt, dur, 0, 1, 0, M.ic_try_add_mi);
        }
        char buf[160];
        snprintf(buf, sizeof(buf), "Inventory +%dx %s (rem=%d)", g_item_qty - amt, it->name, amt);
        set_status(buf);
    } else {
        Obj inmap = current_inmap();
        Obj anchor = get_fallback_player_unit();
        if (!inmap || !anchor) { set_status("No unit found for drop position."); return; }
        V2I pos = entity_logical_pos(inmap, anchor);
        if (M.ic_drop_argc == 8) {
            typedef Obj (*fn_drop8_t)(Obj self, int32_t map, V2I pos, Obj key, Obj tags, int32_t amt,
                                      float dur, uint8_t autofix, Guid16 src, void *mi);
            ((fn_drop8_t)M.ic_drop_fn)(ic, map, pos, kstr, NULL, g_item_qty, dur, 0, zguid, M.ic_drop_mi);
        } else {
            typedef Obj (*fn_drop7_t)(Obj self, int32_t map, V2I pos, Obj key, Obj tags, int32_t amt,
                                      float dur, uint8_t autofix, void *mi);
            ((fn_drop7_t)M.ic_drop_fn)(ic, map, pos, kstr, NULL, g_item_qty, dur, 0, M.ic_drop_mi);
        }
        char buf[160];
        snprintf(buf, sizeof(buf), "Dropped %dx %s at (%d,%d)", g_item_qty, it->name, pos.x, pos.y);
        set_status(buf);
    }
}

static void action_skill_mod(int idx, int add) {
    if (idx < 0 || idx >= g_skills_n) return;
    Obj u = get_selected_unit();
    if (!u) { set_status("Select a unit first."); return; }
    Obj sc = find_entity_component(u, K.skill_comp);
    if (!sc) { set_status("Selected unit has no SkillComponent."); return; }
    Obj kstr = I.string_new(g_skills[idx].key);
    if (!kstr) return;
    typedef void (*fn_sk_t)(Obj self, Obj key, void *mi);
    if (add) ((fn_sk_t)M.sk_add_fn)(sc, kstr, M.sk_add_mi);
    else ((fn_sk_t)M.sk_rem_fn)(sc, kstr, M.sk_rem_mi);
    char buf[160];
    snprintf(buf, sizeof(buf), "%s skill: %s", add ? "Added" : "Removed", g_skills[idx].name);
    set_status(buf);
}

static void action_reset_cooldowns(void) {
    Obj u = get_selected_unit();
    if (!u) { set_status("Select a unit first."); return; }
    Obj sc = find_entity_component(u, K.skill_comp);
    if (!sc) { set_status("No SkillComponent."); return; }
    Obj cds = AT(sc, O.sk_cooldowns, Obj);
    if (cds) {
        void *clr_mi = H->find_method(obj_class(cds), "Clear", 0);
        void *clr_fn = clr_mi ? H->method_address(clr_mi) : NULL;
        if (clr_fn) ((fn_ctor0_t)clr_fn)(cds, clr_mi);
    }
    AT(sc, O.sk_gcd, float) = 0.0f;
    set_status("Reset all skill cooldowns + GCD on selected unit.");
}

static void action_toggle_equip_bypass(void) {
    Obj u = get_selected_unit();
    if (!u) { set_status("Select a unit first."); return; }
    Obj sc = find_entity_component(u, K.skill_comp);
    if (!sc) { set_status("No SkillComponent."); return; }
    Obj list = AT(sc, O.sk_bypass, Obj);
    if (!list) return;
    Obj key = I.string_new("EquipBypass_All");
    if (!key) return;
    void *lc = obj_class(list);
    void *has_mi = H->find_method(lc, "Contains", 1);
    void *has_fn = has_mi ? H->method_address(has_mi) : NULL;
    void *add_mi = H->find_method(lc, "Add", 1);
    void *add_fn = add_mi ? H->method_address(add_mi) : NULL;
    void *rem_mi = H->find_method(lc, "Remove", 1);
    void *rem_fn = rem_mi ? H->method_address(rem_mi) : NULL;
    if (!has_fn || !add_fn || !rem_fn) return;
    typedef uint8_t (*fn_has_t)(Obj l, Obj s, void *mi);
    typedef void (*fn_add_t)(Obj l, Obj s, void *mi);
    if (((fn_has_t)has_fn)(list, key, has_mi)) {
        ((fn_has_t)rem_fn)(list, key, rem_mi);
        set_status("EquipBypass_All OFF on selected unit.");
    } else {
        ((fn_add_t)add_fn)(list, key, add_mi);
        set_status("EquipBypass_All ON (can cast any skill with any weapon).");
    }
}

static float status_get_val(Obj sc, int32_t stat_type) {
    if (!sc) return 0.0f;
    typedef Obj (*fn_gs_t)(Obj self, int32_t st, void *mi);
    Obj ist = ((fn_gs_t)M.st_get_fn)(sc, stat_type, M.st_get_mi);
    if (!ist) return 0.0f;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(ist, M.ist_get_val_mi, &vmi);
    typedef float (*fn_f0_t)(Obj self, void *mi);
    return fn ? ((fn_f0_t)fn)(ist, vmi) : 0.0f;
}

static void status_set_val(Obj sc, int32_t stat_type, float val) {
    if (!sc) return;
    typedef Obj (*fn_gs_t)(Obj self, int32_t st, void *mi);
    Obj ist = ((fn_gs_t)M.st_get_fn)(sc, stat_type, M.st_get_mi);
    if (!ist) return;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(ist, M.ist_set_val_mi, &vmi);
    typedef void (*fn_sv_t)(Obj self, float v, void *mi);
    if (fn) ((fn_sv_t)fn)(ist, val, vmi);
}

static float status_read_final(Obj sr, Obj sc, int32_t stat_type) {
    if (sr && M.sr_get_val_fn) {
        typedef float (*fn_srg_t)(Obj self, int32_t st, void *mi);
        return ((fn_srg_t)M.sr_get_val_fn)(sr, stat_type, M.sr_get_val_mi);
    }
    return status_get_val(sc, stat_type);
}

static void action_set_hp_pct(float pct, int full_energy) {
    Obj u = get_selected_unit();
    if (!u) { set_status("Select a unit first."); return; }
    Obj sc = find_entity_component(u, K.status_comp);
    if (!sc) { set_status("Selected unit has no StatusComponent."); return; }
    Obj sr = find_status_reader(u);
    if (full_energy) {
        float max_en = status_read_final(sr, sc, STAT_MAX_ENERGY);
        if (max_en <= 0.0f) max_en = 100.0f;
        status_set_val(sc, STAT_ENERGY, max_en);
        set_status("Restored Energy to max on selected unit.");
        return;
    }
    float mh = status_read_final(sr, sc, STAT_MAX_HP_HEAD);
    float mb = status_read_final(sr, sc, STAT_MAX_HP_BODY);
    if (pct < 0.0f) {
        /* 1 HP mode */
        status_set_val(sc, STAT_HP_HEAD, mh > 0.0f ? 1.0f : 0.0f);
        status_set_val(sc, STAT_HP_BODY, 1.0f);
        set_status("Set selected unit to 1 HP.");
    } else if (pct == 0.0f) {
        status_set_val(sc, STAT_HP_HEAD, 0.0f);
        status_set_val(sc, STAT_HP_BODY, 0.0f);
        Obj da = current_data_applier();
        Obj dad = (da && K.dead_apply_data) ? I.object_new(K.dead_apply_data) : NULL;
        if (dad) {
            typedef void (*fn_dad_t)(Obj self, Obj tgt, Obj key, void *mi);
            typedef void (*fn_apply_t)(Obj self, Obj root, Obj sim, void *mi);
            ((fn_dad_t)M.dad_ctor_fn)(dad, u, NULL, M.dad_ctor_mi);
            ((fn_apply_t)M.da_apply_fn)(da, dad, NULL, M.da_apply_mi);
            set_status("Killed selected unit (0 HP + DeadApplyData).");
        } else {
            set_status("Set HP to 0 (DataApplier not ready for DeadApplyData).");
        }
    } else {
        status_set_val(sc, STAT_HP_HEAD, mh * pct);
        status_set_val(sc, STAT_HP_BODY, mb * pct);
        char buf[96];
        snprintf(buf, sizeof(buf), "Set selected unit HP to %.0f%%.", pct * 100.0f);
        set_status(buf);
    }
}

static void action_affecter(const char *key, int stack, float duration, int apply) {
    Obj u = get_selected_unit();
    if (!u) { set_status("Select a unit first."); return; }
    Obj kstr = I.string_new(key);
    if (!kstr) return;
    if (!apply) {
        Obj ac = find_entity_component(u, K.aff_comp);
        if (!ac) { set_status("No AffecterComponent."); return; }
        typedef void (*fn_sub_t)(Obj self, Obj k, int32_t st, void *mi);
        ((fn_sub_t)M.aff_sub_fn)(ac, kstr, 9999, M.aff_sub_mi);
        char buf[160];
        snprintf(buf, sizeof(buf), "Removed affecter %s", key);
        set_status(buf);
        return;
    }
    Obj da = current_data_applier();
    if (!da) { set_status("DataApplier not captured yet."); return; }
    Obj aad = I.object_new(K.aff_apply_data);
    if (!aad) return;
    typedef void (*fn_aad_t)(Obj self, Obj tgt, Obj k, int32_t st, float dur, uint8_t vfx, Obj usr, void *mi);
    ((fn_aad_t)M.aad_ctor_fn)(aad, u, kstr, stack, duration, 1, u, M.aad_ctor_mi);
    typedef void (*fn_apply_t)(Obj self, Obj root, Obj sim, void *mi);
    ((fn_apply_t)M.da_apply_fn)(da, aad, NULL, M.da_apply_mi);
    char buf[160];
    snprintf(buf, sizeof(buf), "Applied %s (x%d, %.0fs)", key, stack, duration);
    set_status(buf);
}

static void action_spawn_unit(int idx) {
    if (idx < 0 || idx >= g_units_n) return;
    Obj sp = current_unit_spawner();
    Obj inmap = current_inmap();
    Obj anchor = get_fallback_player_unit();
    if (!sp || !inmap || !anchor) { set_status("UnitSpawner or map not ready."); return; }
    V2I base_pos = entity_logical_pos(inmap, anchor);
    int32_t map = current_map_type();
    Obj kstr = I.string_new(g_units[idx].key);
    if (!kstr) return;
    NullableGuid20 none_guid;
    memset(&none_guid, 0, sizeof(none_guid));
    typedef Obj (*fn_spawn_t)(Obj self, int32_t map, Obj key, V2I pos, int32_t faction,
                              NullableGuid20 def_guid, Obj add_aff, NullableGuid20 summoner, void *mi);
    int spawned = 0;
    for (int i = 0; i < g_spawn_cnt; i++) {
        V2I p = { base_pos.x + (i % 3) - 1, base_pos.y + (i / 3) + 1 };
        V2I valid = near_movable_pos(inmap, p);
        if (((fn_spawn_t)M.spawner_npc_fn)(sp, map, kstr, valid, g_spawn_faction, none_guid, NULL, none_guid, M.spawner_npc_mi)) {
            spawned++;
        }
    }
    const char *fnm = (g_spawn_faction == FACTION_ENEMY) ? "Enemy" : (g_spawn_faction == FACTION_ALLY ? "Ally" : "Neutral");
    char buf[160];
    snprintf(buf, sizeof(buf), "Spawned %dx %s (%s)", spawned, g_units[idx].name, fnm);
    set_status(buf);
}

static void action_teleport_to_cursor(void) {
    Obj u = get_selected_unit();
    Obj inmap = current_inmap();
    Obj da = current_data_applier();
    if (!u || !inmap || !da) { set_status("Select a unit first."); return; }
    typedef Obj (*fn_cam0_t)(void *mi);
    typedef V3F (*fn_mpos_t)(void *mi);
    typedef V3F (*fn_s2w_t)(Obj cam, V3F p, void *mi);
    Obj cam = ((fn_cam0_t)M.cam_main_fn)(M.cam_main_mi);
    if (!cam) { set_status("Main camera not found."); return; }
    V3F mp = ((fn_mpos_t)M.input_mouse_fn)(M.input_mouse_mi);
    V3F wp = ((fn_s2w_t)M.cam_s2w_fn)(cam, mp, M.cam_s2w_mi);
    V2I want = { (int32_t)floorf(wp.x + 0.5f), (int32_t)floorf(wp.y + 0.5f) };
    V2I safe = is_pos_movable(inmap, want) ? want : near_movable_pos(inmap, want);
    if (!is_pos_movable(inmap, safe)) { set_status("No movable tile near cursor."); return; }

    V2I prev = entity_logical_pos(inmap, u);
    Obj mad = I.object_new(K.move_apply_data);
    if (!mad) return;
    ((fn_ctor0_t)M.mad_ctor_fn)(mad, M.mad_ctor_mi);
    wset(mad, O.mad_target, u);
    AT(mad, O.mad_pos, V2F)     = (V2F){ (float)safe.x, (float)safe.y };
    AT(mad, O.mad_force, uint8_t)   = 1;
    AT(mad, O.mad_logical, uint8_t) = 1;
    if (O.mad_prev >= 0) AT(mad, O.mad_prev, V2I) = prev;
    typedef void (*fn_apply_t)(Obj self, Obj root, Obj sim, void *mi);
    ((fn_apply_t)M.da_apply_fn)(da, mad, NULL, M.da_apply_mi);
    char buf[128];
    snprintf(buf, sizeof(buf), "Teleported unit to (%d, %d).", safe.x, safe.y);
    set_status(buf);
}

static void action_return_to_base(void) {
    if (current_map_type() != MAP_DUNGEON) { set_status("Already in Base."); return; }
    Obj inmap = current_inmap();
    Obj da = current_data_applier();
    if (!inmap || !da) { set_status("Map or DataApplier not ready."); return; }
    void *vmi = NULL;
    void *fn = resolve_iface_fn(inmap, M.inmap_all_players_mi, &vmi);
    if (!fn) return;
    typedef Obj (*fn_players_t)(Obj im, uint8_t include_dead, void *mi);
    Obj players = ((fn_players_t)fn)(inmap, 0, vmi);
    if (list_count(players) <= 0) { set_status("No alive settlers to return."); return; }
    Obj owner = list_get_obj(players, 0);
    Obj tp = I.object_new(K.tp_apply_data);
    if (!tp) return;
    typedef void (*fn_tp_t)(Obj self, Obj owner, Obj players, int32_t from, int32_t to, void *mi);
    ((fn_tp_t)M.tpd_ctor_fn)(tp, owner, players, MAP_DUNGEON, MAP_BASE, M.tpd_ctor_mi);
    typedef void (*fn_apply_t)(Obj self, Obj root, Obj sim, void *mi);
    ((fn_apply_t)M.da_apply_fn)(da, tp, NULL, M.da_apply_mi);
    set_status("Returning party to Base...");
}

/* ============================================================================
 * NATIVE dsl_ui PANEL
 * ============================================================================ */

static void rebuild_tab_body(void);
static void rebuild_scroll_list(void);
static void close_panel(void *ud);

static void cb_tab(void *ud, DSLObj w) {
    (void)w;
    g_tab = (int)(intptr_t)ud;
    g_search[0] = 0;
    rebuild_tab_body();
}

static void cb_item_cat(void *ud, DSLObj w) { (void)w; g_item_cat = (int)(intptr_t)ud; rebuild_tab_body(); }
static void cb_item_qty(void *ud, DSLObj w) { (void)w; g_item_qty = (int)(intptr_t)ud; rebuild_tab_body(); }
static void cb_spawn_fac(void *ud, DSLObj w) { (void)w; g_spawn_faction = (int)(intptr_t)ud; rebuild_tab_body(); }
static void cb_spawn_cnt(void *ud, DSLObj w) { (void)w; g_spawn_cnt = (int)(intptr_t)ud; rebuild_tab_body(); }
static void cb_section_relayout(void *ud, DSLObj hdr, int open) { (void)ud; (void)hdr; (void)open; rebuild_tab_body(); }

static void cb_item_inv(void *ud, DSLObj w)  { (void)w; action_give_item((int)(intptr_t)ud, 1); }
static void cb_item_drop(void *ud, DSLObj w) { (void)w; action_give_item((int)(intptr_t)ud, 0); }
static void cb_sk_add(void *ud, DSLObj w)    { (void)w; action_skill_mod((int)(intptr_t)ud, 1); }
static void cb_sk_rem(void *ud, DSLObj w)    { (void)w; action_skill_mod((int)(intptr_t)ud, 0); }
static void cb_sk_cd(void *ud, DSLObj w)     { (void)ud; (void)w; action_reset_cooldowns(); }
static void cb_sk_byp(void *ud, DSLObj w)    { (void)ud; (void)w; action_toggle_equip_bypass(); }
static void cb_hp_100(void *ud, DSLObj w)    { (void)ud; (void)w; action_set_hp_pct(1.0f, 0); }
static void cb_hp_50(void *ud, DSLObj w)     { (void)ud; (void)w; action_set_hp_pct(0.5f, 0); }
static void cb_hp_1(void *ud, DSLObj w)      { (void)ud; (void)w; action_set_hp_pct(-1.0f, 0); }
static void cb_en_100(void *ud, DSLObj w)    { (void)ud; (void)w; action_set_hp_pct(1.0f, 1); }
static void cb_kill(void *ud, DSLObj w)      { (void)ud; (void)w; action_set_hp_pct(0.0f, 0); }
static void cb_qaff_stun(void *ud, DSLObj w) { (void)ud; (void)w; action_affecter("AFFECTER_Stun", 1, 3.0f, 1); }
static void cb_qaff_brk(void *ud, DSLObj w)  { (void)ud; (void)w; action_affecter("AFFECTER_Break", 1, 10.0f, 1); }
static void cb_qaff_frc(void *ud, DSLObj w)  { (void)ud; (void)w; action_affecter("AFFECTER_Fracture", 1, 10.0f, 1); }
static void cb_qaff_psn(void *ud, DSLObj w)  { (void)ud; (void)w; action_affecter("AFFECTER_Poison", 1, 10.0f, 1); }
static void cb_qaff_brn(void *ud, DSLObj w)  { (void)ud; (void)w; action_affecter("AFFECTER_Burn", 1, 10.0f, 1); }
static void cb_qaff_clr(void *ud, DSLObj w)  { (void)ud; (void)w; action_affecter("AFFECTER_WaitForAppearFX", 1, 0.0f, 0); }
static void cb_aff_add(void *ud, DSLObj w)   { (void)w; int i = (int)(intptr_t)ud; if (i >= 0 && i < g_affs_n) action_affecter(g_affs[i].key, 1, 10.0f, 1); }
static void cb_aff_rem(void *ud, DSLObj w)   { (void)w; int i = (int)(intptr_t)ud; if (i >= 0 && i < g_affs_n) action_affecter(g_affs[i].key, 1, 0.0f, 0); }
static void cb_spawn(void *ud, DSLObj w)     { (void)w; action_spawn_unit((int)(intptr_t)ud); }
static void cb_tp_cur(void *ud, DSLObj w)    { (void)ud; (void)w; action_teleport_to_cursor(); }
static void cb_ret_base(void *ud, DSLObj w)  { (void)ud; (void)w; action_return_to_base(); }

static void cb_search_submit(void *ud, DSLObj f) {
    (void)ud;
    const DSLUi *ui = dsl_ui(H);
    if (!ui || !f) return;
    char buf[96] = "";
    ui->field_get(f, buf, sizeof(buf));
    if (strcmp(buf, g_search) != 0) {
        snprintf(g_search, sizeof(g_search), "%s", buf);
        rebuild_scroll_list();
    }
}

static int item_matches_cat(const ItemRec *it, int cat) {
    if (cat == 0) return 1;
    if (cat == 1) return it->sub_type > 100 && it->sub_type < 199; /* Weapons */
    if (cat == 2) return it->sub_type > 300 && it->sub_type < 399; /* Armor/Shield */
    if (cat == 3) return it->item_type == ITEM_CONSUMABLE || it->item_type == ITEM_FOOD;
    if (cat == 4) return strstr(it->key, "Elixir") != NULL || strstr(it->key, "Soul") != NULL || strstr(it->key, "ManaStone") != NULL;
    if (cat == 5) return it->item_type == ITEM_RESOURCE || it->item_type == ITEM_MISC || it->item_type == ITEM_AMMO;
    return 1;
}

static int is_units_lab_guid(const char *guid) {
    if (!guid || strlen(guid) < 15) return 0;
    static const char pfx[] = "7e57f167-";
    for (int i = 0; i < 9; i++) {
        if (tolower((unsigned char)guid[i]) != pfx[i]) return 0;
    }
    return guid[14] == '0';
}

static void refresh_target_and_stats(void) {
    const DSLUi *ui = dsl_ui(H);
    if (!ui || !g_open) return;

    Obj u = get_selected_unit();
    const char *mname = (current_map_type() == MAP_DUNGEON) ? "Dungeon" : "Base";
    const char *lab_sfx = g_in_units_lab ? "  [Units Lab]" : "";
    char tbuf[160];
    if (u) {
        char ukey[64];
        cs_str_to_utf8(AT(u, O.unit_key, Obj), ukey, sizeof(ukey));
        int32_t fac = ((int32_t (*)(Obj, void *))M.unit_faction_fn)(u, M.unit_faction_mi);
        const char *fnm = (fac == FACTION_PLAYER) ? "Player" : (fac == FACTION_ENEMY ? "Enemy" : (fac == FACTION_ALLY ? "Ally" : "Other"));
        snprintf(tbuf, sizeof(tbuf), "Target: %s (%s)  |  Map: %s%s", ukey[0] ? ukey : "Unit", fnm, mname, lab_sfx);
    } else {
        snprintf(tbuf, sizeof(tbuf), "Target: (none selected)  |  Map: %s%s", mname, lab_sfx);
    }
    if (g_target_lbl) ui->set_text(g_target_lbl, tbuf);

    if (g_tab == TAB_UNIT && g_stats_lbl) {
        if (!u) {
            ui->set_text(g_stats_lbl, "Select any unit (settler or monster) to inspect stats.");
        } else {
            Obj sc = find_entity_component(u, K.status_comp);
            Obj sr = find_status_reader(u);
            if (sr || sc) {
                char sbuf[256];
                snprintf(sbuf, sizeof(sbuf),
                         "HP Head/Body: %.0f/%.0f + %.0f/%.0f  |  Energy: %.0f/%.0f\n"
                         "PAP: %.0f  MAP: %.0f  PhysRes: %.0f  MagRes: %.0f  Hit: %.0f  Dodge: %.0f",
                         status_read_final(sr, sc, STAT_HP_HEAD), status_read_final(sr, sc, STAT_MAX_HP_HEAD),
                         status_read_final(sr, sc, STAT_HP_BODY), status_read_final(sr, sc, STAT_MAX_HP_BODY),
                         status_read_final(sr, sc, STAT_ENERGY),  status_read_final(sr, sc, STAT_MAX_ENERGY),
                         status_read_final(sr, sc, STAT_PHYS_ATK), status_read_final(sr, sc, STAT_MAG_ATK),
                         status_read_final(sr, sc, STAT_PHYS_RES), status_read_final(sr, sc, STAT_MAG_RES),
                         status_read_final(sr, sc, STAT_HIT),      status_read_final(sr, sc, STAT_DODGE));
                ui->set_text(g_stats_lbl, sbuf);
            }
        }
    }
}

#define MAX_SHOWN_ROWS 80

static void rebuild_scroll_list(void) {
    const DSLUi *ui = dsl_ui(H);
    if (!ui || !g_body) return;
    if (g_list_wrap) { ui->destroy(g_list_wrap); g_list_wrap = NULL; }
    g_scroll_content = NULL;

    float scroll_h = 468.0f - g_list_y;
    if (scroll_h < 60.0f) scroll_h = 60.0f;
    g_list_wrap = ui->panel(g_body, 8, g_list_y, 520, scroll_h, 0x16141AFF);
    if (!g_list_wrap) return;
    g_scroll_content = ui->scroll(g_list_wrap, 0, 0, 520, scroll_h);
    if (!g_scroll_content) return;

    float ry = 4.0f;
    int shown = 0, total = 0;

    if (g_tab == TAB_ITEMS) {
        for (int i = 0; i < g_items_n; i++) {
            if (!item_matches_cat(&g_items[i], g_item_cat)) continue;
            if (!ci_contains(g_items[i].name, g_search) && !ci_contains(g_items[i].key, g_search)) continue;
            total++;
            if (shown >= MAX_SHOWN_ROWS) continue;
            ui->text(g_scroll_content, 6, ry + 3, 336, 24, g_items[i].name, 15, DSL_TXT_LEFT, 0xEAE4D8FF);
            ui->button(g_scroll_content, 346, ry, 80, 26, "To Inv", cb_item_inv, (void *)(intptr_t)i);
            ui->button(g_scroll_content, 430, ry, 74, 26, "Drop", cb_item_drop, (void *)(intptr_t)i);
            ry += 30.0f;
            shown++;
        }
        if (total > MAX_SHOWN_ROWS) {
            char hint[96];
            snprintf(hint, sizeof(hint), "Showing %d / %d matches — type to refine search.", shown, total);
            ui->text(g_scroll_content, 6, ry + 4, 496, 24, hint, 14, DSL_TXT_CENTER, 0xC8A878FF);
            ry += 28.0f;
        }
    } else if (g_tab == TAB_SKILLS) {
        for (int i = 0; i < g_skills_n; i++) {
            if (!ci_contains(g_skills[i].name, g_search) && !ci_contains(g_skills[i].key, g_search)) continue;
            total++;
            if (shown >= MAX_SHOWN_ROWS) continue;
            ui->text(g_scroll_content, 6, ry + 3, 352, 24, g_skills[i].name, 15, DSL_TXT_LEFT, 0xEAE4D8FF);
            ui->button(g_scroll_content, 362, ry, 68, 26, "+Add", cb_sk_add, (void *)(intptr_t)i);
            ui->button(g_scroll_content, 434, ry, 70, 26, "-Rem", cb_sk_rem, (void *)(intptr_t)i);
            ry += 30.0f;
            shown++;
        }
        if (total > MAX_SHOWN_ROWS) {
            char hint[96];
            snprintf(hint, sizeof(hint), "Showing %d / %d skills — refine search.", shown, total);
            ui->text(g_scroll_content, 6, ry + 4, 496, 24, hint, 14, DSL_TXT_CENTER, 0xC8A878FF);
            ry += 28.0f;
        }
    } else if (g_tab == TAB_UNIT) {
        for (int i = 0; i < g_affs_n; i++) {
            if (!ci_contains(g_affs[i].name, g_search) && !ci_contains(g_affs[i].key, g_search)) continue;
            total++;
            if (shown >= MAX_SHOWN_ROWS) continue;
            ui->text(g_scroll_content, 6, ry + 3, 352, 24, g_affs[i].name, 14, DSL_TXT_LEFT, 0xEAE4D8FF);
            ui->button(g_scroll_content, 362, ry, 70, 26, "+Apply", cb_aff_add, (void *)(intptr_t)i);
            ui->button(g_scroll_content, 436, ry, 68, 26, "-Rem",   cb_aff_rem, (void *)(intptr_t)i);
            ry += 30.0f;
            shown++;
        }
        if (total > MAX_SHOWN_ROWS) {
            char hint[96];
            snprintf(hint, sizeof(hint), "Showing %d / %d affecters — refine search.", shown, total);
            ui->text(g_scroll_content, 6, ry + 4, 496, 24, hint, 14, DSL_TXT_CENTER, 0xC8A878FF);
            ry += 28.0f;
        }
    } else if (g_tab == TAB_WORLD) {
        for (int i = 0; i < g_units_n; i++) {
            if (!ci_contains(g_units[i].name, g_search) && !ci_contains(g_units[i].key, g_search)) continue;
            total++;
            if (shown >= MAX_SHOWN_ROWS) continue;
            ui->text(g_scroll_content, 6, ry + 3, 408, 24, g_units[i].name, 14, DSL_TXT_LEFT, 0xEAE4D8FF);
            ui->button(g_scroll_content, 418, ry, 86, 26, "Spawn", cb_spawn, (void *)(intptr_t)i);
            ry += 30.0f;
            shown++;
        }
        if (total > MAX_SHOWN_ROWS) {
            char hint[96];
            snprintf(hint, sizeof(hint), "Showing %d / %d units — refine search.", shown, total);
            ui->text(g_scroll_content, 6, ry + 4, 496, 24, hint, 14, DSL_TXT_CENTER, 0xC8A878FF);
            ry += 28.0f;
        }
    }

    ui->scroll_height(g_scroll_content, ry + 8.0f);
}

static void rebuild_tab_body(void) {
    const DSLUi *ui = dsl_ui(H);
    if (!ui || !g_win) return;
    for (int i = 0; i < 4; i++) {
        if (g_tab_btns[i]) ui->set_enabled(g_tab_btns[i], i != g_tab);
    }
    if (g_body) { ui->destroy(g_body); g_body = NULL; }
    g_search_field = NULL;
    g_list_wrap = NULL;
    g_scroll_content = NULL;
    g_stats_lbl = NULL;

    /* Body container inside 560x640 window (header 56px, tabs 36px, target 26px, status bar 28px at bottom) */
    g_body = ui->panel(g_win, 12, 124, 536, 476, 0x1A181EFF);
    if (!g_body) return;

    float y = 8.0f;

    if (g_tab == TAB_ITEMS) {
        g_search_field = ui->field(g_body, 8, y, 326, 30, "Search item name or key...", g_search, cb_search_submit, NULL);
        static const int qtys[4] = { 1, 5, 10, 99 };
        static const char *qlabels[4] = { "x1", "x5", "x10", "x99" };
        for (int i = 0; i < 4; i++) {
            DSLObj b = ui->button(g_body, 340 + i * 47, y, 44, 30, qlabels[i], cb_item_qty, (void *)(intptr_t)qtys[i]);
            if (b && g_item_qty == qtys[i]) ui->set_enabled(b, 0);
        }
        y += 36.0f;

        static const char *cats[6] = { "All", "Wpn", "Arm", "Use", "Soul/Elx", "Mat" };
        for (int i = 0; i < 6; i++) {
            DSLObj b = ui->button(g_body, 8 + i * 87, y, 83, 26, cats[i], cb_item_cat, (void *)(intptr_t)i);
            if (b && g_item_cat == i) ui->set_enabled(b, 0);
        }
        y += 32.0f;
    } else if (g_tab == TAB_SKILLS) {
        g_search_field = ui->field(g_body, 8, y, 520, 30, "Search skill name or key...", g_search, cb_search_submit, NULL);
        y += 36.0f;
        ui->button(g_body, 8, y, 254, 28, "Reset Cooldowns + GCD", cb_sk_cd, NULL);
        ui->button(g_body, 270, y, 258, 28, "Toggle Equip Bypass", cb_sk_byp, NULL);
        y += 34.0f;
    } else if (g_tab == TAB_UNIT) {
        /* Vitals quick bar */
        ui->button(g_body,   8, y, 100, 28, "Full Heal", cb_hp_100, NULL);
        ui->button(g_body, 112, y,  96, 28, "50% HP",    cb_hp_50,  NULL);
        ui->button(g_body, 212, y,  84, 28, "1 HP",      cb_hp_1,   NULL);
        ui->button(g_body, 300, y, 120, 28, "Full Energy", cb_en_100, NULL);
        ui->button(g_body, 424, y, 104, 28, "Kill (0 HP)", cb_kill,  NULL);
        y += 34.0f;

        /* Quick QA affecters */
        ui->button(g_body,   8, y,  82, 26, "Stun 3s",   cb_qaff_stun, NULL);
        ui->button(g_body,  94, y,  82, 26, "Break",     cb_qaff_brk,  NULL);
        ui->button(g_body, 180, y,  86, 26, "Fracture",  cb_qaff_frc,  NULL);
        ui->button(g_body, 270, y,  76, 26, "Poison",    cb_qaff_psn,  NULL);
        ui->button(g_body, 350, y,  70, 26, "Burn",      cb_qaff_brn,  NULL);
        ui->button(g_body, 424, y, 104, 26, "-AppearFX", cb_qaff_clr,  NULL);
        y += 32.0f;

        /* Collapsible live stats section */
        const char *sec_key = "debug-spawner.unit.stats";
        if (dsl_section(ui, g_body, 8, y, 520, "Live Stats", sec_key, 0, cb_section_relayout, NULL)) {
            y += DSL_SECTION_H + 2.0f;
            if (dsl_section_open(ui, sec_key, 1)) {
                g_stats_lbl = ui->text(g_body, 12, y, 512, 42, "", 13, DSL_TXT_LEFT | DSL_TXT_WRAP, 0xD8D2C6FF);
                y += 46.0f;
            }
        }

        g_search_field = ui->field(g_body, 8, y, 520, 30, "Search affecter name or key...", g_search, cb_search_submit, NULL);
        y += 34.0f;
    } else if (g_tab == TAB_WORLD) {
        ui->button(g_body,   8, y, 256, 30, "Teleport Selected -> Cursor", cb_tp_cur, NULL);
        ui->button(g_body, 272, y, 256, 30, "Return Party -> Base",        cb_ret_base, NULL);
        y += 36.0f;

        g_search_field = ui->field(g_body, 8, y, 246, 30, "Search unit / monster...", g_search, cb_search_submit, NULL);
        static const int facs[3] = { FACTION_ENEMY, FACTION_ALLY, FACTION_NEUTRAL };
        static const char *flbl[3] = { "Enemy", "Ally", "Neut" };
        for (int i = 0; i < 3; i++) {
            DSLObj b = ui->button(g_body, 260 + i * 56, y, 52, 30, flbl[i], cb_spawn_fac, (void *)(intptr_t)facs[i]);
            if (b && g_spawn_faction == facs[i]) ui->set_enabled(b, 0);
        }
        static const int cnts[3] = { 1, 3, 5 };
        static const char *clbl[3] = { "x1", "x3", "x5" };
        for (int i = 0; i < 3; i++) {
            DSLObj b = ui->button(g_body, 432 + i * 32, y, 30, 30, clbl[i], cb_spawn_cnt, (void *)(intptr_t)cnts[i]);
            if (b && g_spawn_cnt == cnts[i]) ui->set_enabled(b, 0);
        }
        y += 36.0f;
    }

    g_list_y = y;
    rebuild_scroll_list();
    refresh_target_and_stats();
}

static void close_panel(void *ud) {
    (void)ud;
    const DSLUi *ui = dsl_ui(H);
    if (ui && g_win) dsl_window_close(ui, g_win);
    g_win = NULL;
    for (int i = 0; i < 4; i++) g_tab_btns[i] = NULL;
    g_body = NULL;
    g_target_lbl = NULL;
    g_status_lbl = NULL;
    g_search_field = NULL;
    g_list_wrap = NULL;
    g_scroll_content = NULL;
    g_stats_lbl = NULL;
    g_open = 0;
}

static void open_panel(void) {
    const DSLUi *ui = dsl_ui(H);
    if (!ui || g_open) return;
    ensure_tables_loaded();

    DSLWinStd opt;
    memset(&opt, 0, sizeof(opt));
    opt.size       = sizeof(opt);
    opt.kind       = DSL_WIN_PANEL;
    opt.w          = 560.0f;
    opt.h          = 640.0f;
    opt.title      = g_in_units_lab ? "Debug Spawner [Units Lab]" : "Debug Spawner";
    opt.close      = close_panel;
    opt.flags      = DSL_WIN_SIZE;
    opt.move_key   = "debug-spawner.main";
    opt.x          = g_in_units_lab ? 1300.0f : 60.0f;
    opt.y          = g_in_units_lab ? 176.0f : 80.0f;
    opt.band_h     = 54.0f;
    opt.title_x    = 18.0f;
    opt.title_size = 24.0f;

    DSLWinParts parts;
    g_win = dsl_window_std(ui, &opt, &parts);
    if (!g_win) return;

    /* Tab strip right below header */
    static const char *tabs[4] = { "Items", "Skills", "Unit/Status", "World/Spawn" };
    for (int i = 0; i < 4; i++) {
        g_tab_btns[i] = ui->button(g_win, 12 + i * 135, 62, 131, 30, tabs[i], cb_tab, (void *)(intptr_t)i);
    }

    g_target_lbl = ui->text(g_win, 14, 96, 532, 24, "Target: ...", 14, DSL_TXT_LEFT, 0xD6C29AFF);
    g_status_lbl = ui->text(g_win, 14, 606, 532, 24, g_status_msg, 13, DSL_TXT_LEFT, 0x9CD0A8FF);

    g_open = 1;
    rebuild_tab_body();
}

static void toggle_panel(void) {
    if (g_open) close_panel(NULL);
    else open_panel();
}

static void cb_corner_click(void *ud, DSLObj w) {
    (void)ud; (void)w;
    toggle_panel();
}

/* ---- Unity UI & Sprite helpers for top-right yellow icon bar docking ---- */
static int unity_alive(Obj o) {
    if (!o || !M.obj_alive_fn) return 0;
    typedef uint8_t (*fn_alive_t)(Obj obj, void *mi);
    return ((fn_alive_t)M.obj_alive_fn)(o, M.obj_alive_mi) != 0;
}

static Obj comp_transform(Obj c) {
    if (!unity_alive(c) || !M.comp_tr_fn) return NULL;
    typedef Obj (*fn_o0_t)(Obj self, void *mi);
    return ((fn_o0_t)M.comp_tr_fn)(c, M.comp_tr_mi);
}

static Obj comp_get_type_obj(void *klass) {
    if (!klass || !I.class_get_type || !I.type_get_object) return NULL;
    void *t = I.class_get_type(klass);
    return t ? I.type_get_object(t) : NULL;
}

static Obj comp_get(Obj c, void *klass) {
    if (!unity_alive(c) || !M.comp_get_fn) return NULL;
    Obj ty = comp_get_type_obj(klass);
    if (!ty) return NULL;
    typedef Obj (*fn_gc_t)(Obj self, Obj t, void *mi);
    Obj r = ((fn_gc_t)M.comp_get_fn)(c, ty, M.comp_get_mi);
    return unity_alive(r) ? r : NULL;
}

static Obj find_first_image(Obj tr, int depth) {
    if (!unity_alive(tr) || depth > 3) return NULL;
    Obj im = comp_get(tr, K.u_image);
    if (im) return im;
    if (!M.tr_ccount_fn || !M.tr_child_fn) return NULL;
    typedef int32_t (*fn_cc_t)(Obj self, void *mi);
    typedef Obj (*fn_ch_t)(Obj self, int32_t idx, void *mi);
    int32_t n = ((fn_cc_t)M.tr_ccount_fn)(tr, M.tr_ccount_mi);
    for (int32_t i = 0; i < n; i++) {
        Obj ch = ((fn_ch_t)M.tr_child_fn)(tr, i, M.tr_child_mi);
        Obj hit = find_first_image(ch, depth + 1);
        if (hit) return hit;
    }
    return NULL;
}

static void graphic_set_color(Obj gr, Color4F c) {
    if (!unity_alive(gr) || !M.gr_color_mi) return;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(gr, M.gr_color_mi, &vmi);
    if (!fn) { fn = H->method_address(M.gr_color_mi); vmi = M.gr_color_mi; }
    typedef void (*fn_col_t)(Obj self, Color4F col, void *mi);
    if (fn) ((fn_col_t)fn)(gr, c, vmi);
}

static void graphic_set_raycast(Obj gr, uint8_t on) {
    if (!unity_alive(gr) || !M.gr_raycast_mi) return;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(gr, M.gr_raycast_mi, &vmi);
    if (!fn) { fn = H->method_address(M.gr_raycast_mi); vmi = M.gr_raycast_mi; }
    typedef void (*fn_rc_t)(Obj self, uint8_t v, void *mi);
    if (fn) ((fn_rc_t)fn)(gr, on, vmi);
}

static V2F rt_get_pos(Obj rt) {
    typedef V2F (*fn_v2g_t)(Obj self, void *mi);
    return ((fn_v2g_t)M.rt_getpos_fn)(rt, M.rt_getpos_mi);
}
static void rt_set_pos(Obj rt, V2F v) {
    typedef void (*fn_v2s_t)(Obj self, V2F val, void *mi);
    ((fn_v2s_t)M.rt_setpos_fn)(rt, v, M.rt_setpos_mi);
}
static V2F rt_get_sz(Obj rt) {
    typedef V2F (*fn_v2g_t)(Obj self, void *mi);
    return ((fn_v2g_t)M.rt_getsz_fn)(rt, M.rt_getsz_mi);
}
static void rt_set_sz(Obj rt, V2F v) {
    typedef void (*fn_v2s_t)(Obj self, V2F val, void *mi);
    ((fn_v2s_t)M.rt_setsz_fn)(rt, v, M.rt_setsz_mi);
}

/* Build a crisp point-filtered Sprite from an RGBA32 pixel buffer (y=0 top -> flipped to Unity bottom-up).
   Returns both Sprite and owning Texture2D so caller pins both against Resources.UnloadUnusedAssets. */
static Obj make_pixel_sprite(int w, int h, const Color32 *top_down_px, Obj *out_tex) {
    if (out_tex) *out_tex = NULL;
    if (!K.u_tex2d || !K.u_color32 || !M.tex2d_ctor_fn || !M.tex2d_setpx_fn || !M.tex2d_apply_fn || !M.spr_create_fn) {
        return NULL;
    }
    Obj tex = I.object_new(K.u_tex2d);
    if (!tex) return NULL;
    typedef void (*fn_tctor_t)(Obj self, int32_t width, int32_t height, int32_t fmt, uint8_t mip, void *mi);
    ((fn_tctor_t)M.tex2d_ctor_fn)(tex, w, h, 4 /* TextureFormat.RGBA32 */, 0, M.tex2d_ctor_mi);
    if (M.obj_hide_fn) {
        typedef void (*fn_i1_t)(Obj self, int32_t v, void *mi);
        ((fn_i1_t)M.obj_hide_fn)(tex, 61 /* HideFlags.HideAndDontSave */, M.obj_hide_mi);
    }
    if (M.tex_filter_fn) {
        typedef void (*fn_i1_t)(Obj self, int32_t v, void *mi);
        ((fn_i1_t)M.tex_filter_fn)(tex, 0 /* FilterMode.Point */, M.tex_filter_mi);
    }
    if (M.tex_wrap_fn) {
        typedef void (*fn_i1_t)(Obj self, int32_t v, void *mi);
        ((fn_i1_t)M.tex_wrap_fn)(tex, 1 /* TextureWrapMode.Clamp */, M.tex_wrap_mi);
    }
    Obj arr = I.array_new(K.u_color32, (uintptr_t)(w * h));
    if (!arr) return NULL;
    Color32 *dst = (Color32 *)((char *)arr + AHDR);
    for (int y = 0; y < h; y++) {
        int uy = h - 1 - y;
        memcpy(&dst[uy * w], &top_down_px[y * w], (size_t)w * sizeof(Color32));
    }
    typedef void (*fn_setpx_t)(Obj self, Obj colors, void *mi);
    typedef void (*fn_apply_t)(Obj self, void *mi);
    typedef Obj (*fn_spr_t)(Obj t, Rect4F r, V2F piv, float ppu, void *mi);
    ((fn_setpx_t)M.tex2d_setpx_fn)(tex, arr, M.tex2d_setpx_mi);
    ((fn_apply_t)M.tex2d_apply_fn)(tex, M.tex2d_apply_mi);
    Rect4F rc = { 0.0f, 0.0f, (float)w, (float)h };
    V2F piv = { 0.5f, 0.5f };
    Obj spr = ((fn_spr_t)M.spr_create_fn)(tex, rc, piv, 100.0f, M.spr_create_mi);
    if (unity_alive(spr) && M.obj_hide_fn) {
        typedef void (*fn_i1_t)(Obj self, int32_t v, void *mi);
        ((fn_i1_t)M.obj_hide_fn)(spr, 61 /* HideFlags.HideAndDontSave */, M.obj_hide_mi);
    }
    if (out_tex) *out_tex = tex;
    return spr;
}

static Obj get_bug_icon_sprite(void) {
    Obj cur = g_bug_spr_h ? I.gch_target(g_bug_spr_h) : NULL;
    Obj tex = g_bug_tex_h ? I.gch_target(g_bug_tex_h) : NULL;
    if (unity_alive(cur) && unity_alive(tex)) return cur;
    if (g_bug_spr_h) { I.gch_free(g_bug_spr_h); g_bug_spr_h = 0; }
    if (g_bug_tex_h) { I.gch_free(g_bug_tex_h); g_bug_tex_h = 0; }

    /* 15x15 monochrome pixel-art Debug Beetle matching exact #222025 ink of Menu & Guide icons */
    static const char *const grid[15] = {
        "...##.....##...",
        "....##...##....",
        ".....#####.....",
        "....#######....",
        ".##..#####..##.",
        "..###.....###..",
        "....###.###....",
        ".#####.#.#####.",
        "....###.###....",
        "....###.###....",
        "..####.#.####..",
        ".##.#######.##.",
        ".....#####.....",
        "......###......",
        "..............."
    };
    Color32 px[15 * 15];
    memset(px, 0, sizeof(px));
    const Color32 ink = { 0x22, 0x20, 0x25, 0xFF };
    for (int y = 0; y < 15; y++) {
        for (int x = 0; x < 15; x++) {
            if (grid[y][x] == '#') px[y * 15 + x] = ink;
        }
    }
    Obj new_tex = NULL;
    Obj s = make_pixel_sprite(15, 15, px, &new_tex);
    if (unity_alive(s) && unity_alive(new_tex)) {
        g_bug_tex_h = I.gch_new(new_tex, 0);
        g_bug_spr_h = I.gch_new(s, 0);
    }
    return s;
}

static Obj get_bazel_ext_sprite(void) {
    Obj cur = g_bazel_spr_h ? I.gch_target(g_bazel_spr_h) : NULL;
    Obj tex = g_bazel_tex_h ? I.gch_target(g_bazel_tex_h) : NULL;
    if (unity_alive(cur) && unity_alive(tex)) return cur;
    if (g_bazel_spr_h) { I.gch_free(g_bazel_spr_h); g_bazel_spr_h = 0; }
    if (g_bazel_tex_h) { I.gch_free(g_bazel_tex_h); g_bazel_tex_h = 0; }

    /* Exact 1x28 vertical column sampled from stock Bazel.png (cols 115..153 of right yellow tray) */
    Color32 col[28];
    const Color32 bg  = { 0x24, 0x21, 0x27, 0xFF };
    const Color32 d1  = { 0x2A, 0x22, 0x1F, 0xFF };
    const Color32 br1 = { 0xB6, 0x83, 0x5A, 0xFF };
    const Color32 br2 = { 0x81, 0x51, 0x44, 0xFF };
    for (int y = 0; y < 24; y++) col[y] = bg;
    col[24] = d1;
    col[25] = br1;
    col[26] = br2;
    col[27] = bg;
    Obj new_tex = NULL;
    Obj s = make_pixel_sprite(1, 28, col, &new_tex);
    if (unity_alive(s) && unity_alive(new_tex)) {
        g_bazel_tex_h = I.gch_new(new_tex, 0);
        g_bazel_spr_h = I.gch_new(s, 0);
    }
    return s;
}

static const char *hotkey_label(void) {
    if (g_hotkey_code == KEY_F9) return "F9";
    if (g_hotkey_code == KEY_BACKQUOTE) return "`";
    return "F8";
}

static void update_dock_tooltip(const DSLUi *ui) {
    if (!ui || !ui->tooltip || !g_dock_btn) return;
    char title[64];
    snprintf(title, sizeof(title), "%s (%s)", g_in_units_lab ? "Debug Lab" : "Debug Spawner", hotkey_label());
    const char *body = g_in_units_lab
        ? "Left-click to toggle Debug Spawner (Units Laboratory)."
        : "Left-click to toggle the Debug Spawner panel.";
    ui->tooltip(g_dock_btn, title, body);
    g_dock_tip_lab = g_in_units_lab * 1000 + g_hotkey_code;
}

static void destroy_fallback_pill(const DSLUi *ui) {
    if (!g_corner_win) return;
    if (ui) {
        dsl_esc_drop(ui, g_corner_win);
        ui->destroy(g_corner_win);
    }
    g_corner_win = NULL;
    g_corner_btn = NULL;
    g_corner_lab_tag = -1;
}

static void undock_hud_button(int restore_rects) {
    const DSLUi *ui = dsl_ui(H);
    if (restore_rects && g_dock_fmv_done) {
        Obj fmv = weak_get(&g_faction_view_h);
        Obj fmv_tr = unity_alive(fmv) ? comp_transform(fmv) : NULL;
        Obj sys_btn = (unity_alive(fmv) && O.fmv_sys_btn >= 0) ? AT(fmv, O.fmv_sys_btn, Obj) : NULL;
        Obj sys_tr = unity_alive(sys_btn) ? comp_transform(sys_btn) : NULL;
        typedef Obj (*fn_tr0_t)(Obj self, void *mi);
        typedef Obj (*fn_find_t)(Obj self, Obj name, void *mi);
        Obj panel_opt = unity_alive(sys_tr) ? ((fn_tr0_t)M.tr_parent_fn)(sys_tr, M.tr_parent_mi) : NULL;
        Obj joint_bg  = unity_alive(fmv_tr) ? ((fn_find_t)M.tr_find_fn)(fmv_tr, I.string_new("UI_JointBackGround"), M.tr_find_mi) : NULL;
        Obj panel_inf = unity_alive(fmv_tr) ? ((fn_find_t)M.tr_find_fn)(fmv_tr, I.string_new("Panel_FactionInfo"), M.tr_find_mi) : NULL;
        if (unity_alive(joint_bg))  rt_set_pos(joint_bg,  g_orig_bg_pos);
        if (unity_alive(panel_inf)) rt_set_pos(panel_inf, g_orig_info_pos);
        if (unity_alive(panel_opt)) {
            rt_set_pos(panel_opt, g_orig_opt_pos);
            rt_set_sz(panel_opt,  g_orig_opt_sz);
        }
    }
    if (restore_rects && g_dock_psc_done) {
        Obj psc = weak_get(&g_shortcut_view_h);
        Obj psc_tr = unity_alive(psc) ? comp_transform(psc) : NULL;
        if (unity_alive(psc_tr)) rt_set_sz(psc_tr, g_orig_psc_sz);
    }
    if (ui) {
        if (g_dock_btn) ui->destroy(g_dock_btn);
        if (g_dock_ext) ui->destroy(g_dock_ext);
    }
    g_dock_btn = NULL;
    g_dock_ext = NULL;
    g_dock_fmv_done = 0;
    g_dock_psc_done = 0;
    g_dock_tip_lab = -1;
}

static void sync_corner_pill(void) {
    const DSLUi *ui = dsl_ui(H);
    if (!ui) return;

    if (!g_show_corner) {
        if (g_dock_fmv_done || g_dock_psc_done) undock_hud_button(1);
        destroy_fallback_pill(ui);
        return;
    }

    g_dock_world_frames++;

    /* 1. Try to dock cleanly into FactionManagementStaticUI's top-right yellow icon group */
    if (!g_dock_fmv_done) {
        Obj fmv = weak_get(&g_faction_view_h);
        if (!unity_alive(fmv) && K.faction_view) {
            fmv = dsl_view_find(ui, K.faction_view, DSL_VIEW_WORLD);
            if (unity_alive(fmv)) weak_set(&g_faction_view_h, fmv);
        }
        if (unity_alive(fmv) && O.fmv_sys_btn >= 0) {
            Obj fmv_tr = comp_transform(fmv);
            Obj sys_btn = AT(fmv, O.fmv_sys_btn, Obj);
            Obj sys_tr = unity_alive(sys_btn) ? comp_transform(sys_btn) : NULL;
            typedef Obj (*fn_tr0_t)(Obj self, void *mi);
            typedef Obj (*fn_find_t)(Obj self, Obj name, void *mi);
            Obj panel_opt = unity_alive(sys_tr) ? ((fn_tr0_t)M.tr_parent_fn)(sys_tr, M.tr_parent_mi) : NULL;
            Obj joint_bg  = unity_alive(fmv_tr) ? ((fn_find_t)M.tr_find_fn)(fmv_tr, I.string_new("UI_JointBackGround"), M.tr_find_mi) : NULL;
            Obj panel_inf = unity_alive(fmv_tr) ? ((fn_find_t)M.tr_find_fn)(fmv_tr, I.string_new("Panel_FactionInfo"), M.tr_find_mi) : NULL;

            if (unity_alive(panel_opt) && unity_alive(joint_bg) && unity_alive(panel_inf)) {
                /* Save original stock layout before shifting +48px */
                g_orig_bg_pos   = rt_get_pos(joint_bg);
                g_orig_info_pos = rt_get_pos(panel_inf);
                g_orig_opt_pos  = rt_get_pos(panel_opt);
                g_orig_opt_sz   = rt_get_sz(panel_opt);

                rt_set_pos(joint_bg,  (V2F){ g_orig_bg_pos.x - DOCK_SHIFT, g_orig_bg_pos.y });
                rt_set_pos(panel_inf, (V2F){ g_orig_info_pos.x - DOCK_SHIFT, g_orig_info_pos.y });
                rt_set_pos(panel_opt, (V2F){ g_orig_opt_pos.x - DOCK_SHIFT, g_orig_opt_pos.y });
                rt_set_sz(panel_opt,  (V2F){ g_orig_opt_sz.x + DOCK_SHIFT, g_orig_opt_sz.y });

                /* Seamless (48+2)x56 bronze bezel right-extension strictly behind UI_JointBackGround & Panel_Option */
                Obj ext_spr = get_bazel_ext_sprite();
                g_dock_ext = ui->panel((DSLObj)fmv_tr, 0.0f, 0.0f, DOCK_SHIFT + 2.0f, 56.0f, 0xFFFFFFFF);
                if (g_dock_ext) {
                    typedef void (*fn_v2s_t)(Obj self, V2F v, void *mi);
                    typedef void (*fn_sib_t)(Obj self, int32_t idx, void *mi);
                    typedef void (*fn_sp_t)(Obj self, Obj s, void *mi);
                    typedef void (*fn_i1_t)(Obj self, int32_t v, void *mi);
                    V2F tr_anc = { 1.0f, 1.0f };
                    ((fn_v2s_t)M.rt_amin_fn)(g_dock_ext, tr_anc, M.rt_amin_mi);
                    ((fn_v2s_t)M.rt_amax_fn)(g_dock_ext, tr_anc, M.rt_amax_mi);
                    ((fn_v2s_t)M.rt_piv_fn)(g_dock_ext, tr_anc, M.rt_piv_mi);
                    rt_set_pos(g_dock_ext, (V2F){ 0.0f, 0.0f });
                    rt_set_sz(g_dock_ext, (V2F){ DOCK_SHIFT + 2.0f, 56.0f });
                    ((fn_sib_t)M.tr_setsib_fn)(g_dock_ext, 0, M.tr_setsib_mi);
                    Obj ext_img = comp_get(g_dock_ext, K.u_image);
                    if (ext_img) {
                        if (unity_alive(ext_spr)) ((fn_sp_t)M.img_setspr_fn)(ext_img, ext_spr, M.img_setspr_mi);
                        if (M.img_type_fn) ((fn_i1_t)M.img_type_fn)(ext_img, 0 /* Simple */, M.img_type_mi);
                        graphic_set_color(ext_img, (Color4F){ 1.0f, 1.0f, 1.0f, 1.0f });
                        graphic_set_raycast(ext_img, 0);
                    }
                }

                /* Native 38x38 yellow square button aligned at exact 48px pitch (-125, -77, -29) inside Panel_Option */
                g_dock_btn = ui->button((DSLObj)panel_opt, 14.0f, 6.0f, 38.0f, 38.0f, "", cb_corner_click, NULL);
                if (g_dock_btn) {
                    typedef Obj (*fn_gs_t)(Obj self, void *mi);
                    typedef void (*fn_sp_t)(Obj self, Obj s, void *mi);
                    typedef void (*fn_i1_t)(Obj self, int32_t v, void *mi);
                    Obj sys_img = comp_get(sys_btn, K.u_image);
                    Obj yel_spr = sys_img ? ((fn_gs_t)M.img_getspr_fn)(sys_img, M.img_getspr_mi) : NULL;
                    Obj btn_img = find_first_image(g_dock_btn, 0);
                    if (btn_img && unity_alive(yel_spr)) {
                        ((fn_sp_t)M.img_setspr_fn)(btn_img, yel_spr, M.img_setspr_mi);
                        if (M.img_type_fn) ((fn_i1_t)M.img_type_fn)(btn_img, 0 /* Simple */, M.img_type_mi);
                        graphic_set_color(btn_img, (Color4F){ 1.0f, 1.0f, 1.0f, 1.0f });
                    }
                    /* Centered 30x30 monochrome pixel-art Debug Beetle icon (#222025) */
                    Obj ico_spr = get_bug_icon_sprite();
                    DSLObj ico_rt = ui->panel(g_dock_btn, 4.0f, 4.0f, 30.0f, 30.0f, 0xFFFFFFFF);
                    if (ico_rt) {
                        Obj ico_img = comp_get(ico_rt, K.u_image);
                        if (ico_img) {
                            if (unity_alive(ico_spr)) ((fn_sp_t)M.img_setspr_fn)(ico_img, ico_spr, M.img_setspr_mi);
                            if (M.img_type_fn) ((fn_i1_t)M.img_type_fn)(ico_img, 0 /* Simple */, M.img_type_mi);
                            graphic_set_color(ico_img, (Color4F){ 1.0f, 1.0f, 1.0f, 1.0f });
                            graphic_set_raycast(ico_img, 0);
                        }
                    }
                    update_dock_tooltip(ui);
                }

                destroy_fallback_pill(ui);
                g_dock_fmv_done = 1;
                H->log(ME, "debug-spawner: docked yellow icon button into FactionManagementStaticUI (+48px)");
            }
        }
    }

    /* 2. Shift PlayerUnitShortCutUI (+48px width) so settler portraits stay completely clear of the 5 white icons */
    if (g_dock_fmv_done && !g_dock_psc_done) {
        Obj psc = weak_get(&g_shortcut_view_h);
        if (!unity_alive(psc) && K.shortcut_view) {
            psc = dsl_view_find(ui, K.shortcut_view, DSL_VIEW_WORLD);
            if (unity_alive(psc)) weak_set(&g_shortcut_view_h, psc);
        }
        Obj psc_tr = unity_alive(psc) ? comp_transform(psc) : NULL;
        if (unity_alive(psc_tr)) {
            g_orig_psc_sz = rt_get_sz(psc_tr);
            rt_set_sz(psc_tr, (V2F){ g_orig_psc_sz.x + DOCK_SHIFT, g_orig_psc_sz.y });
            g_dock_psc_done = 1;
        }
    }

    /* Keep docked tooltip synced with Units Lab state / hotkey setting */
    if (g_dock_fmv_done && g_dock_btn && g_dock_tip_lab != g_in_units_lab * 1000 + g_hotkey_code) {
        update_dock_tooltip(ui);
    }

    /* 3. Graceful fallback pill only if FactionManagementView never appears after 60 frames */
    if (!g_dock_fmv_done && g_dock_world_frames >= 60) {
        if (!g_corner_win) {
            g_corner_win = ui->panel(NULL, 1756, 112, 148, 38, 0x1D1922E8);
            if (g_corner_win) {
                ui->panel(g_corner_win, 0, 0, 148, 2, 0xC89F58FF);
                const char *lbl = g_in_units_lab ? "Debug Lab" : "Debug";
                const char *tt  = g_in_units_lab ? "Debug Spawner (Units Lab)" : "Debug Spawner";
                g_corner_btn = ui->button(g_corner_win, 5, 5, 138, 28, lbl, cb_corner_click, NULL);
                if (g_corner_btn && ui->tooltip) {
                    ui->tooltip(g_corner_btn, tt, "Left-click to toggle Debug Spawner (or press hotkey). Right-drag to move.");
                }
                g_corner_lab_tag = g_in_units_lab;
                dsl_esc_push(ui, g_corner_win, NULL, NULL, DSL_ESC_HUD);
                dsl_scale_follow(ui, g_corner_win);
                dsl_movable(ui, g_corner_win, "debug-spawner.hud_btn");
            }
        } else if (g_corner_btn && g_corner_lab_tag != g_in_units_lab) {
            ui->set_text(g_corner_btn, g_in_units_lab ? "Debug Lab" : "Debug");
            g_corner_lab_tag = g_in_units_lab;
        }
    }
}

static void on_hud_view_event(void *ud, const DSLEvent *ev) {
    (void)ud;
    if (!ev || !ev->view) return;
    if (ev->klass == K.faction_view) {
        weak_set(&g_faction_view_h, ev->view);
    } else if (ev->klass == K.shortcut_view) {
        weak_set(&g_shortcut_view_h, ev->view);
    }
}

/* ============================================================================
 * 3 PASSIVE CAPTURE HOOKS + LOADER EVENTS
 * ============================================================================ */

static void h_item_ctrl_ctor(Obj self, void *mi) {
    orig_item_ctrl_ctor(self, mi);
    if (self) weak_set(&g_item_ctrl_h, self);
}

static void h_select_proc(Obj self, Obj list, void *mi) {
    if (self) weak_set(&g_select_proc_h, self);
    orig_select_proc(self, list, mi);
}

static void h_da_inject(Obj self, Obj tasks, Obj passives, Obj dbs, void *mi) {
    orig_da_inject(self, tasks, passives, dbs, mi);
    if (!self) return;
    Obj md = AT(self, O.da_map_data, Obj);
    if (md && obj_class(md) == K.runtime_dungeon) weak_set(&g_applier_dung_h, self);
    else weak_set(&g_applier_base_h, self);
}

static void on_frame_world(void *ud, const DSLEvent *ev) {
    (void)ud;
    if (!ev || ev->loading) return;

    sync_corner_pill();

    /* Cheap 1-call hotkey check when text input is not focused */
    typedef uint8_t (*fn_kd_t)(int32_t key, void *mi);
    typedef uint8_t (*fn_focus_t)(void *mi);
    if (((fn_kd_t)M.input_keydown_fn)(g_hotkey_code, M.input_keydown_mi)) {
        uint8_t typing = M.key_text_focus_fn ? ((fn_focus_t)M.key_text_focus_fn)(M.key_text_focus_mi) : 0;
        if (!typing) toggle_panel();
    }

    if (!g_open) return;

    /* Live search polling (~10 Hz) only while open */
    if (g_search_field && ev->frame - g_last_search_poll >= 6) {
        g_last_search_poll = ev->frame;
        const DSLUi *ui = dsl_ui(H);
        if (ui) {
            char cur[96] = "";
            ui->field_get(g_search_field, cur, sizeof(cur));
            if (strcmp(cur, g_search) != 0) {
                snprintf(g_search, sizeof(g_search), "%s", cur);
                rebuild_scroll_list();
            }
        }
    }

    /* Target & live stats refresh (~4 Hz) only while open */
    if (ev->frame - g_last_stat_poll >= 15) {
        g_last_stat_poll = ev->frame;
        refresh_target_and_stats();
    }
}

static void on_world_event(void *ud, const DSLEvent *ev) {
    (void)ud;
    if (!ev) return;
    if (ev->type == DSL_EV_WORLD_LOADED) {
        g_in_units_lab = is_units_lab_guid(ev->guid);
        H->log(ME, "debug-spawner: world loaded (units_lab=%d)", g_in_units_lab);
    } else if (ev->type == DSL_EV_WORLD_CLOSED || (ev->type == DSL_EV_SCENE && ev->scene != DSL_SCENE_WORLD)) {
        close_panel(NULL);
        g_in_units_lab = 0;
        g_dock_world_frames = 0;
        undock_hud_button(0);
        destroy_fallback_pill(dsl_ui(H));
        weak_clear(&g_faction_view_h);
        weak_clear(&g_shortcut_view_h);
        if (ev->type == DSL_EV_SCENE && ev->scene != DSL_SCENE_WORLD) {
            weak_clear(&g_applier_base_h);
            weak_clear(&g_applier_dung_h);
        }
    }
}

static void load_settings(void) {
    const char *hk = dsl_get_choice(H, ME, "hotkey", "f8");
    if (hk && strcmp(hk, "f9") == 0) g_hotkey_code = KEY_F9;
    else if (hk && strcmp(hk, "backquote") == 0) g_hotkey_code = KEY_BACKQUOTE;
    else g_hotkey_code = KEY_F8;
    g_show_corner = dsl_get_bool(H, ME, "show_corner_button", 1);
}

static void on_setting_change(void *ud, const char *id) {
    (void)ud; (void)id;
    load_settings();
}

/* ============================================================================
 * DYNAMIC IL2CPP DISCOVERY & INIT
 * ============================================================================ */

#define NEED_FN(dst, sym) do { \
    *(void **)&(dst) = H->il2cpp_fn(sym); \
    if (!(dst)) { H->log(ME, "missing il2cpp export: %s", sym); return -1; } \
} while (0)

#define NEED_CLS(dst, ns, name) do { \
    (dst) = dsl_need_class(H, ME, ns, name); \
    if (!(dst)) { H->log(ME, "missing class: %s.%s", ns, name); return -1; } \
} while (0)

#define NEED_FLD(dst, ns, cls, fld) do { \
    (dst) = dsl_need_field(H, ME, ns, cls, fld); \
    if ((dst) < 0) { H->log(ME, "missing field: %s.%s.%s", ns, cls, fld); return -1; } \
} while (0)

#define NEED_METH(mi_dst, fn_dst, ns, cls, mname, argc) do { \
    (mi_dst) = dsl_need_method(H, ME, ns, cls, mname, argc); \
    (fn_dst) = (mi_dst) ? H->method_address(mi_dst) : NULL; \
    if (!(fn_dst)) { H->log(ME, "missing method: %s.%s.%s/%d", ns, cls, mname, argc); return -1; } \
} while (0)

static void *find_method_by_param(void *klass, const char *mname, uint32_t argc,
                                  uint32_t pidx, const char *type_substr) {
    if (!klass || !mname) return NULL;
    void *iter = NULL;
    void *m;
    while ((m = I.class_get_methods(klass, &iter)) != NULL) {
        const char *nm = I.method_get_name(m);
        if (!nm || strcmp(nm, mname) != 0) continue;
        if (I.method_get_param_count(m) != argc) continue;
        void *pt = I.method_get_param(m, pidx);
        if (!pt) continue;
        char *tn = I.type_get_name(pt);
        int ok = (tn && strstr(tn, type_substr) != NULL);
        if (tn && I.il_free) I.il_free(tn);
        if (ok) return m;
    }
    return NULL;
}

static int resolve_all(void) {
    NEED_FN(I.object_get_class,          "il2cpp_object_get_class");
    NEED_FN(I.object_new,                "il2cpp_object_new");
    NEED_FN(I.class_get_parent,          "il2cpp_class_get_parent");
    NEED_FN(I.class_get_field_from_name, "il2cpp_class_get_field_from_name");
    NEED_FN(I.field_static_get_value,    "il2cpp_field_static_get_value");
    NEED_FN(I.class_get_methods,         "il2cpp_class_get_methods");
    NEED_FN(I.method_get_name,           "il2cpp_method_get_name");
    NEED_FN(I.method_get_param_count,    "il2cpp_method_get_param_count");
    NEED_FN(I.method_get_param,          "il2cpp_method_get_param");
    NEED_FN(I.type_get_name,             "il2cpp_type_get_name");
    I.il_free = H->il2cpp_fn("il2cpp_free");
    NEED_FN(I.class_get_element_class,   "il2cpp_class_get_element_class");
    NEED_FN(I.class_array_element_size,  "il2cpp_class_array_element_size");
    NEED_FN(I.object_get_virtual_method, "il2cpp_object_get_virtual_method");
    NEED_FN(I.wbarrier,                  "il2cpp_gc_wbarrier_set_field");
    NEED_FN(I.string_chars,              "il2cpp_string_chars");
    NEED_FN(I.string_length,             "il2cpp_string_length");
    NEED_FN(I.string_new,                "il2cpp_string_new");
    NEED_FN(I.gch_weak,                  "il2cpp_gchandle_new_weakref");
    NEED_FN(I.gch_new,                   "il2cpp_gchandle_new");
    NEED_FN(I.gch_target,                "il2cpp_gchandle_get_target");
    NEED_FN(I.gch_free,                  "il2cpp_gchandle_free");
    NEED_FN(I.class_get_type,            "il2cpp_class_get_type");
    NEED_FN(I.type_get_object,           "il2cpp_type_get_object");
    NEED_FN(I.array_new,                 "il2cpp_array_new");

    NEED_CLS(K.item_ctrl,        "Refactor.Main.Processor",  "ItemControlProcessor");
    NEED_CLS(K.select_proc,      "Refactor.Main.Processor",  "SelectProcessor");
    NEED_CLS(K.data_applier,     "Refactor.Tick",            "DataApplier");
    NEED_CLS(K.runtime_dungeon,  "Refactor.Runtime",         "RuntimeDungeonData");
    NEED_CLS(K.lifecycle_helper, "Refactor.Main",            "EntityLifecycleHelper");
    NEED_CLS(K.unit_spawner,     "Refactor.Main",            "UnitSpawner");
    NEED_CLS(K.dsm,              "Refactor.Util",            "DataSheetManager");
    NEED_CLS(K.item_tdata,       "Util.Sheet",               "ItemTableData");
    NEED_CLS(K.skill_tdata,      "Util.Sheet",               "SkillTableData");
    NEED_CLS(K.aff_tdata,        "Util.Sheet",               "AffecterTableData");
    NEED_CLS(K.unit_tdata,       "Util.Sheet",               "UnitTableData");
    NEED_CLS(K.text_tdata,       "Util.Sheet",               "TextKeyTableData");
    NEED_CLS(K.key_disp,         "Refactor.Main.InputModule","KeyInputDispatcher");
    NEED_CLS(K.unity_input,      "UnityEngine",              "Input");
    NEED_CLS(K.unity_camera,     "UnityEngine",              "Camera");
    NEED_CLS(K.u_object,         "UnityEngine",              "Object");
    NEED_CLS(K.u_comp,           "UnityEngine",              "Component");
    NEED_CLS(K.u_tr,             "UnityEngine",              "Transform");
    NEED_CLS(K.u_rt,             "UnityEngine",              "RectTransform");
    NEED_CLS(K.u_graphic,        "UnityEngine.UI",           "Graphic");
    NEED_CLS(K.u_image,          "UnityEngine.UI",           "Image");
    NEED_CLS(K.u_texture,        "UnityEngine",              "Texture");
    NEED_CLS(K.u_tex2d,          "UnityEngine",              "Texture2D");
    NEED_CLS(K.u_sprite,         "UnityEngine",              "Sprite");
    NEED_CLS(K.u_color32,        "UnityEngine",              "Color32");
    NEED_CLS(K.faction_view,     "Refactor.UI",              "FactionManagementView");
    NEED_CLS(K.shortcut_view,    "Refactor.UI",              "PlayerUnitShortCutView");
    NEED_CLS(K.unit_entity,      "Refactor",                 "UnitEntity");
    NEED_CLS(K.entity_comp,      "Refactor.Main",            "EntityComponent");
    NEED_CLS(K.comp_list,        "Refactor.Main",            "ComponentList");
    NEED_CLS(K.skill_comp,       "Refactor.Component",       "SkillComponent");
    NEED_CLS(K.status_comp,      "Refactor.Component",       "StatusComponent");
    NEED_CLS(K.status_reader,    "Refactor",                 "StatusReader");
    NEED_CLS(K.aff_comp,         "Refactor.Component",       "AffecterComponent");
    NEED_CLS(K.aff_apply_data,   "Refactor",                 "AffecterApplyData");
    NEED_CLS(K.move_apply_data,  "Refactor",                 "MoveApplyData");
    NEED_CLS(K.tp_apply_data,    "Refactor",                 "TeleportApplyData");
    NEED_CLS(K.dead_apply_data,  "Refactor",                 "DeadApplyData");
    NEED_CLS(K.iselect_iface,    "Refactor",                 "ISelectReader");
    NEED_CLS(K.inmap_iface,      "Refactor",                 "IInMapDataSupplier");
    NEED_CLS(K.ientity_iface,    "Refactor",                 "IEntity");
    NEED_CLS(K.istatus_iface,    "Refactor.Component",       "IStatus");

    NEED_FLD(O.ic_cur_map,     "Refactor.Main.Processor", "ItemControlProcessor", "_currentMap");
    NEED_FLD(O.ic_inmaps,      "Refactor.Main.Processor", "ItemControlProcessor", "_inMapDatas");
    NEED_FLD(O.ic_lifecycle,   "Refactor.Main.Processor", "ItemControlProcessor", "_entityLifecycleHelper");
    NEED_FLD(O.lh_spawner,     "Refactor.Main",           "EntityLifecycleHelper","_unitSpawner");
    NEED_FLD(O.sp_select_data, "Refactor.Main.Processor", "SelectProcessor",      "_selectData");
    NEED_FLD(O.da_map_data,    "Refactor.Tick",           "DataApplier",          "_mapData");

    NEED_FLD(O.dsm_item,  "Refactor.Util", "DataSheetManager", "_itemTable");
    NEED_FLD(O.dsm_skill, "Refactor.Util", "DataSheetManager", "_skillTable");
    NEED_FLD(O.dsm_aff,   "Refactor.Util", "DataSheetManager", "_affecterTable");
    NEED_FLD(O.dsm_unit,  "Refactor.Util", "DataSheetManager", "_unitTable");
    NEED_FLD(O.dsm_text,  "Refactor.Util", "DataSheetManager", "_textKeyTable");

    NEED_FLD(O.itd_key,      "Util.Sheet", "ItemTableData",     "Key");
    NEED_FLD(O.itd_dev1,     "Util.Sheet", "ItemTableData",     "DevComment1");
    NEED_FLD(O.itd_type,     "Util.Sheet", "ItemTableData",     "ItemType");
    NEED_FLD(O.itd_sub,      "Util.Sheet", "ItemTableData",     "ItemSubType");
    NEED_FLD(O.itd_dur,      "Util.Sheet", "ItemTableData",     "Durability");
    NEED_FLD(O.itd_maxstack, "Util.Sheet", "ItemTableData",     "MaxStack");
    NEED_FLD(O.std_key,      "Util.Sheet", "SkillTableData",    "Key");
    NEED_FLD(O.std_dev,      "Util.Sheet", "SkillTableData",    "DevComment_SkillName");
    NEED_FLD(O.std_type,     "Util.Sheet", "SkillTableData",    "SkillType");
    NEED_FLD(O.atd_key,      "Util.Sheet", "AffecterTableData", "Key");
    NEED_FLD(O.atd_dev1,     "Util.Sheet", "AffecterTableData", "DevComment1");
    NEED_FLD(O.atd_maxstack, "Util.Sheet", "AffecterTableData", "MaxStack");
    NEED_FLD(O.atd_hasdur,   "Util.Sheet", "AffecterTableData", "HasDuration");
    NEED_FLD(O.utd_key,      "Util.Sheet", "UnitTableData",     "Key");
    NEED_FLD(O.utd_dev1,     "Util.Sheet", "UnitTableData",     "DevComment1");
    NEED_FLD(O.utd_faction,  "Util.Sheet", "UnitTableData",     "Faction");
    NEED_FLD(O.ttd_key,      "Util.Sheet", "TextKeyTableData",  "Key");
    NEED_FLD(O.ttd_en,       "Util.Sheet", "TextKeyTableData",  "English");

    NEED_FLD(O.unit_guid,    "Refactor",           "UnitEntity",      "<Guid>k__BackingField");
    NEED_FLD(O.unit_key,     "Refactor",           "UnitEntity",      "<Key>k__BackingField");
    NEED_FLD(O.ec_comps,     "Refactor.Main",      "EntityComponent", "_components");
    NEED_FLD(O.sk_cooldowns, "Refactor.Component", "SkillComponent",  "_cooldowns");
    NEED_FLD(O.sk_gcd,       "Refactor.Component", "SkillComponent",  "_globalCooldown");
    NEED_FLD(O.sk_bypass,    "Refactor.Component", "SkillComponent",  "_equipBypassList");
    NEED_FLD(O.mad_target,   "Refactor",           "MoveApplyData",   "<Target>k__BackingField");
    NEED_FLD(O.mad_pos,      "Refactor",           "MoveApplyData",   "<Position>k__BackingField");
    NEED_FLD(O.mad_force,    "Refactor",           "MoveApplyData",   "<ForceMove>k__BackingField");
    NEED_FLD(O.mad_logical,  "Refactor",           "MoveApplyData",   "<IsLogicalMove>k__BackingField");
    O.mad_prev = H->field_offset(K.move_apply_data, "<PreviousLogicalPosition>k__BackingField"); /* absent on 25846389 */
    NEED_FLD(O.fmv_sys_btn,  "Refactor.UI",        "FactionManagementView", "_systemMenuButton");

    O.ec_instance_fld  = I.class_get_field_from_name(K.entity_comp, "_instance");
    void *dsm_parent   = I.class_get_parent(K.dsm);
    O.dsm_instance_fld = dsm_parent ? I.class_get_field_from_name(dsm_parent, "_instance") : NULL;
    if (!O.ec_instance_fld || !O.dsm_instance_fld) {
        H->log(ME, "missing static _instance field");
        return -1;
    }

    M.input_keydown_mi = find_method_by_param(K.unity_input, "GetKeyDown", 1, 0, "KeyCode");
    if (!M.input_keydown_mi) M.input_keydown_mi = H->find_method(K.unity_input, "GetKeyDownInt", 1);
    M.input_keydown_fn = M.input_keydown_mi ? H->method_address(M.input_keydown_mi) : NULL;
    if (!M.input_keydown_fn) { H->log(ME, "missing UnityEngine.Input.GetKeyDown(KeyCode)"); return -1; }
    NEED_METH(M.input_mouse_mi,   M.input_mouse_fn,   "UnityEngine", "Input",  "get_mousePosition",0);
    NEED_METH(M.cam_main_mi,      M.cam_main_fn,      "UnityEngine", "Camera", "get_main",         0);
    NEED_METH(M.cam_s2w_mi,       M.cam_s2w_fn,       "UnityEngine", "Camera", "ScreenToWorldPoint",1);
    M.key_text_focus_mi = H->find_method(K.key_disp, "IsTextInputFocused", 0);
    M.key_text_focus_fn = M.key_text_focus_mi ? H->method_address(M.key_text_focus_mi) : NULL;

    /* ItemControlProcessor.TryAddToInventory (10 args on 27316807/27498443, 9 args on 25846389) */
    M.ic_try_add_mi = H->find_method(K.item_ctrl, "TryAddToInventory", 10);
    if (M.ic_try_add_mi) { M.ic_try_add_argc = 10; }
    else { M.ic_try_add_mi = H->find_method(K.item_ctrl, "TryAddToInventory", 9); M.ic_try_add_argc = 9; }
    M.ic_try_add_fn = M.ic_try_add_mi ? H->method_address(M.ic_try_add_mi) : NULL;

    /* ItemControlProcessor.DropToMap (8 args on 27316807/27498443, 7 args on 25846389) */
    M.ic_drop_mi = H->find_method(K.item_ctrl, "DropToMap", 8);
    if (M.ic_drop_mi) { M.ic_drop_argc = 8; }
    else { M.ic_drop_mi = H->find_method(K.item_ctrl, "DropToMap", 7); M.ic_drop_argc = 7; }
    M.ic_drop_fn = M.ic_drop_mi ? H->method_address(M.ic_drop_mi) : NULL;
    if (!M.ic_try_add_fn || !M.ic_drop_fn) {
        H->log(ME, "missing ItemControlProcessor TryAddToInventory / DropToMap");
        return -1;
    }

    NEED_METH(M.spawner_npc_mi,   M.spawner_npc_fn,   "Refactor.Main",           "UnitSpawner",       "SpawnNonPlayableUnit", 7);
    NEED_METH(M.da_apply_mi,      M.da_apply_fn,      "Refactor.Tick",           "DataApplier",       "Apply",                2);
    NEED_METH(M.aad_ctor_mi,      M.aad_ctor_fn,      "Refactor",                "AffecterApplyData", ".ctor",                6);
    NEED_METH(M.mad_ctor_mi,      M.mad_ctor_fn,      "Refactor",                "MoveApplyData",     ".ctor",                0);
    NEED_METH(M.tpd_ctor_mi,      M.tpd_ctor_fn,      "Refactor",                "TeleportApplyData", ".ctor",                4);
    NEED_METH(M.dad_ctor_mi,      M.dad_ctor_fn,      "Refactor",                "DeadApplyData",     ".ctor",                2);
    NEED_METH(M.clist_get_all_mi,    M.clist_get_all_fn,    "Refactor.Main",           "ComponentList",     "GetAllComponents",     0);
    NEED_METH(M.clist_try_reader_mi, M.clist_try_reader_fn, "Refactor.Main",           "ComponentList",     "TryGetReader",         2);
    NEED_METH(M.sr_get_val_mi,       M.sr_get_val_fn,       "Refactor",                "StatusReader",      "GetValue",             1);
    NEED_METH(M.sk_add_mi,           M.sk_add_fn,           "Refactor.Component",      "SkillComponent",    "AddSkill",             1);
    NEED_METH(M.sk_rem_mi,        M.sk_rem_fn,        "Refactor.Component",      "SkillComponent",    "RemoveSkill",          1);
    NEED_METH(M.st_get_mi,        M.st_get_fn,        "Refactor.Component",      "StatusComponent",   "GetStatus",            1);
    NEED_METH(M.aff_sub_mi,       M.aff_sub_fn,       "Refactor.Component",      "AffecterComponent", "SubtractStack",        2);
    NEED_METH(M.unit_is_dead_mi,  M.unit_is_dead_fn,  "Refactor",                "UnitEntity",        "get_IsDead",           0);
    NEED_METH(M.unit_faction_mi,  M.unit_faction_fn,  "Refactor",                "UnitEntity",        "get_Faction",          0);

    M.isel_get_all_mi      = dsl_need_method(H, ME, "Refactor",           "ISelectReader",      "GetAllSelected",       0);
    M.inmap_all_players_mi = dsl_need_method(H, ME, "Refactor",           "IInMapDataSupplier", "GetAllPlayerUnits",    1);
    M.inmap_get_lpos_mi    = dsl_need_method(H, ME, "Refactor",           "IInMapDataSupplier", "GetLogicalPosition",   1);
    M.inmap_near_mov_mi    = dsl_need_method(H, ME, "Refactor",           "IInMapDataSupplier", "GetNearMovablePosition",1);
    M.inmap_is_mov_mi      = dsl_need_method(H, ME, "Refactor",           "IInMapDataSupplier", "IsMovable",            1);
    M.ient_get_guid_mi     = dsl_need_method(H, ME, "Refactor",           "IEntity",            "get_Guid",             0);
    M.ist_get_val_mi       = dsl_need_method(H, ME, "Refactor.Component", "IStatus",            "get_Value",            0);
    M.ist_set_val_mi       = dsl_need_method(H, ME, "Refactor.Component", "IStatus",            "SetValue",             1);
    if (!M.isel_get_all_mi || !M.inmap_all_players_mi || !M.inmap_get_lpos_mi ||
        !M.inmap_near_mov_mi || !M.inmap_is_mov_mi || !M.ient_get_guid_mi ||
        !M.ist_get_val_mi || !M.ist_set_val_mi) {
        H->log(ME, "missing interface MethodInfo");
        return -1;
    }

    /* Unity UI & Sprite methods for docking into top-right yellow icon bar */
    NEED_METH(M.obj_alive_mi,  M.obj_alive_fn,  "UnityEngine",    "Object",        "op_Implicit",        1);
    M.obj_hide_mi = H->find_method(K.u_object, "set_hideFlags", 1);
    M.obj_hide_fn = M.obj_hide_mi ? H->method_address(M.obj_hide_mi) : NULL;
    NEED_METH(M.comp_tr_mi,    M.comp_tr_fn,    "UnityEngine",    "Component",     "get_transform",      0);
    M.comp_get_mi = find_method_by_param(K.u_comp, "GetComponent", 1, 0, "System.Type");
    M.comp_get_fn = M.comp_get_mi ? H->method_address(M.comp_get_mi) : NULL;
    NEED_METH(M.tr_parent_mi,  M.tr_parent_fn,  "UnityEngine",    "Transform",     "get_parent",         0);
    NEED_METH(M.tr_find_mi,    M.tr_find_fn,    "UnityEngine",    "Transform",     "Find",               1);
    NEED_METH(M.tr_setsib_mi,  M.tr_setsib_fn,  "UnityEngine",    "Transform",     "SetSiblingIndex",    1);
    NEED_METH(M.tr_ccount_mi,  M.tr_ccount_fn,  "UnityEngine",    "Transform",     "get_childCount",     0);
    NEED_METH(M.tr_child_mi,   M.tr_child_fn,   "UnityEngine",    "Transform",     "GetChild",           1);
    NEED_METH(M.rt_getpos_mi,  M.rt_getpos_fn,  "UnityEngine",    "RectTransform", "get_anchoredPosition",0);
    NEED_METH(M.rt_setpos_mi,  M.rt_setpos_fn,  "UnityEngine",    "RectTransform", "set_anchoredPosition",1);
    NEED_METH(M.rt_getsz_mi,   M.rt_getsz_fn,   "UnityEngine",    "RectTransform", "get_sizeDelta",      0);
    NEED_METH(M.rt_setsz_mi,   M.rt_setsz_fn,   "UnityEngine",    "RectTransform", "set_sizeDelta",      1);
    NEED_METH(M.rt_amin_mi,    M.rt_amin_fn,    "UnityEngine",    "RectTransform", "set_anchorMin",      1);
    NEED_METH(M.rt_amax_mi,    M.rt_amax_fn,    "UnityEngine",    "RectTransform", "set_anchorMax",      1);
    NEED_METH(M.rt_piv_mi,     M.rt_piv_fn,     "UnityEngine",    "RectTransform", "set_pivot",          1);
    NEED_METH(M.img_getspr_mi, M.img_getspr_fn, "UnityEngine.UI", "Image",         "get_sprite",         0);
    NEED_METH(M.img_setspr_mi, M.img_setspr_fn, "UnityEngine.UI", "Image",         "set_sprite",         1);
    M.img_type_mi = H->find_method(K.u_image, "set_type", 1);
    M.img_type_fn = M.img_type_mi ? H->method_address(M.img_type_mi) : NULL;
    M.gr_color_mi   = dsl_need_method(H, ME, "UnityEngine.UI", "Graphic", "set_color",         1);
    M.gr_raycast_mi = dsl_need_method(H, ME, "UnityEngine.UI", "Graphic", "set_raycastTarget", 1);
    M.tex_filter_mi = H->find_method(K.u_texture, "set_filterMode", 1);
    M.tex_filter_fn = M.tex_filter_mi ? H->method_address(M.tex_filter_mi) : NULL;
    M.tex_wrap_mi   = H->find_method(K.u_texture, "set_wrapMode", 1);
    M.tex_wrap_fn   = M.tex_wrap_mi ? H->method_address(M.tex_wrap_mi) : NULL;
    M.tex2d_ctor_mi = find_method_by_param(K.u_tex2d, ".ctor", 4, 2, "TextureFormat");
    M.tex2d_ctor_fn = M.tex2d_ctor_mi ? H->method_address(M.tex2d_ctor_mi) : NULL;
    NEED_METH(M.tex2d_setpx_mi,M.tex2d_setpx_fn,"UnityEngine",    "Texture2D",     "SetPixels32",        1);
    NEED_METH(M.tex2d_apply_mi,M.tex2d_apply_fn,"UnityEngine",    "Texture2D",     "Apply",              0);
    M.spr_create_mi = find_method_by_param(K.u_sprite, "Create", 4, 0, "Texture2D");
    M.spr_create_fn = M.spr_create_mi ? H->method_address(M.spr_create_mi) : NULL;
    if (!M.comp_get_fn || !M.gr_color_mi || !M.gr_raycast_mi || !M.tex2d_ctor_fn || !M.spr_create_fn) {
        H->log(ME, "missing Unity UI docking method");
        return -1;
    }
    return 0;
}

DSL_EXPORT int dsl_plugin_init(const DSLHost *host, DSLPlugin *self) {
    H = host;
    ME = self;

    load_settings();
    if (resolve_all() != 0) return -1;

    if (H->hook_method(ME, "Refactor.Main.Processor", "ItemControlProcessor", ".ctor", 0,
                       (void *)h_item_ctrl_ctor, (void **)&orig_item_ctrl_ctor) != 0 ||
        H->hook_method(ME, "Refactor.Main.Processor", "SelectProcessor", "Select", 1,
                       (void *)h_select_proc, (void **)&orig_select_proc) != 0 ||
        H->hook_method(ME, "Refactor.Tick", "DataApplier", "Inject", 3,
                       (void *)h_da_inject, (void **)&orig_da_inject) != 0) {
        H->log(ME, "failed to install passive service capture hooks");
        return -1;
    }

    dsl_on_event(H, ME, DSL_EV_FRAME,        DSL_EVF_WORLD, NULL,            on_frame_world,    NULL);
    dsl_on_event(H, ME, DSL_EV_WORLD_LOADED, 0,             NULL,            on_world_event,    NULL);
    dsl_on_event(H, ME, DSL_EV_WORLD_CLOSED, 0,             NULL,            on_world_event,    NULL);
    dsl_on_event(H, ME, DSL_EV_SCENE,        0,             NULL,            on_world_event,    NULL);
    dsl_on_event(H, ME, DSL_EV_VIEW_CREATED, 0,             K.faction_view,  on_hud_view_event, (void *)1);
    dsl_on_event(H, ME, DSL_EV_VIEW_SHOWN,   0,             K.faction_view,  on_hud_view_event, (void *)1);
    dsl_on_event(H, ME, DSL_EV_VIEW_CREATED, 0,             K.shortcut_view, on_hud_view_event, (void *)2);
    dsl_on_event(H, ME, DSL_EV_VIEW_SHOWN,   0,             K.shortcut_view, on_hud_view_event, (void *)2);
    dsl_on_setting_change(H, ME, on_setting_change, NULL);

    H->log(ME, "ready v0.2.1 (hotkey=%d, corner=%d, add_argc=%d, drop_argc=%d)",
           g_hotkey_code, g_show_corner, M.ic_try_add_argc, M.ic_drop_argc);
    return 0;
}
