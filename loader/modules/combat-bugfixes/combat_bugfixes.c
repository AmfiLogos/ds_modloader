// Combat bug fixes (mod id combat-bugfixes):
// Gameplay bug-fix mod ("category": "fix", "scope": "gameplay", "sim": true) addressing three
// recurring combat bugs across game builds 25846389, 27316807, and 27498443 (Mac arm64 + Win x64):
//
// 1. Missed attacks triggering effects (setting: fix_miss_procs):
//    - Layer A (TickEvent.CallOnAfterProcess): skips PassiveAction OnDamage_AfterProcess handlers
//      when DamageExecutionLog.ResultType == Miss (3), preserving intentional on-miss passives
//      (Jester Inscription, Self-Repair, Guild Guard) and any non-PassiveAction listeners.
//    - Layer B (TickEvent.CallOnCalcStatus / CallOnBeforeProcess): defers Chain Knight Sentinel Soul
//      and Bulk Shot until CallOnAfterProcess so they only fire when ResultType != Miss, and rolls
//      back Giant Stone Golem Soul's stack gain on Miss while keeping its CalcStatus damage reduction.
//    - Layer C (AffecterSimulator.Simulate / MoveSimulator.Simulate / TickEvent.CallOnAfterProcess):
//      suppresses follow-up AddAffecter / RemoveAffecter (and their OnAffecter_AfterProcess passive
//      listeners) and ForceMove knockback executions on targets that only missed Damage executions
//      in the same Execution (leaving multi-hit landed skills, self-buffs, and normal movement untouched).
//
// 2. Pulsating Rock / summoned combat buildings skipped by skills (setting: fix_pulsating_rock):
//    - CombatUtility.GetTilesInDirection: lets Grasping Vines pass through living combatable
//      buildings on Ground tiles while still stopping cleanly at real walls, void, fog, or
//      non-combatable buildings.
//    - SKILL_WaterDive.<AttackRoutine>d__*.MoveNext: adds hostile living BuildingEntity targets to
//      the Bubbling explosion burst before Execution.Dispose.
//    - SKILL_BulkShot.Passive_BulkShot.<BulkShotRoutine>d__*.MoveNext: adds hostile living
//      BuildingEntity targets on the 4 Manhattan-1 cross tiles up to the Values[0] cap.
//    - AFFECTER_ShockWaveInscription.Passive_ShockWave.<ShockwaveRoutine>d__*.MoveNext: adds
//      hostile living BuildingEntity targets in the [-range..+range] square splash.
//
// 3. Stun interrupting enemy summon cast wind-ups (setting: fix_summon_stun):
//    - ExecutionSequence.CheckCondition: during the pre-spawn wind-up (SequenceType.InActivation,
//      iterator state == 1) of ONLY SKILL_RatSwarm, SKILL_SummonLadybug, and SKILL_ResurrectionGoblin,
//      evaluates ValidSelfCondition (Stun=800, Knockback=804, Unconscious=900, Silence=802, IsDead)
//      on every tick just like Predelay does for SKILL_CallGloth / SKILL_CallFemaleGloth, while
//      letting post-spawn cleanup (WaitForAppearFX removal / InCombat) finish cleanly once spawned.
//      SKILL_Split (Medium Slime) is intentionally left untouched.
//    - SKILL_ResurrectionGoblin.<SkillRoutine>d__*.MoveNext: moves the 2.0s channel delay BEFORE
//      Execution.Spawn (replacing the post-spawn 2.0s delay with Execution.DelayTick) and validates
//      the target corpse before spawning so stunning or killing the Shaman mid-channel leaves neither
//      a stray/duplicate goblin nor a broken corpse.
//
// 100% by-name IL2CPP lookups (zero hardcoded RVAs or platform offsets), deterministic simulation
// (zero UnityEngine.Random calls), always chains orig in every hook (T1h compliant).
#define DSL_PLUGIN_API 7
#include "dsl_sdk.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

DSL_PLUGIN();

static const DSLHost *H;
static DSLPlugin *ME;

typedef void *Obj;
typedef struct { uint64_t lo, hi; } Guid16;
typedef struct { int32_t x, y; } V2I;
typedef struct { uint8_t has_value; uint8_t _pad[3]; int32_t value; } NullableI32;

#define AT(o, off, T) (*(T *)((char *)(o) + (off)))
#define AHDR 0x20                 /* il2cpp array header: klass, monitor, bounds, max_length */

enum {
    EXEC_RES_NORMAL = 0,
    EXEC_RES_MISS   = 3,
    STAT_MAGIC_ATK  = 27,
    DMG_TYPE_PHYS   = 1,
    FACTION_ALLY    = 2,
    FACTION_ENEMY   = 3,
    BLD_TYPE_SUMMON = 18,
    SEQ_IN_ACTIVATION = 2,
    CHK_SUCCESSED   = 1,
    CHK_UNVALID_TGT = -997
};

/* ---- Settings (gameplay-scoped: loaded at init) ---- */
static int g_fix_miss_procs = 1;
static int g_fix_pulsating_rock = 1;
static int g_fix_summon_stun = 1;

/* ---- IL2CPP runtime exports ---- */
static struct {
    void *(*object_get_class)(Obj);
    Obj (*object_new)(void *);
    void *(*class_get_nested_types)(void *, void **);
    void *(*class_get_fields)(void *, void **);
    const char *(*field_get_name)(void *);
    size_t (*field_get_offset)(void *);
    const char *(*class_get_name)(void *);
    void *(*class_get_methods)(void *, void **);
    const char *(*method_get_name)(void *);
    uint32_t (*method_get_param_count)(void *);
    void *(*method_get_param)(void *, uint32_t);
    char *(*type_get_name)(void *);
    void (*il_free)(void *);
    uint8_t (*class_is_subclass_of)(void *, void *, uint8_t);
    void *(*object_get_virtual_method)(Obj, void *);
    void (*wbarrier)(Obj, void **, Obj);
    const uint16_t *(*string_chars)(Obj);
    int32_t (*string_length)(Obj);
    uintptr_t (*gch_new)(Obj, uint8_t);
    uintptr_t (*gch_weak)(Obj, uint8_t);
    Obj (*gch_target)(uintptr_t);
    void (*gch_free)(uintptr_t);
} I;

/* ---- Resolved classes ---- */
static struct {
    void *tick_event;
    void *on_dmg_action;
    void *delegate_cls;
    void *mcast_cls;
    void *execution;
    void *exec_ctx;
    void *exec_data;
    void *dmg_exec_data;
    void *dmg_exec_log;
    void *aff_exec_data;
    void *aff_exec_log;
    void *move_exec_data;
    void *move_exec_log;
    void *dispose_exec_data;
    void *data_value;
    void *aff_sim;
    void *move_sim;
    void *combat_util;
    void *inmap_iface;
    void *ientity_iface;
    void *grid_data;
    void *unit_entity;
    void *building_entity;
    void *building_tdata;
    void *entity_ext;
    void *passive_action;
    /* Specific passives / iterators */
    void *jester_passive;
    void *self_repair_passive;
    void *guild_guard_passive;
    void *chain_knight_passive;
    void *golem_soul_passive;
    void *bulk_shot_skill;
    void *bulk_shot_passive;
    void *bulk_shot_iter;
    void *water_dive_skill;
    void *water_dive_iter;
    void *shockwave_aff;
    void *shockwave_passive;
    void *shockwave_iter;
    /* Feature #3: summon stun-interrupt */
    void *exec_seq;
    void *exec_builder;
    void *conv_node_iter;
    void *valid_self_cond;
    void *rat_swarm_skill;
    void *rat_swarm_iter;
    void *summon_ladybug_skill;
    void *summon_ladybug_iter;
    void *res_goblin_skill;
    void *res_goblin_iter;
} K;

/* ---- Resolved field offsets (100% by name) ---- */
static struct {
    /* TickEvent */
    int32_t te_inmap, te_calc, te_before, te_after, te_aff_after;
    /* Delegate / MulticastDelegate */
    int32_t del_target, mcast_delegates;
    /* Execution / Context / Data / Logs */
    int32_t exec_guid, exec_ctx;
    int32_t ctx_publisher, ctx_user, ctx_target_ent, ctx_tgrid;
    int32_t seq_type, seq_root, seq_node_routine;
    int32_t conv_data_routine;
    int32_t rs_state, rs_inmap;
    int32_t sl_state, sl_inmap;
    int32_t rg_state, rg_current, rg_inmap, rg_context;
    int32_t ed_log;
    int32_t dmg_base, dmg_user, dmg_target;
    int32_t dmg_log_res;
    int32_t aff_base, aff_user, aff_target, aff_key;
    int32_t aff_log_res, aff_log_applies, aff_log_amount;
    int32_t move_base, move_user, move_target, move_force;
    int32_t move_log_res, move_log_applies;
    /* Entities / Grid / PassiveAction */
    int32_t unit_guid, bld_guid, bld_data, bdata_type;
    int32_t grid_pos, grid_flag;
    int32_t passive_owner, passive_values;
    int32_t golem_stack;
    /* SKILL_WaterDive.<AttackRoutine>d__* */
    int32_t wd_state, wd_current, wd_context, wd_inmap, wd_def_atk, wd_bubble_vals;
    /* SKILL_BulkShot + Passive_BulkShot + <BulkShotRoutine>d__* */
    int32_t bs_deleg_dmg;         /* optional: >= 0 on 27316807/27498443, -1 on 25846389 */
    int32_t bs_publisher;
    int32_t bs_state, bs_current, bs_this, bs_data, bs_pos, bs_inmap, bs_count;
    int32_t bs_iter_dmg;          /* optional: >= 0 on 27316807/27498443, -1 on 25846389 */
    /* AFFECTER_ShockWaveInscription.Passive_ShockWave.<ShockwaveRoutine>d__* */
    int32_t sw_state, sw_current, sw_this, sw_data, sw_inmap, sw_pos, sw_range, sw_damage;
} O;

/* ---- Resolved MethodInfo* & code pointers ---- */
static struct {
    void *del_combine_mi, *del_combine_fn;
    void *on_dmg_invoke_mi, *on_dmg_invoke_fn;
    void *exec_dmg_mi, *exec_dmg_fn;
    void *exec_delagate_mi, *exec_delagate_fn;
    void *ctx_convert_mi, *ctx_convert_fn;
    void *dv_fixed_mi, *dv_fixed_fn;
    void *dv_self_coef_mi, *dv_self_coef_fn;
    void *dv_add_mi, *dv_add_fn;
    void *snap_8dir_mi, *snap_8dir_fn;
    void *ent_is_hostile_mi, *ent_is_hostile_fn;
    void *bld_is_dead_mi, *bld_is_dead_fn;
    void *bld_faction_mi, *bld_faction_fn;
    void *vsc_ctor_mi, *vsc_ctor_fn;
    void *vsc_check_mi, *vsc_check_fn;
    void *exec_delay_mi, *exec_delay_fn;
    void *exec_delay_tick_mi, *exec_delay_tick_fn;
    /* Interface MethodInfo* (dispatched via il2cpp_object_get_virtual_method) */
    void *inmap_is_blocked_mi;
    void *inmap_get_grid_mi;
    void *inmap_get_all_pos_mi;
    void *inmap_get_terrain_mi;   /* optional: present on 27498443, NULL on 25846389 */
    void *inmap_is_valid_mi;
    void *ientity_get_guid_mi;
} M;

/* ---- Hook trampolines ---- */
typedef void (*fn_tick_exec_t)(Obj self, Obj data, void *mi);
typedef Obj (*fn_simulate_t)(Obj self, Obj data, float last_prog, float cur_prog, Obj *out_applies, void *mi);
typedef Obj (*fn_get_tiles_dir_t)(Obj inMapData, V2I start_pos, V2I dir_pos, int32_t range, void *mi);
typedef uint8_t (*fn_move_next_t)(Obj self, void *mi);
typedef int32_t (*fn_seq_check_cond_t)(Obj self, Obj cond_func, void *mi);

static fn_tick_exec_t orig_calc_status;
static fn_tick_exec_t orig_before_process;
static fn_tick_exec_t orig_after_process;
static fn_simulate_t orig_aff_sim;
static fn_simulate_t orig_move_sim;
static fn_get_tiles_dir_t orig_get_tiles_dir;
static fn_move_next_t orig_waterdive_next;
static fn_move_next_t orig_bulkshot_next;
static fn_move_next_t orig_shockwave_next;
static fn_seq_check_cond_t orig_seq_check_condition;
static fn_move_next_t orig_res_goblin_next;

/* ---- Function pointer types for direct IL2CPP calls ---- */
typedef Obj (*fn_del_combine_t)(Obj a, Obj b, void *mi);
typedef void (*fn_on_dmg_invoke_t)(Obj del, Obj inMapData, Obj data, void *mi);
typedef Obj (*fn_exec_dmg_t)(Obj target, Obj value, NullableI32 dmg_type, NullableI32 atk_type, int32_t prop, void *mi);
typedef Obj (*fn_exec_delagate_t)(Guid16 delegator, int32_t idx, Obj ctx, void *mi);
typedef Obj (*fn_ctx_convert_t)(Obj pub, Obj user, Obj target, Obj use_item, Obj delegator, int32_t del_idx, void *mi);
typedef Obj (*fn_dv_fixed_t)(float v, void *mi);
typedef Obj (*fn_dv_self_coef_t)(float coef, int32_t stat_type, void *mi);
typedef void (*fn_dv_add_t)(Obj self, Obj other, void *mi);
typedef V2I (*fn_snap_8dir_t)(V2I delta, void *mi);
typedef uint8_t (*fn_is_hostile_t)(Obj a, Obj b, void *mi);
typedef uint8_t (*fn_bld_is_dead_t)(Obj bld, void *mi);
typedef int32_t (*fn_bld_faction_t)(Obj bld, void *mi);
typedef uint8_t (*fn_inmap_is_blocked_t)(Obj inmap, V2I pos, void *mi);
typedef Obj (*fn_inmap_get_grid_t)(Obj inmap, V2I pos, void *mi);
typedef Obj (*fn_inmap_get_all_pos_t)(Obj inmap, V2I pos, void *mi);
typedef int32_t (*fn_inmap_get_terrain_t)(Obj inmap, V2I pos, void *mi);
typedef uint8_t (*fn_inmap_is_valid_t)(Obj inmap, Guid16 guid, void *mi);
typedef Guid16 (*fn_ientity_get_guid_t)(Obj ent, void *mi);
typedef void (*fn_vsc_ctor_t)(Obj self, void *mi);
typedef int32_t (*fn_vsc_check_t)(Obj self, Obj inmap, Obj ctx, void *mi);
typedef Obj (*fn_exec_delay_t)(float delay, uint8_t apply_atk_spd, void *mi);
typedef Obj (*fn_exec_delay_tick_t)(void *mi);

