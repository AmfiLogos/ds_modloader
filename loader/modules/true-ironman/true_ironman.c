// True Ironman (mod id true-ironman):
// Mid-dungeon save & resume + anti-save-scum triggers + optional strict single-slot Ironman mode,
// with full atomic sidecar persistence for latent mid-dungeon reload bugs (#81 & #96) across game
// builds 25846389, 27316807, and 27498443 (Mac arm64 + Win x64):
//
// 1. Mid-dungeon save enabling & anti-save-scum triggers:
//    - InputEventFactory.ConvertUIEventToEventData: sets QuitToTitleSceneRequested.autoSaveBeforeQuit
//      to true even when _currentMap == MapType.Dungeon (1).
//    - CampaignLoadingEventHandler..ctor / CampaignSaveHelper.{ResolveNextAutoSaveIndex,CleanupAutoSaves}:
//      captures the live save helper and enforces single rolling slot capacity when strict_ironman is enabled.
//    - SystemMenuPresenter.OnActivateView: disables manual Save/Load buttons right after the presenter
//      evaluates interactability in strict_ironman mode (zero race / zero 1-frame flash).
//    - CombatStateApplier.Apply (dungeon combat end -> debounced save), MainEventApplier.Apply(DeadApplyData)
//      (player death -> urgent save), DungeonBehaviorSimulator.OnEnterDungeon (fresh floor entry -> save),
//      and DSL_EV_FRAME periodic dungeon timer (live-reloaded via dsl_on_setting_change).
//
// 2. Sidecar JSON persistence fixing #81 (DungeonBehaviorSimulator + DungeonCoreHandler + TaskSourceContainer/SharedTaskData.IsStarted)
//    and #96 (AFFECTER_BeeHive.Passive_BeeHive + AFFECTER_MandrakeAwake.Passive_MandrakeAwake):
//    - Written atomically into <ModData>/true-ironman/save_<sanitized_save_name>.json on CampaignSaveLoader.Save.
//    - Loaded on CampaignSaveLoader.TryLoad and hydrated right after DungeonBehaviorSimulator.OnEnterDungeon,
//      TaskApplier.CalculateSideEffect, Passive_BeeHive.OnEnable, and Passive_MandrakeAwake.OnEnable.
//
// 100% by-name IL2CPP lookups, ICF=1 on Windows, clean 4-insn arm64 prologues across all 3 builds,
// T1h always-chain-orig, T2 uint8_t bools, T11 deterministic (zero UnityEngine.Random calls), zero FindObjectOfType.
#define DSL_PLUGIN_API 7
#include "dsl_sdk.h"
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#  include <direct.h>
#else
#  include <errno.h>
#  include <sys/stat.h>
#  include <time.h>
#  include <unistd.h>
#endif

DSL_PLUGIN();

static const DSLHost *H;
static DSLPlugin *ME;

typedef void *Obj;
typedef struct { uint64_t lo, hi; } Guid16;

#define AT(o, off, T) (*(T *)((char *)(o) + (off)))
#define AHDR 0x20 /* il2cpp array header: klass, monitor, bounds, max_length */

enum {
    MAP_BASE          = 0,
    MAP_DUNGEON       = 1,
    FACTION_PLAYER    = 1,
    COMBAT_IN_COMBAT  = 2,
    DSTATE_CORE_ACT   = 4
};

enum {
    SAVE_NONE      = 0,
    SAVE_DEBOUNCED = 1,
    SAVE_NORMAL    = 2,
    SAVE_URGENT    = 3
};

/* ---- Settings ---- */
static int g_strict_ironman       = 1;
static int g_save_on_death        = 1;
static int g_save_on_combat_end   = 1;
static int g_dungeon_autosave_sec = 120;

/* ---- IL2CPP runtime exports ---- */
static struct {
    void *(*object_get_class)(Obj);
    Obj (*object_new)(void *);
    void *(*class_get_parent)(void *);
    void *(*class_get_nested_types)(void *, void **);
    void *(*class_get_element_class)(void *);
    int32_t (*class_array_element_size)(void *);
    const char *(*class_get_name)(void *);
    void *(*class_get_methods)(void *, void **);
    const char *(*method_get_name)(void *);
    uint32_t (*method_get_param_count)(void *);
    void *(*method_get_param)(void *, uint32_t);
    char *(*type_get_name)(void *);
    void (*il_free)(void *);
    void *(*object_get_virtual_method)(Obj, void *);
    void (*wbarrier)(Obj, void **, Obj);
    const uint16_t *(*string_chars)(Obj);
    int32_t (*string_length)(Obj);
    Obj (*string_new)(const char *);
    uintptr_t (*gch_weak)(Obj, uint8_t);
    Obj (*gch_target)(uintptr_t);
    void (*gch_free)(uintptr_t);
    void *(*class_get_field_from_name)(void *, const char *);
    void (*field_static_get_value)(void *, void *);
} I;

/* ---- Resolved classes ---- */
static struct {
    void *input_factory;
    void *quit_req;
    void *cleh;
    void *campaign_data;
    void *save_helper;
    void *save_loader;
    void *dbs;
    void *core_handler;
    void *pending_group;
    void *room_respawn;
    void *raw_dungeon;
    void *task_container;
    void *task_source;
    void *shared_task;
    void *task_applier;
    void *task_apply_data;
    void *itask_reader;
    void *beehive_aff;
    void *beehive_passive;
    void *mandrake_aff;
    void *mandrake_passive;
    void *passive_action;
    void *combat_state_applier;
    void *combat_state_data;
    void *main_event_applier;
    void *dead_apply_data;
    void *unit_entity;
    void *building_entity;
    void *entity_comp;
    void *comp_list;
    void *affecter_comp;
    void *combat_info_comp;
    void *system_menu_view;
    void *sysmenu_presenter;
    void *inmap_iface;
    void *ientity_iface;
    void *list_guid_cls; /* captured lazily from live _activePatrolGroups / PendingCombatGroup */
} K;

/* ---- Resolved field offsets (100% by name) ---- */
static struct {
    int32_t if_cur_map, if_save_loader;
    int32_t qr_autosave;
    int32_t cleh_save_helper, cleh_save_loader, cleh_campaign_data;
    int32_t cdc_cur_map, cdc_task_container;
    int32_t sh_loader;
    int32_t sl_guid, sl_savename, sl_campaign_data;
    int32_t dbs_raw, dbs_inmap, dbs_respawns, dbs_state, dbs_handlers;
    int32_t dbs_seed, dbs_patrol_term, dbs_floor_min, dbs_core_act, dbs_safe_floor;
    int32_t raw_region, raw_floor, raw_seed;
    int32_t rri_room_id, rri_sched, rri_ready_tick;
    int32_t dch_queue, dch_active, dch_pending;
    int32_t pcg_guids, pcg_ticks;
    int32_t tc_task_source, ts_all_tasks;
    int32_t task_guid, task_is_started;
    int32_t ta_reader;
    int32_t tad_guid;
    int32_t pa_owner;
    int32_t bh_gather, bh_time, bh_spawn_cnt, bh_spawn_max;
    int32_t md_gather, md_time;
    int32_t csa_map, csa_comps;
    int32_t csd_target, csd_state;
    int32_t dad_target;
    int32_t unit_guid, bld_guid;
    int32_t ec_comps;
    int32_t ci_state;
    int32_t vp_view;
    void *ec_instance_fld;
} O;

/* ---- Resolved MethodInfo* & code pointers ---- */
static struct {
    void *sh_req_autosave_mi, *sh_req_autosave_fn;
    void *sh_is_autosaving_mi, *sh_is_autosaving_fn;
    void *sl_is_saving_mi, *sl_is_saving_fn;
    void *sl_save_mi;
    int sl_save_argc;
    void *rri_ctor_mi, *rri_ctor_fn;
    void *pcg_ctor_mi, *pcg_ctor_fn;
    void *unit_faction_mi, *unit_faction_fn;
    void *unit_is_dead_mi, *unit_is_dead_fn;
    void *aff_has_mi, *aff_has_fn;
    void *clist_get_all_mi, *clist_get_all_fn;
    void *smv_set_save_mi, *smv_set_save_fn;
    void *smv_set_load_mi, *smv_set_load_fn;
    void *itask_get_or_def_mi;
    void *inmap_is_valid_mi;
    void *inmap_all_players_mi;
    void *ientity_get_guid_mi;
} M;

/* ---- Hook trampolines ---- */
typedef Obj (*fn_ui_event_t)(Obj self, Obj ui_input, int32_t modifier, void *mi);
typedef void (*fn_ctor0_t)(Obj self, void *mi);
typedef void (*fn_cleh_ctor_t)(Obj self, Obj a1, Obj a2, Obj a3, void *mi);
typedef int32_t (*fn_resolve_idx_t)(Obj self, Obj save_load_set, Guid16 campaign_guid, int32_t max_count, void *mi);
typedef void (*fn_cleanup_auto_t)(Obj self, Guid16 campaign_guid, int32_t max_count, Obj retained_name, void *mi);
typedef uint8_t (*fn_save4_t)(Obj self, Obj name, uint8_t is_auto, Obj display, Obj lease, void *mi);
typedef uint8_t (*fn_save3_t)(Obj self, Obj name, uint8_t is_auto, Obj display, void *mi);
typedef uint8_t (*fn_tryload_t)(Obj self, Obj fname, Obj *out_data, Obj *out_reason, void *mi);
typedef void (*fn_enter_dungeon_t)(Obj self, Obj runtime_dungeon, void *mi);
typedef Obj (*fn_calc_side_t)(Obj self, Obj data, void *mi);
typedef void (*fn_passive_enable_t)(Obj self, Obj tick_event, Obj inmap, void *mi);
typedef void (*fn_apply2_t)(Obj self, Obj data, Obj derive, void *mi);
typedef void (*fn_apply1_t)(Obj self, Obj data, void *mi);
typedef void (*fn_void0_t)(Obj self, void *mi);

static fn_ui_event_t orig_ui_event;
static fn_cleh_ctor_t orig_cleh_ctor;
static fn_resolve_idx_t orig_resolve_autosave_idx;
static fn_cleanup_auto_t orig_cleanup_autosaves;
static fn_save4_t orig_save4;
static fn_save3_t orig_save3;
static fn_tryload_t orig_tryload;
static fn_enter_dungeon_t orig_enter_dungeon;
static fn_calc_side_t orig_calc_side_effect;
static fn_passive_enable_t orig_beehive_enable;
static fn_passive_enable_t orig_mandrake_enable;
static fn_apply2_t orig_combat_state_apply;
static fn_apply1_t orig_dead_apply;
static fn_void0_t orig_sysmenu_activate;

/* ---- Direct call types ---- */
typedef void (*fn_req_autosave_t)(Obj self, uint8_t force, void *mi);
typedef uint8_t (*fn_bool0_t)(Obj self, void *mi);
typedef int32_t (*fn_i32_0_t)(Obj self, void *mi);
typedef uint8_t (*fn_aff_has_t)(Obj self, Obj key_str, void *mi);
typedef Obj (*fn_obj0_t)(Obj self, void *mi);
typedef void (*fn_pcg_ctor_t)(Obj self, Obj guids_list, int32_t ticks, void *mi);
typedef void (*fn_smv_set_save_t)(Obj self, uint8_t can_save, Obj reason, void *mi);
typedef void (*fn_smv_set_load_t)(Obj self, uint8_t can_load, void *mi);
typedef Obj (*fn_itask_get_t)(Obj self, Guid16 guid, void *mi);
typedef uint8_t (*fn_inmap_is_valid_t)(Obj self, Guid16 guid, void *mi);
typedef Obj (*fn_inmap_players_t)(Obj self, uint8_t include_dead, void *mi);
typedef Guid16 (*fn_ientity_guid_t)(Obj self, void *mi);

/* ---- Live object weak handles ---- */
static uintptr_t g_input_factory_h = 0;
static uintptr_t g_cleh_h          = 0;
static uintptr_t g_save_helper_h   = 0;
static uintptr_t g_save_loader_h   = 0;
static uintptr_t g_dbs_h           = 0;

#define MAX_LIVE_HAZARDS 64
static uintptr_t g_live_beehives[MAX_LIVE_HAZARDS];
static uintptr_t g_live_mandrakes[MAX_LIVE_HAZARDS];

/* ---- Save request & timer state ---- */
static int g_save_want = SAVE_NONE;
static uint64_t g_save_ready_ms = 0;
static uint64_t g_last_save_req_ms = 0;
static int g_saw_dungeon_combat = 0;
static int g_loading_from_save = 0;
static int g_dungeon_restored = 0;

/* ---- Restored started tasks buffer (loaded from sidecar on TryLoad) ---- */
#define MAX_STARTED_TASKS 256
static Guid16 g_restored_started[MAX_STARTED_TASKS];
static int g_restored_started_n = 0;

