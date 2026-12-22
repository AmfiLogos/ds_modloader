// Mods per world: refuse to load a world that was played with another gameplay mod set (launcher contract,
// ~/ds_launcher core/src/flow.rs Session). Active only when the launcher started the game (DSML_SESSION set).
//   hook:  Refactor.Main.Event.CampaignLoadingEventHandler.LoadCampaign(string)  (title Load list, Continue, rig and
//          MP loads all go through it; it only builds the coroutine, the work runs later in MoveNext)
//   guid:  the game's own TryGetSaveHeader(saveName, out CampaignSaveHeader, out CampaignSaveLoadSet); CampaignGuid @0
//   rule:  worlds[guid] exists and != this copy's modset -> refuse; unknown guid -> allow; a module that exports
//          dsl_world_check_skip() returning 1 (multiplayer guest: the HELLO check covers it) -> allow
//   a module that exports dsl_world_temporary(guid) returning 1: that world is never registered (dsl_reg.c world_frame)
//   refuse: the game's CancelIronModeLoad(notice, log) (closes the loading view, shows a popup with that text) and
//          the original coroutine object with its state set to "finished", so the caller's `yield return` ends at once.
// The world check also fills dsload_modset.json (dsl_main.c) with what the session file says.
#include "dsl_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "dsl_os.h"

#define REFUSE_TEXT TR("This world uses other mods.")
/* in a world (Esc menu Load): no restart there (owner 2026-10-16 #10), flow K only from the title */
#define REFUSE_IN_WORLD TR("This world uses other mods. Go back to the title screen to load it.")
int dsl_reg_scene(void);                             /* dsl_reg.c: MainFlow._currentScene, 1 title, 2 world */
void dsl_reg_note_loaded_world(void);                /* dsl_reg.c: LoadCampaign started (not a new world) */
void dsl_saves_notice_later(const char *text);       /* dsl_saves.c: the kit's notice box a few frames from now */
/* CancelIronModeLoad's notice (CommonNoticeView.Show_Confirm, build 25846389): a text that starts with "TEXTKEY" is
   looked up in the game's table, any other text shows as it is. So these plain sentences show; the box does not grow. */

static void *(*orig_load)(void *self, void *name, const void *mi);
static uint8_t (*try_header)(void *self, void *name, void *hdr, void **set, const void *mi);
static void (*cancel_notice)(void *self, void *notice, void *log, const void *mi);
static void *(*str_new)(const char *);
static int (*skip_fns[32])(void);
static int nskip;
/* a module's temporary worlds (multiplayer: the Foreign Expedition hub, made new for each session and never saved, owner
   2026-10-25): never registered in worlds.json (dsl_reg.c world_frame). Module export int dsl_world_temporary(const char *guid). */
static int (*temp_fns[32])(const char *);
static int ntemp;
int dsl_world_is_temporary(const char *guid) {
    for (int i = 0; i < ntemp; i++) if (temp_fns[i](guid)) return 1;
    return 0;
}
int dsl_world_refusals;

static char *read_all(const char *p) {
    FILE *f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 0 || n > (8 << 20)) { fclose(f); return NULL; }
    char *b = malloc((size_t)n + 1); size_t r = fread(b, 1, (size_t)n, f); fclose(f); b[r] = 0; return b;
}