/* ---- Diagnostic log caps (avoid log spam while proving every path works) ---- */
#define LOG_CAP 25
static struct {
    int after_miss, deferred_skip, deferred_run, golem_revert, golem_suppress;
    int aff_miss, aff_after_miss, move_miss;
    int vines_ext, wd_burst, bs_splash, sw_splash;
    int summon_stun_cancel, res_goblin_channel, res_goblin_no_corpse;
} g_log;

/* ---- Inline helpers ---- */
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

static int str_eq_ascii(Obj cs_str, const char *ascii) {
    if (!cs_str || !ascii) return 0;
    int32_t len = I.string_length(cs_str);
    size_t alen = strlen(ascii);
    if (len != (int32_t)alen) return 0;
    const uint16_t *chars = I.string_chars(cs_str);
    if (!chars) return 0;
    for (int32_t i = 0; i < len; i++) {
        if (chars[i] != (uint16_t)(unsigned char)ascii[i]) return 0;
    }
    return 1;
}

/* ---- Concrete List<T> layout cache (100% by-name, zero hardcoded offsets) ---- */
typedef struct {
    void *klass;
    int32_t o_items, o_size, o_ver;
} ListLayout;

#define MAX_LIST_CACHE 16
static ListLayout g_list_cache[MAX_LIST_CACHE];
static int g_list_cache_n = 0;

static const ListLayout *get_list_layout(Obj list) {
    void *cls = obj_class(list);
    if (!cls) return NULL;
    for (int i = 0; i < g_list_cache_n; i++) {
        if (g_list_cache[i].klass == cls) return &g_list_cache[i];
    }
    int32_t oi = H->field_offset(cls, "_items");
    int32_t os = H->field_offset(cls, "_size");
    int32_t ov = H->field_offset(cls, "_version");
    if (oi < 0 || os < 0 || ov < 0) return NULL;
    int slot = (g_list_cache_n < MAX_LIST_CACHE) ? g_list_cache_n++ : (MAX_LIST_CACHE - 1);
    g_list_cache[slot].klass = cls;
    g_list_cache[slot].o_items = oi;
    g_list_cache[slot].o_size = os;
    g_list_cache[slot].o_ver = ov;
    return &g_list_cache[slot];
}

static void list_clear_fast(Obj list) {
    const ListLayout *ll = get_list_layout(list);
    if (!ll) return;
    int32_t sz = AT(list, ll->o_size, int32_t);
    if (sz <= 0) return;
    Obj items = AT(list, ll->o_items, Obj);
    if (items) {
        int32_t cap = arr_len(items);
        int32_t n = sz < cap ? sz : cap;
        for (int32_t i = 0; i < n; i++) {
            wset(items, AHDR + i * (int32_t)sizeof(Obj), NULL);
        }
    }
    AT(list, ll->o_size, int32_t) = 0;
    AT(list, ll->o_ver, int32_t) += 1;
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
    return fn ? ((fn_ientity_get_guid_t)fn)(ent, vmi) : z;
}

static uint8_t inmap_is_blocked(Obj inmap, V2I pos) {
    void *vmi = NULL;
    void *fn = resolve_iface_fn(inmap, M.inmap_is_blocked_mi, &vmi);
    return fn ? ((fn_inmap_is_blocked_t)fn)(inmap, pos, vmi) : 1;
}

static Obj inmap_get_grid(Obj inmap, V2I pos) {
    void *vmi = NULL;
    void *fn = resolve_iface_fn(inmap, M.inmap_get_grid_mi, &vmi);
    return fn ? ((fn_inmap_get_grid_t)fn)(inmap, pos, vmi) : NULL;
}

static Obj inmap_get_all_pos(Obj inmap, V2I pos) {
    void *vmi = NULL;
    void *fn = resolve_iface_fn(inmap, M.inmap_get_all_pos_mi, &vmi);
    return fn ? ((fn_inmap_get_all_pos_t)fn)(inmap, pos, vmi) : NULL;
}

static int inmap_terrain_is_ground(Obj inmap, V2I pos) {
    if (!M.inmap_get_terrain_mi) return 1; /* build 25846389: fall back to GridData.Flag */
    void *vmi = NULL;
    void *fn = resolve_iface_fn(inmap, M.inmap_get_terrain_mi, &vmi);
    if (!fn) return 1;
    return ((fn_inmap_get_terrain_t)fn)(inmap, pos, vmi) == 0;
}

static uint8_t inmap_is_valid_entity(Obj inmap, Guid16 guid) {
    if (!inmap || !guid_nonzero(guid)) return 0;
    void *vmi = NULL;
    void *fn = resolve_iface_fn(inmap, M.inmap_is_valid_mi, &vmi);
    return fn ? ((fn_inmap_is_valid_t)fn)(inmap, guid, vmi) : 1;
}

/* ============================================================================
 * PART 1: MISSED-ATTACK PROC / EFFECT SUPPRESSION (fix_miss_procs)
 * ============================================================================ */

/* Per-DamageExecutionData deferred handler & Golem Soul stack rollback table.
   Populated in CallOnCalcStatus / CallOnBeforeProcess, consumed in CallOnAfterProcess. */
#define MAX_DEF_SLOTS 16
#define MAX_DEF_DELS  8
#define MAX_GOLEM_REC 4

typedef struct {
    Obj dmg_data;
    Obj deferred[MAX_DEF_DELS];
    int deferred_n;
    Obj golem_obj[MAX_GOLEM_REC];
    Guid16 golem_target[MAX_GOLEM_REC];
    int golem_n;
} DeferredSlot;

static DeferredSlot g_def[MAX_DEF_SLOTS];
static int g_def_next = 0;

static DeferredSlot *def_find(Obj dmg_data) {
    for (int i = 0; i < MAX_DEF_SLOTS; i++) {
        if (g_def[i].dmg_data == dmg_data) return &g_def[i];
    }
    return NULL;
}

static DeferredSlot *def_get_or_alloc(Obj dmg_data) {
    DeferredSlot *s = def_find(dmg_data);
    if (s) return s;
    for (int i = 0; i < MAX_DEF_SLOTS; i++) {
        if (!g_def[i].dmg_data) {
            memset(&g_def[i], 0, sizeof(g_def[i]));
            g_def[i].dmg_data = dmg_data;
            return &g_def[i];
        }
    }
    s = &g_def[g_def_next];
    g_def_next = (g_def_next + 1) % MAX_DEF_SLOTS;
    memset(s, 0, sizeof(*s));
    s->dmg_data = dmg_data;
    return s;
}

static void def_clear_for(Obj dmg_data) {
    DeferredSlot *s = def_find(dmg_data);
    if (s) memset(s, 0, sizeof(*s));
}

/* Pending Giant Stone Golem Soul stack affecter suppressions (queued when a missed hit
   caused AddStatusRoutine to publish AddAffecterRoutine for AFFECTER_StoneGolemSoulCount). */
#define MAX_GOLEM_SUP 16
typedef struct {
    Guid16 target;
    int count;
} GolemSupEntry;

static GolemSupEntry g_golem_sup[MAX_GOLEM_SUP];
static int g_golem_sup_next = 0;

static void golem_sup_add(Guid16 target) {
    if (!guid_nonzero(target)) return;
    for (int i = 0; i < MAX_GOLEM_SUP; i++) {
        if (g_golem_sup[i].count > 0 && guid_eq(g_golem_sup[i].target, target)) {
            g_golem_sup[i].count++;
            return;
        }
    }
    for (int i = 0; i < MAX_GOLEM_SUP; i++) {
        if (g_golem_sup[i].count <= 0) {
            g_golem_sup[i].target = target;
            g_golem_sup[i].count = 1;
            return;
        }
    }
    g_golem_sup[g_golem_sup_next].target = target;
    g_golem_sup[g_golem_sup_next].count = 1;
    g_golem_sup_next = (g_golem_sup_next + 1) % MAX_GOLEM_SUP;
}

static int golem_sup_consume(Guid16 target) {
    if (!guid_nonzero(target)) return 0;
    for (int i = 0; i < MAX_GOLEM_SUP; i++) {
        if (g_golem_sup[i].count > 0 && guid_eq(g_golem_sup[i].target, target)) {
            g_golem_sup[i].count--;
            if (g_golem_sup[i].count == 0) g_golem_sup[i].target = (Guid16){0, 0};
            return 1;
        }
    }
    return 0;
}

/* Ring buffer of (BaseExecution.Guid, Target.Guid) hit/miss outcomes for Layer C.
   Suppresses follow-up debuffs/knockbacks ONLY when at least one Damage missed AND no Damage
   landed on that (Execution, Target) pair (so multi-hit skills with a landed hit still apply). */
#define MISS_RING_CAP 128
typedef struct {
    Guid16 exec_guid;
    Guid16 target_guid;
    uint8_t active;
    uint8_t hit_seen;
    uint8_t miss_seen;
} MissEntry;

static MissEntry g_miss_ring[MISS_RING_CAP];
static int g_miss_ring_next = 0;

static void miss_ring_record_outcome(Guid16 exec_g, Guid16 target_g, int is_miss) {
    if (!guid_nonzero(exec_g) || !guid_nonzero(target_g)) return;
    for (int i = 0; i < MISS_RING_CAP; i++) {
        if (g_miss_ring[i].active &&
            guid_eq(g_miss_ring[i].exec_guid, exec_g) &&
            guid_eq(g_miss_ring[i].target_guid, target_g)) {
            if (is_miss) g_miss_ring[i].miss_seen = 1;
            else g_miss_ring[i].hit_seen = 1;
            return;
        }
    }
    MissEntry *e = &g_miss_ring[g_miss_ring_next];
    g_miss_ring_next = (g_miss_ring_next + 1) % MISS_RING_CAP;
    e->exec_guid = exec_g;
    e->target_guid = target_g;
    e->active = 1;
    e->hit_seen = is_miss ? 0 : 1;
    e->miss_seen = is_miss ? 1 : 0;
}

static int miss_ring_should_suppress(Guid16 exec_g, Guid16 target_g) {
    if (!guid_nonzero(exec_g) || !guid_nonzero(target_g)) return 0;
    for (int i = 0; i < MISS_RING_CAP; i++) {
        if (g_miss_ring[i].active &&
            guid_eq(g_miss_ring[i].exec_guid, exec_g) &&
            guid_eq(g_miss_ring[i].target_guid, target_g)) {
            return (g_miss_ring[i].miss_seen && !g_miss_ring[i].hit_seen);
        }
    }
    return 0;
}

/* Synchronous suppression handoff from AffecterSimulator.Simulate -> TickEvent.CallOnAfterProcess
   so suppressed AffecterExecutionData does not still fire OnAffecter_AfterProcess passives
   (e.g. AFFECTER_SmashInscription). */
#define SUP_AFF_CAP 8
static Obj g_sup_aff[SUP_AFF_CAP];
static int g_sup_aff_next = 0;

static void sup_aff_push(Obj aff_data) {
    if (!aff_data) return;
    for (int i = 0; i < SUP_AFF_CAP; i++) {
        if (g_sup_aff[i] == aff_data) return;
    }
    for (int i = 0; i < SUP_AFF_CAP; i++) {
        if (!g_sup_aff[i]) { g_sup_aff[i] = aff_data; return; }
    }
    g_sup_aff[g_sup_aff_next] = aff_data;
    g_sup_aff_next = (g_sup_aff_next + 1) % SUP_AFF_CAP;
}

static int sup_aff_consume(Obj aff_data) {
    if (!aff_data) return 0;
    for (int i = 0; i < SUP_AFF_CAP; i++) {
        if (g_sup_aff[i] == aff_data) {
            g_sup_aff[i] = NULL;
            return 1;
        }
    }
    return 0;
}

/* Delegate list helpers (zero allocation when nothing is filtered out) */
static int is_allowlisted_after_miss(Obj del) {
    Obj tgt = del ? AT(del, O.del_target, Obj) : NULL;
    if (!tgt) return 1; /* static / non-passive listener: always keep */
    void *tcls = obj_class(tgt);
    if (!tcls) return 1;
    if (tcls == K.jester_passive ||
        tcls == K.self_repair_passive ||
        tcls == K.guild_guard_passive) {
        return 1;
    }
    /* Keep any non-PassiveAction system/UI/log listener automatically */
    if (!I.class_is_subclass_of(tcls, K.passive_action, 0)) return 1;
    return 0;
}

static int pred_keep_non_passive(Obj del, void *ud) {
    (void)ud;
    Obj tgt = del ? AT(del, O.del_target, Obj) : NULL;
    if (!tgt) return 1;
    void *tcls = obj_class(tgt);
    if (!tcls) return 1;
    return !I.class_is_subclass_of(tcls, K.passive_action, 0);
}