/* ---- Sidecar in-memory model (#81 + #96) ---- */
#define MAX_ROOMS         128
#define MAX_QUEUE_ROOMS   64
#define MAX_PATROL_GROUPS 32
#define MAX_GROUP_UNITS   32
#define MAX_PENDING_GRPS  32
#define MAX_HAZARD_RECS   64
#define MAX_STR_KEY       64

typedef struct {
    char room_id[MAX_STR_KEY];
    int scheduled;
    int32_t ready_tick;
} RoomRespawnRec;

typedef struct {
    Guid16 guids[MAX_GROUP_UNITS];
    int count;
    int32_t remaining_ticks;
} UnitGroupRec;

typedef struct {
    Guid16 owner_guid;
    int is_gather_start;
    int32_t time_counter;
    int32_t spawn_count;
} HazardRec;

typedef struct {
    int valid;
    int has_dungeon;
    char save_name[128];
    char floor_sig[64];
    int32_t dungeon_state;
    int32_t current_seed;
    int32_t patrol_term;
    int32_t floor_entered_min;
    int is_core_activated;
    int is_in_safe_floor;
    RoomRespawnRec rooms[MAX_ROOMS];
    int rooms_n;
    char patrol_queue[MAX_QUEUE_ROOMS][MAX_STR_KEY];
    int patrol_queue_n;
    UnitGroupRec active_groups[MAX_PATROL_GROUPS];
    int active_groups_n;
    UnitGroupRec pending_groups[MAX_PENDING_GRPS];
    int pending_groups_n;
    Guid16 started_tasks[MAX_STARTED_TASKS];
    int started_tasks_n;
    HazardRec beehives[MAX_HAZARD_RECS];
    int beehives_n;
    HazardRec mandrakes[MAX_HAZARD_RECS];
    int mandrakes_n;
} SidecarState;

static SidecarState g_pending_restore;
static SidecarState g_save_snap; /* static to keep stack frames tiny */

/* ---- Platform time / fs helpers ---- */
static uint64_t now_ms(void) {
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
#endif
}

static void ensure_dir(const char *path) {
    if (!path || !path[0]) return;
#ifdef _WIN32
    _mkdir(path);
#else
    mkdir(path, 0755);
#endif
}

static int atomic_replace_file(const char *tmp_path, const char *dst_path) {
#ifdef _WIN32
    return MoveFileExA(tmp_path, dst_path, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
#else
    return rename(tmp_path, dst_path);
#endif
}

/* ---- Inline IL2CPP & Guid helpers ---- */
static inline void *obj_class(Obj o) {
    return o ? I.object_get_class(o) : NULL;
}

static inline void wset(Obj o, int32_t off, Obj v) {
    void **p = (void **)((char *)o + off);
    if (I.wbarrier) I.wbarrier(o, p, v);
    else *p = v;
}

static inline int32_t arr_len(Obj arr) {
    return arr ? (int32_t)AT(arr, 0x18, uintptr_t) : 0;
}

static inline int guid_eq(Guid16 a, Guid16 b) {
    return a.lo == b.lo && a.hi == b.hi;
}

static inline int guid_nonzero(Guid16 g) {
    return (g.lo | g.hi) != 0;
}

static void guid_to_hex(Guid16 g, char out[33]) {
    snprintf(out, 33, "%016llx%016llx",
             (unsigned long long)g.lo, (unsigned long long)g.hi);
}

static int hex_to_guid(const char *hex, Guid16 *out) {
    if (!hex || strlen(hex) < 32) return 0;
    char lo_s[17], hi_s[17];
    memcpy(lo_s, hex, 16); lo_s[16] = 0;
    memcpy(hi_s, hex + 16, 16); hi_s[16] = 0;
    char *e1 = NULL, *e2 = NULL;
    uint64_t lo = strtoull(lo_s, &e1, 16);
    uint64_t hi = strtoull(hi_s, &e2, 16);
    if (!e1 || *e1 != 0 || !e2 || *e2 != 0) return 0;
    out->lo = lo;
    out->hi = hi;
    return 1;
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
        if (c < 0x80) {
            out[pos++] = (char)c;
        } else if (c < 0x800 && pos + 2 < cap) {
            out[pos++] = (char)(0xC0 | (c >> 6));
            out[pos++] = (char)(0x80 | (c & 0x3F));
        } else if (pos + 3 < cap) {
            out[pos++] = (char)(0xE0 | (c >> 12));
            out[pos++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[pos++] = (char)(0x80 | (c & 0x3F));
        } else {
            break;
        }
    }
    out[pos] = 0;
}

static void sanitize_filename(const char *src, char *out, size_t cap) {
    size_t pos = 0;
    if (src) {
        for (const unsigned char *p = (const unsigned char *)src; *p && pos + 1 < cap; p++) {
            unsigned char c = *p;
            if (isalnum(c) || c == '-' || c == '_') out[pos++] = (char)c;
            else out[pos++] = '_';
        }
    }
    if (pos == 0 && cap > 1) { out[pos++] = '0'; }
    out[pos] = 0;
}

static Obj weak_get(uintptr_t *slot) {
    if (!slot || !*slot) return NULL;
    Obj o = I.gch_target(*slot);
    if (!o) {
        I.gch_free(*slot);
        *slot = 0;
    }
    return o;
}

static void weak_set(uintptr_t *slot, Obj obj) {
    if (!slot) return;
    if (*slot) {
        Obj cur = I.gch_target(*slot);
        if (cur == obj) return;
        I.gch_free(*slot);
        *slot = 0;
    }
    if (obj) *slot = I.gch_weak(obj, 0);
}

static void weak_clear(uintptr_t *slot) {
    if (slot && *slot) {
        I.gch_free(*slot);
        *slot = 0;
    }
}

static void hazard_track(uintptr_t *arr, Obj obj) {
    if (!obj) return;
    int free_idx = -1;
    for (int i = 0; i < MAX_LIVE_HAZARDS; i++) {
        if (!arr[i]) {
            if (free_idx < 0) free_idx = i;
            continue;
        }
        Obj cur = I.gch_target(arr[i]);
        if (!cur) {
            I.gch_free(arr[i]);
            arr[i] = 0;
            if (free_idx < 0) free_idx = i;
        } else if (cur == obj) {
            return;
        }
    }
    if (free_idx >= 0) arr[free_idx] = I.gch_weak(obj, 0);
}

/* ---- Interface virtual dispatch cache ---- */
typedef struct {
    void *klass;
    void *iface_mi;
    void *vmi;
    void *fn;
} VDispatchEntry;

#define MAX_VDISPATCH 32
static VDispatchEntry g_vdisp[MAX_VDISPATCH];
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
    if (fn && g_vdisp_n < MAX_VDISPATCH) {
        g_vdisp[g_vdisp_n].klass = cls;
        g_vdisp[g_vdisp_n].iface_mi = iface_mi;
        g_vdisp[g_vdisp_n].vmi = vmi;
        g_vdisp[g_vdisp_n].fn = fn;
        g_vdisp_n++;
    }
    *out_vmi = vmi;
    return fn;
}

static Guid16 entity_guid(Obj ent) {
    Guid16 z = { 0, 0 };
    if (!ent) return z;
    void *cls = obj_class(ent);
    if (cls == K.unit_entity) return AT(ent, O.unit_guid, Guid16);
    if (cls == K.building_entity) return AT(ent, O.bld_guid, Guid16);
    void *vmi = NULL;
    void *fn = resolve_iface_fn(ent, M.ientity_get_guid_mi, &vmi);
    return fn ? ((fn_ientity_guid_t)fn)(ent, vmi) : z;
}

static uint8_t inmap_is_valid(Obj inmap, Guid16 g) {
    if (!inmap || !guid_nonzero(g)) return 0;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(inmap, M.inmap_is_valid_mi, &vmi);
    return fn ? ((fn_inmap_is_valid_t)fn)(inmap, g, vmi) : 1;
}

/* ---- Concrete generic List<T> / Queue<T> / Dictionary<K,V> dynamic layout helpers ---- */
typedef struct {
    void *klass;
    int32_t o_items, o_size;
} ListLay;

typedef struct {
    void *klass;
    int32_t o_entries, o_count;
    int32_t e_stride, e_hash, e_key, e_val;
} DictLay;

#define MAX_GEN_CACHE 24
static ListLay g_list_lay[MAX_GEN_CACHE];
static int g_list_lay_n = 0;
static DictLay g_dict_lay[MAX_GEN_CACHE];
static int g_dict_lay_n = 0;

static const ListLay *get_list_lay(Obj list) {
    void *cls = obj_class(list);
    if (!cls) return NULL;
    for (int i = 0; i < g_list_lay_n; i++) {
        if (g_list_lay[i].klass == cls) return &g_list_lay[i];
    }
    int32_t oi = H->field_offset(cls, "_items");
    int32_t os = H->field_offset(cls, "_size");
    if (oi < 0 || os < 0) return NULL;
    int s = g_list_lay_n < MAX_GEN_CACHE ? g_list_lay_n++ : MAX_GEN_CACHE - 1;
    g_list_lay[s].klass = cls;
    g_list_lay[s].o_items = oi;
    g_list_lay[s].o_size = os;
    return &g_list_lay[s];
}

static const DictLay *get_dict_lay(Obj dict) {
    void *cls = obj_class(dict);
    if (!cls) return NULL;
    for (int i = 0; i < g_dict_lay_n; i++) {
        if (g_dict_lay[i].klass == cls) return &g_dict_lay[i];
    }
    int32_t oe = H->field_offset(cls, "_entries");
    int32_t oc = H->field_offset(cls, "_count");
    if (oe < 0 || oc < 0) return NULL;
    Obj entries = AT(dict, oe, Obj);
    if (!entries) return NULL; /* entries not allocated yet; safe to retry once populated */
    void *arr_cls = obj_class(entries);
    void *ent_cls = arr_cls ? I.class_get_element_class(arr_cls) : NULL;
    if (!ent_cls) return NULL;
    int32_t stride = I.class_array_element_size(ent_cls);
    int32_t oh = H->field_offset(ent_cls, "hashCode");
    int32_t ok = H->field_offset(ent_cls, "key");
    int32_t ov = H->field_offset(ent_cls, "value");
    if (stride <= 0 || oh < 0 || ok < 0 || ov < 0) return NULL;
    /* IL2CPP reports value-type field offsets relative to boxed Il2CppObject (+0x10). */
    int32_t box_hdr = (oh >= 0x10) ? 0x10 : 0;
    int s = g_dict_lay_n < MAX_GEN_CACHE ? g_dict_lay_n++ : MAX_GEN_CACHE - 1;
    g_dict_lay[s].klass = cls;
    g_dict_lay[s].o_entries = oe;
    g_dict_lay[s].o_count = oc;
    g_dict_lay[s].e_stride = stride;
    g_dict_lay[s].e_hash = oh - box_hdr;
    g_dict_lay[s].e_key = ok - box_hdr;
    g_dict_lay[s].e_val = ov - box_hdr;
    return &g_dict_lay[s];
}

/* Look up a specific component class on any IEntity via EntityComponent._instance._components */
static Obj find_entity_component(Obj ent, void *target_comp_cls) {
    if (!ent || !target_comp_cls || !O.ec_instance_fld) return NULL;
    Obj ec = NULL;
    I.field_static_get_value(O.ec_instance_fld, &ec);
    if (!ec) return NULL;
    Obj dict = AT(ec, O.ec_comps, Obj);
    if (!dict) return NULL;
    void *dict_cls = obj_class(dict);
    void *try_mi = H->find_method(dict_cls, "TryGetValue", 2);
    void *try_fn = try_mi ? H->method_address(try_mi) : NULL;
    if (!try_fn) return NULL;
    typedef uint8_t (*fn_try_get_t)(Obj d, Obj key, Obj *out_val, void *mi);
    Obj clist = NULL;
    if (!((fn_try_get_t)try_fn)(dict, ent, &clist, try_mi) || !clist) return NULL;
    Obj list = ((fn_obj0_t)M.clist_get_all_fn)(clist, M.clist_get_all_mi);
    if (!list) return NULL;
    const ListLay *ll = get_list_lay(list);
    if (!ll) return NULL;
    Obj items = AT(list, ll->o_items, Obj);
    int32_t sz = AT(list, ll->o_size, int32_t);
    int32_t cap = arr_len(items);
    if (sz > cap) sz = cap;
    for (int32_t i = 0; i < sz; i++) {
        Obj c = AT(items, AHDR + i * (int32_t)sizeof(Obj), Obj);
        if (c && obj_class(c) == target_comp_cls) return c;
    }
    return NULL;
}

