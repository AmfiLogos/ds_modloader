// Official game bug-fix mods whose bugs the game itself fixed natively starting in a given Steam build.
// On that build and newer: these fixes are no longer bundled, are refused at scan time if manually dropped into
// mods/, are hidden from the Mods window, and are ignored in stored worlds.json mod keys so existing saves from
// earlier builds or kits (0.1.34-0.1.37) load without "mod missing" refusals.
#pragma once
#include <stdlib.h>
#include <string.h>

static inline int dsl_fix_native_in_build(const char *id, const char *build) {
    if (!id || !build || !*build) return 0;
    char *end = NULL;
    unsigned long long b = strtoull(build, &end, 10);
    if (!end || *end || b == 0) return 0;                 /* non-numeric build (e.g. host test "test"): never strip */
    static const struct { const char *id; unsigned long long fixed_from; } NATIVE[] = {
        { "gcd-cdr",   27316807ULL },                      /* Update 4 (DS_B.0.4.38+): SkillCooldownCalculator.GetAdjustedGlobalCooldown */
        { "sound-fix", 27316807ULL },                      /* Update 4 (DS_B.0.4.38+): FXPresenter.OnSoundSettingChanged -> RefreshSoundSetting */
    };
    for (size_t i = 0; i < sizeof NATIVE / sizeof NATIVE[0]; i++)
        if (!strcmp(NATIVE[i].id, id) && b >= NATIVE[i].fixed_from) return 1;
    return 0;
}