/* Filter a MulticastDelegate keeping only entries where keep_fn returns 1.
   Returns 1 if *out_filtered differs from orig_del (caller must swap & restore), 0 if unchanged. */
typedef int (*del_pred_t)(Obj del, void *ud);

static int filter_delegate(Obj orig_del, del_pred_t keep_fn, void *ud, Obj *out_filtered, int *out_dropped) {
    *out_filtered = orig_del;
    if (out_dropped) *out_dropped = 0;
    if (!orig_del) return 0;

    Obj arr = AT(orig_del, O.mcast_delegates, Obj);
    if (!arr) {
        if (keep_fn(orig_del, ud)) return 0;
        *out_filtered = NULL;
        if (out_dropped) *out_dropped = 1;
        return 1;
    }

    int32_t n = arr_len(arr);
    if (n <= 0) return 0;
    uint8_t keep_buf[128];
    uint8_t *keep = (n <= (int32_t)sizeof(keep_buf)) ? keep_buf : (uint8_t *)malloc((size_t)n);
    if (!keep) return 0;

    int dropped = 0;
    for (int32_t i = 0; i < n; i++) {
        Obj elem = AT(arr, AHDR + i * (int32_t)sizeof(Obj), Obj);
        if (!elem) { keep[i] = 0; continue; }
        keep[i] = keep_fn(elem, ud) ? 1 : 0;
        if (!keep[i]) dropped++;
    }
    if (dropped == 0) {
        if (keep != keep_buf) free(keep);
        return 0;
    }
    if (out_dropped) *out_dropped = dropped;

    Obj built = NULL;
    fn_del_combine_t combine = (fn_del_combine_t)M.del_combine_fn;
    for (int32_t i = 0; i < n; i++) {
        if (!keep[i]) continue;
        Obj elem = AT(arr, AHDR + i * (int32_t)sizeof(Obj), Obj);
        built = built ? combine(built, elem, M.del_combine_mi) : elem;
    }
    if (keep != keep_buf) free(keep);
    *out_filtered = built;
    return 1;
}

typedef struct {
    Obj match_cls;
    Obj match_user;
    Obj dmg_data;
} DeferCtx;

static int pred_defer_on_user(Obj del, void *ud) {
    DeferCtx *c = (DeferCtx *)ud;
    Obj tgt = del ? AT(del, O.del_target, Obj) : NULL;
    if (!tgt || obj_class(tgt) != c->match_cls) return 1;
    Obj owner = AT(tgt, O.passive_owner, Obj);
    if (owner != c->match_user) return 1;
    DeferredSlot *s = def_get_or_alloc(c->dmg_data);
    if (s->deferred_n < MAX_DEF_DELS) s->deferred[s->deferred_n++] = del;
    return 0; /* drop from pre-roll phase, run in CallOnAfterProcess if hit */
}

static int pred_after_miss(Obj del, void *ud) {
    (void)ud;
    return is_allowlisted_after_miss(del);
}

/* Snapshot GiantStoneGolemSoul._stack before CallOnCalcStatus for matching target passives */
typedef struct {
    Obj passive;
    int32_t stack_before;
} GolemSnap;

static int collect_golem_snaps(Obj orig_del, Obj dmg_target, GolemSnap *out, int cap) {
    if (!orig_del || !dmg_target) return 0;
    int cnt = 0;
    Obj arr = AT(orig_del, O.mcast_delegates, Obj);
    if (!arr) {
        Obj tgt = AT(orig_del, O.del_target, Obj);
        if (tgt && obj_class(tgt) == K.golem_soul_passive && AT(tgt, O.passive_owner, Obj) == dmg_target) {
            out[cnt].passive = tgt;
            out[cnt].stack_before = AT(tgt, O.golem_stack, int32_t);
            cnt++;
        }
        return cnt;
    }
    int32_t n = arr_len(arr);
    for (int32_t i = 0; i < n && cnt < cap; i++) {
        Obj elem = AT(arr, AHDR + i * (int32_t)sizeof(Obj), Obj);
        Obj tgt = elem ? AT(elem, O.del_target, Obj) : NULL;
        if (tgt && obj_class(tgt) == K.golem_soul_passive && AT(tgt, O.passive_owner, Obj) == dmg_target) {
            out[cnt].passive = tgt;
            out[cnt].stack_before = AT(tgt, O.golem_stack, int32_t);
            cnt++;
        }
    }
    return cnt;
}

/* ---- Hook 1: Refactor.TickEvent.CallOnCalcStatus(IExecutionData) ---- */
static void h_call_calc_status(Obj self, Obj data, void *mi) {
    if (!g_fix_miss_procs || !self || !data || obj_class(data) != K.dmg_exec_data) {
        orig_calc_status(self, data, mi);
        return;
    }
    /* Fresh DamageExecutionData: clear any stale slot sharing the same address */
    def_clear_for(data);

    Obj orig_del = AT(self, O.te_calc, Obj);
    if (!orig_del) {
        orig_calc_status(self, data, mi);
        return;
    }

    Obj dmg_user = AT(data, O.dmg_user, Obj);
    Obj dmg_target = AT(data, O.dmg_target, Obj);

    GolemSnap gsnaps[MAX_GOLEM_REC];
    int gcnt = collect_golem_snaps(orig_del, dmg_target, gsnaps, MAX_GOLEM_REC);

    DeferCtx dctx = { K.chain_knight_passive, dmg_user, data };
    Obj filtered = orig_del;
    int swapped = filter_delegate(orig_del, pred_defer_on_user, &dctx, &filtered, NULL);

    if (swapped) wset(self, O.te_calc, filtered);
    orig_calc_status(self, data, mi);
    if (swapped) wset(self, O.te_calc, orig_del);

    /* If GiantStoneGolemSoul incremented _stack during CalcStatus, remember so AfterProcess
       can revert _stack and suppress AFFECTER_StoneGolemSoulCount if this hit misses. */
    for (int i = 0; i < gcnt; i++) {
        int32_t after = AT(gsnaps[i].passive, O.golem_stack, int32_t);
        if (after > gsnaps[i].stack_before) {
            DeferredSlot *s = def_get_or_alloc(data);
            if (s->golem_n < MAX_GOLEM_REC) {
                s->golem_obj[s->golem_n] = gsnaps[i].passive;
                s->golem_target[s->golem_n] = entity_guid(dmg_target);
                s->golem_n++;
            }
        }
    }
}

/* ---- Hook 2: Refactor.TickEvent.CallOnBeforeProcess(IExecutionData) ---- */
static void h_call_before_process(Obj self, Obj data, void *mi) {
    if (!g_fix_miss_procs || !self || !data || obj_class(data) != K.dmg_exec_data) {
        orig_before_process(self, data, mi);
        return;
    }
    Obj orig_del = AT(self, O.te_before, Obj);
    if (!orig_del) {
        orig_before_process(self, data, mi);
        return;
    }

    DeferCtx dctx = { K.bulk_shot_passive, AT(data, O.dmg_user, Obj), data };
    Obj filtered = orig_del;
    int swapped = filter_delegate(orig_del, pred_defer_on_user, &dctx, &filtered, NULL);

    if (swapped) wset(self, O.te_before, filtered);
    orig_before_process(self, data, mi);
    if (swapped) wset(self, O.te_before, orig_del);
}

/* ---- Hook 3: Refactor.TickEvent.CallOnAfterProcess(IExecutionData) ---- */
static void h_call_after_process(Obj self, Obj data, void *mi) {
    if (!g_fix_miss_procs || !self || !data) {
        orig_after_process(self, data, mi);
        return;
    }

    void *dcls = obj_class(data);

    /* Layer C follow-through: suppressed AffecterExecutionData must not fire
       PassiveAction OnAffecter_AfterProcess listeners (e.g. AFFECTER_SmashInscription). */
    if (dcls == K.aff_exec_data) {
        if (sup_aff_consume(data)) {
            Obj orig_del = AT(self, O.te_aff_after, Obj);
            Obj filtered = orig_del;
            int dropped = 0;
            int swapped = filter_delegate(orig_del, pred_keep_non_passive, NULL, &filtered, &dropped);
            if (swapped) {
                wset(self, O.te_aff_after, filtered);
                if (g_log.aff_after_miss < LOG_CAP) {
                    g_log.aff_after_miss++;
                    H->log(ME, "miss-aff-after: suppressed %d OnAffecter_AfterProcess passive(s) (#%d)",
                           dropped, g_log.aff_after_miss);
                }
            }
            orig_after_process(self, data, mi);
            if (swapped) wset(self, O.te_aff_after, orig_del);
            return;
        }
        orig_after_process(self, data, mi);
        return;
    }

    if (dcls != K.dmg_exec_data) {
        orig_after_process(self, data, mi);
        return;
    }

    Obj log = AT(data, O.ed_log, Obj);
    int32_t res = (log && obj_class(log) == K.dmg_exec_log)
                  ? AT(log, O.dmg_log_res, int32_t) : EXEC_RES_NORMAL;
    int is_miss = (res == EXEC_RES_MISS);

    /* Consume deferred slot before calling any handlers (re-entrancy safe) */
    DeferredSlot snap;
    int has_snap = 0;
    DeferredSlot *slot = def_find(data);
    if (slot) {
        snap = *slot;
        memset(slot, 0, sizeof(*slot));
        has_snap = 1;
    }

    /* Track (BaseExecution.Guid, Target.Guid) hit/miss outcomes for Layer C */
    Obj base_exec = AT(data, O.dmg_base, Obj);
    Obj dmg_user = AT(data, O.dmg_user, Obj);
    Obj dmg_target = AT(data, O.dmg_target, Obj);
    if (base_exec && dmg_target && dmg_target != dmg_user) {
        Guid16 eg = AT(base_exec, O.exec_guid, Guid16);
        Guid16 tg = entity_guid(dmg_target);
        miss_ring_record_outcome(eg, tg, is_miss);
    }

    if (is_miss) {
        /* Layer B rollback: Giant Stone Golem Soul _stack + queued affecter suppress */
        if (has_snap) {
            for (int i = 0; i < snap.golem_n; i++) {
                int32_t cur = AT(snap.golem_obj[i], O.golem_stack, int32_t);
                if (cur > 0) AT(snap.golem_obj[i], O.golem_stack, int32_t) = cur - 1;
                golem_sup_add(snap.golem_target[i]);
                if (g_log.golem_revert < LOG_CAP) {
                    g_log.golem_revert++;
                    H->log(ME, "miss-golem: reverted stack (%d->%d) and queued affecter suppress (#%d)",
                           cur, cur > 0 ? cur - 1 : 0, g_log.golem_revert);
                }
            }
            if (snap.deferred_n > 0 && g_log.deferred_skip < LOG_CAP) {
                g_log.deferred_skip++;
                H->log(ME, "miss-defer: skipped %d pre-roll proc(s) on Miss (#%d)",
                       snap.deferred_n, g_log.deferred_skip);
            }
        }

        /* Layer A: suppress non-allowlisted PassiveAction OnDamage_AfterProcess handlers */
        Obj orig_del = AT(self, O.te_after, Obj);
        Obj filtered = orig_del;
        int dropped = 0;
        int swapped = filter_delegate(orig_del, pred_after_miss, NULL, &filtered, &dropped);
        if (swapped) {
            wset(self, O.te_after, filtered);
            if (g_log.after_miss < LOG_CAP) {
                g_log.after_miss++;
                H->log(ME, "miss-after: suppressed %d OnDamage_AfterProcess passive(s) on Miss (#%d)",
                       dropped, g_log.after_miss);
            }
        }
        orig_after_process(self, data, mi);
        if (swapped) wset(self, O.te_after, orig_del);
        return;
    }

    /* Non-miss: run orig normally, then invoke deferred ChainKnight / BulkShot handlers */
    orig_after_process(self, data, mi);

    if (has_snap && snap.deferred_n > 0) {
        Obj inmap = AT(self, O.te_inmap, Obj);
        fn_on_dmg_invoke_t inv = (fn_on_dmg_invoke_t)M.on_dmg_invoke_fn;
        for (int i = 0; i < snap.deferred_n; i++) {
            inv(snap.deferred[i], inmap, data, M.on_dmg_invoke_mi);
        }
        if (g_log.deferred_run < LOG_CAP) {
            g_log.deferred_run++;
            H->log(ME, "hit-defer: ran %d deferred proc(s) on non-Miss result=%d (#%d)",
                   snap.deferred_n, res, g_log.deferred_run);
        }
    }
}