static int entity_has_affecter(Obj ent, const char *key_ascii) {
    Obj ac = find_entity_component(ent, K.affecter_comp);
    if (!ac) return 0;
    Obj ks = I.string_new(key_ascii);
    if (!ks) return 0;
    return ((fn_aff_has_t)M.aff_has_fn)(ac, ks, M.aff_has_mi) != 0;
}

/* ---- Sidecar path & compact JSON writer / parser ---- */
static int build_sidecar_path(const char *save_name, char *out, size_t cap) {
    const char *dir = dsl_mod_data_dir(H, ME);
    if (!dir || !dir[0] || !save_name || !save_name[0]) return -1;
    ensure_dir(dir);
    char clean[96];
    sanitize_filename(save_name, clean, sizeof(clean));
    int n = snprintf(out, cap, "%s/save_%s.json", dir, clean);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

static void json_write_escaped(FILE *f, const char *s) {
    fputc('"', f);
    for (const unsigned char *p = (const unsigned char *)s; p && *p; p++) {
        if (*p == '"' || *p == '\\') { fputc('\\', f); fputc((char)*p, f); }
        else if (*p >= 0x20) { fputc((char)*p, f); }
    }
    fputc('"', f);
}

static int write_sidecar_json(const SidecarState *st) {
    char dst[512], tmp[528];
    if (build_sidecar_path(st->save_name, dst, sizeof(dst)) != 0) return -1;
    snprintf(tmp, sizeof(tmp), "%s.tmp", dst);

    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;

    fprintf(f, "{\n  \"schema_version\": 1,\n  \"save_name\": ");
    json_write_escaped(f, st->save_name);
    fprintf(f, ",\n  \"has_dungeon\": %d,\n  \"floor_sig\": ", st->has_dungeon);
    json_write_escaped(f, st->floor_sig);
    fprintf(f, ",\n  \"dungeon_state\": %d,\n  \"current_seed\": %d,\n  \"patrol_term\": %d,\n"
               "  \"floor_entered_min\": %d,\n  \"is_core_activated\": %d,\n  \"is_in_safe_floor\": %d,\n",
            st->dungeon_state, st->current_seed, st->patrol_term,
            st->floor_entered_min, st->is_core_activated, st->is_in_safe_floor);

    /* rooms */
    fprintf(f, "  \"rooms\": [");
    for (int i = 0; i < st->rooms_n; i++) {
        if (i) fputc(',', f);
        fprintf(f, "\n    {\"id\": ");
        json_write_escaped(f, st->rooms[i].room_id);
        fprintf(f, ", \"sched\": %d, \"tick\": %d}", st->rooms[i].scheduled, st->rooms[i].ready_tick);
    }
    fprintf(f, "],\n");

    /* patrol_queue */
    fprintf(f, "  \"patrol_queue\": [");
    for (int i = 0; i < st->patrol_queue_n; i++) {
        if (i) fputc(',', f);
        json_write_escaped(f, st->patrol_queue[i]);
    }
    fprintf(f, "],\n");

    /* active_groups */
    fprintf(f, "  \"active_groups\": [");
    for (int i = 0; i < st->active_groups_n; i++) {
        if (i) fputc(',', f);
        fputc('[', f);
        for (int j = 0; j < st->active_groups[i].count; j++) {
            char hx[33];
            guid_to_hex(st->active_groups[i].guids[j], hx);
            if (j) fputc(',', f);
            fprintf(f, "\"%s\"", hx);
        }
        fputc(']', f);
    }
    fprintf(f, "],\n");

    /* pending_groups */
    fprintf(f, "  \"pending_groups\": [");
    for (int i = 0; i < st->pending_groups_n; i++) {
        if (i) fputc(',', f);
        fprintf(f, "\n    {\"ticks\": %d, \"guids\": [", st->pending_groups[i].remaining_ticks);
        for (int j = 0; j < st->pending_groups[i].count; j++) {
            char hx[33];
            guid_to_hex(st->pending_groups[i].guids[j], hx);
            if (j) fputc(',', f);
            fprintf(f, "\"%s\"", hx);
        }
        fprintf(f, "]}");
    }
    fprintf(f, "],\n");

    /* started_tasks */
    fprintf(f, "  \"started_tasks\": [");
    for (int i = 0; i < st->started_tasks_n; i++) {
        char hx[33];
        guid_to_hex(st->started_tasks[i], hx);
        if (i) fputc(',', f);
        fprintf(f, "\"%s\"", hx);
    }
    fprintf(f, "],\n");

    /* beehives */
    fprintf(f, "  \"beehives\": [");
    for (int i = 0; i < st->beehives_n; i++) {
        char hx[33];
        guid_to_hex(st->beehives[i].owner_guid, hx);
        if (i) fputc(',', f);
        fprintf(f, "\n    {\"guid\": \"%s\", \"gather\": %d, \"time\": %d, \"count\": %d}",
                hx, st->beehives[i].is_gather_start, st->beehives[i].time_counter, st->beehives[i].spawn_count);
    }
    fprintf(f, "],\n");

    /* mandrakes */
    fprintf(f, "  \"mandrakes\": [");
    for (int i = 0; i < st->mandrakes_n; i++) {
        char hx[33];
        guid_to_hex(st->mandrakes[i].owner_guid, hx);
        if (i) fputc(',', f);
        fprintf(f, "\n    {\"guid\": \"%s\", \"gather\": %d, \"time\": %d}",
                hx, st->mandrakes[i].is_gather_start, st->mandrakes[i].time_counter);
    }
    fprintf(f, "]\n}\n");

    fflush(f);
#ifndef _WIN32
    fsync(fileno(f));
#endif
    fclose(f);
    return atomic_replace_file(tmp, dst);
}

/* ---- Minimal defensive JSON reader (only parses our own schema above) ---- */
static const char *skip_ws(const char *p) {
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static const char *parse_jstr(const char *p, char *out, size_t cap) {
    p = skip_ws(p);
    if (!p || *p != '"') return NULL;
    p++;
    size_t pos = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) p++;
        if (out && pos + 1 < cap) out[pos++] = *p;
        p++;
    }
    if (out && cap > 0) out[pos] = 0;
    return (*p == '"') ? p + 1 : NULL;
}

static const char *parse_jint(const char *p, int32_t *out) {
    p = skip_ws(p);
    if (!p) return NULL;
    char *end = NULL;
    long v = strtol(p, &end, 10);
    if (end == p) return NULL;
    if (out) *out = (int32_t)v;
    return end;
}

static const char *find_jkey(const char *buf, const char *key) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(buf, pat);
    if (!p) return NULL;
    p += strlen(pat);
    p = skip_ws(p);
    if (*p != ':') return NULL;
    return skip_ws(p + 1);
}

static const char *find_array_end(const char *p) {
    int depth = 0;
    int in_str = 0;
    for (; p && *p; p++) {
        if (in_str) {
            if (*p == '\\' && p[1]) p++;
            else if (*p == '"') in_str = 0;
        } else {
            if (*p == '"') in_str = 1;
            else if (*p == '[') depth++;
            else if (*p == ']') {
                depth--;
                if (depth == 0) return p;
            }
        }
    }
    return NULL;
}

static int read_sidecar_json(const char *save_name, SidecarState *out) {
    memset(out, 0, sizeof(*out));
    char path[512];
    if (build_sidecar_path(save_name, path, sizeof(path)) != 0) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0 || sz > 512 * 1024) { fclose(f); return -1; }
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return -1; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = 0;

    int32_t ver = 0;
    const char *p = find_jkey(buf, "schema_version");
    if (!p || !parse_jint(p, &ver) || ver != 1) { free(buf); return -1; }

    if ((p = find_jkey(buf, "save_name"))) parse_jstr(p, out->save_name, sizeof(out->save_name));
    if ((p = find_jkey(buf, "has_dungeon"))) parse_jint(p, &out->has_dungeon);
    if ((p = find_jkey(buf, "floor_sig"))) parse_jstr(p, out->floor_sig, sizeof(out->floor_sig));
    if ((p = find_jkey(buf, "dungeon_state"))) parse_jint(p, &out->dungeon_state);
    if ((p = find_jkey(buf, "current_seed"))) parse_jint(p, &out->current_seed);
    if ((p = find_jkey(buf, "patrol_term"))) parse_jint(p, &out->patrol_term);
    if ((p = find_jkey(buf, "floor_entered_min"))) parse_jint(p, &out->floor_entered_min);
    if ((p = find_jkey(buf, "is_core_activated"))) parse_jint(p, &out->is_core_activated);
    if ((p = find_jkey(buf, "is_in_safe_floor"))) parse_jint(p, &out->is_in_safe_floor);

    /* rooms */
    if ((p = find_jkey(buf, "rooms")) && *p == '[') {
        const char *end = find_array_end(p);
        const char *q = p + 1;
        while (end && q < end && out->rooms_n < MAX_ROOMS) {
            q = strchr(q, '{');
            if (!q || q >= end) break;
            const char *obj_end = strchr(q, '}');
            if (!obj_end || obj_end > end) break;
            char tmp[256];
            size_t len = (size_t)(obj_end - q + 1);
            if (len < sizeof(tmp)) {
                memcpy(tmp, q, len); tmp[len] = 0;
                RoomRespawnRec *r = &out->rooms[out->rooms_n];
                const char *v;
                if ((v = find_jkey(tmp, "id")) && parse_jstr(v, r->room_id, sizeof(r->room_id))) {
                    if ((v = find_jkey(tmp, "sched"))) parse_jint(v, &r->scheduled);
                    if ((v = find_jkey(tmp, "tick"))) parse_jint(v, &r->ready_tick);
                    out->rooms_n++;
                }
            }
            q = obj_end + 1;
        }
    }

    /* patrol_queue */
    if ((p = find_jkey(buf, "patrol_queue")) && *p == '[') {
        const char *end = find_array_end(p);
        const char *q = p + 1;
        while (end && q < end && out->patrol_queue_n < MAX_QUEUE_ROOMS) {
            q = skip_ws(q);
            if (*q == ',') { q++; continue; }
            if (*q != '"') break;
            q = parse_jstr(q, out->patrol_queue[out->patrol_queue_n], MAX_STR_KEY);
            if (!q) break;
            out->patrol_queue_n++;
        }
    }

    /* active_groups */
    if ((p = find_jkey(buf, "active_groups")) && *p == '[') {
        const char *end = find_array_end(p);
        const char *q = p + 1;
        while (end && q < end && out->active_groups_n < MAX_PATROL_GROUPS) {
            q = strchr(q, '[');
            if (!q || q >= end) break;
            const char *ge = find_array_end(q);
            if (!ge || ge > end) break;
            UnitGroupRec *g = &out->active_groups[out->active_groups_n];
            g->count = 0;
            const char *s = q + 1;
            while (s < ge && g->count < MAX_GROUP_UNITS) {
                s = skip_ws(s);
                if (*s == ',') { s++; continue; }
                if (*s != '"') break;
                char hx[40];
                s = parse_jstr(s, hx, sizeof(hx));
                if (!s) break;
                if (hex_to_guid(hx, &g->guids[g->count])) g->count++;
            }
            if (g->count > 0) out->active_groups_n++;
            q = ge + 1;
        }
    }

    /* pending_groups */
    if ((p = find_jkey(buf, "pending_groups")) && *p == '[') {
        const char *end = find_array_end(p);
        const char *q = p + 1;
        while (end && q < end && out->pending_groups_n < MAX_PENDING_GRPS) {
            q = strchr(q, '{');
            if (!q || q >= end) break;
            const char *oe = strchr(q, '}');
            if (!oe || oe > end) break;
            size_t len = (size_t)(oe - q + 1);
            char *tmp = (char *)malloc(len + 1);
            if (tmp) {
                memcpy(tmp, q, len); tmp[len] = 0;
                UnitGroupRec *g = &out->pending_groups[out->pending_groups_n];
                g->count = 0;
                g->remaining_ticks = 0;
                const char *v;
                if ((v = find_jkey(tmp, "ticks"))) parse_jint(v, &g->remaining_ticks);
                if ((v = find_jkey(tmp, "guids")) && *v == '[') {
                    const char *ge = find_array_end(v);
                    const char *s = v + 1;
                    while (ge && s < ge && g->count < MAX_GROUP_UNITS) {
                        s = skip_ws(s);
                        if (*s == ',') { s++; continue; }
                        if (*s != '"') break;
                        char hx[40];
                        s = parse_jstr(s, hx, sizeof(hx));
                        if (!s) break;
                        if (hex_to_guid(hx, &g->guids[g->count])) g->count++;
                    }
                }
                if (g->count > 0) out->pending_groups_n++;
                free(tmp);
            }
            q = oe + 1;
        }
    }

    /* started_tasks */
    if ((p = find_jkey(buf, "started_tasks")) && *p == '[') {
        const char *end = find_array_end(p);
        const char *q = p + 1;
        while (end && q < end && out->started_tasks_n < MAX_STARTED_TASKS) {
            q = skip_ws(q);
            if (*q == ',') { q++; continue; }
            if (*q != '"') break;
            char hx[40];
            q = parse_jstr(q, hx, sizeof(hx));
            if (!q) break;
            if (hex_to_guid(hx, &out->started_tasks[out->started_tasks_n])) out->started_tasks_n++;
        }
    }

    /* beehives */
    if ((p = find_jkey(buf, "beehives")) && *p == '[') {
        const char *end = find_array_end(p);
        const char *q = p + 1;
        while (end && q < end && out->beehives_n < MAX_HAZARD_RECS) {
            q = strchr(q, '{');
            if (!q || q >= end) break;
            const char *oe = strchr(q, '}');
            if (!oe || oe > end) break;
            char tmp[256];
            size_t len = (size_t)(oe - q + 1);
            if (len < sizeof(tmp)) {
                memcpy(tmp, q, len); tmp[len] = 0;
                HazardRec *h = &out->beehives[out->beehives_n];
                char hx[40];
                const char *v;
                if ((v = find_jkey(tmp, "guid")) && parse_jstr(v, hx, sizeof(hx)) && hex_to_guid(hx, &h->owner_guid)) {
                    if ((v = find_jkey(tmp, "gather"))) parse_jint(v, &h->is_gather_start);
                    if ((v = find_jkey(tmp, "time"))) parse_jint(v, &h->time_counter);
                    if ((v = find_jkey(tmp, "count"))) parse_jint(v, &h->spawn_count);
                    out->beehives_n++;
                }
            }
            q = oe + 1;
        }
    }

    /* mandrakes */
    if ((p = find_jkey(buf, "mandrakes")) && *p == '[') {
        const char *end = find_array_end(p);
        const char *q = p + 1;
        while (end && q < end && out->mandrakes_n < MAX_HAZARD_RECS) {
            q = strchr(q, '{');
            if (!q || q >= end) break;
            const char *oe = strchr(q, '}');
            if (!oe || oe > end) break;
            char tmp[256];
            size_t len = (size_t)(oe - q + 1);
            if (len < sizeof(tmp)) {
                memcpy(tmp, q, len); tmp[len] = 0;
                HazardRec *h = &out->mandrakes[out->mandrakes_n];
                char hx[40];
                const char *v;
                if ((v = find_jkey(tmp, "guid")) && parse_jstr(v, hx, sizeof(hx)) && hex_to_guid(hx, &h->owner_guid)) {
                    if ((v = find_jkey(tmp, "gather"))) parse_jint(v, &h->is_gather_start);
                    if ((v = find_jkey(tmp, "time"))) parse_jint(v, &h->time_counter);
                    out->mandrakes_n++;
                }
            }
            q = oe + 1;
        }
    }

    free(buf);
    out->valid = 1;
    return 0;
}