/* utf-16 il2cpp string -> ascii (enough for save names) */
static void str_ascii(void *s, char *out, size_t n) {
    out[0] = 0; if (!s) return;
    int32_t len = *(int32_t*)((char*)s + 0x10); const uint16_t *c = (const uint16_t*)((char*)s + 0x14);
    size_t k = 0; for (int32_t i = 0; i < len && k + 1 < n; i++) out[k++] = c[i] < 128 ? (char)c[i] : '?';
    out[k] = 0;
}
static void guid_text(const uint8_t *b, char *out) {
    snprintf(out, 40, "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             *(const uint32_t*)b, *(const uint16_t*)(b + 4), *(const uint16_t*)(b + 6), b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

/* a save header's CampaignGuid and combat / management levels (CampaignSaveHeader, a value type: il2cpp field offsets
   include the 0x10 boxed object header, so unboxed offset = field_offset - 0x10; e.g. CampaignGuid is 0x0 on 25846389
   and 0x8 on 27316807 after CombatLogFormatVersion was inserted). dsl_rows.c uses these too. */
static int32_t hdr_off_guid = -2, hdr_off_c = -2, hdr_off_m = -2;
static void hdr_offsets_init(void) {
    if (hdr_off_guid != -2) return;
    void *k = dsl_find_class("Refactor", "CampaignSaveHeader");
    int32_t g = k ? dsl_field_offset(k, "CampaignGuid") : -1;
    int32_t a = k ? dsl_field_offset(k, "CombatDifficulty") : -1;
    int32_t b = k ? dsl_field_offset(k, "ManagementDifficulty") : -1;
    hdr_off_guid = g >= 0x10 ? g - 0x10 : -1;
    hdr_off_c = a >= 0x10 ? a - 0x10 : -1;
    hdr_off_m = b >= 0x10 ? b - 0x10 : -1;
    if (hdr_off_guid < 0 || hdr_off_c < 0 || hdr_off_m < 0)
        dsl_log("world check: save header fields not found (guid %d c %d m %d)", hdr_off_guid, hdr_off_c, hdr_off_m);
}
int dsl_hdr_guid(const uint8_t *hdr, char out[40]) {
    hdr_offsets_init();
    if (!hdr || hdr_off_guid < 0 || hdr_off_guid + 16 > 0x100) return 0;
    guid_text(hdr + hdr_off_guid, out);
    return 1;
}
int dsl_hdr_levels(const uint8_t *hdr, int *c, int *m) {
    hdr_offsets_init();
    if (!hdr || hdr_off_c < 0 || hdr_off_m < 0 || hdr_off_c + 4 > 0x100 || hdr_off_m + 4 > 0x100) return 0;
    *c = *(const int32_t *)(hdr + hdr_off_c); *m = *(const int32_t *)(hdr + hdr_off_m);
    return 1;
}

/* a game save with save_dependent mods that did not come through the load request (dsl_saves.c asks there first):
   refused like a world of other mods; the question "Load / Cancel" follows over the stock box, Load loads it again */
static void *gate(void *self, void *it, const char *nm) {
    if (!dsl_saves_load_gate(nm)) return it;
    dsl_log("world check: %s held: the save warning asks first", nm);
    if (it) *(int32_t*)((char*)it + 0x10) = -2;
    if (cancel_notice && str_new) cancel_notice(self, str_new(TR("This world is one of your game saves.")), str_new("dsload: save warning first"), NULL);
    return it;
}
static void *my_load(void *self, void *name, const void *mi) {
    void *it = orig_load(self, name, mi);
    char nm[256]; str_ascii(name, nm, sizeof nm);
    for (int i = 0; i < nskip; i++) if (skip_fns[i]()) { dsl_log("world check: load %s skipped (multiplayer guest: the join check covers it)", nm); return it; }
    const char *sp = getenv("DSML_SESSION"), *mine = getenv("DSML_MODSET");
    char *txt = sp ? read_all(sp) : NULL;
    JNode *s = txt ? json_parse(txt) : NULL; free(txt);
    const char *kept = NULL;
    if (dsl_worlds_bad(&kept)) {                                         /* never load a world without knowing its mods */
        json_free(s);
        dsl_log("world check: REFUSED %s: worlds.json could not be read (kept as %s)", nm, kept);
        dsl_world_refusals++;
        if (it) *(int32_t*)((char*)it + 0x10) = -2;
        if (cancel_notice && str_new) {          /* the stock box is a fixed 520 x 109: a short text there, the long one
                                                    with the path in the kit's box (it grows) a few frames later */
            char msg[1600]; snprintf(msg, sizeof msg, TR("The list of mods for each world could not be read, so no world is loaded now. The file is kept as %s. Restart the game, and if this message comes back, send that file with a bug report."), kept); dsi_utf8_fix_end(msg);
            cancel_notice(self, str_new(TR("No world can be loaded now.")), str_new("dsload: worlds.json unreadable"), NULL);
            dsl_saves_notice_later(msg);
        }
        return it;
    }
    if (!s) { dsl_log("world check: session file %s not readable: load %s allowed", sp ? sp : "?", nm); return it; }
    if (!mine || !*mine) mine = json_str(s, "modset");
    uint8_t hdr[0x100] = {0}; void *set = NULL;
    if (!try_header || !try_header(self, name, hdr, &set, NULL)) { dsl_log("world check: no header for %s: the game handles it", nm); json_free(s); return it; }
    char g[40];
    if (!dsl_hdr_guid(hdr, g)) { dsl_log("world check: save header guid field missing for %s: load allowed", nm); json_free(s); return it; }
    { int lc, lm; if (dsl_hdr_levels(hdr, &lc, &lm)) dsl_world_note_level(g, lc, lm); }   /* custom difficulty: by its level */
    dsl_reg_note_loaded_world();                                         /* existing save loaded, not a brand-new world */
    dsl_world_hello(g);                                                  /* a host's multiplayer set: as this world uses it */
    dsl_saves_loading(nm, g);                                            /* a game world: its next saves go to the game's folder */
    JNode *worlds = json_get(s, "worlds"), *w = NULL;
    if (worlds && worlds->t == JN_OBJ) for (JNode *c = worlds->child; c; c = c->next) if (c->key && !strcasecmp(c->key, g)) w = c;
    char ek[512];
    if (!w || w->t != JN_STR) {
        /* not registered, but on the level of a custom difficulty that does not run here (Hell in a boot-guard start):
           refused as a registered Hell world is (nvboot 2026-11-02: the Hell gap); any other world: allowed */
        if (!dsl_world_diff_missing(g, mine, ek, sizeof ek)) { dsl_log("world check: %s (world %s) not registered by the launcher: allowed", nm, g); json_free(s); return gate(self, it, nm); }
        dsl_log("world check: %s (world %s) not registered, on a custom difficulty that does not run here", nm, g);
    } else {
        dsl_world_key_eff(g, w->str, ek, sizeof ek);                    /* + fixes on in all worlds - the world's offs */
        if (mine && dsl_world_key_match(g, ek, mine)) { dsl_log("world check: %s (world %s) uses this mod set: allowed", nm, g); json_free(s); return gate(self, it, nm); }
    }
    dsl_log("world check: REFUSED %s (world %s): the world's mod set %s, this copy %s", nm, g, ek, mine ? mine : "?");
    int in_world = dsl_reg_scene() == 2;
    if (!in_world) dsl_world_mismatch(nm, g, ek);       /* asks "Load it with them?" (flow K, dsl_reg.c) */
    json_free(s);
    dsl_world_refusals++;
    if (it) *(int32_t*)((char*)it + 0x10) = -2;      /* <>1__state: MoveNext returns false at once */
    if (cancel_notice && str_new) {
        char lg[200]; snprintf(lg, sizeof lg, "dsload: world %s needs another mod set", g);
        cancel_notice(self, str_new(in_world ? REFUSE_IN_WORLD : REFUSE_TEXT), str_new(lg), NULL);
    }
    return it;
}

/* after il2cpp_init; owner = the loader */
void dsl_world_install(void **modules, int n) {
    for (int i = 0; i < n && nskip < 32; i++) {
        int (*f)(void) = modules[i] ? (int (*)(void))dsl_os_dlsym(modules[i], "dsl_world_check_skip") : NULL;
        if (f) skip_fns[nskip++] = f;
        int (*t)(const char *) = modules[i] && ntemp < 32 ? (int (*)(const char *))dsl_os_dlsym(modules[i], "dsl_world_temporary") : NULL;
        if (t) temp_fns[ntemp++] = t;
    }
    if (!getenv("DSML_SESSION")) { dsl_log("world check: off (game not started by the launcher)"); return; }
    const char *ns = "Refactor.Main.Event", *k = "CampaignLoadingEventHandler";
    void *cls = dsl_find_class(ns, k);
    void *m_load = cls ? dsl_find_method(cls, "LoadCampaign", 1) : NULL;
    void *m_hdr = cls ? dsl_find_method(cls, "TryGetSaveHeader", 3) : NULL;
    void *m_cancel = cls ? dsl_find_method(cls, "CancelIronModeLoad", 2) : NULL;
    try_header = m_hdr ? dsl_method_address(m_hdr) : NULL;
    cancel_notice = m_cancel ? dsl_method_address(m_cancel) : NULL;
    str_new = dsl_ga_sym("il2cpp_string_new");
    void *a = m_load ? dsl_method_address(m_load) : NULL;
    if (!a || !try_header) { dsl_log("world check: CampaignLoadingEventHandler methods not found: check OFF"); return; }
    if (dsl_hook(DSL_OWNER_LOADER, a, (void*)my_load, (void**)&orig_load, "loader world check LoadCampaign"))
        dsl_log("world check: hook refused: check OFF");
    else dsl_log("world check: on (session %s, this copy's mod set %s, %d skip callback(s))", getenv("DSML_SESSION"),
                 getenv("DSML_MODSET") ? getenv("DSML_MODSET") : "(from the session file)", nskip);
}