/* ---- Hook 4: Refactor.Combat.ExecutionProcess.AffecterSimulator.Simulate ---- */
static Obj h_aff_sim(Obj self, Obj data, float last_prog, float cur_prog, Obj *out_applies, void *mi) {
    Obj log = orig_aff_sim(self, data, last_prog, cur_prog, out_applies, mi);
    if (!g_fix_miss_procs || !data) return log;

    Obj target = AT(data, O.aff_target, Obj);
    if (!target) return log;

    /* Check C1: Giant Stone Golem Soul missed-hit stack affecter */
    Obj key = AT(data, O.aff_key, Obj);
    int32_t log_amt = (log && obj_class(log) == K.aff_exec_log) ? AT(log, O.aff_log_amount, int32_t) : 0;
    if (log_amt > 0 && str_eq_ascii(key, "AFFECTER_StoneGolemSoulCount")) {
        Guid16 tg = entity_guid(target);
        if (golem_sup_consume(tg)) {
            if (out_applies && *out_applies) list_clear_fast(*out_applies);
            if (log && obj_class(log) == K.aff_exec_log) {
                Obj la = AT(log, O.aff_log_applies, Obj);
                if (la && (!out_applies || la != *out_applies)) list_clear_fast(la);
                AT(log, O.aff_log_res, int32_t) = EXEC_RES_NORMAL; /* matches CreateSkippedLog */
                AT(log, O.aff_log_amount, int32_t) = 0;
            }
            sup_aff_push(data);
            if (g_log.golem_suppress < LOG_CAP) {
                g_log.golem_suppress++;
                H->log(ME, "miss-golem: suppressed AFFECTER_StoneGolemSoulCount (#%d)",
                       g_log.golem_suppress);
            }
            return log;
        }
    }

    /* Check C2: Active skill AddAffecter / RemoveAffecter following missed Damage in same Execution */
    Obj base_exec = AT(data, O.aff_base, Obj);
    Obj user = AT(data, O.aff_user, Obj);
    if (base_exec && target != user) {
        Guid16 eg = AT(base_exec, O.exec_guid, Guid16);
        Guid16 tg = entity_guid(target);
        if (miss_ring_should_suppress(eg, tg)) {
            if (out_applies && *out_applies) list_clear_fast(*out_applies);
            if (log && obj_class(log) == K.aff_exec_log) {
                Obj la = AT(log, O.aff_log_applies, Obj);
                if (la && (!out_applies || la != *out_applies)) list_clear_fast(la);
                AT(log, O.aff_log_res, int32_t) = EXEC_RES_NORMAL; /* matches CreateSkippedLog */
                AT(log, O.aff_log_amount, int32_t) = 0;
            }
            sup_aff_push(data);
            if (g_log.aff_miss < LOG_CAP) {
                g_log.aff_miss++;
                H->log(ME, "miss-skill-aff: suppressed follow-up affecter on missed target (#%d)",
                       g_log.aff_miss);
            }
        }
    }
    return log;
}

/* ---- Hook 5: Refactor.Combat.ExecutionProcess.MoveSimulator.Simulate ---- */
static Obj h_move_sim(Obj self, Obj data, float last_prog, float cur_prog, Obj *out_applies, void *mi) {
    Obj log = orig_move_sim(self, data, last_prog, cur_prog, out_applies, mi);
    if (!g_fix_miss_procs || !data) return log;

    uint8_t force_move = AT(data, O.move_force, uint8_t);
    if (!force_move) return log;

    Obj base_exec = AT(data, O.move_base, Obj);
    Obj user = AT(data, O.move_user, Obj);
    Obj target = AT(data, O.move_target, Obj);
    if (!base_exec || !target || target == user) return log;

    Guid16 eg = AT(base_exec, O.exec_guid, Guid16);
    Guid16 tg = entity_guid(target);
    if (miss_ring_should_suppress(eg, tg)) {
        if (out_applies && *out_applies) list_clear_fast(*out_applies);
        if (log && obj_class(log) == K.move_exec_log) {
            Obj la = AT(log, O.move_log_applies, Obj);
            if (la && (!out_applies || la != *out_applies)) list_clear_fast(la);
            AT(log, O.move_log_res, int32_t) = EXEC_RES_NORMAL;
        }
        if (g_log.move_miss < LOG_CAP) {
            g_log.move_miss++;
            H->log(ME, "miss-skill-kb: suppressed forced knockback on missed target (#%d)",
                   g_log.move_miss);
        }
    }
    return log;
}

/* ============================================================================
 * PART 2: PULSATING ROCK / SUMMONED COMBAT BUILDING FIXES (fix_pulsating_rock)
 * ============================================================================ */

static int is_living_combatable_building(Obj bld) {
    if (!bld || obj_class(bld) != K.building_entity) return 0;
    if (((fn_bld_is_dead_t)M.bld_is_dead_fn)(bld, M.bld_is_dead_mi)) return 0;
    Obj bdata = AT(bld, O.bld_data, Obj);
    int32_t btype = bdata ? AT(bdata, O.bdata_type, int32_t) : 0;
    int32_t fac = ((fn_bld_faction_t)M.bld_faction_fn)(bld, M.bld_faction_mi);
    return (btype == BLD_TYPE_SUMMON || fac == FACTION_ENEMY);
}

/* True ONLY when tile `pos` is on Ground terrain, has GridFlag == Blocked (1) with no wall/void/fog
   bits, contains at least one living combatable BuildingEntity, and contains no non-combatable
   living BuildingEntity. */
static int tile_blocked_only_by_combatable_building(Obj inmap, V2I pos) {
    if (!inmap_terrain_is_ground(inmap, pos)) return 0;
    Obj gd = inmap_get_grid(inmap, pos);
    if (!gd) return 0;
    int32_t flag = AT(gd, O.grid_flag, int32_t);
    if (flag != 1) return 0; /* real wall/void/fog has (flag & ~1) != 0; non-grid block has 0 */

    Obj ents = inmap_get_all_pos(inmap, pos);
    if (!ents) return 0;
    const ListLayout *ll = get_list_layout(ents);
    if (!ll) return 0;
    int32_t sz = AT(ents, ll->o_size, int32_t);
    Obj items = AT(ents, ll->o_items, Obj);
    if (!items || sz <= 0) return 0;
    int32_t cap = arr_len(items);
    if (sz > cap) sz = cap;

    int found_combatable = 0;
    for (int32_t i = 0; i < sz; i++) {
        Obj e = AT(items, AHDR + i * (int32_t)sizeof(Obj), Obj);
        if (!e || obj_class(e) != K.building_entity) continue;
        if (((fn_bld_is_dead_t)M.bld_is_dead_fn)(e, M.bld_is_dead_mi)) continue;
        if (is_living_combatable_building(e)) {
            found_combatable = 1;
        } else {
            return 0; /* non-combatable blocking building (chest, door, pillar, etc.) */
        }
    }
    return found_combatable;
}

/* ---- Hook 6: Refactor.Combat.CombatUtility.GetTilesInDirection ---- */
static Obj h_get_tiles_dir(Obj inMapData, V2I start_pos, V2I dir_pos, int32_t range, void *mi) {
    Obj list = orig_get_tiles_dir(inMapData, start_pos, dir_pos, range, mi);
    if (!g_fix_pulsating_rock || !list || !inMapData || range <= 0) return list;

    const ListLayout *ll = get_list_layout(list);
    if (!ll) return list;
    int32_t sz = AT(list, ll->o_size, int32_t);
    if (sz <= 0 || sz >= range + 1) return list; /* already reached full range or zero dir */

    Obj items = AT(list, ll->o_items, Obj);
    if (!items) return list;
    int32_t cap = arr_len(items);
    if (cap < range + 1) return list; /* orig constructs List<Vector2Int>(range + 1) */

    V2I delta = { dir_pos.x - start_pos.x, dir_pos.y - start_pos.y };
    V2I step = ((fn_snap_8dir_t)M.snap_8dir_fn)(delta, M.snap_8dir_mi);
    if (step.x == 0 && step.y == 0) return list;

    /* Sanity check: last tile added by orig matches start_pos + (sz - 1) * step */
    V2I last = AT(items, AHDR + (sz - 1) * (int32_t)sizeof(V2I), V2I);
    if (last.x != start_pos.x + step.x * (sz - 1) ||
        last.y != start_pos.y + step.y * (sz - 1)) {
        return list;
    }

    int added = 0;
    for (int32_t k = sz; k <= range && sz < cap; k++) {
        V2I cur = { start_pos.x + step.x * k, start_pos.y + step.y * k };
        if (inmap_is_blocked(inMapData, cur)) {
            if (!tile_blocked_only_by_combatable_building(inMapData, cur)) break;
        }
        AT(items, AHDR + sz * (int32_t)sizeof(V2I), V2I) = cur;
        sz++;
        AT(list, ll->o_size, int32_t) = sz;
        AT(list, ll->o_ver, int32_t) += 1;
        added++;
    }
    if (added > 0 && g_log.vines_ext < LOG_CAP) {
        g_log.vines_ext++;
        H->log(ME, "pulsating-rock: GetTilesInDirection extended +%d tile(s) past combatable building (#%d)",
               added, g_log.vines_ext);
    }
    return list;
}

/* Helper: collect distinct living hostile BuildingEntity targets on a single tile */
static int collect_hostile_buildings_at(Obj inmap, V2I pos, Obj user, Obj skip_target,
                                        int check_not_ally, Obj *out, int count, int cap) {
    if (count >= cap) return count;
    Obj ents = inmap_get_all_pos(inmap, pos);
    if (!ents) return count;
    const ListLayout *ll = get_list_layout(ents);
    if (!ll) return count;
    int32_t sz = AT(ents, ll->o_size, int32_t);
    Obj items = AT(ents, ll->o_items, Obj);
    if (!items || sz <= 0) return count;
    int32_t icap = arr_len(items);
    if (sz > icap) sz = icap;

    fn_is_hostile_t is_hostile = (fn_is_hostile_t)M.ent_is_hostile_fn;
    fn_bld_is_dead_t is_dead = (fn_bld_is_dead_t)M.bld_is_dead_fn;
    fn_bld_faction_t get_fac = (fn_bld_faction_t)M.bld_faction_fn;

    for (int32_t i = 0; i < sz && count < cap; i++) {
        Obj e = AT(items, AHDR + i * (int32_t)sizeof(Obj), Obj);
        if (!e || e == skip_target || obj_class(e) != K.building_entity) continue;
        if (is_dead(e, M.bld_is_dead_mi)) continue;
        if (!is_hostile(e, user, M.ent_is_hostile_mi)) continue;
        if (check_not_ally && get_fac(e, M.bld_faction_mi) == FACTION_ALLY) continue;
        int dup = 0;
        for (int j = 0; j < count; j++) {
            if (out[j] == e) { dup = 1; break; }
        }
        if (!dup) out[count++] = e;
    }
    return count;
}

/* ---- Side-tables for the 3 iterator MoveNext hooks (weak GC handles, zero raw pointers) ---- */
#define MAX_ITER_SLOTS 16
#define MAX_BLD_TARGETS 16

typedef struct {
    uintptr_t iter_h;             /* weak handle to iterator */
    uintptr_t saved_dispose_h;    /* strong handle to paused DisposeExecutionData */
    int32_t saved_state;
    uintptr_t target_h[MAX_BLD_TARGETS]; /* weak handles to BuildingEntity targets */
    int count;
    int idx;
} WDSlot;

typedef struct {
    uintptr_t iter_h;             /* weak handle to iterator */
    uintptr_t target_h[MAX_BLD_TARGETS]; /* weak handles to BuildingEntity targets */
    int count;
    int idx;
} ExtraSlot;

static WDSlot g_wd_slots[MAX_ITER_SLOTS];
static ExtraSlot g_bs_slots[MAX_ITER_SLOTS];
static ExtraSlot g_sw_slots[MAX_ITER_SLOTS];

static void wd_slot_free(WDSlot *s) {
    if (!s) return;
    if (s->iter_h) I.gch_free(s->iter_h);
    if (s->saved_dispose_h) I.gch_free(s->saved_dispose_h);
    for (int i = 0; i < MAX_BLD_TARGETS; i++) {
        if (s->target_h[i]) I.gch_free(s->target_h[i]);
    }
    memset(s, 0, sizeof(*s));
}

static void extra_slot_free(ExtraSlot *s) {
    if (!s) return;
    if (s->iter_h) I.gch_free(s->iter_h);
    for (int i = 0; i < MAX_BLD_TARGETS; i++) {
        if (s->target_h[i]) I.gch_free(s->target_h[i]);
    }
    memset(s, 0, sizeof(*s));
}

static WDSlot *wd_slot_find_and_sweep(Obj self) {
    WDSlot *found = NULL;
    for (int i = 0; i < MAX_ITER_SLOTS; i++) {
        if (!g_wd_slots[i].iter_h) continue;
        Obj o = I.gch_target(g_wd_slots[i].iter_h);
        if (!o) { wd_slot_free(&g_wd_slots[i]); continue; }
        if (o == self) found = &g_wd_slots[i];
    }
    return found;
}

static ExtraSlot *extra_slot_find_and_sweep(ExtraSlot *arr, Obj self) {
    ExtraSlot *found = NULL;
    for (int i = 0; i < MAX_ITER_SLOTS; i++) {
        if (!arr[i].iter_h) continue;
        Obj o = I.gch_target(arr[i].iter_h);
        if (!o) { extra_slot_free(&arr[i]); continue; }
        if (o == self) found = &arr[i];
    }
    return found;
}

#define DONE_RING_CAP 16
static uintptr_t g_bs_done[DONE_RING_CAP];
static int g_bs_done_next = 0;
static uintptr_t g_sw_done[DONE_RING_CAP];
static int g_sw_done_next = 0;

static int done_ring_has(uintptr_t *ring, Obj iter) {
    for (int i = 0; i < DONE_RING_CAP; i++) {
        if (!ring[i]) continue;
        Obj o = I.gch_target(ring[i]);
        if (!o) { I.gch_free(ring[i]); ring[i] = 0; continue; }
        if (o == iter) return 1;
    }
    return 0;
}

static void done_ring_add(uintptr_t *ring, int *next, Obj iter) {
    if (ring[*next]) I.gch_free(ring[*next]);
    ring[*next] = I.gch_weak(iter, 0);
    *next = (*next + 1) % DONE_RING_CAP;
}

static void done_ring_remove(uintptr_t *ring, Obj iter) {
    for (int i = 0; i < DONE_RING_CAP; i++) {
        if (!ring[i]) continue;
        Obj o = I.gch_target(ring[i]);
        if (!o || o == iter) { I.gch_free(ring[i]); ring[i] = 0; }
    }
}

static void done_ring_clear(uintptr_t *ring, int *next) {
    for (int i = 0; i < DONE_RING_CAP; i++) {
        if (ring[i]) { I.gch_free(ring[i]); ring[i] = 0; }
    }
    *next = 0;
}