/* ---- Snapshot live #81 & #96 state into SidecarState ---- */
static void compute_floor_sig(Obj dbs, char out[64]) {
    out[0] = 0;
    if (!dbs) return;
    Obj raw = AT(dbs, O.dbs_raw, Obj);
    if (!raw) return;
    int32_t reg = AT(raw, O.raw_region, int32_t);
    int32_t flr = AT(raw, O.raw_floor, int32_t);
    int32_t seed = AT(raw, O.raw_seed, int32_t);
    snprintf(out, 64, "%d:%d:%d", reg, flr, seed);
}

static Obj find_core_handler(Obj dbs) {
    if (!dbs) return NULL;
    Obj handlers = AT(dbs, O.dbs_handlers, Obj);
    if (!handlers) return NULL;
    const DictLay *dl = get_dict_lay(handlers);
    if (!dl) return NULL;
    Obj entries = AT(handlers, dl->o_entries, Obj);
    int32_t cnt = AT(handlers, dl->o_count, int32_t);
    int32_t cap = arr_len(entries);
    if (cnt > cap) cnt = cap;
    for (int32_t i = 0; i < cnt; i++) {
        char *ep = (char *)entries + AHDR + i * dl->e_stride;
        if (*(int32_t *)(ep + dl->e_hash) < 0) continue;
        int32_t key = *(int32_t *)(ep + dl->e_key);
        Obj val = *(Obj *)(ep + dl->e_val);
        if (key == DSTATE_CORE_ACT && val && obj_class(val) == K.core_handler) return val;
    }
    return NULL;
}

static void read_guid_list(Obj list, UnitGroupRec *dst) {
    dst->count = 0;
    if (!list) return;
    if (!K.list_guid_cls) K.list_guid_cls = obj_class(list);
    const ListLay *ll = get_list_lay(list);
    if (!ll) return;
    Obj items = AT(list, ll->o_items, Obj);
    int32_t sz = AT(list, ll->o_size, int32_t);
    int32_t cap = arr_len(items);
    if (sz > cap) sz = cap;
    for (int32_t i = 0; i < sz && dst->count < MAX_GROUP_UNITS; i++) {
        Guid16 g = AT(items, AHDR + i * (int32_t)sizeof(Guid16), Guid16);
        if (guid_nonzero(g)) dst->guids[dst->count++] = g;
    }
}

static Obj get_campaign_data(void) {
    Obj sl = weak_get(&g_save_loader_h);
    Obj cdc = (sl && O.sl_campaign_data >= 0) ? AT(sl, O.sl_campaign_data, Obj) : NULL;
    if (!cdc) {
        Obj cleh = weak_get(&g_cleh_h);
        if (cleh && O.cleh_campaign_data >= 0) cdc = AT(cleh, O.cleh_campaign_data, Obj);
    }
    return cdc;
}

static int is_currently_in_dungeon(void) {
    Obj cdc = get_campaign_data();
    if (cdc) return AT(cdc, O.cdc_cur_map, int32_t) == MAP_DUNGEON;
    Obj ifac = weak_get(&g_input_factory_h);
    return (ifac && AT(ifac, O.if_cur_map, int32_t) == MAP_DUNGEON);
}

static void capture_snapshot(const char *save_name, SidecarState *st) {
    memset(st, 0, sizeof(*st));
    snprintf(st->save_name, sizeof(st->save_name), "%s", save_name ? save_name : "");

    /* Started SharedTaskData GUIDs (#81): read directly from CampaignDataContainer.TaskContainer._taskSource._allTasks */
    Obj cdc = get_campaign_data();
    Obj tc = cdc ? AT(cdc, O.cdc_task_container, Obj) : NULL;
    Obj ts = tc ? AT(tc, O.tc_task_source, Obj) : NULL;
    Obj all_tasks = (ts && obj_class(ts) == K.task_source) ? AT(ts, O.ts_all_tasks, Obj) : NULL;
    const DictLay *tdl = all_tasks ? get_dict_lay(all_tasks) : NULL;
    if (tdl) {
        Obj entries = AT(all_tasks, tdl->o_entries, Obj);
        int32_t cnt = AT(all_tasks, tdl->o_count, int32_t);
        int32_t cap = arr_len(entries);
        if (cnt > cap) cnt = cap;
        for (int32_t i = 0; i < cnt && st->started_tasks_n < MAX_STARTED_TASKS; i++) {
            char *ep = (char *)entries + AHDR + i * tdl->e_stride;
            if (*(int32_t *)(ep + tdl->e_hash) < 0) continue;
            Obj task = *(Obj *)(ep + tdl->e_val);
            if (!task || !AT(task, O.task_is_started, uint8_t)) continue;
            Guid16 g = AT(task, O.task_guid, Guid16);
            if (!guid_nonzero(g)) continue;
            st->started_tasks[st->started_tasks_n++] = g;
        }
    }

    /* Live DungeonBehaviorSimulator (#81) */
    Obj dbs = weak_get(&g_dbs_h);
    int in_dungeon = is_currently_in_dungeon();
    Obj inmap = (dbs && in_dungeon) ? AT(dbs, O.dbs_inmap, Obj) : NULL;
    if (dbs && in_dungeon) {
        st->has_dungeon = 1;
        compute_floor_sig(dbs, st->floor_sig);
        st->dungeon_state     = AT(dbs, O.dbs_state, int32_t);
        st->current_seed      = AT(dbs, O.dbs_seed, int32_t);
        st->patrol_term       = AT(dbs, O.dbs_patrol_term, int32_t);
        st->floor_entered_min = AT(dbs, O.dbs_floor_min, int32_t);
        st->is_core_activated = AT(dbs, O.dbs_core_act, uint8_t) ? 1 : 0;
        st->is_in_safe_floor  = AT(dbs, O.dbs_safe_floor, uint8_t) ? 1 : 0;

        /* _roomRespawnInfos */
        Obj rdict = AT(dbs, O.dbs_respawns, Obj);
        const DictLay *dl = rdict ? get_dict_lay(rdict) : NULL;
        if (dl) {
            Obj entries = AT(rdict, dl->o_entries, Obj);
            int32_t cnt = AT(rdict, dl->o_count, int32_t);
            int32_t cap = arr_len(entries);
            if (cnt > cap) cnt = cap;
            for (int32_t i = 0; i < cnt && st->rooms_n < MAX_ROOMS; i++) {
                char *ep = (char *)entries + AHDR + i * dl->e_stride;
                if (*(int32_t *)(ep + dl->e_hash) < 0) continue;
                Obj rri = *(Obj *)(ep + dl->e_val);
                if (!rri) continue;
                Obj rid = AT(rri, O.rri_room_id, Obj);
                RoomRespawnRec *r = &st->rooms[st->rooms_n];
                cs_str_to_utf8(rid, r->room_id, sizeof(r->room_id));
                if (!r->room_id[0]) continue;
                r->scheduled  = AT(rri, O.rri_sched, uint8_t) ? 1 : 0;
                r->ready_tick = AT(rri, O.rri_ready_tick, int32_t);
                st->rooms_n++;
            }
        }

        /* DungeonCoreHandler */
        Obj dch = find_core_handler(dbs);
        if (dch) {
            /* Queue<string> _patrolSpawnQueue */
            Obj q = AT(dch, O.dch_queue, Obj);
            if (q) {
                void *qc = obj_class(q);
                int32_t oa = H->field_offset(qc, "_array");
                int32_t oh = H->field_offset(qc, "_head");
                int32_t os = H->field_offset(qc, "_size");
                if (oa >= 0 && oh >= 0 && os >= 0) {
                    Obj arr = AT(q, oa, Obj);
                    int32_t head = AT(q, oh, int32_t);
                    int32_t sz = AT(q, os, int32_t);
                    int32_t cap = arr_len(arr);
                    if (arr && cap > 0 && sz > 0) {
                        if (sz > cap) sz = cap;
                        for (int32_t i = 0; i < sz && st->patrol_queue_n < MAX_QUEUE_ROOMS; i++) {
                            int32_t idx = (head + i) % cap;
                            Obj s = AT(arr, AHDR + idx * (int32_t)sizeof(Obj), Obj);
                            cs_str_to_utf8(s, st->patrol_queue[st->patrol_queue_n], MAX_STR_KEY);
                            if (st->patrol_queue[st->patrol_queue_n][0]) st->patrol_queue_n++;
                        }
                    }
                }
            }

            /* List<List<Guid>> _activePatrolGroups */
            Obj act = AT(dch, O.dch_active, Obj);
            const ListLay *al = act ? get_list_lay(act) : NULL;
            if (al) {
                Obj items = AT(act, al->o_items, Obj);
                int32_t sz = AT(act, al->o_size, int32_t);
                int32_t cap = arr_len(items);
                if (sz > cap) sz = cap;
                for (int32_t i = 0; i < sz && st->active_groups_n < MAX_PATROL_GROUPS; i++) {
                    Obj glist = AT(items, AHDR + i * (int32_t)sizeof(Obj), Obj);
                    UnitGroupRec *g = &st->active_groups[st->active_groups_n];
                    read_guid_list(glist, g);
                    if (g->count > 0) st->active_groups_n++;
                }
            }

            /* List<PendingCombatGroup> _pendingCombatGroups */
            Obj pend = AT(dch, O.dch_pending, Obj);
            const ListLay *pl = pend ? get_list_lay(pend) : NULL;
            if (pl) {
                Obj items = AT(pend, pl->o_items, Obj);
                int32_t sz = AT(pend, pl->o_size, int32_t);
                int32_t cap = arr_len(items);
                if (sz > cap) sz = cap;
                for (int32_t i = 0; i < sz && st->pending_groups_n < MAX_PENDING_GRPS; i++) {
                    Obj pcg = AT(items, AHDR + i * (int32_t)sizeof(Obj), Obj);
                    if (!pcg) continue;
                    UnitGroupRec *g = &st->pending_groups[st->pending_groups_n];
                    read_guid_list(AT(pcg, O.pcg_guids, Obj), g);
                    g->remaining_ticks = AT(pcg, O.pcg_ticks, int32_t);
                    if (g->count > 0) st->pending_groups_n++;
                }
            }
        }
    }

    /* Live BeeHives & Mandrakes (#96): only record valid in-map dungeon hazards */
    if (in_dungeon && inmap) {
        for (int i = 0; i < MAX_LIVE_HAZARDS && st->beehives_n < MAX_HAZARD_RECS; i++) {
            Obj bh = weak_get(&g_live_beehives[i]);
            if (!bh) continue;
            Obj owner = AT(bh, O.pa_owner, Obj);
            Guid16 og = entity_guid(owner);
            if (!guid_nonzero(og) || !inmap_is_valid(inmap, og)) continue;
            HazardRec *h = &st->beehives[st->beehives_n++];
            h->owner_guid      = og;
            h->is_gather_start = AT(bh, O.bh_gather, uint8_t) ? 1 : 0;
            h->time_counter    = AT(bh, O.bh_time, int32_t);
            h->spawn_count     = AT(bh, O.bh_spawn_cnt, int32_t);
        }
        for (int i = 0; i < MAX_LIVE_HAZARDS && st->mandrakes_n < MAX_HAZARD_RECS; i++) {
            Obj md = weak_get(&g_live_mandrakes[i]);
            if (!md) continue;
            Obj owner = AT(md, O.pa_owner, Obj);
            Guid16 og = entity_guid(owner);
            if (!guid_nonzero(og) || !inmap_is_valid(inmap, og)) continue;
            HazardRec *h = &st->mandrakes[st->mandrakes_n++];
            h->owner_guid      = og;
            h->is_gather_start = AT(md, O.md_gather, uint8_t) ? 1 : 0;
            h->time_counter    = AT(md, O.md_time, int32_t);
            h->spawn_count     = 0;
        }
    }

    st->valid = 1;
}

