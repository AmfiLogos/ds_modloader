// True Ironman (mod id true-ironman, v0.3.0):
// Enhances regular built-in Ironman Mode by default (mode_scope="ironman_only", zero extra New Game UI)
// or offers an optional separate per-world toggle (mode_scope="separate_toggle", dynamically placed
// with zero overlap), mid-dungeon save & resume + anti-save-scum triggers + optional strict single-slot
// Ironman mode, Load screen badge, and full dungeon-reload bugfixes (#20, #34, #35, #46, #59, #81, #96)
// across game builds 25846389, 27316807, 27498443, and 27594528 (Mac arm64 + Win x64):
//
// 1. Activation mode (mode_scope) & Load screen badge:
//    - Default ("ironman_only"): activates automatically on any world whose built-in Ironman Mode is ON
//      (detected via CampaignSaveHeader / CampaignStartSetting / CreateCampaignRequested, incl. Devastation/Hell
//      forced Ironman; Units Lab 7e57f167-... worlds are automatically skipped), with NO extra New Game card.
//    - Optional ("separate_toggle"): shows a dynamically placed True Ironman card on CreateCampaignView's
//      Campaign Settings step (measures live world corners of MODS OF THIS WORLD & NEW GAME SETTINGS, placing
//      below MODS OF THIS WORLD when space fits or cleanly centered below NEW GAME SETTINGS when tall), persisted
//      per campaign GUID in <ModData>/true-ironman/worlds.json.
//    - DSLLoadRow badge ("True Ironman") on active Ironman / enabled campaigns in the stock Load screen.
//
// 2. Mid-dungeon save enabling & anti-save-scum triggers (gated on per-world True Ironman active):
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
// 3. Full dungeon-reload bugfix suite (gated on per-world True Ironman active):
//    - #81 (DungeonBehaviorSimulator + DungeonCoreHandler + TaskSourceContainer/SharedTaskData.IsStarted)
//      and #96 (AFFECTER_BeeHive.Passive_BeeHive + AFFECTER_MandrakeAwake.Passive_MandrakeAwake) via atomic
//      sidecar JSON in <ModData>/true-ironman/save_<sanitized_save_name>.json.
//    - #34 (AFFECTER_LiquidMonster slime regen lost on reload), #59 (AFFECTER_SpinyCarapace / CrystalCarapace
//      999s reflect lost on reload & 999s timer expiry), #20 (SKILL_Withstand _isActive desync + OnDispose leak),
//      #46 (SKILL_LastCinder missing OnInit check + OnDispose leak), and #35 (SKILL_GiantTree ~10.7% HP loss on
//      reload) via PassiveActionContainer.{Register/3,Unregister/3}.
//
// 100% by-name IL2CPP lookups, ICF=1 on Windows, clean 4-insn arm64 prologues across all 4 builds,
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
    STAT_MAX_HP_HEAD  = 7,
    STAT_MAX_HP_BODY  = 8,
    STAT_HP_TOTAL     = 9,
    STAT_HP_HEAD      = 13,
    STAT_HP_BODY      = 14,
    STAT_MAX_HP_TOT   = 22
};

enum {
    SAVE_NONE      = 0,
    SAVE_DEBOUNCED = 1,
    SAVE_NORMAL    = 2,
    SAVE_URGENT    = 3
};

enum {
    MODE_IRONMAN_ONLY    = 0,
    MODE_SEPARATE_TOGGLE = 1
};

/* ---- Settings ---- */
static int g_mode_scope           = MODE_IRONMAN_ONLY;
static int g_strict_ironman       = 1;
static int g_save_on_death        = 1;
static int g_save_on_combat_end   = 1;
static int g_dungeon_autosave_sec = 120;

/* ---- IL2CPP runtime exports ---- */
static struct {
    void *(*object_get_class)(Obj);
    Obj (*object_new)(void *);
    Obj (*array_new)(void *, uintptr_t);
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
    void *save_data;
    void *save_header;
    void *camp_setting;
    void *camp_start;
    void *cc_presenter;
    void *cc_view;
    void *cc_req;
    void *u_obj;
    void *u_comp;
    void *u_go;
    void *u_tr;
    void *u_rt;
    void *u_vec3;
    void *pac;
    void *withstand_skill;
    void *withstand_passive;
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
    void *status_comp;
    void *status_reader;
    void *istatus_iface;
    void *system_menu_view;
    void *sysmenu_presenter;
    void *inmap_iface;
    void *ientity_iface;
    void *list_guid_cls; /* captured lazily from live _activePatrolGroups / PendingCombatGroup */
} K;