static Obj make_waterdive_burst_damage(Obj iter, Obj target) {
    Obj vals = AT(iter, O.wd_bubble_vals, Obj);
    float def_atk = AT(iter, O.wd_def_atk, float);
    float coef = AT(vals, AHDR, float) * 0.005f;
    Obj dv = ((fn_dv_self_coef_t)M.dv_self_coef_fn)(coef, STAT_MAGIC_ATK, M.dv_self_coef_mi);
    Obj fv = ((fn_dv_fixed_t)M.dv_fixed_fn)(def_atk, M.dv_fixed_mi);
    if (dv && fv) ((fn_dv_add_t)M.dv_add_fn)(dv, fv, M.dv_add_mi);
    NullableI32 none = { 0, { 0, 0, 0 }, 0 };
    return ((fn_exec_dmg_t)M.exec_dmg_fn)(target, dv, none, none, 0, M.exec_dmg_mi);
}

/* ---- Hook 7: SKILL_WaterDive.<AttackRoutine>d__*.MoveNext ---- */
static uint8_t h_waterdive_next(Obj self, void *mi) {
    WDSlot *slot = wd_slot_find_and_sweep(self);
    /* If iterator restarted/reused at state 0, evict any stale paused slot before running orig */
    if (slot && AT(self, O.wd_state, int32_t) == 0) {
        wd_slot_free(slot);
        slot = NULL;
    }

    uint8_t ret = orig_waterdive_next(self, mi);

    if (!g_fix_pulsating_rock) {
        if (slot) wd_slot_free(slot);
        return ret;
    }

    if (slot) {
        /* orig ran with state == -1 and returned 0 (T1h compliant) */
        fn_bld_is_dead_t is_dead = (fn_bld_is_dead_t)M.bld_is_dead_fn;
        while (slot->idx < slot->count) {
            uintptr_t th = slot->target_h[slot->idx];
            slot->target_h[slot->idx] = 0;
            slot->idx++;
            Obj tgt = th ? I.gch_target(th) : NULL;
            if (th) I.gch_free(th);
            if (tgt && obj_class(tgt) == K.building_entity && !is_dead(tgt, M.bld_is_dead_mi)) {
                Obj dmg = make_waterdive_burst_damage(self, tgt);
                wset(self, O.wd_current, dmg);
                return 1;
            }
        }
        /* All hostile buildings damaged: yield original Execution.Dispose and restore state */
        Obj saved = slot->saved_dispose_h ? I.gch_target(slot->saved_dispose_h) : NULL;
        int32_t sstate = slot->saved_state;
        wd_slot_free(slot);
        wset(self, O.wd_current, saved);
        AT(self, O.wd_state, int32_t) = sstate;
        return 1;
    }

    if (!ret) return 0;

    Obj cur = AT(self, O.wd_current, Obj);
    if (!cur || obj_class(cur) != K.dispose_exec_data) return 1;

    Obj ctx = AT(self, O.wd_context, Obj);
    Obj inmap = AT(self, O.wd_inmap, Obj);
    Obj vals = AT(self, O.wd_bubble_vals, Obj);
    if (!ctx || !inmap || !vals || arr_len(vals) < 1) return 1;

    Obj user = AT(ctx, O.ctx_user, Obj);
    Obj tgrid = AT(ctx, O.ctx_tgrid, Obj);
    if (!user || !tgrid) return 1;

    V2I center = AT(tgrid, O.grid_pos, V2I);
    Obj blds[MAX_BLD_TARGETS];
    int nb = 0;
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            V2I p = { center.x + dx, center.y + dy };
            nb = collect_hostile_buildings_at(inmap, p, user, NULL, 1, blds, nb, MAX_BLD_TARGETS);
        }
    }
    if (nb == 0) return 1;

    WDSlot *ns = NULL;
    for (int i = 0; i < MAX_ITER_SLOTS; i++) {
        if (!g_wd_slots[i].iter_h) { ns = &g_wd_slots[i]; break; }
    }
    if (!ns) return 1;

    ns->iter_h = I.gch_weak(self, 0);
    ns->saved_dispose_h = I.gch_new(cur, 0);
    ns->saved_state = AT(self, O.wd_state, int32_t);
    for (int i = 1; i < nb; i++) ns->target_h[i] = I.gch_weak(blds[i], 0);
    ns->count = nb;
    ns->idx = 1;

    /* Pause orig while we emit the building burst hits, then restore saved_state for Dispose */
    AT(self, O.wd_state, int32_t) = -1;
    Obj dmg0 = make_waterdive_burst_damage(self, blds[0]);
    wset(self, O.wd_current, dmg0);

    if (g_log.wd_burst < LOG_CAP) {
        g_log.wd_burst++;
        H->log(ME, "pulsating-rock: WaterDive burst hit %d hostile building(s) (#%d)",
               nb, g_log.wd_burst);
    }
    return 1;
}

static Obj make_bulkshot_delegate(Obj iter, Obj passive, Obj target) {
    Obj owner = AT(passive, O.passive_owner, Obj);
    Obj pub = AT(passive, O.bs_publisher, Obj);
    if (!owner || !pub) return NULL;
    if (O.bs_deleg_dmg >= 0 && O.bs_iter_dmg >= 0) {
        AT(pub, O.bs_deleg_dmg, float) = AT(iter, O.bs_iter_dmg, float);
    }
    Obj ctx = ((fn_ctx_convert_t)M.ctx_convert_fn)(pub, owner, target, NULL, NULL, -1, M.ctx_convert_mi);
    if (!ctx) return NULL;
    return ((fn_exec_delagate_t)M.exec_delagate_fn)(entity_guid(owner), 0, ctx, M.exec_delagate_mi);
}

/* ---- Hook 8: SKILL_BulkShot.Passive_BulkShot.<BulkShotRoutine>d__*.MoveNext ---- */
static uint8_t h_bulkshot_next(Obj self, void *mi) {
    ExtraSlot *slot = extra_slot_find_and_sweep(g_bs_slots, self);
    if (AT(self, O.bs_state, int32_t) == 0) {
        if (slot) { extra_slot_free(slot); slot = NULL; }
        done_ring_remove(g_bs_done, self);
    }

    uint8_t ret = orig_bulkshot_next(self, mi);

    if (!g_fix_pulsating_rock) {
        if (slot) extra_slot_free(slot);
        return ret;
    }

    if (slot) {
        fn_bld_is_dead_t is_dead = (fn_bld_is_dead_t)M.bld_is_dead_fn;
        while (slot->idx < slot->count) {
            uintptr_t th = slot->target_h[slot->idx];
            slot->target_h[slot->idx] = 0;
            slot->idx++;
            Obj tgt = th ? I.gch_target(th) : NULL;
            if (th) I.gch_free(th);
            if (!tgt || obj_class(tgt) != K.building_entity || is_dead(tgt, M.bld_is_dead_mi)) continue;
            Obj passive = AT(self, O.bs_this, Obj);
            Obj del = passive ? make_bulkshot_delegate(self, passive, tgt) : NULL;
            if (del) {
                wset(self, O.bs_current, del);
                AT(self, O.bs_count, int32_t) += 1;
                return 1;
            }
        }
        extra_slot_free(slot);
        return 0;
    }

    if (ret) return 1;
    if (done_ring_has(g_bs_done, self)) return 0;
    done_ring_add(g_bs_done, &g_bs_done_next, self);

    Obj passive = AT(self, O.bs_this, Obj);
    Obj dmg_data = AT(self, O.bs_data, Obj);
    Obj inmap = AT(self, O.bs_inmap, Obj);
    if (!passive || !dmg_data || !inmap) return 0;

    Obj values = AT(passive, O.passive_values, Obj);
    if (!values || arr_len(values) < 1) return 0;
    int32_t max_targets = (int32_t)(AT(values, AHDR, float) + 0.5f);
    int32_t cur_count = AT(self, O.bs_count, int32_t);
    int32_t rem = max_targets - cur_count;
    if (rem <= 0) return 0;
    if (rem > MAX_BLD_TARGETS) rem = MAX_BLD_TARGETS;

    Obj owner = AT(passive, O.passive_owner, Obj);
    Obj orig_target = AT(dmg_data, O.dmg_target, Obj);
    if (!owner) return 0;

    V2I pos = AT(self, O.bs_pos, V2I);
    static const int8_t DX[4] = { 1, -1, 0, 0 };
    static const int8_t DY[4] = { 0, 0, 1, -1 };
    Obj blds[MAX_BLD_TARGETS];
    int nb = 0;
    for (int d = 0; d < 4 && nb < rem; d++) {
        V2I p = { pos.x + DX[d], pos.y + DY[d] };
        nb = collect_hostile_buildings_at(inmap, p, owner, orig_target, 0, blds, nb, rem);
    }
    if (nb == 0) return 0;

    Obj del0 = make_bulkshot_delegate(self, passive, blds[0]);
    if (!del0) return 0;
    wset(self, O.bs_current, del0);
    AT(self, O.bs_count, int32_t) = cur_count + 1;

    if (nb > 1) {
        for (int i = 0; i < MAX_ITER_SLOTS; i++) {
            if (!g_bs_slots[i].iter_h) {
                g_bs_slots[i].iter_h = I.gch_weak(self, 0);
                for (int j = 1; j < nb; j++) g_bs_slots[i].target_h[j] = I.gch_weak(blds[j], 0);
                g_bs_slots[i].count = nb;
                g_bs_slots[i].idx = 1;
                break;
            }
        }
    }
    if (g_log.bs_splash < LOG_CAP) {
        g_log.bs_splash++;
        H->log(ME, "pulsating-rock: BulkShot splash hit %d hostile building(s) (#%d)",
               nb, g_log.bs_splash);
    }
    return 1;
}

static Obj make_shockwave_damage(Obj target, float dmg_val) {
    Obj dv = ((fn_dv_fixed_t)M.dv_fixed_fn)(dmg_val, M.dv_fixed_mi);
    NullableI32 phys = { 1, { 0, 0, 0 }, DMG_TYPE_PHYS };
    NullableI32 none = { 0, { 0, 0, 0 }, 0 };
    return ((fn_exec_dmg_t)M.exec_dmg_fn)(target, dv, phys, none, 0, M.exec_dmg_mi);
}

/* ---- Hook 9: AFFECTER_ShockWaveInscription.Passive_ShockWave.<ShockwaveRoutine>d__*.MoveNext ---- */
static uint8_t h_shockwave_next(Obj self, void *mi) {
    ExtraSlot *slot = extra_slot_find_and_sweep(g_sw_slots, self);
    if (AT(self, O.sw_state, int32_t) == 0) {
        if (slot) { extra_slot_free(slot); slot = NULL; }
        done_ring_remove(g_sw_done, self);
    }

    uint8_t ret = orig_shockwave_next(self, mi);

    if (!g_fix_pulsating_rock) {
        if (slot) extra_slot_free(slot);
        return ret;
    }

    if (slot) {
        fn_bld_is_dead_t is_dead = (fn_bld_is_dead_t)M.bld_is_dead_fn;
        while (slot->idx < slot->count) {
            uintptr_t th = slot->target_h[slot->idx];
            slot->target_h[slot->idx] = 0;
            slot->idx++;
            Obj tgt = th ? I.gch_target(th) : NULL;
            if (th) I.gch_free(th);
            if (!tgt || obj_class(tgt) != K.building_entity || is_dead(tgt, M.bld_is_dead_mi)) continue;
            float dmg_val = AT(self, O.sw_damage, float);
            Obj exec_dmg = make_shockwave_damage(tgt, dmg_val);
            if (exec_dmg) {
                wset(self, O.sw_current, exec_dmg);
                return 1;
            }
        }
        extra_slot_free(slot);
        return 0;
    }

    if (ret) return 1;
    if (done_ring_has(g_sw_done, self)) return 0;
    done_ring_add(g_sw_done, &g_sw_done_next, self);

    Obj passive = AT(self, O.sw_this, Obj);
    Obj dmg_data = AT(self, O.sw_data, Obj);
    Obj inmap = AT(self, O.sw_inmap, Obj);
    int32_t range = AT(self, O.sw_range, int32_t);
    float dmg_val = AT(self, O.sw_damage, float);
    if (!passive || !dmg_data || !inmap || range < 0 || range > 16 || dmg_val <= 0.0f) return 0;

    Obj owner = AT(passive, O.passive_owner, Obj);
    Obj orig_target = AT(dmg_data, O.dmg_target, Obj);
    if (!owner) return 0;

    V2I pos = AT(self, O.sw_pos, V2I);
    Obj blds[MAX_BLD_TARGETS];
    int nb = 0;
    for (int32_t dx = -range; dx <= range && nb < MAX_BLD_TARGETS; dx++) {
        for (int32_t dy = -range; dy <= range && nb < MAX_BLD_TARGETS; dy++) {
            V2I p = { pos.x + dx, pos.y + dy };
            nb = collect_hostile_buildings_at(inmap, p, owner, orig_target, 0, blds, nb, MAX_BLD_TARGETS);
        }
    }
    if (nb == 0) return 0;

    Obj dmg0 = make_shockwave_damage(blds[0], dmg_val);
    if (!dmg0) return 0;
    wset(self, O.sw_current, dmg0);

    if (nb > 1) {
        for (int i = 0; i < MAX_ITER_SLOTS; i++) {
            if (!g_sw_slots[i].iter_h) {
                g_sw_slots[i].iter_h = I.gch_weak(self, 0);
                for (int j = 1; j < nb; j++) g_sw_slots[i].target_h[j] = I.gch_weak(blds[j], 0);
                g_sw_slots[i].count = nb;
                g_sw_slots[i].idx = 1;
                break;
            }
        }
    }
    if (g_log.sw_splash < LOG_CAP) {
        g_log.sw_splash++;
        H->log(ME, "pulsating-rock: ShockWave splash hit %d hostile building(s) (#%d)",
               nb, g_log.sw_splash);
    }
    return 1;
}