/* ---- Hydrate #81 into DungeonBehaviorSimulator + DungeonCoreHandler ---- */
static Obj build_guid_list(Obj inmap, const UnitGroupRec *rec) {
    if (!K.list_guid_cls || !rec || rec->count <= 0) return NULL;
    Obj list = I.object_new(K.list_guid_cls);
    if (!list) return NULL;
    void *ctor_mi = H->find_method(K.list_guid_cls, ".ctor", 0);
    void *ctor_fn = ctor_mi ? H->method_address(ctor_mi) : NULL;
    void *add_mi  = H->find_method(K.list_guid_cls, "Add", 1);
    void *add_fn  = add_mi ? H->method_address(add_mi) : NULL;
    if (!ctor_fn || !add_fn) return NULL;
    ((fn_ctor0_t)ctor_fn)(list, ctor_mi);
    typedef void (*fn_add_guid_t)(Obj l, Guid16 g, void *mi);
    int added = 0;
    for (int i = 0; i < rec->count; i++) {
        if (!inmap || inmap_is_valid(inmap, rec->guids[i])) {
            ((fn_add_guid_t)add_fn)(list, rec->guids[i], add_mi);
            added++;
        }
    }
    return added > 0 ? list : NULL;
}

static void restore_dungeon_state(Obj dbs, const SidecarState *st) {
    if (!dbs || !st || !st->valid || !st->has_dungeon) return;

    AT(dbs, O.dbs_state, int32_t)       = st->dungeon_state;
    AT(dbs, O.dbs_seed, int32_t)        = st->current_seed;
    AT(dbs, O.dbs_patrol_term, int32_t) = st->patrol_term;
    AT(dbs, O.dbs_floor_min, int32_t)   = st->floor_entered_min;
    AT(dbs, O.dbs_core_act, uint8_t)    = st->is_core_activated ? 1 : 0;
    AT(dbs, O.dbs_safe_floor, uint8_t)  = st->is_in_safe_floor ? 1 : 0;

    /* Restore _roomRespawnInfos */
    Obj rdict = AT(dbs, O.dbs_respawns, Obj);
    if (rdict && st->rooms_n > 0) {
        void *dc = obj_class(rdict);
        void *clr_mi = H->find_method(dc, "Clear", 0);
        void *clr_fn = clr_mi ? H->method_address(clr_mi) : NULL;
        void *set_mi = H->find_method(dc, "set_Item", 2);
        void *set_fn = set_mi ? H->method_address(set_mi) : NULL;
        if (clr_fn && set_fn) {
            ((fn_ctor0_t)clr_fn)(rdict, clr_mi);
            typedef void (*fn_dict_set_t)(Obj d, Obj k, Obj v, void *mi);
            for (int i = 0; i < st->rooms_n; i++) {
                Obj rri = I.object_new(K.room_respawn);
                if (!rri) continue;
                ((fn_ctor0_t)M.rri_ctor_fn)(rri, M.rri_ctor_mi);
                Obj kstr = I.string_new(st->rooms[i].room_id);
                if (!kstr) continue;
                wset(rri, O.rri_room_id, kstr);
                AT(rri, O.rri_sched, uint8_t)      = st->rooms[i].scheduled ? 1 : 0;
                AT(rri, O.rri_ready_tick, int32_t) = st->rooms[i].ready_tick;
                ((fn_dict_set_t)set_fn)(rdict, kstr, rri, set_mi);
            }
        }
    }

    /* Restore DungeonCoreHandler */
    Obj inmap = AT(dbs, O.dbs_inmap, Obj);
    Obj dch = find_core_handler(dbs);
    if (dch) {
        /* _patrolSpawnQueue */
        Obj q = AT(dch, O.dch_queue, Obj);
        if (q && st->patrol_queue_n > 0) {
            void *qc = obj_class(q);
            void *clr_mi = H->find_method(qc, "Clear", 0);
            void *clr_fn = clr_mi ? H->method_address(clr_mi) : NULL;
            void *enq_mi = H->find_method(qc, "Enqueue", 1);
            void *enq_fn = enq_mi ? H->method_address(enq_mi) : NULL;
            if (clr_fn && enq_fn) {
                ((fn_ctor0_t)clr_fn)(q, clr_mi);
                typedef void (*fn_enq_t)(Obj qobj, Obj item, void *mi);
                for (int i = 0; i < st->patrol_queue_n; i++) {
                    Obj s = I.string_new(st->patrol_queue[i]);
                    if (s) ((fn_enq_t)enq_fn)(q, s, enq_mi);
                }
            }
        }

        /* Ensure K.list_guid_cls is known if we have groups to rebuild */
        if (!K.list_guid_cls) {
            Obj act = AT(dch, O.dch_active, Obj);
            if (act) {
                void *ac = obj_class(act);
                void *add_mi = H->find_method(ac, "Add", 1);
                /* Discover List<Guid> from the _items element class of List<List<Guid>> */
                const ListLay *al = get_list_lay(act);
                if (al) {
                    Obj items = AT(act, al->o_items, Obj);
                    if (items) K.list_guid_cls = I.class_get_element_class(obj_class(items));
                }
                (void)add_mi;
            }
        }

        /* _activePatrolGroups */
        Obj act = AT(dch, O.dch_active, Obj);
        if (act && st->active_groups_n > 0 && K.list_guid_cls) {
            void *ac = obj_class(act);
            void *clr_mi = H->find_method(ac, "Clear", 0);
            void *clr_fn = clr_mi ? H->method_address(clr_mi) : NULL;
            void *add_mi = H->find_method(ac, "Add", 1);
            void *add_fn = add_mi ? H->method_address(add_mi) : NULL;
            if (clr_fn && add_fn) {
                ((fn_ctor0_t)clr_fn)(act, clr_mi);
                typedef void (*fn_add_obj_t)(Obj l, Obj v, void *mi);
                for (int i = 0; i < st->active_groups_n; i++) {
                    Obj glist = build_guid_list(inmap, &st->active_groups[i]);
                    if (glist) ((fn_add_obj_t)add_fn)(act, glist, add_mi);
                }
            }
        }

        /* _pendingCombatGroups */
        Obj pend = AT(dch, O.dch_pending, Obj);
        if (pend && st->pending_groups_n > 0 && K.list_guid_cls) {
            void *pc = obj_class(pend);
            void *clr_mi = H->find_method(pc, "Clear", 0);
            void *clr_fn = clr_mi ? H->method_address(clr_mi) : NULL;
            void *add_mi = H->find_method(pc, "Add", 1);
            void *add_fn = add_mi ? H->method_address(add_mi) : NULL;
            if (clr_fn && add_fn) {
                ((fn_ctor0_t)clr_fn)(pend, clr_mi);
                typedef void (*fn_add_obj_t)(Obj l, Obj v, void *mi);
                for (int i = 0; i < st->pending_groups_n; i++) {
                    Obj glist = build_guid_list(inmap, &st->pending_groups[i]);
                    if (!glist) continue;
                    Obj pcg = I.object_new(K.pending_group);
                    if (!pcg) continue;
                    ((fn_pcg_ctor_t)M.pcg_ctor_fn)(pcg, glist, st->pending_groups[i].remaining_ticks, M.pcg_ctor_mi);
                    ((fn_add_obj_t)add_fn)(pend, pcg, add_mi);
                }
            }
        }
    }

    H->log(ME, "true-ironman: restored #81 dungeon state (sig=%s state=%d patrol=%d floorMin=%d core=%d rooms=%d q=%d pend=%d tasks=%d)",
           st->floor_sig, st->dungeon_state, st->patrol_term, st->floor_entered_min,
           st->is_core_activated, st->rooms_n, st->patrol_queue_n, st->pending_groups_n, st->started_tasks_n);
}

/* ============================================================================
 * HOOKS
 * ============================================================================ */

static void request_save_level(int level, uint64_t delay_ms) {
    uint64_t t = now_ms() + delay_ms;
    if (level > g_save_want) {
        g_save_want = level;
        g_save_ready_ms = t;
    } else if (level == g_save_want && t < g_save_ready_ms) {
        g_save_ready_ms = t;
    }
}

/* Hook 1: InputEventFactory.ConvertUIEventToEventData */
static Obj h_ui_event(Obj self, Obj ui_input, int32_t modifier, void *mi) {
    if (self) {
        weak_set(&g_input_factory_h, self);
        if (O.if_save_loader >= 0) {
            Obj sl = AT(self, O.if_save_loader, Obj);
            if (sl) weak_set(&g_save_loader_h, sl);
        }
    }
    Obj ev = orig_ui_event(self, ui_input, modifier, mi);
    if (ev && obj_class(ev) == K.quit_req) {
        if (!AT(ev, O.qr_autosave, uint8_t)) {
            AT(ev, O.qr_autosave, uint8_t) = 1;
            H->log(ME, "true-ironman: enabled QuitToTitleSceneRequested.autoSaveBeforeQuit in dungeon");
        }
    }
    return ev;
}

/* Hook 2: CampaignLoadingEventHandler..ctor/3 (captures CampaignSaveHelper + CampaignDataContainer on all 3 builds) */
static void h_cleh_ctor(Obj self, Obj a1, Obj a2, Obj a3, void *mi) {
    orig_cleh_ctor(self, a1, a2, a3, mi);
    if (!self) return;
    weak_set(&g_cleh_h, self);
    Obj sh = AT(self, O.cleh_save_helper, Obj);
    if (sh) weak_set(&g_save_helper_h, sh);
    if (O.cleh_save_loader >= 0) {
        Obj sl = AT(self, O.cleh_save_loader, Obj);
        if (sl) weak_set(&g_save_loader_h, sl);
    }
}

/* Hook 3a: CampaignSaveHelper.ResolveNextAutoSaveIndex/3 (single rolling slot in strict_ironman).
   NOTE: Never dereference `self` — LLVM arm64 dead-arg-eliminates unused `this` at the call site!
   `save_load_set` is a 48-byte struct passed by hidden pointer in x1 (arm64) / rdx (Win x64),
   forwarded verbatim untouched. */
static int32_t h_resolve_autosave_idx(Obj self, Obj save_load_set, Guid16 campaign_guid, int32_t max_count, void *mi) {
    if (g_strict_ironman) max_count = 1;
    return orig_resolve_autosave_idx(self, save_load_set, campaign_guid, max_count, mi);
}

/* Hook 3b: CampaignSaveHelper.CleanupAutoSaves/3 (prune to single rolling slot in strict_ironman).
   Never dereference `self` (live handles are already captured via h_cleh_ctor + on_frame_world). */
static void h_cleanup_autosaves(Obj self, Guid16 campaign_guid, int32_t max_count, Obj retained_name, void *mi) {
    if (g_strict_ironman) max_count = 1;
    orig_cleanup_autosaves(self, campaign_guid, max_count, retained_name, mi);
}