/* ---- Resolved field offsets (100% by name) ---- */
static struct {
    int32_t if_cur_map, if_save_loader, if_setting;
    int32_t qr_autosave;
    int32_t cleh_save_helper, cleh_save_loader, cleh_campaign_data, cleh_setting;
    int32_t cdc_cur_map, cdc_task_container;
    int32_t sh_loader, sh_setting;
    int32_t sl_guid, sl_savename, sl_campaign_data, sl_setting;
    int32_t csc_start, css_iron, css_cdiff;
    int32_t ccr_iron, ccr_cdiff;
    int32_t ccv_set_panel;
    int32_t csd_header, csh_guid, csh_cdiff, csh_iron, csh_freesave;
    int32_t pac_actions, pa_values, ws_is_active;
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
    void *aff_add_mi, *aff_add_fn;
    void *aff_sub_mi, *aff_sub_fn;
    void *aff_add_dur_mi, *aff_add_dur_fn;
    void *aff_get_dur_mi, *aff_get_dur_fn;
    void *clist_get_all_mi, *clist_get_all_fn;
    void *clist_try_reader_mi, *clist_try_reader_fn;
    void *sr_get_val_mi, *sr_get_val_fn;
    void *st_get_mi, *st_get_fn;
    void *ist_get_val_mi, *ist_set_val_mi;
    void *pac_reg_mi;
    void *smv_set_save_mi, *smv_set_save_fn;
    void *smv_set_load_mi, *smv_set_load_fn;
    void *itask_get_or_def_mi;
    void *inmap_is_valid_mi;
    void *inmap_all_players_mi;
    void *ientity_get_guid_mi;
    void *cleh_try_hdr_mi, *cleh_try_hdr_fn;
    void *u_alive_mi, *u_alive_fn;
    void *u_comp_tr_mi, *u_comp_tr_fn;
    void *u_comp_go_mi, *u_comp_go_fn;
    void *u_go_tree_mi, *u_go_tree_fn;
    void *u_tr_parent_mi, *u_tr_parent_fn;
    void *u_tr_ccnt_mi, *u_tr_ccnt_fn;
    void *u_tr_child_mi, *u_tr_child_fn;
    void *u_rt_corners_mi, *u_rt_corners_fn;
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
typedef void (*fn_cc_req_ctor_t)(Obj self, Obj name, int32_t scen, int32_t cdiff, int32_t mdiff,
                                 Obj seed, uint8_t iron, uint8_t magic, uint8_t tut,
                                 Obj estab, uint8_t lock_cons, void *mi);
typedef void (*fn_pac_reg_t)(Obj self, Obj entity, Obj key_str, uint8_t flag, void *mi);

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
static fn_void0_t orig_cc_activate;
static fn_void0_t orig_cc_show_setting;
static fn_void0_t orig_cc_show_scenario;
static fn_void0_t orig_cc_show_establish;
static fn_cc_req_ctor_t orig_cc_req_ctor;
static fn_pac_reg_t orig_pac_register;
static fn_pac_reg_t orig_pac_unregister;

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
static uintptr_t g_pac_h           = 0;
static uintptr_t g_cc_view_h       = 0;
static uintptr_t g_corners_arr_h   = 0;

#define MAX_LIVE_HAZARDS 64
static uintptr_t g_live_beehives[MAX_LIVE_HAZARDS];
static uintptr_t g_live_mandrakes[MAX_LIVE_HAZARDS];

/* ---- Per-world True Ironman persistence (worlds.json) + New Campaign toggle UI ---- */
#define MAX_WORLD_RECS 256
typedef struct {
    char guid[40];
    int enabled;
} WorldRec;

static WorldRec g_worlds[MAX_WORLD_RECS];
static int g_worlds_n = 0;
static int g_worlds_loaded = 0;
static int g_world_ti_active = 0;
static int g_world_ironman = 0;
static int g_pending_new_world_iron = -1;
static char g_current_world_guid[40] = "";
static int g_create_ti_on = 1;
static int g_create_view_visited = 0;
static int g_pending_new_world_ti = -1;
static uintptr_t g_create_panel_h = 0;
static uintptr_t g_create_title_h = 0;
static uintptr_t g_create_toggle_h = 0;
static uintptr_t g_create_desc_h = 0;
static int g_create_parented = 0;
static int g_create_horiz = -1;
static float g_create_last_x = -9999.0f, g_create_last_y = -9999.0f;
static float g_create_last_w = 0.0f, g_create_last_h = 0.0f;
static uint64_t g_create_layout_frame = 0;
static int g_create_layout_warmup = 0;

/* Cached built-in Ironman status by save name & by campaign GUID (for Load screen & autosave hooks) */
#define MAX_IRON_CACHE 256
typedef struct {
    char key[128];
    int iron;
} IronCacheRec;
static IronCacheRec g_hdr_iron[MAX_IRON_CACHE];
static int g_hdr_iron_n = 0;
static IronCacheRec g_guid_iron[MAX_IRON_CACHE];
static int g_guid_iron_n = 0;

/* ---- #35 GiantTree reload ratio restore & #59 Carapace reflect timer keeper ---- */
#define MAX_GT_PENDING 32
typedef struct {
    uintptr_t ent_h;
    float pre_mh, pre_mb, pre_hh, pre_hb;
    int frames;
} GtPending;
static GtPending g_gt_pending[MAX_GT_PENDING];
static int g_gt_pending_n = 0;

#define MAX_CARAPACE 64
typedef struct {
    uintptr_t ent_h;
    int is_crystal;
} CarapaceRec;
static CarapaceRec g_carapaces[MAX_CARAPACE];
static int g_carapaces_n = 0;
static uint64_t g_last_carapace_ms = 0;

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

/* Matches loader's dsl_world.c guid_text() format (lowercase hyphenated UUID) */
static void guid_bytes_to_uuid(const uint8_t *b, char out[40]) {
    uint32_t d1 = 0;
    uint16_t d2 = 0, d3 = 0;
    memcpy(&d1, b, 4);
    memcpy(&d2, b + 4, 2);
    memcpy(&d3, b + 6, 2);
    snprintf(out, 40, "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             d1, d2, d3, b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

static void guid16_to_uuid(Guid16 g, char out[40]) {
    uint8_t b[16];
    memcpy(b, &g, 16);
    guid_bytes_to_uuid(b, out);
}

static void normalize_uuid_lower(const char *src, char out[40]) {
    size_t i = 0;
    if (src) {
        for (; src[i] && i < 39; i++) out[i] = (char)tolower((unsigned char)src[i]);
    }
    out[i] = 0;
}

static int is_units_lab_guid(const char *guid) {
    if (!guid || strlen(guid) < 15) return 0;
    static const char pfx[] = "7e57f167-";
    for (int i = 0; i < 9; i++) {
        if (tolower((unsigned char)guid[i]) != pfx[i]) return 0;
    }
    return guid[14] == '0';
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

/* Look up ComponentList on any IEntity via EntityComponent._instance._components */
static Obj find_component_list(Obj ent) {
    if (!ent || !O.ec_instance_fld) return NULL;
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
    if (!((fn_try_get_t)try_fn)(dict, ent, &clist, try_mi)) return NULL;
    return clist;
}

/* Look up a specific component class on any IEntity via EntityComponent._instance._components */
static Obj find_entity_component(Obj ent, void *target_comp_cls) {
    if (!ent || !target_comp_cls) return NULL;
    Obj clist = find_component_list(ent);
    if (!clist) return NULL;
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

static float status_read_val(Obj sr, Obj sc, int32_t stat_type) {
    if (sr && M.sr_get_val_fn) {
        typedef float (*fn_srg_t)(Obj self, int32_t st, void *mi);
        return ((fn_srg_t)M.sr_get_val_fn)(sr, stat_type, M.sr_get_val_mi);
    }
    if (!sc || !M.st_get_fn) return 0.0f;
    typedef Obj (*fn_gs_t)(Obj self, int32_t st, void *mi);
    Obj ist = ((fn_gs_t)M.st_get_fn)(sc, stat_type, M.st_get_mi);
    if (!ist) return 0.0f;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(ist, M.ist_get_val_mi, &vmi);
    typedef float (*fn_f0_t)(Obj self, void *mi);
    return fn ? ((fn_f0_t)fn)(ist, vmi) : 0.0f;
}

static void status_set_val(Obj sc, int32_t stat_type, float val) {
    if (!sc || !M.st_get_fn) return;
    typedef Obj (*fn_gs_t)(Obj self, int32_t st, void *mi);
    Obj ist = ((fn_gs_t)M.st_get_fn)(sc, stat_type, M.st_get_mi);
    if (!ist) return;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(ist, M.ist_set_val_mi, &vmi);
    typedef void (*fn_sv_t)(Obj self, float v, void *mi);
    if (fn) ((fn_sv_t)fn)(ist, val, vmi);
}

static int entity_has_affecter(Obj ent, const char *key_ascii) {
    Obj ac = find_entity_component(ent, K.affecter_comp);
    if (!ac) return 0;
    Obj ks = I.string_new(key_ascii);
    if (!ks) return 0;
    return ((fn_aff_has_t)M.aff_has_fn)(ac, ks, M.aff_has_mi) != 0;
}

static void entity_add_affecter(Obj ent, const char *key_ascii, int32_t stack, float duration) {
    Obj ac = find_entity_component(ent, K.affecter_comp);
    if (!ac || !M.aff_add_fn) return;
    Obj ks = I.string_new(key_ascii);
    if (!ks) return;
    typedef void (*fn_add_t)(Obj self, Obj key, int32_t st, float dur, void *mi);
    ((fn_add_t)M.aff_add_fn)(ac, ks, stack, duration, M.aff_add_mi);
}

static void entity_sub_affecter(Obj ent, const char *key_ascii, int32_t stack) {
    Obj ac = find_entity_component(ent, K.affecter_comp);
    if (!ac || !M.aff_sub_fn) return;
    Obj ks = I.string_new(key_ascii);
    if (!ks) return;
    typedef void (*fn_sub_t)(Obj self, Obj key, int32_t st, void *mi);
    ((fn_sub_t)M.aff_sub_fn)(ac, ks, stack, M.aff_sub_mi);
}

static Obj find_passive_action(Obj pac, Obj ent, const char *key_ascii) {
    if (!pac || !ent || !key_ascii || O.pac_actions < 0) return NULL;
    Guid16 eg = entity_guid(ent);
    if (!guid_nonzero(eg)) return NULL;
    Obj outer = AT(pac, O.pac_actions, Obj);
    const DictLay *odl = outer ? get_dict_lay(outer) : NULL;
    if (!odl) return NULL;
    Obj o_entries = AT(outer, odl->o_entries, Obj);
    int32_t o_cnt = AT(outer, odl->o_count, int32_t);
    int32_t o_cap = arr_len(o_entries);
    if (o_cnt > o_cap) o_cnt = o_cap;
    Obj inner = NULL;
    for (int32_t i = 0; i < o_cnt; i++) {
        char *ep = (char *)o_entries + AHDR + i * odl->e_stride;
        if (*(int32_t *)(ep + odl->e_hash) < 0) continue;
        Guid16 k;
        memcpy(&k, ep + odl->e_key, sizeof(Guid16));
        if (guid_eq(k, eg)) {
            inner = *(Obj *)(ep + odl->e_val);
            break;
        }
    }
    if (!inner) return NULL;
    const DictLay *idl = get_dict_lay(inner);
    if (!idl) return NULL;
    Obj i_entries = AT(inner, idl->o_entries, Obj);
    int32_t i_cnt = AT(inner, idl->o_count, int32_t);
    int32_t i_cap = arr_len(i_entries);
    if (i_cnt > i_cap) i_cnt = i_cap;
    for (int32_t i = 0; i < i_cnt; i++) {
        char *ep = (char *)i_entries + AHDR + i * idl->e_stride;
        if (*(int32_t *)(ep + idl->e_hash) < 0) continue;
        Obj ks = *(Obj *)(ep + idl->e_key);
        char buf[80];
        cs_str_to_utf8(ks, buf, sizeof(buf));
        if (strcmp(buf, key_ascii) == 0) {
            return *(Obj *)(ep + idl->e_val);
        }
    }
    return NULL;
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

/* ---- Per-world True Ironman settings (<ModData>/true-ironman/worlds.json) ---- */
static int build_worlds_path(char *out, size_t cap) {
    const char *dir = dsl_mod_data_dir(H, ME);
    if (!dir || !dir[0]) return -1;
    ensure_dir(dir);
    int n = snprintf(out, cap, "%s/worlds.json", dir);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

static void load_worlds_json(void) {
    if (g_worlds_loaded) return;
    g_worlds_loaded = 1;
    g_worlds_n = 0;

    char path[512];
    if (build_worlds_path(path, sizeof(path)) != 0) return;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0 || sz > 256 * 1024) { fclose(f); return; }
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = 0;

    const char *p = find_jkey(buf, "worlds");
    if (p && *p == '{') {
        p++;
        while (*p && *p != '}' && g_worlds_n < MAX_WORLD_RECS) {
            p = skip_ws(p);
            if (*p == ',') { p++; continue; }
            if (*p != '"') break;
            char raw_g[48];
            p = parse_jstr(p, raw_g, sizeof(raw_g));
            if (!p) break;
            p = skip_ws(p);
            if (*p != ':') break;
            p++;
            int32_t en = 0;
            p = parse_jint(p, &en);
            if (!p) break;
            normalize_uuid_lower(raw_g, g_worlds[g_worlds_n].guid);
            g_worlds[g_worlds_n].enabled = en ? 1 : 0;
            if (g_worlds[g_worlds_n].guid[0]) g_worlds_n++;
        }
    }
    free(buf);
}

static int save_worlds_json(void) {
    char dst[512], tmp[528];
    if (build_worlds_path(dst, sizeof(dst)) != 0) return -1;
    snprintf(tmp, sizeof(tmp), "%s.tmp", dst);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    fprintf(f, "{\n  \"schema_version\": 1,\n  \"worlds\": {\n");
    for (int i = 0; i < g_worlds_n; i++) {
        fprintf(f, "    \"%s\": %d%s\n", g_worlds[i].guid, g_worlds[i].enabled ? 1 : 0,
                (i + 1 < g_worlds_n) ? "," : "");
    }
    fprintf(f, "  }\n}\n");
    fflush(f);
#ifndef _WIN32
    fsync(fileno(f));
#endif
    fclose(f);
    return atomic_replace_file(tmp, dst);
}

/* Returns 1 = explicitly ON, 0 = explicitly OFF, -1 = no entry (legacy/unmarked world) */
static int world_ti_lookup(const char *guid) {
    load_worlds_json();
    if (!guid || !guid[0]) return -1;
    char norm[40];
    normalize_uuid_lower(guid, norm);
    for (int i = 0; i < g_worlds_n; i++) {
        if (strcmp(g_worlds[i].guid, norm) == 0) return g_worlds[i].enabled;
    }
    return -1;
}

static int world_ti_is_active_uuid(const char *guid) {
    if (!guid || !guid[0]) return 1;
    if (is_units_lab_guid(guid)) return 0;
    return world_ti_lookup(guid) != 0;
}

static int iron_cache_get(const IronCacheRec *arr, int n, const char *key) {
    if (!key || !key[0]) return -1;
    for (int i = 0; i < n; i++) {
        if (strcmp(arr[i].key, key) == 0) return arr[i].iron;
    }
    return -1;
}

static void iron_cache_put(IronCacheRec *arr, int *n, const char *key, int iron) {
    if (!key || !key[0]) return;
    for (int i = 0; i < *n; i++) {
        if (strcmp(arr[i].key, key) == 0) {
            arr[i].iron = iron ? 1 : 0;
            return;
        }
    }
    int idx = (*n < MAX_IRON_CACHE) ? (*n)++ : (MAX_IRON_CACHE - 1);
    snprintf(arr[idx].key, sizeof(arr[idx].key), "%s", key);
    arr[idx].iron = iron ? 1 : 0;
}

/* Matches CampaignSaveHeader.ResolveIronModeEnabled() + covers CombatDifficulty >= 4 (Devastation/Hell) */
static int header_is_ironman(const uint8_t *hdr) {
    if (!hdr || O.csh_cdiff < 0 || O.csh_iron < 0 || O.csh_freesave < 0) return 0;
    int32_t cdiff = 0;
    memcpy(&cdiff, hdr + O.csh_cdiff, sizeof(cdiff));
    if (cdiff >= 4) return 1;
    uint8_t has_val = hdr[O.csh_iron];
    uint8_t val     = hdr[O.csh_iron + 1];
    if (has_val) return val != 0;
    return hdr[O.csh_freesave] == 0;
}

/* Read built-in Ironman flag directly from live CampaignSettingContainer.CampaignStartSetting */
static int live_campaign_is_ironman(void) {
    Obj csc = NULL;
    if (O.sl_setting >= 0) {
        Obj sl = weak_get(&g_save_loader_h);
        if (sl) csc = AT(sl, O.sl_setting, Obj);
    }
    if (!csc && O.cleh_setting >= 0) {
        Obj cleh = weak_get(&g_cleh_h);
        if (cleh) csc = AT(cleh, O.cleh_setting, Obj);
    }
    if (!csc && O.sh_setting >= 0) {
        Obj sh = weak_get(&g_save_helper_h);
        if (sh) csc = AT(sh, O.sh_setting, Obj);
    }
    if (!csc && O.if_setting >= 0) {
        Obj ifac = weak_get(&g_input_factory_h);
        if (ifac) csc = AT(ifac, O.if_setting, Obj);
    }
    if (!csc || O.csc_start < 0 || O.css_iron < 0 || O.css_cdiff < 0) return -1;
    Obj css = AT(csc, O.csc_start, Obj);
    if (!css) return -1;
    return (AT(css, O.css_iron, uint8_t) != 0 || AT(css, O.css_cdiff, int32_t) >= 4) ? 1 : 0;
}

/* Query save header's built-in Ironman status (cached by save name & GUID) */
static int save_header_is_ironman(const char *save_name, const char *guid) {
    if (save_name && save_name[0]) {
        int c = iron_cache_get(g_hdr_iron, g_hdr_iron_n, save_name);
        if (c >= 0) return c;
        Obj cleh = weak_get(&g_cleh_h);
        if (cleh && M.cleh_try_hdr_fn) {
            Obj ks = I.string_new(save_name);
            if (ks) {
                typedef uint8_t (*fn_try_hdr_t)(Obj self, Obj name, void *out_hdr, void *out_set, void *mi);
                uint8_t hdr_buf[0x180];
                uint8_t set_buf[0x80];
                memset(hdr_buf, 0, sizeof(hdr_buf));
                memset(set_buf, 0, sizeof(set_buf));
                if (((fn_try_hdr_t)M.cleh_try_hdr_fn)(cleh, ks, hdr_buf, set_buf, M.cleh_try_hdr_mi)) {
                    int iron = header_is_ironman(hdr_buf);
                    iron_cache_put(g_hdr_iron, &g_hdr_iron_n, save_name, iron);
                    if (O.csh_guid >= 0) {
                        char hguid[40];
                        guid_bytes_to_uuid(hdr_buf + O.csh_guid, hguid);
                        if (hguid[0]) iron_cache_put(g_guid_iron, &g_guid_iron_n, hguid, iron);
                    }
                    return iron;
                }
            }
        }
    }
    if (guid && guid[0]) {
        char norm[40];
        normalize_uuid_lower(guid, norm);
        int c = iron_cache_get(g_guid_iron, g_guid_iron_n, norm);
        if (c >= 0) return c;
    }
    return 0;
}

static int eval_world_ti_active(const char *guid, int built_in_iron) {
    if (guid && guid[0] && is_units_lab_guid(guid)) return 0;
    if (g_mode_scope == MODE_IRONMAN_ONLY) return built_in_iron ? 1 : 0;
    return world_ti_is_active_uuid(guid);
}

static int world_ti_is_active_guid16(Guid16 g) {
    if (!guid_nonzero(g)) return g_world_ti_active;
    char uuid[40];
    guid16_to_uuid(g, uuid);
    if (is_units_lab_guid(uuid)) return 0;
    if (g_mode_scope == MODE_IRONMAN_ONLY) {
        if (g_current_world_guid[0] && strcmp(g_current_world_guid, uuid) == 0) {
            int live = live_campaign_is_ironman();
            return (live >= 0) ? live : g_world_ironman;
        }
        int cached = iron_cache_get(g_guid_iron, g_guid_iron_n, uuid);
        return (cached >= 0) ? cached : g_world_ti_active;
    }
    return world_ti_is_active_uuid(uuid);
}

static void world_ti_set(const char *guid, int enabled) {
    load_worlds_json();
    if (!guid || !guid[0] || is_units_lab_guid(guid)) return;
    char norm[40];
    normalize_uuid_lower(guid, norm);
    for (int i = 0; i < g_worlds_n; i++) {
        if (strcmp(g_worlds[i].guid, norm) == 0) {
            g_worlds[i].enabled = enabled ? 1 : 0;
            save_worlds_json();
            if (DSL_HAS(H, loadlist_refresh)) H->loadlist_refresh();
            return;
        }
    }
    if (g_worlds_n < MAX_WORLD_RECS) {
        snprintf(g_worlds[g_worlds_n].guid, sizeof(g_worlds[g_worlds_n].guid), "%s", norm);
        g_worlds[g_worlds_n].enabled = enabled ? 1 : 0;
        g_worlds_n++;
        save_worlds_json();
        if (DSL_HAS(H, loadlist_refresh)) H->loadlist_refresh();
    }
}

static void ti_loadrow_text(void *ud, const char *guid, const char *save_name, char *out, size_t cap) {
    (void)ud;
    if (!out || cap == 0) return;
    out[0] = 0;
    if (guid && guid[0] && is_units_lab_guid(guid)) return;
    if (g_mode_scope == MODE_IRONMAN_ONLY) {
        if (save_header_is_ironman(save_name, guid) == 1) {
            snprintf(out, cap, "True Ironman");
        }
    } else {
        if (guid && guid[0] && world_ti_lookup(guid) == 1) {
            snprintf(out, cap, "True Ironman");
        }
    }
}

/* ---- New Campaign Mode Toggle UI (ONLY shown when mode_scope == "separate_toggle") ---- */
static int unity_alive(Obj o) {
    if (!o) return 0;
    if (!M.u_alive_fn) return 1;
    typedef uint8_t (*fn_alive_t)(Obj obj, void *mi);
    return ((fn_alive_t)M.u_alive_fn)(o, M.u_alive_mi) != 0;
}

static int rt_world_bounds(Obj rt, float out[4]) {
    if (!rt || !K.u_rt || !K.u_vec3 || !M.u_rt_corners_fn || !I.array_new) return 0;
    if (!unity_alive(rt) || obj_class(rt) != K.u_rt) return 0;
    Obj arr = weak_get(&g_corners_arr_h);
    if (!arr) {
        arr = I.array_new(K.u_vec3, 4);
        if (!arr) return 0;
        weak_set(&g_corners_arr_h, arr);
    }
    typedef void (*fn_corners_t)(Obj self, Obj arr_obj, void *mi);
    ((fn_corners_t)M.u_rt_corners_fn)(rt, arr, M.u_rt_corners_mi);
    const float *v = (const float *)((const char *)arr + AHDR);
    float minx = v[0], maxx = v[0], miny = v[1], maxy = v[1];
    for (int i = 1; i < 4; i++) {
        float x = v[i * 3 + 0];
        float y = v[i * 3 + 1];
        if (x < minx) minx = x;
        if (x > maxx) maxx = x;
        if (y < miny) miny = y;
        if (y > maxy) maxy = y;
    }
    out[0] = minx; out[1] = miny; out[2] = maxx; out[3] = maxy;
    return (maxx - minx > 1.0f && maxy - miny > 1.0f) ? 1 : 0;
}

static Obj get_setting_panel_tr(void) {
    if (O.ccv_set_panel < 0 || !M.u_comp_tr_fn) return NULL;
    Obj view = weak_get(&g_cc_view_h);
    if (!view || !unity_alive(view)) return NULL;
    Obj set_panel = AT(view, O.ccv_set_panel, Obj);
    if (!set_panel || !unity_alive(set_panel)) return NULL;
    return ((fn_obj0_t)M.u_comp_tr_fn)(set_panel, M.u_comp_tr_mi);
}

static void destroy_create_panel(void) {
    Obj p = weak_get(&g_create_panel_h);
    const DSLUi *ui = dsl_ui(H);
    if (p && ui) {
        if (!g_create_parented) dsl_esc_drop(ui, (DSLObj)p);
        if (unity_alive(p)) ui->destroy((DSLObj)p);
    }
    weak_clear(&g_create_panel_h);
    weak_clear(&g_create_title_h);
    weak_clear(&g_create_toggle_h);
    weak_clear(&g_create_desc_h);
    g_create_parented = 0;
    g_create_horiz = -1;
    g_create_last_x = -9999.0f;
    g_create_last_y = -9999.0f;
    g_create_last_w = 0.0f;
    g_create_last_h = 0.0f;
    g_create_layout_warmup = 0;
}

static void update_create_desc(void) {
    const DSLUi *ui = dsl_ui(H);
    Obj desc = weak_get(&g_create_desc_h);
    if (!ui || !desc || !unity_alive(desc)) return;
    if (g_create_ti_on) {
        ui->set_text((DSLObj)desc,
                     "ON: Mid-dungeon save & resume, single rolling slot, and full dungeon reload fixes.");
    } else {
        ui->set_text((DSLObj)desc,
                     "OFF: Standard Dungeon Settlers save rules apply for this world.");
    }
}

static void cb_create_ti_toggle(void *ud, DSLObj w) {
    (void)ud;
    const DSLUi *ui = dsl_ui(H);
    if (!ui || !w) return;
    g_create_ti_on = ui->toggle_get(w) ? 1 : 0;
    update_create_desc();
    H->log(ME, "true-ironman: new campaign mode toggle -> %s", g_create_ti_on ? "ON" : "OFF");
}

static void apply_create_panel_layout(float x, float y, float w, float h, int horiz) {
    const DSLUi *ui = dsl_ui(H);
    Obj panel = weak_get(&g_create_panel_h);
    if (!ui || !panel || !unity_alive(panel)) return;
    float dx = x - g_create_last_x; if (dx < 0) dx = -dx;
    float dy = y - g_create_last_y; if (dy < 0) dy = -dy;
    float dw = w - g_create_last_w; if (dw < 0) dw = -dw;
    float dh = h - g_create_last_h; if (dh < 0) dh = -dh;
    if (horiz == g_create_horiz && dx < 1.0f && dy < 1.0f && dw < 1.0f && dh < 1.0f) return;

    g_create_last_x = x;
    g_create_last_y = y;
    g_create_last_w = w;
    g_create_last_h = h;
    g_create_horiz = horiz;

    Obj title = weak_get(&g_create_title_h);
    Obj tog   = weak_get(&g_create_toggle_h);
    Obj desc  = weak_get(&g_create_desc_h);
    ui->place((DSLObj)panel, x, y, w, h);
    if (!horiz) {
        if (title && unity_alive(title)) ui->place((DSLObj)title, 14.0f, 12.0f, w - 28.0f, 28.0f);
        if (tog   && unity_alive(tog))   ui->place((DSLObj)tog,   14.0f, 48.0f, w - 28.0f, 36.0f);
        if (desc  && unity_alive(desc))  ui->place((DSLObj)desc,  14.0f, 90.0f, w - 28.0f, h - 100.0f);
    } else {
        float tw = 196.0f;
        if (title && unity_alive(title)) ui->place((DSLObj)title, 16.0f, 12.0f, tw, 28.0f);
        if (tog   && unity_alive(tog))   ui->place((DSLObj)tog,   224.0f, 10.0f, w - 240.0f, 36.0f);
        if (desc  && unity_alive(desc))  ui->place((DSLObj)desc,  16.0f, 52.0f, w - 32.0f, 42.0f);
    }
}

/* Dynamically measure live MODS OF THIS WORLD & NEW GAME SETTINGS bounds so separate_toggle card
   NEVER overlaps MODS OF THIS WORLD, NEW GAME SETTINGS, Title Sidebar, or Roadmap/Discord. */
static void layout_create_panel(void) {
    Obj panel = weak_get(&g_create_panel_h);
    if (!panel || !g_create_parented) return;
    if (!unity_alive(panel)) {
        destroy_create_panel();
        return;
    }
    Obj set_tr = get_setting_panel_tr();
    if (!set_tr || !M.u_tr_parent_fn || !M.u_tr_ccnt_fn || !M.u_tr_child_fn) return;
    Obj frame_tr = ((fn_obj0_t)M.u_tr_parent_fn)(set_tr, M.u_tr_parent_mi);
    if (!frame_tr) return;

    float P[4], F[4], S[4];
    if (!rt_world_bounds(set_tr, P) || !rt_world_bounds(frame_tr, F)) return;
    if (!rt_world_bounds(panel, S)) return;
    float ref_w = (g_create_last_w > 50.0f) ? g_create_last_w : 330.0f;
    float wpu = (S[2] - S[0]) / ref_w;
    if (wpu <= 1e-5f) return;

    /* Walk up to root Canvas RectTransform for exact full-screen bounds in identical world space */
    float R[4] = { F[0] - 600.0f * wpu, F[1] - 200.0f * wpu, F[2] + 600.0f * wpu, F[3] + 200.0f * wpu };
    Obj cur = frame_tr;
    for (int depth = 0; depth < 16 && cur; depth++) {
        Obj par = ((fn_obj0_t)M.u_tr_parent_fn)(cur, M.u_tr_parent_mi);
        if (!par || !unity_alive(par)) {
            rt_world_bounds(cur, R);
            break;
        }
        cur = par;
    }

    /* Measure all active right-hand side panels attached to SubUI_CampaignSetting (Custom Difficulty + Mods of This World) */
    int32_t ccnt = ((fn_i32_0_t)M.u_tr_ccnt_fn)(set_tr, M.u_tr_ccnt_mi);
    typedef Obj (*fn_child_t)(Obj self, int32_t idx, void *mi);
    int right_has = 0;
    float right_min_x = 0.0f, right_max_x = 0.0f, right_bot_y = 0.0f;
    for (int32_t i = 0; i < ccnt && i < 64; i++) {
        Obj ch = ((fn_child_t)M.u_tr_child_fn)(set_tr, i, M.u_tr_child_mi);
        if (!ch || ch == panel) continue;
        if (M.u_comp_go_fn && M.u_go_tree_fn) {
            Obj go = ((fn_obj0_t)M.u_comp_go_fn)(ch, M.u_comp_go_mi);
            if (!go || !((fn_bool0_t)M.u_go_tree_fn)(go, M.u_go_tree_mi)) continue;
        }
        float C[4];
        if (!rt_world_bounds(ch, C)) continue;
        /* Right column panels sit strictly to the right of NEW GAME SETTINGS (F[2]) */
        if (C[0] >= F[2] - 2.0f * wpu && (C[2] - C[0]) >= 80.0f * wpu && (C[3] - C[1]) >= 24.0f * wpu) {
            if (!right_has) {
                right_has = 1;
                right_min_x = C[0];
                right_max_x = C[2];
                right_bot_y = C[1];
            } else {
                if (C[0] < right_min_x) right_min_x = C[0];
                if (C[2] > right_max_x) right_max_x = C[2];
                if (C[1] < right_bot_y) right_bot_y = C[1];
            }
        }
    }

    float vert_h = 164.0f;
    float gap = 16.0f;
    float bottom_right_guard = 148.0f; /* stay cleanly above Roadmap/Discord buttons */

    if (!right_has) {
        /* No right-column panels present: dock cleanly at top-right beside NEW GAME SETTINGS */
        float vx = (F[2] - P[0]) / wpu + gap;
        float vy = (P[3] - F[3]) / wpu + 56.0f;
        float vw = 330.0f;
        if (F[2] + (gap + vw + 12.0f) * wpu <= R[2]) {
            apply_create_panel_layout(vx, vy, vw, vert_h, 0);
            return;
        }
    } else {
        /* Place cleanly below MODS OF THIS WORLD if it fits above Roadmap/Discord and inside right edge */
        float vw = (right_max_x - right_min_x) / wpu;
        if (vw < 300.0f) vw = 300.0f;
        if (vw > 380.0f) vw = 380.0f;
        if (right_min_x + (vw + 8.0f) * wpu <= R[2] &&
            right_bot_y - (gap + vert_h) * wpu >= R[1] + bottom_right_guard * wpu) {
            float vx = (right_min_x - P[0]) / wpu;
            float vy = (P[3] - right_bot_y) / wpu + gap;
            apply_create_panel_layout(vx, vy, vw, vert_h, 0);
            return;
        }
    }

    /* Right column is tall (many mods): place sleek horizontal bar centered cleanly below (or above) NEW GAME SETTINGS */
    float hw = (F[2] - F[0]) / wpu;
    if (hw < 540.0f) hw = 540.0f;
    if (hw > 760.0f) hw = 760.0f;
    float hh = 102.0f;
    float hx = ((F[0] + F[2]) * 0.5f - P[0]) / wpu - hw * 0.5f;
    float hy;
    if (F[1] - (10.0f + hh) * wpu >= R[1] + 8.0f * wpu) {
        hy = (P[3] - F[1]) / wpu + 10.0f;
    } else {
        hy = (P[3] - F[3]) / wpu - hh - 10.0f;
    }
    apply_create_panel_layout(hx, hy, hw, hh, 1);
}

static void show_create_panel(void) {
    if (g_mode_scope != MODE_SEPARATE_TOGGLE) {
        destroy_create_panel();
        return;
    }
    const DSLUi *ui = dsl_ui(H);
    if (!ui) return;
    Obj existing = weak_get(&g_create_panel_h);
    if (existing) {
        if (!unity_alive(existing)) {
            destroy_create_panel();
        } else {
            Obj tog = weak_get(&g_create_toggle_h);
            if (tog && unity_alive(tog)) ui->toggle_set((DSLObj)tog, g_create_ti_on);
            update_create_desc();
            layout_create_panel();
            return;
        }
    }

    Obj set_tr = get_setting_panel_tr();
    g_create_parented = set_tr ? 1 : 0;
    /* When parented to SubUI_CampaignSetting, layout_create_panel() places dynamically right below
       MODS OF THIS WORLD (or horizontally below NEW GAME SETTINGS if tall). Fallback places centered
       below NEW GAME SETTINGS on dsl_ui_layer so it never collides with MODS OF THIS WORLD. */
    float init_x = g_create_parented ? 820.0f : 570.0f;
    float init_y = g_create_parented ? 480.0f : 936.0f;
    float init_w = g_create_parented ? 330.0f : 750.0f;
    float init_h = g_create_parented ? 164.0f : 102.0f;
    int init_horiz = g_create_parented ? 0 : 1;

    DSLObj p = ui->panel((DSLObj)set_tr, init_x, init_y, init_w, init_h, 0);
    if (!p) { g_create_parented = 0; return; }
    weak_set(&g_create_panel_h, (Obj)p);
    DSLObj t = ui->text(p, 14, 12, 302, 28, "TRUE IRONMAN", 20, DSL_TXT_LEFT | DSL_TXT_TITLE, 0xD9BE8FFF);
    DSLObj g = ui->toggle(p, 14, 48, 302, "True Ironman Mode", g_create_ti_on, cb_create_ti_toggle, NULL);
    DSLObj d = ui->text(p, 14, 90, 302, 62, "", 13, DSL_TXT_LEFT | DSL_TXT_WRAP, 0xD9C7B0FF);
    if (t) weak_set(&g_create_title_h, (Obj)t);
    if (g) weak_set(&g_create_toggle_h, (Obj)g);
    if (d) weak_set(&g_create_desc_h, (Obj)d);
    update_create_desc();
    if (ui->tooltip) {
        ui->tooltip(p, "True Ironman Mode",
                    "Choose whether this new world uses True Ironman rules. Saved per world and tagged in the Load screen.");
    }
    g_create_horiz = -1;
    g_create_last_x = -9999.0f;
    apply_create_panel_layout(init_x, init_y, init_w, init_h, init_horiz);
    if (!g_create_parented) {
        dsl_esc_push(ui, p, NULL, NULL, DSL_ESC_HUD);
        dsl_scale_follow(ui, p);
        dsl_rules_own(ui, p, DSL_RULE_MOVE);
    } else {
        g_create_layout_frame = 0;
        g_create_layout_warmup = 0;
        layout_create_panel();
    }
}

/* ---- Reload Bugfix Helpers (#20, #35, #46, #59) ---- */
static void clear_reload_trackers(void) {
    for (int i = 0; i < g_gt_pending_n; i++) weak_clear(&g_gt_pending[i].ent_h);
    g_gt_pending_n = 0;
    for (int i = 0; i < g_carapaces_n; i++) weak_clear(&g_carapaces[i].ent_h);
    g_carapaces_n = 0;
    g_last_carapace_ms = 0;
}

static void carapace_track(Obj ent, int is_crystal) {
    if (!ent) return;
    for (int i = 0; i < g_carapaces_n; i++) {
        Obj cur = weak_get(&g_carapaces[i].ent_h);
        if (!cur) {
            g_carapaces[i] = g_carapaces[--g_carapaces_n];
            i--;
            continue;
        }
        if (cur == ent && g_carapaces[i].is_crystal == is_crystal) return;
    }
    if (g_carapaces_n < MAX_CARAPACE) {
        g_carapaces[g_carapaces_n].ent_h = I.gch_weak(ent, 0);
        g_carapaces[g_carapaces_n].is_crystal = is_crystal;
        g_carapaces_n++;
    }
}

static void carapace_untrack(Obj ent, int is_crystal) {
    if (!ent) return;
    for (int i = 0; i < g_carapaces_n; i++) {
        Obj cur = weak_get(&g_carapaces[i].ent_h);
        if (!cur || (cur == ent && g_carapaces[i].is_crystal == is_crystal)) {
            weak_clear(&g_carapaces[i].ent_h);
            g_carapaces[i] = g_carapaces[--g_carapaces_n];
            i--;
        }
    }
}

/* #59: Prevent 999s ReflectMelee/ReflectMagic from expiring while Spiny/CrystalCarapace is still active */
static void tick_carapace_refresh(uint64_t now) {
    if (g_carapaces_n <= 0 || !g_world_ti_active) return;
    if (g_last_carapace_ms != 0 && now - g_last_carapace_ms < 10000ULL) return;
    g_last_carapace_ms = now;

    typedef float (*fn_get_dur_t)(Obj self, Obj key, void *mi);
    typedef void (*fn_add_dur_t)(Obj self, Obj key, float dur, void *mi);

    for (int i = 0; i < g_carapaces_n; i++) {
        Obj ent = weak_get(&g_carapaces[i].ent_h);
        if (!ent) {
            g_carapaces[i] = g_carapaces[--g_carapaces_n];
            i--;
            continue;
        }
        if (obj_class(ent) == K.unit_entity && ((fn_bool0_t)M.unit_is_dead_fn)(ent, M.unit_is_dead_mi)) {
            weak_clear(&g_carapaces[i].ent_h);
            g_carapaces[i] = g_carapaces[--g_carapaces_n];
            i--;
            continue;
        }
        const char *car_key = g_carapaces[i].is_crystal ? "AFFECTER_CrystalCarapace" : "AFFECTER_SpinyCarapace";
        const char *ref_key = g_carapaces[i].is_crystal ? "AFFECTER_ReflectMagic"    : "AFFECTER_ReflectMelee";
        Obj ac = find_entity_component(ent, K.affecter_comp);
        if (!ac) continue;
        Obj cks = I.string_new(car_key);
        if (!cks || !((fn_aff_has_t)M.aff_has_fn)(ac, cks, M.aff_has_mi)) {
            weak_clear(&g_carapaces[i].ent_h);
            g_carapaces[i] = g_carapaces[--g_carapaces_n];
            i--;
            continue;
        }
        Obj rks = I.string_new(ref_key);
        if (!rks) continue;
        if (((fn_aff_has_t)M.aff_has_fn)(ac, rks, M.aff_has_mi)) {
            float rem = ((fn_get_dur_t)M.aff_get_dur_fn)(ac, rks, M.aff_get_dur_mi);
            if (rem > 0.0f && rem < 600.0f) {
                ((fn_add_dur_t)M.aff_add_dur_fn)(ac, rks, 999.0f - rem, M.aff_add_dur_mi);
            }
        } else {
            /* Expired reflect while carapace still active: restore affecter + passive via orig_pac_register */
            entity_add_affecter(ent, ref_key, 1, 999.0f);
            Obj pac = weak_get(&g_pac_h);
            if (pac && orig_pac_register && M.pac_reg_mi) {
                orig_pac_register(pac, ent, rks, 1, M.pac_reg_mi);
            }
            H->log(ME, "true-ironman: #59 restored expired %s for %s", ref_key, car_key);
        }
    }
}

/* #35: Snapshot pre-GiantTree HP ratios on reload before Passive_GiantTree.OnInit adds +12% MaxHP */
static void gt_record_pending(Obj ent) {
    if (!ent || g_gt_pending_n >= MAX_GT_PENDING) return;
    Obj sc = find_entity_component(ent, K.status_comp);
    Obj sr = find_status_reader(ent);
    if (!sc && !sr) return;
    float mh = status_read_val(sr, sc, STAT_MAX_HP_HEAD);
    float mb = status_read_val(sr, sc, STAT_MAX_HP_BODY);
    if (mh <= 0.01f && mb <= 0.01f) return;
    float hh = status_read_val(sr, sc, STAT_HP_HEAD);
    float hb = status_read_val(sr, sc, STAT_HP_BODY);
    for (int i = 0; i < g_gt_pending_n; i++) {
        if (weak_get(&g_gt_pending[i].ent_h) == ent) return;
    }
    GtPending *g = &g_gt_pending[g_gt_pending_n++];
    g->ent_h  = I.gch_weak(ent, 0);
    g->pre_mh = mh;
    g->pre_mb = mb;
    g->pre_hh = hh;
    g->pre_hb = hb;
    g->frames = 0;
}

static void tick_giant_tree_restore(void) {
    if (g_gt_pending_n <= 0 || !g_world_ti_active) return;
    for (int i = 0; i < g_gt_pending_n; i++) {
        GtPending *g = &g_gt_pending[i];
        Obj ent = weak_get(&g->ent_h);
        g->frames++;
        if (!ent || g->frames > 120) {
            weak_clear(&g->ent_h);
            g_gt_pending[i] = g_gt_pending[--g_gt_pending_n];
            i--;
            continue;
        }
        Obj sc = find_entity_component(ent, K.status_comp);
        Obj sr = find_status_reader(ent);
        if (!sc) continue;
        float cur_mh = status_read_val(sr, sc, STAT_MAX_HP_HEAD);
        float cur_mb = status_read_val(sr, sc, STAT_MAX_HP_BODY);
        if (cur_mh > g->pre_mh + 0.5f || cur_mb > g->pre_mb + 0.5f) {
            if (g->pre_mh > 0.01f && cur_mh > g->pre_mh + 0.5f) {
                float r = g->pre_hh / g->pre_mh;
                if (r < 0.0f) r = 0.0f;
                if (r > 1.0f) r = 1.0f;
                float want = r * cur_mh;
                if (status_read_val(sr, sc, STAT_HP_HEAD) < want - 0.1f) {
                    status_set_val(sc, STAT_HP_HEAD, want);
                }
            }
            if (g->pre_mb > 0.01f && cur_mb > g->pre_mb + 0.5f) {
                float r = g->pre_hb / g->pre_mb;
                if (r < 0.0f) r = 0.0f;
                if (r > 1.0f) r = 1.0f;
                float want = r * cur_mb;
                if (status_read_val(sr, sc, STAT_HP_BODY) < want - 0.1f) {
                    status_set_val(sc, STAT_HP_BODY, want);
                }
            }
            H->log(ME, "true-ironman: #35 restored SKILL_GiantTree HP ratio (MaxHP %.0f/%.0f -> %.0f/%.0f)",
                   g->pre_mh, g->pre_mb, cur_mh, cur_mb);
            weak_clear(&g->ent_h);
            g_gt_pending[i] = g_gt_pending[--g_gt_pending_n];
            i--;
        }
    }
}

/* #20: Sync Passive_Withstand._isActive and AFFECTER_Withstand with current HP <= 50% on init/reload */
static void sync_withstand(Obj pac, Obj ent) {
    Obj sc = find_entity_component(ent, K.status_comp);
    Obj sr = find_status_reader(ent);
    float max_hp = status_read_val(sr, sc, STAT_MAX_HP_TOT);
    if (max_hp <= 0.01f) return;
    float cur_hp = status_read_val(sr, sc, STAT_HP_TOTAL);
    int want = ((cur_hp / max_hp) <= 0.5f) ? 1 : 0;
    int has = entity_has_affecter(ent, "AFFECTER_Withstand");
    if (want && !has) {
        entity_add_affecter(ent, "AFFECTER_Withstand", 1, 1.0f);
        has = 1;
        H->log(ME, "true-ironman: #20 synced AFFECTER_Withstand ON (hp=%.0f/%.0f)", cur_hp, max_hp);
    } else if (!want && has) {
        entity_sub_affecter(ent, "AFFECTER_Withstand", 9999);
        has = 0;
        H->log(ME, "true-ironman: #20 synced AFFECTER_Withstand OFF (hp=%.0f/%.0f)", cur_hp, max_hp);
    }
    Obj pa = find_passive_action(pac, ent, "SKILL_Withstand");
    if (pa && K.withstand_passive && obj_class(pa) == K.withstand_passive && O.ws_is_active >= 0) {
        AT(pa, O.ws_is_active, uint8_t) = has ? 1 : 0;
    }
}

/* #46: Sync AFFECTER_LastCinder with HealthTotal <= MaxHealthTotal * (Values[0] * 0.01f) on init/reload */
static void sync_last_cinder(Obj pac, Obj ent) {
    Obj sc = find_entity_component(ent, K.status_comp);
    Obj sr = find_status_reader(ent);
    float max_hp = status_read_val(sr, sc, STAT_MAX_HP_TOT);
    if (max_hp <= 0.01f) return;
    float cur_hp = status_read_val(sr, sc, STAT_HP_TOTAL);
    float pct = 0.30f;
    Obj pa = find_passive_action(pac, ent, "SKILL_LastCinder");
    if (pa && O.pa_values >= 0) {
        Obj vals = AT(pa, O.pa_values, Obj);
        if (vals && arr_len(vals) > 0) {
            float v0 = AT(vals, AHDR, float) * 0.01f;
            if (v0 > 0.0f && v0 <= 1.0f) pct = v0;
        }
    }
    int want = (cur_hp <= max_hp * pct) ? 1 : 0;
    int has = entity_has_affecter(ent, "AFFECTER_LastCinder");
    if (want && !has) {
        entity_add_affecter(ent, "AFFECTER_LastCinder", 1, 0.0f);
        H->log(ME, "true-ironman: #46 synced AFFECTER_LastCinder ON (hp=%.0f/%.0f thr=%.0f%%)", cur_hp, max_hp, pct * 100.0f);
    } else if (!want && has) {
        entity_sub_affecter(ent, "AFFECTER_LastCinder", 9999);
        H->log(ME, "true-ironman: #46 synced AFFECTER_LastCinder OFF (hp=%.0f/%.0f thr=%.0f%%)", cur_hp, max_hp, pct * 100.0f);
    }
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
    if (g_world_ti_active && ev && obj_class(ev) == K.quit_req) {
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
    if (g_strict_ironman && world_ti_is_active_guid16(campaign_guid)) max_count = 1;
    return orig_resolve_autosave_idx(self, save_load_set, campaign_guid, max_count, mi);
}

/* Hook 3b: CampaignSaveHelper.CleanupAutoSaves/3 (prune to single rolling slot in strict_ironman).
   Never dereference `self` (live handles are already captured via h_cleh_ctor + on_frame_world). */
static void h_cleanup_autosaves(Obj self, Guid16 campaign_guid, int32_t max_count, Obj retained_name, void *mi) {
    if (g_strict_ironman && world_ti_is_active_guid16(campaign_guid)) max_count = 1;
    orig_cleanup_autosaves(self, campaign_guid, max_count, retained_name, mi);
}

/* Hook 4: CampaignSaveLoader.Save (4 args on 27316807/27498443/27594528, 3 args on 25846389) */
static void on_save_succeeded(Obj loader, Obj campaign_name_str) {
    if (loader) weak_set(&g_save_loader_h, loader);
    g_hdr_iron_n = 0; /* refresh save header cache on next Load screen visit */
    if (!g_world_ti_active) return;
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

        /* Determine Ironman & True Ironman state BEFORE OnEnterDungeon & PassiveActionContainer.Register fire */
        if (out_data && O.csd_header >= 0 && O.csh_guid >= 0) {
            const uint8_t *hdr = (const uint8_t *)out_data + O.csd_header;
            char uuid[40];
            guid_bytes_to_uuid(hdr + O.csh_guid, uuid);
            int iron = header_is_ironman(hdr);
            g_world_ironman = iron;
            snprintf(g_current_world_guid, sizeof(g_current_world_guid), "%s", uuid);
            iron_cache_put(g_hdr_iron, &g_hdr_iron_n, sname, iron);
            iron_cache_put(g_guid_iron, &g_guid_iron_n, uuid, iron);
            g_world_ti_active = eval_world_ti_active(uuid, iron);
            H->log(ME, "true-ironman: TryLoad '%s' guid=%s iron=%d scope=%s ti_active=%d",
                   sname, uuid, iron,
                   (g_mode_scope == MODE_IRONMAN_ONLY) ? "ironman_only" : "separate_toggle",
                   g_world_ti_active);
        }

        clear_reload_trackers();
        for (int i = 0; i < MAX_LIVE_HAZARDS; i++) {
            weak_clear(&g_live_beehives[i]);
            weak_clear(&g_live_mandrakes[i]);
        }

        g_loading_from_save = 1;
        g_dungeon_restored = 0;
        g_restored_started_n = 0;
        if (g_world_ti_active && read_sidecar_json(sname, &g_pending_restore) == 0) {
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
    if (!self || !g_world_ti_active) return;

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
    if (g_world_ti_active && g_restored_started_n > 0 && self && data && obj_class(data) == K.task_apply_data) {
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
    if (!self || !g_world_ti_active) return;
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
    if (!self || !g_world_ti_active) return;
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
    if (!g_world_ti_active || !g_save_on_combat_end || !self || !data) return;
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
    if (!g_world_ti_active || !g_save_on_death || !data) return;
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
    if (!g_world_ti_active || !g_strict_ironman || !self || O.vp_view < 0) return;
    Obj view = AT(self, O.vp_view, Obj);
    if (!view) return;
    if (M.smv_set_save_fn) ((fn_smv_set_save_t)M.smv_set_save_fn)(view, 0, NULL, M.smv_set_save_mi);
    if (M.smv_set_load_fn) ((fn_smv_set_load_t)M.smv_set_load_fn)(view, 0, M.smv_set_load_mi);
}

/* Hooks 14-18: New Campaign True Ironman Mode Toggle & Built-in Ironman Capture */
static void h_cc_activate(Obj self, void *mi) {
    orig_cc_activate(self, mi);
    g_create_view_visited = 1;
    g_create_ti_on = 1;
    g_pending_new_world_ti = -1;
    g_pending_new_world_iron = -1;
    destroy_create_panel();
}

static void h_cc_show_setting(Obj self, void *mi) {
    if (self) weak_set(&g_cc_view_h, self);
    orig_cc_show_setting(self, mi);
    g_create_view_visited = 1;
    show_create_panel();
}

static void h_cc_show_scenario(Obj self, void *mi) {
    orig_cc_show_scenario(self, mi);
    destroy_create_panel();
}

static void h_cc_show_establish(Obj self, void *mi) {
    orig_cc_show_establish(self, mi);
    destroy_create_panel();
}

static void h_cc_req_ctor(Obj self, Obj name, int32_t scen, int32_t cdiff, int32_t mdiff,
                          Obj seed, uint8_t iron, uint8_t magic, uint8_t tut,
                          Obj estab, uint8_t lock_cons, void *mi) {
    orig_cc_req_ctor(self, name, scen, cdiff, mdiff, seed, iron, magic, tut, estab, lock_cons, mi);
    int built_in_iron = (self && AT(self, O.ccr_iron, uint8_t) != 0) ||
                        (self && AT(self, O.ccr_cdiff, int32_t) >= 4) ||
                        (iron != 0 || cdiff >= 4);
    g_pending_new_world_iron = built_in_iron ? 1 : 0;
    g_world_ironman = g_pending_new_world_iron;
    if (g_mode_scope == MODE_IRONMAN_ONLY) {
        g_world_ti_active = g_world_ironman;
        g_create_view_visited = 0;
        destroy_create_panel();
        H->log(ME, "true-ironman: new campaign iron=%d scope=ironman_only ti_active=%d",
               g_world_ironman, g_world_ti_active);
    } else if (g_create_view_visited) {
        g_pending_new_world_ti = g_create_ti_on;
        g_world_ti_active = g_create_ti_on;
        g_create_view_visited = 0;
        destroy_create_panel();
        H->log(ME, "true-ironman: latched new campaign mode=%s (iron=%d)",
               g_create_ti_on ? "ON" : "OFF", g_world_ironman);
    }
}

/* Hooks 19-20: PassiveActionContainer.{Register/3, Unregister/3} (#20, #34, #35, #46, #59) */
static void h_pac_register(Obj self, Obj entity, Obj key_str, uint8_t is_init, void *mi) {
    if (self) weak_set(&g_pac_h, self);
    char key[80];
    key[0] = 0;
    if (g_world_ti_active && entity && key_str) {
        cs_str_to_utf8(key_str, key, sizeof(key));
        if (!is_init && strcmp(key, "AFFECTER_LiquidMonster") == 0) {
            is_init = 1;
            H->log(ME, "true-ironman: #34 forced OnInit for AFFECTER_LiquidMonster on reload");
        } else if (!is_init && strcmp(key, "AFFECTER_SpinyCarapace") == 0) {
            if (!entity_has_affecter(entity, "AFFECTER_ReflectMelee")) {
                is_init = 1;
                H->log(ME, "true-ironman: #59 forced OnInit for AFFECTER_SpinyCarapace on reload");
            }
        } else if (!is_init && strcmp(key, "AFFECTER_CrystalCarapace") == 0) {
            if (!entity_has_affecter(entity, "AFFECTER_ReflectMagic")) {
                is_init = 1;
                H->log(ME, "true-ironman: #59 forced OnInit for AFFECTER_CrystalCarapace on reload");
            }
        } else if (g_loading_from_save && strcmp(key, "SKILL_GiantTree") == 0) {
            gt_record_pending(entity);
        }
    }

    orig_pac_register(self, entity, key_str, is_init, mi);

    if (!g_world_ti_active || !entity || !key[0]) return;
    if (strcmp(key, "AFFECTER_SpinyCarapace") == 0) {
        carapace_track(entity, 0);
    } else if (strcmp(key, "AFFECTER_CrystalCarapace") == 0) {
        carapace_track(entity, 1);
    } else if (strcmp(key, "SKILL_Withstand") == 0) {
        sync_withstand(self, entity);
    } else if (strcmp(key, "SKILL_LastCinder") == 0) {
        sync_last_cinder(self, entity);
    }
}

static void h_pac_unregister(Obj self, Obj entity, Obj key_str, uint8_t is_dispose, void *mi) {
    orig_pac_unregister(self, entity, key_str, is_dispose, mi);
    if (!g_world_ti_active || !entity || !key_str) return;
    char key[80];
    cs_str_to_utf8(key_str, key, sizeof(key));
    if (strcmp(key, "AFFECTER_SpinyCarapace") == 0) {
        carapace_untrack(entity, 0);
    } else if (strcmp(key, "AFFECTER_CrystalCarapace") == 0) {
        carapace_untrack(entity, 1);
    } else if (is_dispose && strcmp(key, "SKILL_Withstand") == 0) {
        if (entity_has_affecter(entity, "AFFECTER_Withstand")) {
            entity_sub_affecter(entity, "AFFECTER_Withstand", 9999);
            H->log(ME, "true-ironman: #20 cleaned leaked AFFECTER_Withstand on dispose");
        }
    } else if (is_dispose && strcmp(key, "SKILL_LastCinder") == 0) {
        if (entity_has_affecter(entity, "AFFECTER_LastCinder")) {
            entity_sub_affecter(entity, "AFFECTER_LastCinder", 9999);
            H->log(ME, "true-ironman: #46 cleaned leaked AFFECTER_LastCinder on dispose");
        }
    }
}

/* ============================================================================
 * LOADER EVENTS & SETTINGS
 * ============================================================================ */

static void on_frame_world(void *ud, const DSLEvent *ev) {
    (void)ud;
    if (!ev || ev->loading) return;
    if (!g_world_ti_active) return;

    uint64_t now = now_ms();
    tick_giant_tree_restore();
    tick_carapace_refresh(now);

    Obj sh = weak_get(&g_save_helper_h);
    if (!sh) return;

    /* Lazily capture DI-injected CampaignSaveLoader once live */
    Obj sl = weak_get(&g_save_loader_h);
    if (!sl) {
        sl = AT(sh, O.sh_loader, Obj);
        if (sl) weak_set(&g_save_loader_h, sl);
    }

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
    g_save_want = SAVE_NONE;
    g_saw_dungeon_combat = 0;
    if (!g_loading_from_save) {
        weak_clear(&g_pac_h);
        clear_reload_trackers();
        for (int i = 0; i < MAX_LIVE_HAZARDS; i++) {
            weak_clear(&g_live_beehives[i]);
            weak_clear(&g_live_mandrakes[i]);
        }
    }
}

static void on_frame_title(void *ud, const DSLEvent *ev) {
    (void)ud;
    if (!g_create_panel_h || !ev || ev->loading) return;
    if (g_mode_scope != MODE_SEPARATE_TOGGLE) {
        destroy_create_panel();
        return;
    }
    if (g_create_layout_warmup < 6 || g_create_layout_frame == 0 || ev->frame - g_create_layout_frame >= 10) {
        if (g_create_layout_warmup < 6) g_create_layout_warmup++;
        g_create_layout_frame = ev->frame;
        layout_create_panel();
    }
}

static void on_view_hidden(void *ud, const DSLEvent *ev) {
    (void)ud;
    (void)ev;
    destroy_create_panel();
}

static void on_world_event(void *ud, const DSLEvent *ev) {
    (void)ud;
    if (!ev) return;
    if (ev->type == DSL_EV_WORLD_LOADED) {
        int live_iron = live_campaign_is_ironman();
        if (live_iron >= 0) {
            g_world_ironman = live_iron;
        } else if (g_pending_new_world_iron >= 0) {
            g_world_ironman = g_pending_new_world_iron;
        }
        g_pending_new_world_iron = -1;

        if (ev->guid && ev->guid[0]) {
            normalize_uuid_lower(ev->guid, g_current_world_guid);
            iron_cache_put(g_guid_iron, &g_guid_iron_n, g_current_world_guid, g_world_ironman);
            if (is_units_lab_guid(g_current_world_guid)) {
                g_world_ti_active = 0;
                g_pending_new_world_ti = -1;
            } else if (g_mode_scope == MODE_IRONMAN_ONLY) {
                g_world_ti_active = g_world_ironman;
                g_pending_new_world_ti = -1;
            } else if (g_pending_new_world_ti >= 0) {
                world_ti_set(g_current_world_guid, g_pending_new_world_ti);
                g_world_ti_active = g_pending_new_world_ti;
                g_pending_new_world_ti = -1;
            } else {
                g_world_ti_active = world_ti_is_active_uuid(g_current_world_guid);
            }
        }
        g_last_save_req_ms = now_ms();
        g_loading_from_save = 0;
        g_dungeon_restored = 0;
        H->log(ME, "true-ironman: world loaded (guid=%s iron=%d scope=%s ti_active=%d)",
               ev->guid ? ev->guid : "", g_world_ironman,
               (g_mode_scope == MODE_IRONMAN_ONLY) ? "ironman_only" : "separate_toggle",
               g_world_ti_active);
    } else if (ev->type == DSL_EV_WORLD_CLOSED ||
               (ev->type == DSL_EV_SCENE && ev->scene != DSL_SCENE_WORLD)) {
        if (ev->type == DSL_EV_SCENE && ev->scene != DSL_SCENE_TITLE) {
            destroy_create_panel();
        }
        if (ev->type == DSL_EV_SCENE && ev->scene == DSL_SCENE_TITLE) {
            g_create_view_visited = 0;
            g_pending_new_world_ti = -1;
            g_pending_new_world_iron = -1;
            g_current_world_guid[0] = 0;
            g_hdr_iron_n = 0;
        }
        reset_world_handles();
        /* Preserve pending sidecar while an in-world reload (TryLoad -> WORLD_CLOSED -> OnEnterDungeon) is active */
        if (!g_loading_from_save) {
            g_restored_started_n = 0;
            memset(&g_pending_restore, 0, sizeof(g_pending_restore));
        }
    }
}

static void load_mode_scope(void) {
    const char *ms = dsl_get_choice(H, ME, "mode_scope", "ironman_only");
    g_mode_scope = (ms && strcmp(ms, "separate_toggle") == 0) ? MODE_SEPARATE_TOGGLE : MODE_IRONMAN_ONLY;
}

static void on_setting_change(void *ud, const char *id) {
    (void)ud;
    if (!id || strcmp(id, "mode_scope") == 0) {
        int prev = g_mode_scope;
        load_mode_scope();
        if (g_mode_scope == MODE_IRONMAN_ONLY) destroy_create_panel();
        if (g_current_world_guid[0]) {
            int live = live_campaign_is_ironman();
            if (live >= 0) g_world_ironman = live;
            g_world_ti_active = eval_world_ti_active(g_current_world_guid, g_world_ironman);
        }
        if (prev != g_mode_scope) {
            H->log(ME, "true-ironman: mode_scope changed -> %s (ti_active=%d)",
                   (g_mode_scope == MODE_IRONMAN_ONLY) ? "ironman_only" : "separate_toggle",
                   g_world_ti_active);
            if (DSL_HAS(H, loadlist_refresh)) H->loadlist_refresh();
        }
    }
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
    I.array_new = H->il2cpp_fn("il2cpp_array_new");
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
    NEED_CLS(K.save_data,            "Refactor",                        "CampaignSaveData");
    NEED_CLS(K.save_header,          "Refactor",                        "CampaignSaveHeader");
    NEED_CLS(K.camp_setting,         "Refactor.Main",                   "CampaignSettingContainer");
    NEED_CLS(K.camp_start,           "Refactor.Main",                   "CampaignStartSetting");
    NEED_CLS(K.cc_presenter,         "Refactor.UI",                     "CreateCampaignPresenter");
    NEED_CLS(K.cc_view,              "Refactor.UI",                     "CreateCampaignView");
    NEED_CLS(K.cc_req,               "Refactor.Main.Event",             "CreateCampaignRequested");
    K.u_obj  = H->find_class("UnityEngine", "Object");
    K.u_comp = H->find_class("UnityEngine", "Component");
    K.u_go   = H->find_class("UnityEngine", "GameObject");
    K.u_tr   = H->find_class("UnityEngine", "Transform");
    K.u_rt   = H->find_class("UnityEngine", "RectTransform");
    K.u_vec3 = H->find_class("UnityEngine", "Vector3");
    NEED_CLS(K.pac,                  "Refactor.Tick",                   "PassiveActionContainer");
    NEED_CLS(K.withstand_skill,      "Refactor.Combat.SkillRelated",    "SKILL_Withstand");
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
    NEED_CLS(K.status_comp,          "Refactor.Component",              "StatusComponent");
    NEED_CLS(K.status_reader,        "Refactor",                        "StatusReader");
    NEED_CLS(K.istatus_iface,        "Refactor.Component",              "IStatus");
    NEED_CLS(K.system_menu_view,     "Refactor.UI",                     "SystemMenuView");
    NEED_CLS(K.sysmenu_presenter,    "Refactor.UI",                     "SystemMenuPresenter");
    NEED_CLS(K.inmap_iface,          "Refactor",                        "IInMapDataSupplier");
    NEED_CLS(K.ientity_iface,        "Refactor",                        "IEntity");

    K.pending_group     = find_nested(K.core_handler, "PendingCombatGroup");
    K.beehive_passive   = find_nested(K.beehive_aff,  "Passive_BeeHive");
    K.mandrake_passive  = find_nested(K.mandrake_aff, "Passive_MandrakeAwake");
    K.withstand_passive = find_nested(K.withstand_skill, "Passive_Withstand");
    if (!K.pending_group || !K.beehive_passive || !K.mandrake_passive || !K.withstand_passive) {
        H->log(ME, "missing nested class (PendingCombatGroup / BeeHive / MandrakeAwake / Withstand)");
        return -1;
    }

    NEED_FLD(O.if_cur_map,       "Refactor.Main.InputModule", "InputEventFactory",           "_currentMap");
    O.if_save_loader = H->field_offset(K.input_factory, "_saveLoader"); /* absent on build 25846389 */
    O.if_setting     = H->field_offset(K.input_factory, "_campaignSettingContainer");
    NEED_FLD(O.qr_autosave,      "Refactor.Main.Event",       "QuitToTitleSceneRequested",   "autoSaveBeforeQuit");
    NEED_FLD(O.cleh_save_helper, "Refactor.Main.Event",       "CampaignLoadingEventHandler", "CampaignSaveHelper");
    O.cleh_save_loader   = H->field_offset(K.cleh, "_campaignSaveLoader");
    O.cleh_campaign_data = H->field_offset(K.cleh, "_campaignData");
    O.cleh_setting       = H->field_offset(K.cleh, "_campaignSetting");
    NEED_FLD(O.cdc_cur_map,        "Refactor.Main",             "CampaignDataContainer",       "<CurrentMap>k__BackingField");
    NEED_FLD(O.cdc_task_container, "Refactor.Main",             "CampaignDataContainer",       "TaskContainer");
    NEED_FLD(O.sh_loader,        "Refactor",                  "CampaignSaveHelper",          "_campaignSaveLoader");
    O.sh_setting         = H->field_offset(K.save_helper, "_campaignSettingContainer");
    NEED_FLD(O.sl_guid,          "Refactor",                  "CampaignSaveLoader",          "_campaignGuid");
    NEED_FLD(O.sl_savename,      "Refactor",                  "CampaignSaveLoader",          "_saveName");
    O.sl_campaign_data   = H->field_offset(K.save_loader, "_campaignDataContainer");
    O.sl_setting         = H->field_offset(K.save_loader, "_campaignSettingContainer");
    NEED_FLD(O.csc_start,        "Refactor.Main",             "CampaignSettingContainer",    "<CampaignStartSetting>k__BackingField");
    NEED_FLD(O.css_iron,         "Refactor.Main",             "CampaignStartSetting",        "_ironModeEnabled");
    NEED_FLD(O.css_cdiff,        "Refactor.Main",             "CampaignStartSetting",        "_combatDifficulty");
    NEED_FLD(O.ccr_iron,         "Refactor.Main.Event",       "CreateCampaignRequested",     "IronModeEnabled");
    NEED_FLD(O.ccr_cdiff,        "Refactor.Main.Event",       "CreateCampaignRequested",     "CombatDifficulty");
    O.ccv_set_panel      = H->field_offset(K.cc_view, "_campaignSettingPanel");

    /* Unboxed value-type offsets inside CampaignSaveData / CampaignSaveHeader (IL2CPP includes +0x10 box header) */
    {
        int32_t fh = H->field_offset(K.save_data, "CampaignSaveHeader");
        int32_t fg = H->field_offset(K.save_header, "CampaignGuid");
        int32_t fc = H->field_offset(K.save_header, "CombatDifficulty");
        int32_t fi = H->field_offset(K.save_header, "IronModeEnabled");
        int32_t ff = H->field_offset(K.save_header, "FreeSaveMode");
        O.csd_header   = (fh >= 0x10) ? (fh - 0x10) : -1;
        O.csh_guid     = (fg >= 0x10) ? (fg - 0x10) : -1;
        O.csh_cdiff    = (fc >= 0x10) ? (fc - 0x10) : -1;
        O.csh_iron     = (fi >= 0x10) ? (fi - 0x10) : -1;
        O.csh_freesave = (ff >= 0x10) ? (ff - 0x10) : -1;
    }
    NEED_FLD(O.pac_actions, "Refactor.Tick", "PassiveActionContainer", "_passiveActions");
    NEED_FLD(O.pa_values,   "Refactor.Combat.AffecterRelated", "PassiveAction", "<Values>k__BackingField");
    O.ws_is_active = H->field_offset(K.withstand_passive, "_isActive");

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
        O.csd_header < 0 || O.csh_guid < 0 || O.csh_cdiff < 0 || O.csh_iron < 0 || O.csh_freesave < 0 ||
        O.ws_is_active < 0 ||
        O.bh_gather < 0 || O.bh_time < 0 || O.bh_spawn_cnt < 0 || O.bh_spawn_max < 0 ||
        O.md_gather < 0 || O.md_time < 0 || !O.ec_instance_fld) {
        H->log(ME, "missing nested, struct, presenter, or static field offset");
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
    NEED_METH(M.aff_add_mi,      M.aff_add_fn,      "Refactor.Component", "AffecterComponent", "AddAffecter",      3);
    NEED_METH(M.aff_sub_mi,      M.aff_sub_fn,      "Refactor.Component", "AffecterComponent", "SubtractStack",    2);
    NEED_METH(M.aff_add_dur_mi,  M.aff_add_dur_fn,  "Refactor.Component", "AffecterComponent", "AddDuration",      2);
    NEED_METH(M.aff_get_dur_mi,  M.aff_get_dur_fn,  "Refactor.Component", "AffecterComponent", "GetDuration",      1);
    NEED_METH(M.clist_get_all_mi,M.clist_get_all_fn,"Refactor.Main",      "ComponentList",     "GetAllComponents", 0);
    NEED_METH(M.clist_try_reader_mi, M.clist_try_reader_fn, "Refactor.Main", "ComponentList",  "TryGetReader",     2);
    NEED_METH(M.sr_get_val_mi,   M.sr_get_val_fn,   "Refactor",           "StatusReader",      "GetValue",         1);
    NEED_METH(M.st_get_mi,       M.st_get_fn,       "Refactor.Component", "StatusComponent",   "GetStatus",        1);
    M.pac_reg_mi = dsl_need_method(H, ME, "Refactor.Tick", "PassiveActionContainer", "Register", 3);

    M.smv_set_save_mi = H->find_method(K.system_menu_view, "SetSaveCampaignInteractable", 2);
    M.smv_set_save_fn = M.smv_set_save_mi ? H->method_address(M.smv_set_save_mi) : NULL;
    M.smv_set_load_mi = H->find_method(K.system_menu_view, "SetLoadCampaignInteractable", 1);
    M.smv_set_load_fn = M.smv_set_load_mi ? H->method_address(M.smv_set_load_mi) : NULL;

    M.cleh_try_hdr_mi = H->find_method(K.cleh, "TryGetSaveHeader", 3);
    M.cleh_try_hdr_fn = M.cleh_try_hdr_mi ? H->method_address(M.cleh_try_hdr_mi) : NULL;

    if (K.u_obj)  { M.u_alive_mi      = H->find_method(K.u_obj,  "op_Implicit", 1);           M.u_alive_fn      = M.u_alive_mi      ? H->method_address(M.u_alive_mi)      : NULL; }
    if (K.u_comp) { M.u_comp_tr_mi    = H->find_method(K.u_comp, "get_transform", 0);         M.u_comp_tr_fn    = M.u_comp_tr_mi    ? H->method_address(M.u_comp_tr_mi)    : NULL;
                    M.u_comp_go_mi    = H->find_method(K.u_comp, "get_gameObject", 0);        M.u_comp_go_fn    = M.u_comp_go_mi    ? H->method_address(M.u_comp_go_mi)    : NULL; }
    if (K.u_go)   { M.u_go_tree_mi    = H->find_method(K.u_go,   "get_activeInHierarchy", 0); M.u_go_tree_fn    = M.u_go_tree_mi    ? H->method_address(M.u_go_tree_mi)    : NULL; }
    if (K.u_tr)   { M.u_tr_parent_mi  = H->find_method(K.u_tr,   "get_parent", 0);            M.u_tr_parent_fn  = M.u_tr_parent_mi  ? H->method_address(M.u_tr_parent_mi)  : NULL;
                    M.u_tr_ccnt_mi    = H->find_method(K.u_tr,   "get_childCount", 0);        M.u_tr_ccnt_fn    = M.u_tr_ccnt_mi    ? H->method_address(M.u_tr_ccnt_mi)    : NULL;
                    M.u_tr_child_mi   = H->find_method(K.u_tr,   "GetChild", 1);              M.u_tr_child_fn   = M.u_tr_child_mi   ? H->method_address(M.u_tr_child_mi)   : NULL; }
    if (K.u_rt)   { M.u_rt_corners_mi = H->find_method(K.u_rt,   "GetWorldCorners", 1);       M.u_rt_corners_fn = M.u_rt_corners_mi ? H->method_address(M.u_rt_corners_mi) : NULL; }

    M.itask_get_or_def_mi  = dsl_need_method(H, ME, "Refactor.Task", "ITaskReader", "GetTaskOrDefault", 1);
    M.inmap_is_valid_mi    = dsl_need_method(H, ME, "Refactor", "IInMapDataSupplier", "IsValidEntity", 1);
    M.inmap_all_players_mi = dsl_need_method(H, ME, "Refactor", "IInMapDataSupplier", "GetAllPlayerUnits", 1);
    M.ientity_get_guid_mi  = dsl_need_method(H, ME, "Refactor", "IEntity", "get_Guid", 0);
    M.ist_get_val_mi       = dsl_need_method(H, ME, "Refactor.Component", "IStatus", "get_Value", 0);
    M.ist_set_val_mi       = dsl_need_method(H, ME, "Refactor.Component", "IStatus", "SetValue", 1);
    if (!M.itask_get_or_def_mi || !M.inmap_is_valid_mi || !M.inmap_all_players_mi || !M.ientity_get_guid_mi ||
        !M.ist_get_val_mi || !M.ist_set_val_mi || !M.pac_reg_mi) {
        H->log(ME, "missing interface or passive method handle");
        return -1;
    }
    return 0;
}

DSL_EXPORT int dsl_plugin_init(const DSLHost *host, DSLPlugin *self) {
    H = host;
    ME = self;

    load_mode_scope();
    g_world_ti_active      = (g_mode_scope == MODE_SEPARATE_TOGGLE) ? 1 : 0;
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
                       (void *)h_sysmenu_activate, (void **)&orig_sysmenu_activate) != 0 ||
        H->hook_method(ME, "Refactor.UI", "CreateCampaignPresenter", "OnActivateView", 0,
                       (void *)h_cc_activate, (void **)&orig_cc_activate) != 0 ||
        H->hook_method(ME, "Refactor.UI", "CreateCampaignView", "ShowGameSettingPanel", 0,
                       (void *)h_cc_show_setting, (void **)&orig_cc_show_setting) != 0 ||
        H->hook_method(ME, "Refactor.UI", "CreateCampaignView", "ShowSelectScenarioPanel", 0,
                       (void *)h_cc_show_scenario, (void **)&orig_cc_show_scenario) != 0 ||
        H->hook_method(ME, "Refactor.UI", "CreateCampaignView", "ShowEstablishModePanel", 0,
                       (void *)h_cc_show_establish, (void **)&orig_cc_show_establish) != 0 ||
        H->hook_method(ME, "Refactor.Main.Event", "CreateCampaignRequested", ".ctor", 10,
                       (void *)h_cc_req_ctor, (void **)&orig_cc_req_ctor) != 0 ||
        H->hook_method(ME, "Refactor.Tick", "PassiveActionContainer", "Register", 3,
                       (void *)h_pac_register, (void **)&orig_pac_register) != 0 ||
        H->hook_method(ME, "Refactor.Tick", "PassiveActionContainer", "Unregister", 3,
                       (void *)h_pac_unregister, (void **)&orig_pac_unregister) != 0) {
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

    /* Load per-world True Ironman table & register Load screen badge */
    load_worlds_json();
    {
        DSLLoadRow row = { ti_loadrow_text, NULL, NULL };
        dsl_loadrow_add(H, ME, &row);
    }

    /* Loader events & live local setting reload */
    dsl_on_event(H, ME, DSL_EV_FRAME,        DSL_EVF_TITLE, NULL,      on_frame_title, NULL);
    dsl_on_event(H, ME, DSL_EV_FRAME,        DSL_EVF_WORLD, NULL,      on_frame_world, NULL);
    dsl_on_event(H, ME, DSL_EV_WORLD_LOADED, 0,             NULL,      on_world_event, NULL);
    dsl_on_event(H, ME, DSL_EV_WORLD_CLOSED, 0,             NULL,      on_world_event, NULL);
    dsl_on_event(H, ME, DSL_EV_SCENE,        0,             NULL,      on_world_event, NULL);
    dsl_on_event(H, ME, DSL_EV_VIEW_HIDDEN,  0,             K.cc_view, on_view_hidden, NULL);
    dsl_on_setting_change(H, ME, on_setting_change, NULL);

    H->log(ME, "ready v0.3.0 (scope=%s strict=%d death=%d combat_end=%d timer=%ds save_argc=%d worlds=%d)",
           (g_mode_scope == MODE_IRONMAN_ONLY) ? "ironman_only" : "separate_toggle",
           g_strict_ironman, g_save_on_death, g_save_on_combat_end,
           g_dungeon_autosave_sec, M.sl_save_argc, g_worlds_n);
    return 0;
}