/* ============================================================================
 * PART 3: STUN INTERRUPTING ENEMY SUMMON WIND-UPS (fix_summon_stun)
 * ============================================================================
 * Target scope (strictly by exact class match):
 *   - SKILL_RatSwarm           (Red Monster Rat / Abyss Red Monster Rat): 0.4s wind-up (state == 1)
 *   - SKILL_SummonLadybug      (Xenon):                                   0.4s wind-up (state == 1)
 *   - SKILL_ResurrectionGoblin (Goblin Chief Shaman / Abyss variant):     2.0s channel moved
 *                                                                         BEFORE Execution.Spawn
 *                                                                         (state == 1)
 * SKILL_Split (Medium Slime), SKILL_CallGloth, and SKILL_CallFemaleGloth are untouched. */

enum {
    RG_PHASE_NONE         = 0,
    RG_PHASE_NEED_CHANNEL = 1, /* State 0 yielded Execution.None(); next call injects Delay(2.0f) */
    RG_PHASE_CHANNELING   = 2, /* 2.0s channel running while state == 1 (interruptible by stun/death) */
    RG_PHASE_SPAWNED      = 3  /* State 1 spawned; next call replaces vanilla Delay(2.0f) with DelayTick */
};

#define MAX_RG_SLOTS 16
typedef struct {
    uintptr_t iter_h;
    int phase;
} ResGoblinSlot;

static ResGoblinSlot g_rg_slots[MAX_RG_SLOTS];
static uintptr_t g_vsc_handle = 0;

static void rg_slot_free(ResGoblinSlot *s) {
    if (!s) return;
    if (s->iter_h) { I.gch_free(s->iter_h); s->iter_h = 0; }
    s->phase = RG_PHASE_NONE;
}

static ResGoblinSlot *rg_slot_find_and_sweep(Obj iter) {
    ResGoblinSlot *found = NULL;
    for (int i = 0; i < MAX_RG_SLOTS; i++) {
        if (!g_rg_slots[i].iter_h) continue;
        Obj cur = I.gch_target(g_rg_slots[i].iter_h);
        if (!cur) {
            rg_slot_free(&g_rg_slots[i]);
            continue;
        }
        if (cur == iter) {
            found = &g_rg_slots[i];
        } else {
            int32_t st = AT(cur, O.rg_state, int32_t);
            if (st != 1 && st != 2) {
                rg_slot_free(&g_rg_slots[i]);
            }
        }
    }
    return found;
}

static ResGoblinSlot *rg_slot_alloc(Obj iter, int phase) {
    for (int i = 0; i < MAX_RG_SLOTS; i++) {
        if (!g_rg_slots[i].iter_h) {
            g_rg_slots[i].iter_h = I.gch_weak(iter, 0);
            g_rg_slots[i].phase = phase;
            return &g_rg_slots[i];
        }
    }
    /* All slots live: recycle slot 0 defensively */
    rg_slot_free(&g_rg_slots[0]);
    g_rg_slots[0].iter_h = I.gch_weak(iter, 0);
    g_rg_slots[0].phase = phase;
    return &g_rg_slots[0];
}

static Obj get_valid_self_cond(void) {
    if (g_vsc_handle) {
        Obj v = I.gch_target(g_vsc_handle);
        if (v) return v;
        I.gch_free(g_vsc_handle);
        g_vsc_handle = 0;
    }
    Obj v = I.object_new(K.valid_self_cond);
    if (!v) return NULL;
    ((fn_vsc_ctor_t)M.vsc_ctor_fn)(v, M.vsc_ctor_mi);
    g_vsc_handle = I.gch_new(v, 0);
    return v;
}

/* ---- Hook 10: ExecutionSequence.CheckCondition (non-inlined on both Mac & Win x64) ---- */
static int32_t h_seq_check_condition(Obj self, Obj cond_func, void *mi) {
    int32_t res = orig_seq_check_condition(self, cond_func, mi);
    if (!g_fix_summon_stun || res != CHK_SUCCESSED || !self) return res;

    if (AT(self, O.seq_type, int32_t) != SEQ_IN_ACTIVATION) return res;

    Obj root_exec = AT(self, O.seq_root, Obj);
    Obj ctx = root_exec ? AT(root_exec, O.exec_ctx, Obj) : NULL;
    Obj pub = ctx ? AT(ctx, O.ctx_publisher, Obj) : NULL;
    if (!pub) return res;

    void *pcls = obj_class(pub);
    const char *skill_label = NULL;
    void *want_iter = NULL;
    int32_t st_off = -1;
    int32_t map_off = -1;

    if (pcls == K.rat_swarm_skill) {
        skill_label = "SKILL_RatSwarm";
        want_iter = K.rat_swarm_iter;
        st_off = O.rs_state;
        map_off = O.rs_inmap;
    } else if (pcls == K.summon_ladybug_skill) {
        skill_label = "SKILL_SummonLadybug";
        want_iter = K.summon_ladybug_iter;
        st_off = O.sl_state;
        map_off = O.sl_inmap;
    } else if (pcls == K.res_goblin_skill) {
        skill_label = "SKILL_ResurrectionGoblin";
        want_iter = K.res_goblin_iter;
        st_off = O.rg_state;
        map_off = O.rg_inmap;
    } else {
        return res;
    }

    Obj node_routine = AT(self, O.seq_node_routine, Obj);
    if (!node_routine || obj_class(node_routine) != K.conv_node_iter) return res;

    Obj data_routine = AT(node_routine, O.conv_data_routine, Obj);
    if (!data_routine || obj_class(data_routine) != want_iter) return res;

    /* Strict pre-spawn gate: only interrupt while state == 1 (before Execution.Spawn runs).
       Once Spawn has started (state >= 2), let WaitForAppearFX removal & InCombat finish cleanly. */
    if (AT(data_routine, st_off, int32_t) != 1) return res;

    Obj inmap = AT(data_routine, map_off, Obj);
    Obj vsc = get_valid_self_cond();
    if (vsc) {
        int32_t chk = ((fn_vsc_check_t)M.vsc_check_fn)(vsc, inmap, ctx, M.vsc_check_mi);
        if (chk != CHK_SUCCESSED) {
            /* ExecutionSequence.<Iterate> clears _nodeStack on cancel and immediately advances
               _nodeRoutine.MoveNext() -> data_routine.MoveNext(). Terminate data_routine here
               so it returns false instead of skipping the Delay into Execution.Spawn. */
            AT(data_routine, st_off, int32_t) = -1;
            if (pcls == K.res_goblin_skill) {
                ResGoblinSlot *s = rg_slot_find_and_sweep(data_routine);
                if (s) rg_slot_free(s);
            }
            if (g_log.summon_stun_cancel < LOG_CAP) {
                g_log.summon_stun_cancel++;
                H->log(ME, "summon-stun: interrupted %s during wind-up (result=%d, #%d)",
                       skill_label, chk, g_log.summon_stun_cancel);
            }
            return chk;
        }
    }

    /* Extra guard for ResurrectionGoblin: abort channel immediately if target corpse was already
       disposed (e.g., resurrected by another Shaman during the 2.0s channel). */
    if (pcls == K.res_goblin_skill && inmap) {
        Obj tgt = AT(ctx, O.ctx_target_ent, Obj);
        if (!tgt || !inmap_is_valid_entity(inmap, entity_guid(tgt))) {
            AT(data_routine, st_off, int32_t) = -1;
            ResGoblinSlot *s = rg_slot_find_and_sweep(data_routine);
            if (s) rg_slot_free(s);
            if (g_log.res_goblin_no_corpse < LOG_CAP) {
                g_log.res_goblin_no_corpse++;
                H->log(ME, "summon-stun: ResurrectionGoblin cancelled mid-channel (corpse gone, #%d)",
                       g_log.res_goblin_no_corpse);
            }
            return CHK_UNVALID_TGT;
        }
    }

    return res;
}

/* ---- Hook 11: SKILL_ResurrectionGoblin.<SkillRoutine>d__*.MoveNext ---- */
static uint8_t h_res_goblin_next(Obj self, void *mi) {
    if (!self) return orig_res_goblin_next(self, mi);

    ResGoblinSlot *slot = rg_slot_find_and_sweep(self);
    int32_t st = AT(self, O.rg_state, int32_t);
    if (st == 0 && slot) {
        rg_slot_free(slot);
        slot = NULL;
    }

    if (!g_fix_summon_stun) {
        if (slot) rg_slot_free(slot);
        return orig_res_goblin_next(self, mi);
    }

    /* Call 2 (after State 0 yielded Execution.None()): inject the 2.0s channel BEFORE Spawn while
       keeping state == 1 so h_seq_check_condition interrupts it on any Stun/Death tick.
       T1h: park state == -1 around orig so orig always runs cleanly as a no-op. */
    if (st == 1 && slot && slot->phase == RG_PHASE_NEED_CHANNEL) {
        Obj delay_data = ((fn_exec_delay_t)M.exec_delay_fn)(2.0f, 0, M.exec_delay_mi);
        if (delay_data) {
            AT(self, O.rg_state, int32_t) = -1;
            (void)orig_res_goblin_next(self, mi);
            AT(self, O.rg_state, int32_t) = 1;
            wset(self, O.rg_current, delay_data);
            slot->phase = RG_PHASE_CHANNELING;
            if (g_log.res_goblin_channel < LOG_CAP) {
                g_log.res_goblin_channel++;
                H->log(ME, "summon-stun: ResurrectionGoblin channeling 2.0s before spawn (#%d)",
                       g_log.res_goblin_channel);
            }
            return 1;
        }
        /* Fallback if Delay allocation failed: let vanilla continue */
        rg_slot_free(slot);
        return orig_res_goblin_next(self, mi);
    }

    /* Call 3 (2.0s channel finished uninterrupted): verify target corpse is still valid, then run
       vanilla State 1 (Execution.Spawn). */
    if (st == 1 && slot && slot->phase == RG_PHASE_CHANNELING) {
        Obj inmap = AT(self, O.rg_inmap, Obj);
        Obj ctx = AT(self, O.rg_context, Obj);
        Obj tgt = ctx ? AT(ctx, O.ctx_target_ent, Obj) : NULL;
        if (inmap && (!tgt || !inmap_is_valid_entity(inmap, entity_guid(tgt)))) {
            rg_slot_free(slot);
            AT(self, O.rg_state, int32_t) = -1;
            if (g_log.res_goblin_no_corpse < LOG_CAP) {
                g_log.res_goblin_no_corpse++;
                H->log(ME, "summon-stun: ResurrectionGoblin skipped spawn (corpse gone, #%d)",
                       g_log.res_goblin_no_corpse);
            }
            return orig_res_goblin_next(self, mi);
        }
        slot->phase = RG_PHASE_SPAWNED;
        uint8_t ret = orig_res_goblin_next(self, mi);
        if (!ret) rg_slot_free(slot);
        return ret;
    }

    /* Call 4 (State 2, right after Spawn): let orig advance to state 3, then swap vanilla's
       post-spawn Delay(2.0f) for a single-tick DelayTick() so SpawnExecutionLog settles without
       sleeping a second 2.0s. */
    if (st == 2 && slot && slot->phase == RG_PHASE_SPAWNED) {
        uint8_t ret = orig_res_goblin_next(self, mi);
        rg_slot_free(slot);
        if (ret) {
            Obj tick_data = ((fn_exec_delay_tick_t)M.exec_delay_tick_fn)(M.exec_delay_tick_mi);
            if (tick_data) {
                wset(self, O.rg_current, tick_data);
            }
        }
        return ret;
    }

    /* Call 1 (State 0) & Calls 5+ (States 3..6): chain directly to orig. */
    uint8_t ret = orig_res_goblin_next(self, mi);
    if (st == 0 && ret && AT(self, O.rg_state, int32_t) == 1) {
        rg_slot_alloc(self, RG_PHASE_NEED_CHANNEL);
    } else if (!ret && slot) {
        rg_slot_free(slot);
    }
    return ret;
}

/* ============================================================================
 * LIFECYCLE / EVENTS / DYNAMIC IL2CPP DISCOVERY
 * ============================================================================ */

static void reset_world_state(void) {
    memset(g_def, 0, sizeof(g_def));
    g_def_next = 0;
    memset(g_golem_sup, 0, sizeof(g_golem_sup));
    g_golem_sup_next = 0;
    memset(g_miss_ring, 0, sizeof(g_miss_ring));
    g_miss_ring_next = 0;
    memset(g_sup_aff, 0, sizeof(g_sup_aff));
    g_sup_aff_next = 0;
    for (int i = 0; i < MAX_ITER_SLOTS; i++) {
        wd_slot_free(&g_wd_slots[i]);
        extra_slot_free(&g_bs_slots[i]);
        extra_slot_free(&g_sw_slots[i]);
    }
    for (int i = 0; i < MAX_RG_SLOTS; i++) {
        rg_slot_free(&g_rg_slots[i]);
    }
    done_ring_clear(g_bs_done, &g_bs_done_next);
    done_ring_clear(g_sw_done, &g_sw_done_next);
    memset(&g_log, 0, sizeof(g_log));
}

static void on_world_event(void *ud, const DSLEvent *ev) {
    (void)ud;
    if (!ev) return;
    if (ev->type == DSL_EV_WORLD_LOADED ||
        ev->type == DSL_EV_WORLD_CLOSED ||
        (ev->type == DSL_EV_SCENE && ev->scene != DSL_SCENE_WORLD)) {
        reset_world_state();
    }
}