/* Hook 4: CampaignSaveLoader.Save (4 args on 27316807/27498443, 3 args on 25846389) */
static void on_save_succeeded(Obj loader, Obj campaign_name_str) {
    if (loader) weak_set(&g_save_loader_h, loader);
    char sname[128];
    cs_str_to_utf8(campaign_name_str, sname, sizeof(sname));
    if (!sname[0] && loader) {
        cs_str_to_utf8(AT(loader, O.sl_savename, Obj), sname, sizeof(sname));
    }
    if (!sname[0]) return;
    capture_snapshot(sname, &g_save_snap);
    if (write_sidecar_json(&g_save_snap) == 0) {
        H->log(ME, "true-ironman: wrote sidecar for '%s' (dungeon=%d rooms=%d tasks=%d bh=%d md=%d)",
               sname, g_save_snap.has_dungeon, g_save_snap.rooms_n,
               g_save_snap.started_tasks_n, g_save_snap.beehives_n, g_save_snap.mandrakes_n);
    }
    g_last_save_req_ms = now_ms();
}

static uint8_t h_loader_save4(Obj self, Obj name, uint8_t is_auto, Obj display, Obj lease, void *mi) {
    uint8_t ok = orig_save4(self, name, is_auto, display, lease, mi);
    if (ok) on_save_succeeded(self, name);
    return ok;
}

static uint8_t h_loader_save3(Obj self, Obj name, uint8_t is_auto, Obj display, void *mi) {
    uint8_t ok = orig_save3(self, name, is_auto, display, mi);
    if (ok) on_save_succeeded(self, name);
    return ok;
}

/* Hook 5: CampaignSaveLoader.TryLoad */
static uint8_t h_loader_tryload(Obj self, Obj fname, Obj *out_data, Obj *out_reason, void *mi) {
    if (self) weak_set(&g_save_loader_h, self);
    uint8_t ok = orig_tryload(self, fname, out_data, out_reason, mi);
    if (ok && fname) {
        char sname[128];
        cs_str_to_utf8(fname, sname, sizeof(sname));
        g_loading_from_save = 1;
        g_dungeon_restored = 0;
        g_restored_started_n = 0;
        if (read_sidecar_json(sname, &g_pending_restore) == 0) {
            for (int i = 0; i < g_pending_restore.started_tasks_n && g_restored_started_n < MAX_STARTED_TASKS; i++) {
                g_restored_started[g_restored_started_n++] = g_pending_restore.started_tasks[i];
            }
            H->log(ME, "true-ironman: loaded sidecar for '%s' (dungeon=%d sig=%s tasks=%d bh=%d md=%d)",
                   sname, g_pending_restore.has_dungeon, g_pending_restore.floor_sig,
                   g_pending_restore.started_tasks_n, g_pending_restore.beehives_n, g_pending_restore.mandrakes_n);
        } else {
            memset(&g_pending_restore, 0, sizeof(g_pending_restore));
        }
    }
    return ok;
}

/* Hook 6: DungeonBehaviorSimulator.OnEnterDungeon */
static void h_enter_dungeon(Obj self, Obj runtime_dungeon, void *mi) {
    if (self) weak_set(&g_dbs_h, self);
    orig_enter_dungeon(self, runtime_dungeon, mi);
    if (!self) return;

    char sig[64];
    compute_floor_sig(self, sig);

    if (g_loading_from_save && !g_dungeon_restored) {
        g_dungeon_restored = 1;
        if (g_pending_restore.valid && g_pending_restore.has_dungeon &&
            strcmp(sig, g_pending_restore.floor_sig) == 0) {
            restore_dungeon_state(self, &g_pending_restore);
        } else if (g_pending_restore.valid && g_pending_restore.has_dungeon) {
            H->log(ME, "true-ironman: sidecar floor_sig mismatch (live=%s saved=%s), skipping #81 restore",
                   sig, g_pending_restore.floor_sig);
        }
        g_last_save_req_ms = now_ms();
    } else if (!g_loading_from_save) {
        /* Fresh floor transition: clear prior floor restore state and schedule floor-entry save */
        memset(&g_pending_restore, 0, sizeof(g_pending_restore));
        g_restored_started_n = 0;
        g_saw_dungeon_combat = 0;
        request_save_level(SAVE_NORMAL, 1000);
    }
}

/* Hook 7: TaskApplier.CalculateSideEffect */
static Obj h_task_side_effect(Obj self, Obj data, void *mi) {
    if (g_restored_started_n > 0 && self && data && obj_class(data) == K.task_apply_data) {
        Guid16 tguid = AT(data, O.tad_guid, Guid16);
        for (int i = 0; i < g_restored_started_n; i++) {
            if (guid_eq(g_restored_started[i], tguid)) {
                Obj reader = AT(self, O.ta_reader, Obj);
                void *vmi = NULL;
                void *fn = resolve_iface_fn(reader, M.itask_get_or_def_mi, &vmi);
                Obj task = fn ? ((fn_itask_get_t)fn)(reader, tguid, vmi) : NULL;
                if (task && !AT(task, O.task_is_started, uint8_t)) {
                    AT(task, O.task_is_started, uint8_t) = 1;
                    H->log(ME, "true-ironman: restored SharedTaskData.IsStarted before CalculateSideEffect");
                }
                g_restored_started[i] = g_restored_started[--g_restored_started_n];
                break;
            }
        }
    }
    return orig_calc_side_effect(self, data, mi);
}

/* Hook 9: AFFECTER_BeeHive.Passive_BeeHive.OnEnable (#96) */
static void h_beehive_enable(Obj self, Obj tick_event, Obj inmap, void *mi) {
    orig_beehive_enable(self, tick_event, inmap, mi);
    if (!self) return;
    hazard_track(g_live_beehives, self);

    Obj owner = AT(self, O.pa_owner, Obj);
    Guid16 og = entity_guid(owner);
    int matched = 0;
    if (g_pending_restore.valid && guid_nonzero(og)) {
        for (int i = 0; i < g_pending_restore.beehives_n; i++) {
            if (guid_eq(g_pending_restore.beehives[i].owner_guid, og)) {
                const HazardRec *h = &g_pending_restore.beehives[i];
                int32_t max_c = AT(self, O.bh_spawn_max, int32_t);
                int32_t sc = h->spawn_count;
                if (sc < 0) sc = 0;
                if (max_c > 0 && sc > max_c) sc = max_c;
                AT(self, O.bh_gather, uint8_t)    = h->is_gather_start ? 1 : 0;
                AT(self, O.bh_time, int32_t)      = h->time_counter;
                AT(self, O.bh_spawn_cnt, int32_t) = sc;
                matched = 1;
                H->log(ME, "true-ironman: restored #96 BeeHive (gather=%d time=%d spawn=%d/%d)",
                       h->is_gather_start, h->time_counter, sc, max_c);
                break;
            }
        }
    }
    if (!matched && owner && entity_has_affecter(owner, "AFFECTER_GatherStarted")) {
        AT(self, O.bh_gather, uint8_t) = 1;
        H->log(ME, "true-ironman: restored #96 BeeHive _isGatherStart from AFFECTER_GatherStarted");
    }
}

/* Hook 10: AFFECTER_MandrakeAwake.Passive_MandrakeAwake.OnEnable (#96) */
static void h_mandrake_enable(Obj self, Obj tick_event, Obj inmap, void *mi) {
    orig_mandrake_enable(self, tick_event, inmap, mi);
    if (!self) return;
    hazard_track(g_live_mandrakes, self);

    Obj owner = AT(self, O.pa_owner, Obj);
    Guid16 og = entity_guid(owner);
    int matched = 0;
    if (g_pending_restore.valid && guid_nonzero(og)) {
        for (int i = 0; i < g_pending_restore.mandrakes_n; i++) {
            if (guid_eq(g_pending_restore.mandrakes[i].owner_guid, og)) {
                const HazardRec *h = &g_pending_restore.mandrakes[i];
                AT(self, O.md_gather, uint8_t) = h->is_gather_start ? 1 : 0;
                AT(self, O.md_time, int32_t)   = h->time_counter;
                matched = 1;
                H->log(ME, "true-ironman: restored #96 MandrakeAwake (gather=%d time=%d)",
                       h->is_gather_start, h->time_counter);
                break;
            }
        }
    }
    if (!matched && owner && entity_has_affecter(owner, "AFFECTER_GatherStarted")) {
        AT(self, O.md_gather, uint8_t) = 1;
        H->log(ME, "true-ironman: restored #96 MandrakeAwake _isGatherStart from AFFECTER_GatherStarted");
    }
}

/* Hook 11: CombatStateApplier.Apply (combat-end dungeon auto-save) */
static int any_player_in_combat(Obj inmap) {
    if (!inmap) return 0;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(inmap, M.inmap_all_players_mi, &vmi);
    if (!fn) return 0;
    Obj list = ((fn_inmap_players_t)fn)(inmap, 0, vmi);
    const ListLay *ll = list ? get_list_lay(list) : NULL;
    if (!ll) return 0;
    Obj items = AT(list, ll->o_items, Obj);
    int32_t sz = AT(list, ll->o_size, int32_t);
    int32_t cap = arr_len(items);
    if (sz > cap) sz = cap;
    for (int32_t i = 0; i < sz; i++) {
        Obj u = AT(items, AHDR + i * (int32_t)sizeof(Obj), Obj);
        if (!u || ((fn_bool0_t)M.unit_is_dead_fn)(u, M.unit_is_dead_mi)) continue;
        Obj ci = find_entity_component(u, K.combat_info_comp);
        if (ci && AT(ci, O.ci_state, int32_t) == COMBAT_IN_COMBAT) return 1;
    }
    return 0;
}

static void h_combat_state_apply(Obj self, Obj data, Obj derive, void *mi) {
    orig_combat_state_apply(self, data, derive, mi);
    if (!g_save_on_combat_end || !self || !data) return;
    if (AT(self, O.csa_map, int32_t) != MAP_DUNGEON) return;
    Obj tgt = AT(data, O.csd_target, Obj);
    if (!tgt || obj_class(tgt) != K.unit_entity) return;
    if (((fn_i32_0_t)M.unit_faction_fn)(tgt, M.unit_faction_mi) != FACTION_PLAYER) return;

    int32_t st = AT(data, O.csd_state, int32_t);
    if (st == COMBAT_IN_COMBAT) {
        g_saw_dungeon_combat = 1;
    } else if (g_saw_dungeon_combat) {
        Obj dbs = weak_get(&g_dbs_h);
        Obj inmap = dbs ? AT(dbs, O.dbs_inmap, Obj) : NULL;
        if (!any_player_in_combat(inmap)) {
            g_saw_dungeon_combat = 0;
            request_save_level(SAVE_DEBOUNCED, 500);
        }
    }
}

/* Hook 12: MainEventApplier.Apply(DeadApplyData) (player death urgent auto-save) */
static void h_dead_apply(Obj self, Obj data, void *mi) {
    orig_dead_apply(self, data, mi);
    if (!g_save_on_death || !data) return;
    Obj tgt = AT(data, O.dad_target, Obj);
    if (!tgt || obj_class(tgt) != K.unit_entity) return;
    if (((fn_i32_0_t)M.unit_faction_fn)(tgt, M.unit_faction_mi) == FACTION_PLAYER) {
        H->log(ME, "true-ironman: settler death detected -> scheduling urgent auto-save");
        request_save_level(SAVE_URGENT, 100);
    }
}

/* Hook 13: SystemMenuPresenter.OnActivateView/0 (disable manual Save/Load after presenter setup) */
static void h_sysmenu_activate(Obj self, void *mi) {
    orig_sysmenu_activate(self, mi);
    if (!g_strict_ironman || !self || O.vp_view < 0) return;
    Obj view = AT(self, O.vp_view, Obj);
    if (!view) return;
    if (M.smv_set_save_fn) ((fn_smv_set_save_t)M.smv_set_save_fn)(view, 0, NULL, M.smv_set_save_mi);
    if (M.smv_set_load_fn) ((fn_smv_set_load_t)M.smv_set_load_fn)(view, 0, M.smv_set_load_mi);
}

/* ============================================================================
 * LOADER EVENTS & SETTINGS
 * ============================================================================ */

