// GCD uses cooldown reduction, as a dsload code module (runtime hook, GameAssembly file unchanged).
// Same rule as the owner's byte patch ~/ds_skill_truth/patch_gcd_cdr.py (memory DungeonSettlers_GcdCdrPatch):
// SkillComponent.SetGlobalCooldown() starts the global cooldown with _globalCooldownValue (combat table, 5 s);
// stock never reads stat 28 (CooldownReduction). Here: value / (1 + cdr / 100), then the game's own
// SetGlobalCooldown(float) applies it (it keeps the larger of the running and the new cooldown, like stock).
// Names by il2cpp lookup; the generic GetComponent<StatusReader> (no name lookup possible) from the per-build table.
#include "dsl_sdk.h"
#include <stdint.h>
#include <stdatomic.h>

DSL_PLUGIN();

static const DSLHost *H;
static DSLPlugin *ME;
static void (*orig_set_gcd)(void *self, const void *mi);
static void (*set_gcd_f)(void *self, float duration, const void *mi);
static void *(*get_component)(void *entity, const void *mi);
static float (*get_value)(void *reader, int32_t stat, const void *mi);
static void (*init_md)(void *slot_addr);
static void **mi_slot;
static int32_t off_owner = -1, off_value = -1;
static _Atomic int calls;
#define STAT_COOLDOWN_REDUCTION 28

static void my_set_gcd(void *self, const void *mi) {
    if (!self) { orig_set_gcd(self, mi); return; }
    float gcd = *(float *)((char *)self + off_value), cdr = 0;
    void *owner = *(void **)((char *)self + off_owner);
    if (owner) {
        init_md(mi_slot);                                  /* resolves the MethodInfo once (no-op afterwards) */
        void *reader = get_component(owner, *mi_slot);
        if (reader) cdr = get_value(reader, STAT_COOLDOWN_REDUCTION, NULL);
    }
    if (cdr != cdr) cdr = 0.0f;
    else if (cdr < -99.0f) cdr = -99.0f;
    float div = 1.0f + cdr * 0.01f, out = gcd / div;
    set_gcd_f(self, out, NULL);
    int n = ++calls;
    if (n <= 10 || n % 500 == 0) H->log(ME, "global cooldown #%d: %.3f s, cooldown reduction %.1f -> %.3f s", n, gcd, cdr, out);
}

DSL_EXPORT int dsl_plugin_init(const DSLHost *host, DSLPlugin *self) {
    H = host; ME = self;
    if (!DSL_HAS(host, table)) { host->log(self, "loader too old (needs API 2)"); return 1; }
    const char *ns = "Refactor.Component", *cls = "SkillComponent";
    void *k = H->find_class(ns, cls);
    if (!k) { H->log(ME, "class %s.%s not found", ns, cls); return 2; }
    /* DS_B.0.4.38 (build 27316807) removed _globalCooldownValue and SetGlobalCooldown/0 and fixed
       TickEventApplier.Apply(GlobalCooldownApplyData) to pass SkillCooldownCalculator.GetAdjustedGlobalCooldown
       directly to SkillComponent.AddGlobalCooldown(float) (and weapon swap via GetAdjustedWeaponSwapGlobalCooldown).
       No hook is needed there (hooking again would double-apply cooldown reduction). */
    if (!H->find_method(k, "SetGlobalCooldown", 0)) {
        void *add_gcd = H->find_method(k, "AddGlobalCooldown", 1);
        void *calc_k = H->find_class("Refactor.Combat", "SkillCooldownCalculator");
        void *adj_gcd = calc_k ? H->find_method(calc_k, "GetAdjustedGlobalCooldown", 1) : NULL;
        if (add_gcd && adj_gcd) {
            H->log(ME, "build %s already applies cooldown reduction to global cooldown natively; no hook needed",
                   host->game_build ? host->game_build : "?");
            return 0;
        }
        H->log(ME, "missing: SetGlobalCooldown/0 and native AddGlobalCooldown/1 (%p) / GetAdjustedGlobalCooldown/1 (%p)",
               add_gcd, adj_gcd);
        return 3;
    }
    off_owner = H->field_offset(k, "_owner");
    off_value = H->field_offset(k, "_globalCooldownValue");
    void *mf = H->find_method(k, "SetGlobalCooldown", 1);
    set_gcd_f = mf ? H->method_address(mf) : NULL;
    get_value = H->find_method_address("Refactor", "StatusReader", "GetValue", 1);
    get_component = H->table(ME, "EntityExtensions.GetComponent<object>");
    mi_slot = H->table(ME, "slot.GetComponent<StatusReader>");
    init_md = H->table(ME, "il2cpp_codegen_initialize_runtime_metadata");
    if (off_owner < 0 || off_value < 0 || !set_gcd_f || !get_value || !get_component || !mi_slot || !init_md) {
        H->log(ME, "missing: owner %d value %d SetGlobalCooldown(float) %p GetValue %p table %p %p %p",
               off_owner, off_value, (void *)set_gcd_f, (void *)get_value, (void *)get_component, (void *)mi_slot, (void *)init_md);
        return 3;
    }
    if (H->hook_method(ME, ns, cls, "SetGlobalCooldown", 0, (void *)my_set_gcd, (void **)&orig_set_gcd)) return 4;
    H->log(ME, "global cooldown now uses cooldown reduction (fields _owner +%#x, _globalCooldownValue +%#x)", off_owner, off_value);
    return 0;
}