static void *find_nested(void *outer, const char *name, int prefix_match) {
    if (!outer || !name) return NULL;
    size_t plen = strlen(name);
    void *iter = NULL;
    void *nt;
    while ((nt = I.class_get_nested_types(outer, &iter)) != NULL) {
        const char *nm = I.class_get_name(nt);
        if (!nm) continue;
        if (prefix_match ? (strncmp(nm, name, plen) == 0) : (strcmp(nm, name) == 0)) {
            return nt;
        }
    }
    return NULL;
}

static int32_t find_field_prefix(void *klass, const char *prefix) {
    if (!klass || !prefix) return -1;
    size_t plen = strlen(prefix);
    void *iter = NULL;
    void *fld;
    while ((fld = I.class_get_fields(klass, &iter)) != NULL) {
        const char *nm = I.field_get_name(fld);
        if (nm && strncmp(nm, prefix, plen) == 0) {
            return (int32_t)I.field_get_offset(fld);
        }
    }
    return -1;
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
    /* Runtime exports */
    NEED_FN(I.object_get_class,          "il2cpp_object_get_class");
    NEED_FN(I.object_new,                "il2cpp_object_new");
    NEED_FN(I.class_get_nested_types,    "il2cpp_class_get_nested_types");
    NEED_FN(I.class_get_fields,          "il2cpp_class_get_fields");
    NEED_FN(I.field_get_name,            "il2cpp_field_get_name");
    NEED_FN(I.field_get_offset,          "il2cpp_field_get_offset");
    NEED_FN(I.class_get_name,            "il2cpp_class_get_name");
    NEED_FN(I.class_get_methods,         "il2cpp_class_get_methods");
    NEED_FN(I.method_get_name,           "il2cpp_method_get_name");
    NEED_FN(I.method_get_param_count,    "il2cpp_method_get_param_count");
    NEED_FN(I.method_get_param,          "il2cpp_method_get_param");
    NEED_FN(I.type_get_name,             "il2cpp_type_get_name");
    I.il_free = H->il2cpp_fn("il2cpp_free");
    NEED_FN(I.class_is_subclass_of,      "il2cpp_class_is_subclass_of");
    NEED_FN(I.object_get_virtual_method, "il2cpp_object_get_virtual_method");
    NEED_FN(I.wbarrier,                  "il2cpp_gc_wbarrier_set_field");
    NEED_FN(I.string_chars,              "il2cpp_string_chars");
    NEED_FN(I.string_length,             "il2cpp_string_length");
    NEED_FN(I.gch_new,                   "il2cpp_gchandle_new");
    NEED_FN(I.gch_weak,                  "il2cpp_gchandle_new_weakref");
    NEED_FN(I.gch_target,                "il2cpp_gchandle_get_target");
    NEED_FN(I.gch_free,                  "il2cpp_gchandle_free");

    /* Top-level classes */
    NEED_CLS(K.tick_event,        "Refactor",                         "TickEvent");
    NEED_CLS(K.on_dmg_action,     "Refactor",                         "OnDamageExecutionAction");
    NEED_CLS(K.delegate_cls,      "System",                           "Delegate");
    NEED_CLS(K.mcast_cls,         "System",                           "MulticastDelegate");
    NEED_CLS(K.execution,         "Refactor.Combat",                  "Execution");
    NEED_CLS(K.exec_ctx,          "Refactor.Combat",                  "ExecutionContext");
    NEED_CLS(K.exec_data,         "Refactor.Combat",                  "ExecutionData");
    NEED_CLS(K.dmg_exec_data,     "Refactor.Combat",                  "DamageExecutionData");
    NEED_CLS(K.dmg_exec_log,      "Refactor.Combat",                  "DamageExecutionLog");
    NEED_CLS(K.aff_exec_data,     "Refactor.Combat",                  "AffecterExecutionData");
    NEED_CLS(K.aff_exec_log,      "Refactor.Combat",                  "AffecterExecutionLog");
    NEED_CLS(K.move_exec_data,    "Refactor.Combat",                  "MoveExecutionData");
    NEED_CLS(K.move_exec_log,     "Refactor.Combat",                  "MoveExecutionLog");
    NEED_CLS(K.dispose_exec_data, "Refactor.Combat",                  "DisposeExecutionData");
    NEED_CLS(K.data_value,        "Refactor",                         "DataValue");
    NEED_CLS(K.aff_sim,           "Refactor.Combat.ExecutionProcess", "AffecterSimulator");
    NEED_CLS(K.move_sim,          "Refactor.Combat.ExecutionProcess", "MoveSimulator");
    NEED_CLS(K.combat_util,       "Refactor.Combat",                  "CombatUtility");
    NEED_CLS(K.inmap_iface,       "Refactor",                         "IInMapDataSupplier");
    NEED_CLS(K.ientity_iface,     "Refactor",                         "IEntity");
    NEED_CLS(K.grid_data,         "Refactor.Runtime.Map",             "GridData");
    NEED_CLS(K.unit_entity,       "Refactor",                         "UnitEntity");
    NEED_CLS(K.building_entity,   "Refactor",                         "BuildingEntity");
    NEED_CLS(K.building_tdata,    "Util.Sheet",                       "BuildingTableData");
    NEED_CLS(K.entity_ext,        "Refactor",                         "EntityExtensions");
    NEED_CLS(K.passive_action,    "Refactor.Combat.AffecterRelated",  "PassiveAction");

    /* Outer classes for nested passives / iterators */
    void *c_jester = dsl_need_class(H, ME, "Refactor.Combat.AffecterRelated", "AFFECTER_JesterInscription");
    void *c_repair = dsl_need_class(H, ME, "Refactor.Combat.AffecterRelated", "AFFECTER_SelfRepair");
    void *c_gguard = dsl_need_class(H, ME, "Refactor.Combat.AffecterRelated", "AFFECTER_GuildGuard");
    void *c_ck     = dsl_need_class(H, ME, "Refactor.Combat.AffecterRelated", "AFFECTER_ChainKnightSentinelSoul");
    void *c_golem  = dsl_need_class(H, ME, "Refactor.Combat.AffecterRelated", "AFFECTER_GiantStoneGolemSoul");
    NEED_CLS(K.bulk_shot_skill,  "Refactor.Combat.SkillRelated",    "SKILL_BulkShot");
    NEED_CLS(K.water_dive_skill, "Refactor.Combat.SkillRelated",    "SKILL_WaterDive");
    NEED_CLS(K.shockwave_aff,    "Refactor.Combat.AffecterRelated", "AFFECTER_ShockWaveInscription");
    NEED_CLS(K.exec_seq,         "Refactor.Combat.ExecutionProcess","ExecutionSequence");
    NEED_CLS(K.exec_builder,     "Refactor.Combat",                 "ExecutionBuilder");
    NEED_CLS(K.valid_self_cond,  "Refactor.Combat",                 "ValidSelfCondition");
    NEED_CLS(K.rat_swarm_skill,      "Refactor.Combat.SkillRelated","SKILL_RatSwarm");
    NEED_CLS(K.summon_ladybug_skill, "Refactor.Combat.SkillRelated","SKILL_SummonLadybug");
    NEED_CLS(K.res_goblin_skill,     "Refactor.Combat.SkillRelated","SKILL_ResurrectionGoblin");
    if (!c_jester || !c_repair || !c_gguard || !c_ck || !c_golem) return -1;

    K.jester_passive       = find_nested(c_jester,         "Passive_JesterInscription",       0);
    K.self_repair_passive  = find_nested(c_repair,         "Passive_SelfRepair",              0);
    K.guild_guard_passive  = find_nested(c_gguard,         "Passive_QuickRecovery",           0); /* game class name under AFFECTER_GuildGuard */
    K.chain_knight_passive = find_nested(c_ck,             "Passive_ChainKnightSentinelSoul", 0);
    K.golem_soul_passive   = find_nested(c_golem,          "Passive_GiantStoneGolemSoul",     0);
    K.bulk_shot_passive    = find_nested(K.bulk_shot_skill, "Passive_BulkShot",               0);
    K.bulk_shot_iter       = find_nested(K.bulk_shot_passive, "<BulkShotRoutine>d__",         1);
    K.water_dive_iter      = find_nested(K.water_dive_skill,  "<AttackRoutine>d__",           1);
    K.shockwave_passive    = find_nested(K.shockwave_aff,     "Passive_ShockWave",            0);
    K.shockwave_iter       = find_nested(K.shockwave_passive, "<ShockwaveRoutine>d__",        1);
    K.conv_node_iter       = find_nested(K.exec_builder,          "<ConvertToNodeRoutine>d__",1);
    K.rat_swarm_iter       = find_nested(K.rat_swarm_skill,       "<SkillRoutine>d__",        1);
    K.summon_ladybug_iter  = find_nested(K.summon_ladybug_skill,  "<SkillRoutine>d__",        1);
    K.res_goblin_iter      = find_nested(K.res_goblin_skill,      "<SkillRoutine>d__",        1);

    if (!K.jester_passive || !K.self_repair_passive || !K.guild_guard_passive ||
        !K.chain_knight_passive || !K.golem_soul_passive ||
        !K.bulk_shot_passive || !K.bulk_shot_iter ||
        !K.water_dive_iter || !K.shockwave_passive || !K.shockwave_iter ||
        !K.conv_node_iter || !K.rat_swarm_iter || !K.summon_ladybug_iter || !K.res_goblin_iter) {
        H->log(ME, "missing nested passive/iterator class");
        return -1;
    }

    /* Field offsets (top-level via dsl_need_field) */
    NEED_FLD(O.te_inmap,         "Refactor",             "TickEvent",             "_inMapData");
    NEED_FLD(O.te_calc,          "Refactor",             "TickEvent",             "OnDamage_CalcStatus");
    NEED_FLD(O.te_before,        "Refactor",             "TickEvent",             "OnDamage_BeforeProcess");
    NEED_FLD(O.te_after,         "Refactor",             "TickEvent",             "OnDamage_AfterProcess");
    NEED_FLD(O.te_aff_after,     "Refactor",             "TickEvent",             "OnAffecter_AfterProcess");
    NEED_FLD(O.del_target,       "System",               "Delegate",              "m_target");
    NEED_FLD(O.mcast_delegates,  "System",               "MulticastDelegate",     "delegates");
    NEED_FLD(O.exec_guid,        "Refactor.Combat",      "Execution",             "<Guid>k__BackingField");
    NEED_FLD(O.exec_ctx,         "Refactor.Combat",      "Execution",             "<Context>k__BackingField");
    NEED_FLD(O.ctx_publisher,    "Refactor.Combat",      "ExecutionContext",      "<Publisher>k__BackingField");
    NEED_FLD(O.ctx_user,         "Refactor.Combat",      "ExecutionContext",      "<User>k__BackingField");
    NEED_FLD(O.ctx_target_ent,   "Refactor.Combat",      "ExecutionContext",      "<TargetEntity>k__BackingField");
    NEED_FLD(O.ctx_tgrid,        "Refactor.Combat",      "ExecutionContext",      "<TargetGrid>k__BackingField");
    NEED_FLD(O.seq_type,         "Refactor.Combat.ExecutionProcess", "ExecutionSequence", "<Type>k__BackingField");
    NEED_FLD(O.seq_root,         "Refactor.Combat.ExecutionProcess", "ExecutionSequence", "<RootExecution>k__BackingField");
    NEED_FLD(O.seq_node_routine, "Refactor.Combat.ExecutionProcess", "ExecutionSequence", "_nodeRoutine");
    NEED_FLD(O.ed_log,           "Refactor.Combat",      "ExecutionData",         "_log");
    NEED_FLD(O.dmg_base,         "Refactor.Combat",      "DamageExecutionData",   "<BaseExecution>k__BackingField");
    NEED_FLD(O.dmg_user,         "Refactor.Combat",      "DamageExecutionData",   "<User>k__BackingField");
    NEED_FLD(O.dmg_target,       "Refactor.Combat",      "DamageExecutionData",   "<Target>k__BackingField");
    NEED_FLD(O.dmg_log_res,      "Refactor.Combat",      "DamageExecutionLog",    "<ResultType>k__BackingField");
    NEED_FLD(O.aff_base,         "Refactor.Combat",      "AffecterExecutionData", "<BaseExecution>k__BackingField");
    NEED_FLD(O.aff_user,         "Refactor.Combat",      "AffecterExecutionData", "<User>k__BackingField");
    NEED_FLD(O.aff_target,       "Refactor.Combat",      "AffecterExecutionData", "<Target>k__BackingField");
    NEED_FLD(O.aff_key,          "Refactor.Combat",      "AffecterExecutionData", "<Key>k__BackingField");
    NEED_FLD(O.aff_log_res,      "Refactor.Combat",      "AffecterExecutionLog",  "<ResultType>k__BackingField");
    NEED_FLD(O.aff_log_applies,  "Refactor.Combat",      "AffecterExecutionLog",  "_applyDatas");
    NEED_FLD(O.aff_log_amount,   "Refactor.Combat",      "AffecterExecutionLog",  "<Amount>k__BackingField");
    NEED_FLD(O.move_base,        "Refactor.Combat",      "MoveExecutionData",     "<BaseExecution>k__BackingField");
    NEED_FLD(O.move_user,        "Refactor.Combat",      "MoveExecutionData",     "<User>k__BackingField");
    NEED_FLD(O.move_target,      "Refactor.Combat",      "MoveExecutionData",     "<Target>k__BackingField");
    NEED_FLD(O.move_force,       "Refactor.Combat",      "MoveExecutionData",     "<ForceMove>k__BackingField");
    NEED_FLD(O.move_log_res,     "Refactor.Combat",      "MoveExecutionLog",      "<ResultType>k__BackingField");
    NEED_FLD(O.move_log_applies, "Refactor.Combat",      "MoveExecutionLog",      "_applyDatas");
    NEED_FLD(O.unit_guid,        "Refactor",             "UnitEntity",            "<Guid>k__BackingField");
    NEED_FLD(O.bld_guid,         "Refactor",             "BuildingEntity",        "<Guid>k__BackingField");
    NEED_FLD(O.bld_data,         "Refactor",             "BuildingEntity",        "<Data>k__BackingField");
    NEED_FLD(O.bdata_type,       "Util.Sheet",           "BuildingTableData",     "Type");
    NEED_FLD(O.grid_pos,         "Refactor.Runtime.Map", "GridData",              "<Position>k__BackingField");
    NEED_FLD(O.grid_flag,        "Refactor.Runtime.Map", "GridData",              "<Flag>k__BackingField");
    NEED_FLD(O.passive_owner,    "Refactor.Combat.AffecterRelated", "PassiveAction", "<Owner>k__BackingField");
    NEED_FLD(O.passive_values,   "Refactor.Combat.AffecterRelated", "PassiveAction", "<Values>k__BackingField");

    /* Nested class / iterator fields (prefix-matched for compiler-generated numbers) */
    O.golem_stack    = H->field_offset(K.golem_soul_passive, "_stack");
    O.wd_state       = H->field_offset(K.water_dive_iter,    "<>1__state");
    O.wd_current     = H->field_offset(K.water_dive_iter,    "<>2__current");
    O.wd_context     = H->field_offset(K.water_dive_iter,    "context");
    O.wd_inmap       = H->field_offset(K.water_dive_iter,    "inMapData");
    O.wd_def_atk     = find_field_prefix(K.water_dive_iter,  "<defaultAttackPower>5__");
    O.wd_bubble_vals = find_field_prefix(K.water_dive_iter,  "<bubbleSplashValues>5__");

    O.bs_deleg_dmg   = H->field_offset(K.bulk_shot_skill,    "_delegatedDamage"); /* optional on 25846389 */
    O.bs_publisher   = H->field_offset(K.bulk_shot_passive,  "_publisher");
    O.bs_state       = H->field_offset(K.bulk_shot_iter,     "<>1__state");
    O.bs_current     = H->field_offset(K.bulk_shot_iter,     "<>2__current");
    O.bs_this        = H->field_offset(K.bulk_shot_iter,     "<>4__this");
    O.bs_data        = H->field_offset(K.bulk_shot_iter,     "data");
    O.bs_pos         = H->field_offset(K.bulk_shot_iter,     "position");
    O.bs_inmap       = H->field_offset(K.bulk_shot_iter,     "inMapData");
    O.bs_count       = find_field_prefix(K.bulk_shot_iter,   "<count>5__");
    O.bs_iter_dmg    = find_field_prefix(K.bulk_shot_iter,   "<damage>5__"); /* optional on 25846389 */

    O.sw_state       = H->field_offset(K.shockwave_iter,     "<>1__state");
    O.sw_current     = H->field_offset(K.shockwave_iter,     "<>2__current");
    O.sw_this        = H->field_offset(K.shockwave_iter,     "<>4__this");
    O.sw_data        = H->field_offset(K.shockwave_iter,     "data");
    O.sw_inmap       = H->field_offset(K.shockwave_iter,     "inMapData");
    O.sw_pos         = H->field_offset(K.shockwave_iter,     "position");
    O.sw_range       = find_field_prefix(K.shockwave_iter,   "<range>5__");
    O.sw_damage      = find_field_prefix(K.shockwave_iter,   "<damage>5__");

    O.conv_data_routine = find_field_prefix(K.conv_node_iter, "<dataRoutine>5__");
    O.rs_state          = H->field_offset(K.rat_swarm_iter,      "<>1__state");
    O.rs_inmap          = H->field_offset(K.rat_swarm_iter,      "inMapData");
    O.sl_state          = H->field_offset(K.summon_ladybug_iter, "<>1__state");
    O.sl_inmap          = H->field_offset(K.summon_ladybug_iter, "inMapData");
    O.rg_state          = H->field_offset(K.res_goblin_iter,     "<>1__state");
    O.rg_current        = H->field_offset(K.res_goblin_iter,     "<>2__current");
    O.rg_inmap          = H->field_offset(K.res_goblin_iter,     "inMapData");
    O.rg_context        = H->field_offset(K.res_goblin_iter,     "context");

    if (O.golem_stack < 0 ||
        O.wd_state < 0 || O.wd_current < 0 || O.wd_context < 0 || O.wd_inmap < 0 ||
        O.wd_def_atk < 0 || O.wd_bubble_vals < 0 ||
        O.bs_publisher < 0 || O.bs_state < 0 || O.bs_current < 0 || O.bs_this < 0 ||
        O.bs_data < 0 || O.bs_pos < 0 || O.bs_inmap < 0 || O.bs_count < 0 ||
        O.sw_state < 0 || O.sw_current < 0 || O.sw_this < 0 || O.sw_data < 0 ||
        O.sw_inmap < 0 || O.sw_pos < 0 || O.sw_range < 0 || O.sw_damage < 0 ||
        O.conv_data_routine < 0 ||
        O.rs_state < 0 || O.rs_inmap < 0 ||
        O.sl_state < 0 || O.sl_inmap < 0 ||
        O.rg_state < 0 || O.rg_current < 0 || O.rg_inmap < 0 || O.rg_context < 0) {
        H->log(ME, "missing nested passive/iterator field");
        return -1;
    }

    /* Methods */
    NEED_METH(M.del_combine_mi,   M.del_combine_fn,   "System",          "Delegate",                "Combine",          2);
    NEED_METH(M.on_dmg_invoke_mi, M.on_dmg_invoke_fn, "Refactor",        "OnDamageExecutionAction", "Invoke",           2);
    NEED_METH(M.exec_dmg_mi,      M.exec_dmg_fn,      "Refactor.Combat", "Execution",               "Damage",           5);
    NEED_METH(M.exec_delagate_mi, M.exec_delagate_fn, "Refactor.Combat", "Execution",               "Delagate",         3);
    NEED_METH(M.exec_delay_mi,    M.exec_delay_fn,    "Refactor.Combat", "Execution",               "Delay",            2);
    NEED_METH(M.exec_delay_tick_mi, M.exec_delay_tick_fn, "Refactor.Combat", "Execution",           "DelayTick",        0);
    NEED_METH(M.vsc_ctor_mi,      M.vsc_ctor_fn,      "Refactor.Combat", "ValidSelfCondition",      ".ctor",            0);
    NEED_METH(M.vsc_check_mi,     M.vsc_check_fn,     "Refactor.Combat", "ValidSelfCondition",      "CheckCondition",   2);
    NEED_METH(M.dv_fixed_mi,      M.dv_fixed_fn,      "Refactor",        "DataValue",               "FixedValue",       1);
    NEED_METH(M.dv_self_coef_mi,  M.dv_self_coef_fn,  "Refactor",        "DataValue",               "SelfCoef",         2);
    NEED_METH(M.dv_add_mi,        M.dv_add_fn,        "Refactor",        "DataValue",               "AddValue",         1);
    NEED_METH(M.snap_8dir_mi,     M.snap_8dir_fn,     "Refactor.Combat", "CombatUtility",           "SnapTo8Direction", 1);
    NEED_METH(M.ent_is_hostile_mi,M.ent_is_hostile_fn,"Refactor",        "EntityExtensions",        "IsHostile",        2);
    NEED_METH(M.bld_is_dead_mi,   M.bld_is_dead_fn,   "Refactor",        "BuildingEntity",          "get_IsDead",       0);
    NEED_METH(M.bld_faction_mi,   M.bld_faction_fn,   "Refactor",        "BuildingEntity",          "get_Faction",      0);

    M.ctx_convert_mi = find_method_by_param(K.exec_ctx, "Convert", 6, 2, "IEntity");
    M.ctx_convert_fn = M.ctx_convert_mi ? H->method_address(M.ctx_convert_mi) : NULL;
    if (!M.ctx_convert_fn) {
        H->log(ME, "missing ExecutionContext.Convert(IEntity) overload");
        return -1;
    }

    /* Interface MethodInfo* handles (dispatched virtually at runtime) */
    M.inmap_is_blocked_mi  = dsl_need_method(H, ME, "Refactor", "IInMapDataSupplier", "IsBlocked",                1);
    M.inmap_get_grid_mi    = dsl_need_method(H, ME, "Refactor", "IInMapDataSupplier", "GetGrid",                  1);
    M.inmap_get_all_pos_mi = dsl_need_method(H, ME, "Refactor", "IInMapDataSupplier", "GetAllEntitiesOnPosition", 1);
    M.inmap_get_terrain_mi = H->find_method(K.inmap_iface, "GetTerrainGrid", 1); /* optional on 25846389 */
    M.inmap_is_valid_mi    = dsl_need_method(H, ME, "Refactor", "IInMapDataSupplier", "IsValidEntity",            1);
    M.ientity_get_guid_mi  = dsl_need_method(H, ME, "Refactor", "IEntity", "get_Guid", 0);
    if (!M.inmap_is_blocked_mi || !M.inmap_get_grid_mi || !M.inmap_get_all_pos_mi ||
        !M.inmap_is_valid_mi || !M.ientity_get_guid_mi) {
        H->log(ME, "missing IInMapDataSupplier / IEntity interface method");
        return -1;
    }
    return 0;
}