static void on_frame_world(void *ud, const DSLEvent *ev) {
    (void)ud;
    if (!ev || ev->loading) return;

    Obj sh = weak_get(&g_save_helper_h);
    if (!sh) return;

    /* Lazily capture DI-injected CampaignSaveLoader once live */
    Obj sl = weak_get(&g_save_loader_h);
    if (!sl) {
        sl = AT(sh, O.sh_loader, Obj);
        if (sl) weak_set(&g_save_loader_h, sl);
    }

    uint64_t now = now_ms();

    /* Periodic dungeon autosave timer */
    if (g_dungeon_autosave_sec > 0 && g_save_want == SAVE_NONE) {
        if (is_currently_in_dungeon()) {
            if (g_last_save_req_ms == 0) g_last_save_req_ms = now;
            if (now - g_last_save_req_ms >= (uint64_t)g_dungeon_autosave_sec * 1000ULL) {
                request_save_level(SAVE_DEBOUNCED, 0);
            }
        }
    }

    if (g_save_want == SAVE_NONE || now < g_save_ready_ms) return;

    /* Respect minimum 10s cooldown for debounced saves; urgent (death) bypasses cooldown */
    if (g_save_want == SAVE_DEBOUNCED && g_last_save_req_ms != 0 && now - g_last_save_req_ms < 10000ULL) {
        return;
    }

    /* Skip while a save is already running (retry next frame) */
    if (M.sh_is_autosaving_fn && ((fn_bool0_t)M.sh_is_autosaving_fn)(sh, M.sh_is_autosaving_mi)) return;
    if (sl && M.sl_is_saving_fn && ((fn_bool0_t)M.sl_is_saving_fn)(sl, M.sl_is_saving_mi)) return;

    uint8_t force = (g_save_want >= SAVE_NORMAL) ? 1 : 0;
    int lvl = g_save_want;
    g_save_want = SAVE_NONE;
    g_last_save_req_ms = now;
    ((fn_req_autosave_t)M.sh_req_autosave_fn)(sh, force, M.sh_req_autosave_mi);
    H->log(ME, "true-ironman: triggered RequestAutoSave(force=%d, level=%d)", force, lvl);
}

static void reset_world_handles(void) {
    weak_clear(&g_dbs_h);
    for (int i = 0; i < MAX_LIVE_HAZARDS; i++) {
        weak_clear(&g_live_beehives[i]);
        weak_clear(&g_live_mandrakes[i]);
    }
    g_save_want = SAVE_NONE;
    g_saw_dungeon_combat = 0;
}

static void on_world_event(void *ud, const DSLEvent *ev) {
    (void)ud;
    if (!ev) return;
    if (ev->type == DSL_EV_WORLD_LOADED) {
        g_last_save_req_ms = now_ms();
        g_loading_from_save = 0;
        g_dungeon_restored = 0;
    } else if (ev->type == DSL_EV_WORLD_CLOSED ||
               (ev->type == DSL_EV_SCENE && ev->scene != DSL_SCENE_WORLD)) {
        reset_world_handles();
        /* Preserve pending sidecar while an in-world reload (TryLoad -> WORLD_CLOSED -> OnEnterDungeon) is active */
        if (!g_loading_from_save) {
            g_restored_started_n = 0;
            memset(&g_pending_restore, 0, sizeof(g_pending_restore));
        }
    }
}

static void on_setting_change(void *ud, const char *id) {
    (void)ud;
    if (!id || strcmp(id, "dungeon_autosave_sec") == 0) {
        g_dungeon_autosave_sec = dsl_get_int(H, ME, "dungeon_autosave_sec", 120);
        if (g_dungeon_autosave_sec < 0) g_dungeon_autosave_sec = 0;
        if (g_dungeon_autosave_sec > 600) g_dungeon_autosave_sec = 600;
    }
}

/* ============================================================================
 * DYNAMIC IL2CPP DISCOVERY & INIT
 * ============================================================================ */

static void *find_nested(void *outer, const char *name) {
    if (!outer || !name) return NULL;
    void *iter = NULL;
    void *nt;
    while ((nt = I.class_get_nested_types(outer, &iter)) != NULL) {
        const char *nm = I.class_get_name(nt);
        if (nm && strcmp(nm, name) == 0) return nt;
    }
    return NULL;
}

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

static int resolve_all(void) {
    NEED_FN(I.object_get_class,          "il2cpp_object_get_class");
    NEED_FN(I.object_new,                "il2cpp_object_new");
    NEED_FN(I.class_get_parent,          "il2cpp_class_get_parent");
    NEED_FN(I.class_get_nested_types,    "il2cpp_class_get_nested_types");
    NEED_FN(I.class_get_element_class,   "il2cpp_class_get_element_class");
    NEED_FN(I.class_array_element_size,  "il2cpp_class_array_element_size");
    NEED_FN(I.class_get_name,            "il2cpp_class_get_name");
    NEED_FN(I.class_get_methods,         "il2cpp_class_get_methods");
    NEED_FN(I.method_get_name,           "il2cpp_method_get_name");
    NEED_FN(I.method_get_param_count,    "il2cpp_method_get_param_count");
    NEED_FN(I.method_get_param,          "il2cpp_method_get_param");
    NEED_FN(I.type_get_name,             "il2cpp_type_get_name");
    I.il_free = H->il2cpp_fn("il2cpp_free");
    NEED_FN(I.object_get_virtual_method, "il2cpp_object_get_virtual_method");
    NEED_FN(I.wbarrier,                  "il2cpp_gc_wbarrier_set_field");
    NEED_FN(I.string_chars,              "il2cpp_string_chars");
    NEED_FN(I.string_length,             "il2cpp_string_length");
    NEED_FN(I.string_new,                "il2cpp_string_new");
    NEED_FN(I.gch_weak,                  "il2cpp_gchandle_new_weakref");
    NEED_FN(I.gch_target,                "il2cpp_gchandle_get_target");
    NEED_FN(I.gch_free,                  "il2cpp_gchandle_free");
    NEED_FN(I.class_get_field_from_name, "il2cpp_class_get_field_from_name");
    NEED_FN(I.field_static_get_value,    "il2cpp_field_static_get_value");

    NEED_CLS(K.input_factory,        "Refactor.Main.InputModule",       "InputEventFactory");
    NEED_CLS(K.quit_req,             "Refactor.Main.Event",             "QuitToTitleSceneRequested");
    NEED_CLS(K.cleh,                 "Refactor.Main.Event",             "CampaignLoadingEventHandler");
    NEED_CLS(K.campaign_data,        "Refactor.Main",                   "CampaignDataContainer");
    NEED_CLS(K.save_helper,          "Refactor",                        "CampaignSaveHelper");
    NEED_CLS(K.save_loader,          "Refactor",                        "CampaignSaveLoader");
    NEED_CLS(K.dbs,                  "Refactor.Runtime",                "DungeonBehaviorSimulator");
    NEED_CLS(K.core_handler,         "Refactor",                        "DungeonCoreHandler");
    NEED_CLS(K.room_respawn,         "Refactor.Runtime",                "RoomRespawnInfo");
    NEED_CLS(K.raw_dungeon,          "Refactor.Map",                    "RawDungeonDataContainer");
    NEED_CLS(K.task_container,       "Refactor.Task",                   "TaskContainer");
    NEED_CLS(K.task_source,          "Refactor.Task",                   "TaskSourceContainer");
    NEED_CLS(K.shared_task,          "Refactor.Task",                   "SharedTaskData");
    NEED_CLS(K.task_applier,         "Refactor.Tick.DataApply",         "TaskApplier");
    NEED_CLS(K.task_apply_data,      "Refactor",                        "TaskApplyData");
    NEED_CLS(K.itask_reader,         "Refactor.Task",                   "ITaskReader");
    NEED_CLS(K.beehive_aff,          "Refactor.Combat.AffecterRelated", "AFFECTER_BeeHive");
    NEED_CLS(K.mandrake_aff,         "Refactor.Combat.AffecterRelated", "AFFECTER_MandrakeAwake");
    NEED_CLS(K.passive_action,       "Refactor.Combat.AffecterRelated", "PassiveAction");
    NEED_CLS(K.combat_state_applier, "Refactor.Tick.DataApply",         "CombatStateApplier");
    NEED_CLS(K.combat_state_data,    "Refactor",                        "CombatStateApplyData");
    NEED_CLS(K.main_event_applier,   "Refactor.Tick.DataApply",         "MainEventApplier");
    NEED_CLS(K.dead_apply_data,      "Refactor",                        "DeadApplyData");
    NEED_CLS(K.unit_entity,          "Refactor",                        "UnitEntity");
    NEED_CLS(K.building_entity,      "Refactor",                        "BuildingEntity");
    NEED_CLS(K.entity_comp,          "Refactor.Main",                   "EntityComponent");
    NEED_CLS(K.comp_list,            "Refactor.Main",                   "ComponentList");
    NEED_CLS(K.affecter_comp,        "Refactor.Component",              "AffecterComponent");
    NEED_CLS(K.combat_info_comp,     "Refactor.Component",              "CombatInfoComponent");
    NEED_CLS(K.system_menu_view,     "Refactor.UI",                     "SystemMenuView");
    NEED_CLS(K.sysmenu_presenter,    "Refactor.UI",                     "SystemMenuPresenter");
    NEED_CLS(K.inmap_iface,          "Refactor",                        "IInMapDataSupplier");
    NEED_CLS(K.ientity_iface,        "Refactor",                        "IEntity");

    K.pending_group    = find_nested(K.core_handler, "PendingCombatGroup");
    K.beehive_passive  = find_nested(K.beehive_aff,  "Passive_BeeHive");
    K.mandrake_passive = find_nested(K.mandrake_aff, "Passive_MandrakeAwake");
    if (!K.pending_group || !K.beehive_passive || !K.mandrake_passive) {
        H->log(ME, "missing nested class (PendingCombatGroup / BeeHive / MandrakeAwake)");
        return -1;
    }

    NEED_FLD(O.if_cur_map,       "Refactor.Main.InputModule", "InputEventFactory",           "_currentMap");
    O.if_save_loader = H->field_offset(K.input_factory, "_saveLoader"); /* absent on build 25846389 */
    NEED_FLD(O.qr_autosave,      "Refactor.Main.Event",       "QuitToTitleSceneRequested",   "autoSaveBeforeQuit");
    NEED_FLD(O.cleh_save_helper, "Refactor.Main.Event",       "CampaignLoadingEventHandler", "CampaignSaveHelper");
    O.cleh_save_loader   = H->field_offset(K.cleh, "_campaignSaveLoader");
    O.cleh_campaign_data = H->field_offset(K.cleh, "_campaignData");
    NEED_FLD(O.cdc_cur_map,        "Refactor.Main",             "CampaignDataContainer",       "<CurrentMap>k__BackingField");
    NEED_FLD(O.cdc_task_container, "Refactor.Main",             "CampaignDataContainer",       "TaskContainer");
    NEED_FLD(O.sh_loader,        "Refactor",                  "CampaignSaveHelper",          "_campaignSaveLoader");
    NEED_FLD(O.sl_guid,          "Refactor",                  "CampaignSaveLoader",          "_campaignGuid");
    NEED_FLD(O.sl_savename,      "Refactor",                  "CampaignSaveLoader",          "_saveName");
    O.sl_campaign_data   = H->field_offset(K.save_loader, "_campaignDataContainer");

    NEED_FLD(O.dbs_raw,         "Refactor.Runtime", "DungeonBehaviorSimulator", "_rawDungeonData");
    NEED_FLD(O.dbs_inmap,       "Refactor.Runtime", "DungeonBehaviorSimulator", "_inMapData");
    NEED_FLD(O.dbs_respawns,    "Refactor.Runtime", "DungeonBehaviorSimulator", "_roomRespawnInfos");
    NEED_FLD(O.dbs_state,       "Refactor.Runtime", "DungeonBehaviorSimulator", "_dungeonState");
    NEED_FLD(O.dbs_handlers,    "Refactor.Runtime", "DungeonBehaviorSimulator", "_handlers");
    NEED_FLD(O.dbs_seed,        "Refactor.Runtime", "DungeonBehaviorSimulator", "_currentSeed");
    NEED_FLD(O.dbs_patrol_term, "Refactor.Runtime", "DungeonBehaviorSimulator", "_patrolTerm");
    NEED_FLD(O.dbs_floor_min,   "Refactor.Runtime", "DungeonBehaviorSimulator", "_floorEnteredMin");
    NEED_FLD(O.dbs_core_act,    "Refactor.Runtime", "DungeonBehaviorSimulator", "_isCoreActivated");
    NEED_FLD(O.dbs_safe_floor,  "Refactor.Runtime", "DungeonBehaviorSimulator", "_isInSafeFloor");

    NEED_FLD(O.raw_region,     "Refactor.Map",     "RawDungeonDataContainer", "_currentRegion");
    NEED_FLD(O.raw_floor,      "Refactor.Map",     "RawDungeonDataContainer", "_currentFloor");
    NEED_FLD(O.raw_seed,       "Refactor.Map",     "RawDungeonDataContainer", "_currentSeed");
    NEED_FLD(O.rri_room_id,    "Refactor.Runtime", "RoomRespawnInfo",         "RoomID");
    NEED_FLD(O.rri_sched,      "Refactor.Runtime", "RoomRespawnInfo",         "IsRespawnScheduled");
    NEED_FLD(O.rri_ready_tick, "Refactor.Runtime", "RoomRespawnInfo",         "RespawnReadyTick");

    NEED_FLD(O.dch_queue,   "Refactor", "DungeonCoreHandler", "_patrolSpawnQueue");
    NEED_FLD(O.dch_active,  "Refactor", "DungeonCoreHandler", "_activePatrolGroups");
    NEED_FLD(O.dch_pending, "Refactor", "DungeonCoreHandler", "_pendingCombatGroups");
    O.pcg_guids = H->field_offset(K.pending_group, "UnitGuids");
    O.pcg_ticks = H->field_offset(K.pending_group, "RemainingTicks");

    NEED_FLD(O.tc_task_source,  "Refactor.Task",            "TaskContainer",       "_taskSource");
    NEED_FLD(O.ts_all_tasks,    "Refactor.Task",            "TaskSourceContainer", "_allTasks");
    NEED_FLD(O.task_guid,       "Refactor.Task",            "SharedTaskData",     "<TaskGuid>k__BackingField");
    NEED_FLD(O.task_is_started, "Refactor.Task",            "SharedTaskData",     "<IsStarted>k__BackingField");
    NEED_FLD(O.ta_reader,       "Refactor.Tick.DataApply",  "TaskApplier",        "_taskReader");
    NEED_FLD(O.tad_guid,        "Refactor",                 "TaskApplyData",      "<TaskGuid>k__BackingField");
    NEED_FLD(O.pa_owner,        "Refactor.Combat.AffecterRelated", "PassiveAction", "<Owner>k__BackingField");

    O.bh_gather    = H->field_offset(K.beehive_passive,  "_isGatherStart");
    O.bh_time      = H->field_offset(K.beehive_passive,  "_timeCounter");
    O.bh_spawn_cnt = H->field_offset(K.beehive_passive,  "_spawnCount");
    O.bh_spawn_max = H->field_offset(K.beehive_passive,  "_spawnMaxCount");
    O.md_gather    = H->field_offset(K.mandrake_passive, "_isGatherStart");
    O.md_time      = H->field_offset(K.mandrake_passive, "_timeCounter");

    NEED_FLD(O.csa_map,    "Refactor.Tick.DataApply", "CombatStateApplier",   "_map");
    NEED_FLD(O.csa_comps,  "Refactor.Tick.DataApply", "CombatStateApplier",   "_components");
    NEED_FLD(O.csd_target, "Refactor",                "CombatStateApplyData", "<Target>k__BackingField");
    NEED_FLD(O.csd_state,  "Refactor",                "CombatStateApplyData", "<State>k__BackingField");
    NEED_FLD(O.dad_target, "Refactor",                "DeadApplyData",        "<Target>k__BackingField");
    NEED_FLD(O.unit_guid,  "Refactor",                "UnitEntity",           "<Guid>k__BackingField");
    NEED_FLD(O.bld_guid,   "Refactor",                "BuildingEntity",       "<Guid>k__BackingField");
    NEED_FLD(O.ec_comps,   "Refactor.Main",           "EntityComponent",      "_components");
    NEED_FLD(O.ci_state,   "Refactor.Component",      "CombatInfoComponent",  "_state");
    O.ec_instance_fld = I.class_get_field_from_name(K.entity_comp, "_instance");

    /* Walk ViewPresenter<SystemMenuView> base hierarchy for <View>k__BackingField */
    O.vp_view = -1;
    for (void *c = K.sysmenu_presenter; c && O.vp_view < 0; c = I.class_get_parent(c)) {
        O.vp_view = H->field_offset(c, "<View>k__BackingField");
    }

    if (O.pcg_guids < 0 || O.pcg_ticks < 0 || O.vp_view < 0 ||
        O.bh_gather < 0 || O.bh_time < 0 || O.bh_spawn_cnt < 0 || O.bh_spawn_max < 0 ||
        O.md_gather < 0 || O.md_time < 0 || !O.ec_instance_fld) {
        H->log(ME, "missing nested, presenter, or static field offset");
        return -1;
    }

    NEED_METH(M.sh_req_autosave_mi, M.sh_req_autosave_fn, "Refactor", "CampaignSaveHelper", "RequestAutoSave", 1);
    M.sh_is_autosaving_mi = H->find_method(K.save_helper, "get_IsAutoSaving", 0);
    M.sh_is_autosaving_fn = M.sh_is_autosaving_mi ? H->method_address(M.sh_is_autosaving_mi) : NULL;
    M.sl_is_saving_mi     = H->find_method(K.save_loader, "get_IsSaving", 0);
    M.sl_is_saving_fn     = M.sl_is_saving_mi ? H->method_address(M.sl_is_saving_mi) : NULL;

    /* CampaignSaveLoader.Save: 4 args on 27316807/27498443, 3 args on 25846389 */
    M.sl_save_mi = H->find_method(K.save_loader, "Save", 4);
    if (M.sl_save_mi) {
        M.sl_save_argc = 4;
    } else {
        M.sl_save_mi = H->find_method(K.save_loader, "Save", 3);
        M.sl_save_argc = M.sl_save_mi ? 3 : 0;
    }
    if (!M.sl_save_mi) {
        H->log(ME, "missing CampaignSaveLoader.Save (3 or 4 args)");
        return -1;
    }

    NEED_METH(M.rri_ctor_mi,     M.rri_ctor_fn,     "Refactor.Runtime",   "RoomRespawnInfo",   ".ctor",            0);
    M.pcg_ctor_mi = H->find_method(K.pending_group, ".ctor", 2);
    M.pcg_ctor_fn = M.pcg_ctor_mi ? H->method_address(M.pcg_ctor_mi) : NULL;
    if (!M.pcg_ctor_fn) { H->log(ME, "missing PendingCombatGroup..ctor/2"); return -1; }

    NEED_METH(M.unit_faction_mi, M.unit_faction_fn, "Refactor",           "UnitEntity",        "get_Faction",      0);
    NEED_METH(M.unit_is_dead_mi, M.unit_is_dead_fn, "Refactor",           "UnitEntity",        "get_IsDead",       0);
    NEED_METH(M.aff_has_mi,      M.aff_has_fn,      "Refactor.Component", "AffecterComponent", "Has",              1);
    NEED_METH(M.clist_get_all_mi,M.clist_get_all_fn,"Refactor.Main",      "ComponentList",     "GetAllComponents", 0);

    M.smv_set_save_mi = H->find_method(K.system_menu_view, "SetSaveCampaignInteractable", 2);
    M.smv_set_save_fn = M.smv_set_save_mi ? H->method_address(M.smv_set_save_mi) : NULL;
    M.smv_set_load_mi = H->find_method(K.system_menu_view, "SetLoadCampaignInteractable", 1);
    M.smv_set_load_fn = M.smv_set_load_mi ? H->method_address(M.smv_set_load_mi) : NULL;

    M.itask_get_or_def_mi  = dsl_need_method(H, ME, "Refactor.Task", "ITaskReader", "GetTaskOrDefault", 1);
    M.inmap_is_valid_mi    = dsl_need_method(H, ME, "Refactor", "IInMapDataSupplier", "IsValidEntity", 1);
    M.inmap_all_players_mi = dsl_need_method(H, ME, "Refactor", "IInMapDataSupplier", "GetAllPlayerUnits", 1);
    M.ientity_get_guid_mi  = dsl_need_method(H, ME, "Refactor", "IEntity", "get_Guid", 0);
    if (!M.itask_get_or_def_mi || !M.inmap_is_valid_mi || !M.inmap_all_players_mi || !M.ientity_get_guid_mi) {
        H->log(ME, "missing interface method handle");
        return -1;
    }
    return 0;
}