DSL_EXPORT int dsl_plugin_init(const DSLHost *host, DSLPlugin *self) {
    H = host;
    ME = self;

    g_fix_miss_procs     = dsl_get_bool(H, ME, "fix_miss_procs", 1);
    g_fix_pulsating_rock = dsl_get_bool(H, ME, "fix_pulsating_rock", 1);
    g_fix_summon_stun    = dsl_get_bool(H, ME, "fix_summon_stun", 1);

    if (resolve_all() != 0) return -1;

    /* Install the 7 top-level named hooks */
    if (H->hook_method(ME, "Refactor", "TickEvent", "CallOnCalcStatus", 1,
                       (void *)h_call_calc_status, (void **)&orig_calc_status) != 0 ||
        H->hook_method(ME, "Refactor", "TickEvent", "CallOnBeforeProcess", 1,
                       (void *)h_call_before_process, (void **)&orig_before_process) != 0 ||
        H->hook_method(ME, "Refactor", "TickEvent", "CallOnAfterProcess", 1,
                       (void *)h_call_after_process, (void **)&orig_after_process) != 0 ||
        H->hook_method(ME, "Refactor.Combat.ExecutionProcess", "AffecterSimulator", "Simulate", 4,
                       (void *)h_aff_sim, (void **)&orig_aff_sim) != 0 ||
        H->hook_method(ME, "Refactor.Combat.ExecutionProcess", "MoveSimulator", "Simulate", 4,
                       (void *)h_move_sim, (void **)&orig_move_sim) != 0 ||
        H->hook_method(ME, "Refactor.Combat", "CombatUtility", "GetTilesInDirection", 4,
                       (void *)h_get_tiles_dir, (void **)&orig_get_tiles_dir) != 0 ||
        H->hook_method(ME, "Refactor.Combat.ExecutionProcess", "ExecutionSequence", "CheckCondition", 1,
                       (void *)h_seq_check_condition, (void **)&orig_seq_check_condition) != 0) {
        H->log(ME, "failed to install named combat hooks");
        return -1;
    }

    /* Install the 4 nested iterator MoveNext hooks (discovered dynamically by prefix) */
    void *wd_mi = H->find_method(K.water_dive_iter, "MoveNext", 0);
    void *bs_mi = H->find_method(K.bulk_shot_iter,  "MoveNext", 0);
    void *sw_mi = H->find_method(K.shockwave_iter,  "MoveNext", 0);
    void *rg_mi = H->find_method(K.res_goblin_iter, "MoveNext", 0);
    void *wd_fn = wd_mi ? H->method_address(wd_mi) : NULL;
    void *bs_fn = bs_mi ? H->method_address(bs_mi) : NULL;
    void *sw_fn = sw_mi ? H->method_address(sw_mi) : NULL;
    void *rg_fn = rg_mi ? H->method_address(rg_mi) : NULL;
    if (!wd_fn || !bs_fn || !sw_fn || !rg_fn) {
        H->log(ME, "missing iterator MoveNext code address");
        return -1;
    }

    if (H->hook(ME, wd_fn, (void *)h_waterdive_next,  (void **)&orig_waterdive_next)  != 0 ||
        H->hook(ME, bs_fn, (void *)h_bulkshot_next,   (void **)&orig_bulkshot_next)   != 0 ||
        H->hook(ME, sw_fn, (void *)h_shockwave_next,  (void **)&orig_shockwave_next)  != 0 ||
        H->hook(ME, rg_fn, (void *)h_res_goblin_next, (void **)&orig_res_goblin_next) != 0) {
        H->log(ME, "failed to install iterator MoveNext hooks");
        return -1;
    }

    dsl_on_event(H, ME, DSL_EV_WORLD_LOADED, 0, NULL, on_world_event, NULL);
    dsl_on_event(H, ME, DSL_EV_WORLD_CLOSED, 0, NULL, on_world_event, NULL);
    dsl_on_event(H, ME, DSL_EV_SCENE,        0, NULL, on_world_event, NULL);

    H->log(ME, "ready (fix_miss_procs=%d, fix_pulsating_rock=%d, fix_summon_stun=%d, terrain_grid=%d, deleg_dmg=%d)",
           g_fix_miss_procs, g_fix_pulsating_rock, g_fix_summon_stun,
           M.inmap_get_terrain_mi != NULL, O.bs_deleg_dmg >= 0);
    return 0;
}