DSL_EXPORT int dsl_plugin_init(const DSLHost *host, DSLPlugin *self) {
    H = host;
    ME = self;

    g_strict_ironman       = dsl_get_bool(H, ME, "strict_ironman", 1);
    g_save_on_death        = dsl_get_bool(H, ME, "save_on_death", 1);
    g_save_on_combat_end   = dsl_get_bool(H, ME, "save_on_combat_end", 1);
    g_dungeon_autosave_sec = dsl_get_int(H, ME, "dungeon_autosave_sec", 120);
    if (g_dungeon_autosave_sec < 0) g_dungeon_autosave_sec = 0;
    if (g_dungeon_autosave_sec > 600) g_dungeon_autosave_sec = 600;

    if (resolve_all() != 0) return -1;

    /* Install top-level named hooks */
    if (H->hook_method(ME, "Refactor.Main.InputModule", "InputEventFactory", "ConvertUIEventToEventData", 2,
                       (void *)h_ui_event, (void **)&orig_ui_event) != 0 ||
        H->hook_method(ME, "Refactor.Main.Event", "CampaignLoadingEventHandler", ".ctor", 3,
                       (void *)h_cleh_ctor, (void **)&orig_cleh_ctor) != 0 ||
        H->hook_method(ME, "Refactor", "CampaignSaveHelper", "ResolveNextAutoSaveIndex", 3,
                       (void *)h_resolve_autosave_idx, (void **)&orig_resolve_autosave_idx) != 0 ||
        H->hook_method(ME, "Refactor", "CampaignSaveHelper", "CleanupAutoSaves", 3,
                       (void *)h_cleanup_autosaves, (void **)&orig_cleanup_autosaves) != 0 ||
        H->hook_method(ME, "Refactor", "CampaignSaveLoader", "TryLoad", 3,
                       (void *)h_loader_tryload, (void **)&orig_tryload) != 0 ||
        H->hook_method(ME, "Refactor.Runtime", "DungeonBehaviorSimulator", "OnEnterDungeon", 1,
                       (void *)h_enter_dungeon, (void **)&orig_enter_dungeon) != 0 ||
        H->hook_method(ME, "Refactor.Tick.DataApply", "TaskApplier", "CalculateSideEffect", 1,
                       (void *)h_task_side_effect, (void **)&orig_calc_side_effect) != 0 ||
        H->hook_method(ME, "Refactor.Tick.DataApply", "CombatStateApplier", "Apply", 2,
                       (void *)h_combat_state_apply, (void **)&orig_combat_state_apply) != 0 ||
        H->hook_method(ME, "Refactor.UI", "SystemMenuPresenter", "OnActivateView", 0,
                       (void *)h_sysmenu_activate, (void **)&orig_sysmenu_activate) != 0) {
        H->log(ME, "failed to install named hooks");
        return -1;
    }

    /* Install CampaignSaveLoader.Save (3-arg on 25846389, 4-arg on 27316807/27498443) */
    void *save_fn = H->method_address(M.sl_save_mi);
    if (!save_fn) { H->log(ME, "missing CampaignSaveLoader.Save address"); return -1; }
    if (M.sl_save_argc == 4) {
        if (H->hook(ME, save_fn, (void *)h_loader_save4, (void **)&orig_save4) != 0) return -1;
    } else {
        if (H->hook(ME, save_fn, (void *)h_loader_save3, (void **)&orig_save3) != 0) return -1;
    }

    /* Install nested hazard OnEnable hooks + MainEventApplier.Apply(DeadApplyData) */
    void *bh_mi   = H->find_method(K.beehive_passive,  "OnEnable", 2);
    void *md_mi   = H->find_method(K.mandrake_passive, "OnEnable", 2);
    void *dead_mi = find_method_by_param(K.main_event_applier, "Apply", 1, 0, "DeadApplyData");
    void *bh_fn   = bh_mi   ? H->method_address(bh_mi)   : NULL;
    void *md_fn   = md_mi   ? H->method_address(md_mi)   : NULL;
    void *dead_fn = dead_mi ? H->method_address(dead_mi) : NULL;
    if (!bh_fn || !md_fn || !dead_fn) {
        H->log(ME, "missing nested OnEnable or DeadApplyData Apply code address");
        return -1;
    }
    if (H->hook(ME, bh_fn,   (void *)h_beehive_enable,  (void **)&orig_beehive_enable)  != 0 ||
        H->hook(ME, md_fn,   (void *)h_mandrake_enable, (void **)&orig_mandrake_enable) != 0 ||
        H->hook(ME, dead_fn, (void *)h_dead_apply,      (void **)&orig_dead_apply)      != 0) {
        H->log(ME, "failed to install nested/overload hooks");
        return -1;
    }

    /* Loader events & live local setting reload */
    dsl_on_event(H, ME, DSL_EV_FRAME,        DSL_EVF_WORLD, NULL, on_frame_world, NULL);
    dsl_on_event(H, ME, DSL_EV_WORLD_LOADED, 0,             NULL, on_world_event, NULL);
    dsl_on_event(H, ME, DSL_EV_WORLD_CLOSED, 0,             NULL, on_world_event, NULL);
    dsl_on_event(H, ME, DSL_EV_SCENE,        0,             NULL, on_world_event, NULL);
    dsl_on_setting_change(H, ME, on_setting_change, NULL);

    H->log(ME, "ready (strict=%d death=%d combat_end=%d timer=%ds save_argc=%d)",
           g_strict_ironman, g_save_on_death, g_save_on_combat_end,
           g_dungeon_autosave_sec, M.sl_save_argc);
    return 0;
}
