// Contract between the loader core (loader/src, lane L1) and the Mods window (loader/ui, lane L2).
// Not part of the module SDK. L1 owns this file; ask L1 for changes.
//
// L1 provides: the tab / title / load-list registries, the frame tick, the dsl_ui kit, the mod list, profiles,
// groups and Apply (soft restart). L2 provides the window: dsl_win_* below (weak symbols: without loader/ui the
// loader still builds and the "Mods" title button only logs).
#pragma once
#include "../sdk/dsl_sdk.h"

/* ---- provided by L1 (loader/src) */
int dsl_tab_count(void);                        /* module tabs sorted by order; the loader's Mods tab is not in it */
const DSLTab *dsl_tab_at(int i);
const char *dsl_tab_owner(int i);               /* module id that added it */
const DSLUi *dsl_ui_kit(void);                  /* NULL before il2cpp_init returned */
void dsl_ui_field_number(DSLObj f, int max_chars);   /* a kit field takes digits only (TMP IntegerNumber), max_chars long */
int dsl_ui_field_focused(DSLObj f);                 /* the kit field has the keyboard */
/* SIZE KEYS (kit 0.1.31): which 0 = smaller, 1 = bigger; key = Unity KeyCode (0 = off); mods = 1 Ctrl | 2 Shift | 4 Alt */
int dsl_ui_size_key(int which, int *mods);
void dsl_ui_size_key_set(int which, int key, int mods);   /* the other row lets go of the same key */
void dsl_ui_size_key_capture(int which);             /* the next key press becomes that row's key; -1 = stop */
int dsl_ui_size_key_capturing(void);                 /* the row waiting for a key, -1 none */
int dsl_ui_size_key_serial(void);                    /* changes with a key or the capture state (the window relabels) */
int dsl_ui_layout_save(void);                         /* LAYOUT: the kept places + sizes -> ui_layout_saved.tsv; rows or -1 */
int dsl_ui_layout_reset(void);                        /* back to the saved layout (rows) or the defaults (0) */
int dsl_ui_layout_saved(void);
void dsl_ui_field_multiline(DSLObj f, int max_chars);   /* a kit field takes many lines (Enter = new line), max_chars long */
/* the Load list's filter panel (dsl_rows.c): screen rects in pixels (y up), 1 = shown; a child by path; scale; width */
int dsl_ui_screen_rect(DSLObj o, float r[4]);       /* a kit widget or any RectTransform */
int dsl_ui_widget_rect(DSLObj o, float r[4]);       /* a kit widget kept as a plain pointer: 0 once the kit forgot it */
void dsl_ui_screen_size(float *w, float *h);
void dsl_ui_tip_below(DSLObj target);              /* its hover card right below its panel first (the filter boxes) */
DSLObj dsl_ui_menu_divider(DSLObj parent, float x, float y, float w, float *h);   /* the title menu's ornament line, w wide; *h its height */
int dsl_ui_move_screen(DSLObj o, float dx, float dy);  /* any RectTransform moved by (dx, dy) screen pixels */
void dsl_ui_flat(DSLObj o, uint32_t rgba);         /* a kit panel as a flat colour */
/* native game UI sprites (src/dsl_ui.c): sliced at 2 canvas units per pixel (matches game pixel scale) */
enum {
    DSL_NSPR_BOX = 1,      /* Tooltip_ETC Box 138x200 (notched copper rim, dark inner groove, uniform fill) */
    DSL_NSPR_DIV = 2,      /* Devider 136x3 (copper divider) */
    DSL_NSPR_DIVLO = 3,    /* Devider_LowLevel 136x2 (tapered hairline divider) */
    DSL_NSPR_HBAR = 4,     /* HorizontalNumbericBar_base 221x5 (Options slider track) */
    DSL_NSPR_HFILL = 5,    /* HorizontalNumbericBar_Color_Normal 3x3 (Options slider fill) */
};
int dsl_ui_native_sprite(DSLObj o, int kind, uint32_t rgba);   /* 1 = applied native sprite, 0 = fallback flat rgba */
DSLObj dsl_ui_child(DSLObj parent, const char *path);   /* Transform.Find */
void dsl_ui_set_scale(DSLObj o, float s);
float dsl_ui_width(DSLObj o);                       /* RectTransform.rect.width, local units */
float dsl_ui_text_line_w(DSLObj o);                 /* a TMP text's one-line preferred width (kit text: at its design size) */
float dsl_ui_text_line_w_min(DSLObj o);             /* ... at the kit's smallest fit size (0.75): one line there = never wraps */
size_t dsl_ui_text_get(DSLObj o, char *out, size_t cap);   /* the text a TMP text holds (rich-text tags included) */
int dsl_ui_children(DSLObj parent, DSLObj *out, int max);  /* direct children (Transforms) */
int dsl_ui_shown(DSLObj o);                         /* active in the hierarchy */
int dsl_ui_text_rendered(DSLObj o, float *w, float *h);   /* test: TMP renderedWidth / renderedHeight (local units) */
int dsl_update_corner_rect(float r[4]);             /* dsl_update.c: the title corner's widgets that show (0 = none) */
int dsl_world_is_modded(const char *guid);          /* dsl_reg.c: a gameplay mod that is not a fix (or one not installed) in the world's set */

/* installed mods (every <mods>/<id>/mod.json seen at start, code or not) */
typedef struct DSLModInfo {
    const char *id, *name, *version, *description, *scope;   /* scope "gameplay" | "client" */
    int enabled;                                 /* in the running profile */
    int active;                                  /* 1 loaded and running, 0 not, -1 failed (reason) */
    const char *reason;                          /* why not active ("" if active) */
    int hidden;                                  /* loader-internal (not shown as a switch) */
    const char *kind;                            /* mod.json "kind": "code" | "bepinex" | "data" ...; never NULL */
    int feature;                                 /* mod.json "category": "feature" = launcher feature (on for every world,
                                                    never in a world's mod set); "game" (default) = per world */
    int fix;                                     /* mod.json "category": "fix" = a fix for a bug of the game: per world
                                                    like a game mod, own tab, never makes a world "Modded" */
    int vanilla_plus;                            /* mod.json "vanilla_plus": true = a small gameplay mod that keeps a world
                                                    "Vanilla & Vanilla+" in the Load list (owner 2026-10-25: Weapon skill slot);
                                                    the world kind only: still in the world's set, the HELLO hash, the warnings */
    int wrong_build;                             /* mod.json "game_builds" excludes this build, or a fix fixed natively here
                                                    (dsl_native_fixes.h): Fixes tab hides it, auto-update skips it */
} DSLModInfo;
int dsl_mods_count(void);
const DSLModInfo *dsl_mods_at(int i);
int dsl_mod_is_feature(const char *id);                      /* launcher feature (mod.json "category": "feature") */
int dsl_features_on(const char **ids, int max);              /* the launcher features that are on (every world) */
/* fixes "On in all worlds" (Fixes tab, default on; <data>/Mods/fixes.json): every world plays with the fix unless its
   Change window turned it off (worlds.json "fix_off"). set: saved at once, 0 = ok. Only for fixes of scope gameplay. */
int dsl_fix_all_worlds(const char *id);
int dsl_fix_set_all_worlds(const char *id, int on);

/* groups (<data>/Mods/groups.json {"groups":[{"name","mods":[ids]}]}) */
int dsl_groups_count(void);
const char *dsl_group_name(int i);
int dsl_group_mods(int i, const char **ids, int max);         /* returns count */
int dsl_group_save(const char *name, const char *const *ids, int n);   /* add or replace by name; 0 = ok */
int dsl_group_delete(const char *name);
/* a mod pack's group also holds gameplay settings ("<mod>/<setting>@<value>" lines, '\n' between; "" = none): picking it
   makes them the drafts of the next Apply. save_ex: a failed write changes nothing (0 = ok). */
int dsl_group_save_ex(const char *name, const char *const *ids, int n, const char *settings);
const char *dsl_group_settings(int i);

/* MOD PACKS (owner 2026-11-02, PLAN_v013 item 36; src/dsl_hostmods.c). A pack = a short text code of gameplay mods with
   their exact versions and gameplay setting values. "Get these mods" (the host-mods plan + get + rollback) is the ONE
   helper that brings mods to this machine: the multiplayer join and the pack import both use it (never a second downloader).
   code: the gameplay mods among ids (installed, switched on) + the values the next Apply uses; name "" = none.
         Returns how many mods are in it, -1 = refused (why).
   plan: the rows JSON of dsl_hostmods_plan + "name", "kit", "group" (the group it will be saved as), "error" (refusal
         text, rows empty). Returns the number of rows that differ, -1 = refused.
   import: starts the get (downloads only official signed releases, sha256 checked); the end saves the group (pack ids
         + the client mods and launcher mods that are on) and switches nothing. 0 = started, -1 = refused (why).
   state: 0 idle, 1 downloading, 2 installing, 4 saved (text = "Saved as the group ..."), -1 failed (text = why, every
         change rolled back); group = the saved group's name.
   ready / finish: the import's files are installed; finish (main thread) reads the mods folder again (DSLModInfo
         strings change: the Mods window keeps its switches first and reloads after) and saves the group. */
int dsl_pack_code(const char *const *ids, int n, const char *name, char *out, size_t cap, char *why, size_t wcap);
int dsl_pack_plan(const char *code, char *out, size_t cap);
int dsl_pack_import(const char *code, char *why, size_t cap);
int dsl_pack_state(int *pct, char *text, size_t cap, char *group, size_t gcap);
int dsl_pack_ready(void);
void dsl_pack_finish(void);
int dsl_mod_stale(const char *id);   /* 1 = on and running, but its files are now another version (an import): Apply */
/* the Import window (ui/dsl_pack.c), opened from the Mods window's Groups header; closed with it */
void dsl_pack_win_open(void);
void dsl_pack_win_close(void);
int dsl_pack_win_is_open(void);
void dsl_pack_win_frame(void);       /* every frame from dsl_win_frame (main thread) */
void dsl_pack_clip_set(const char *s);   /* the clipboard; a test copy: the file DSL_PACK_CLIP (never the player's) */
size_t dsl_pack_clip_get(char *out, size_t cap);
int dsl_settings_lines_edit(const char *id, char *out, size_t cap);   /* the next Apply's values ("<mod>/<set>@<v>") */
int dsl_settings_lines_match(const char *lines);                     /* 1 = every line is the next Apply's value */

/* Apply: write <data>/Mods/pending.json with these ids enabled and soft restart into it. The new process makes it
   active.json once it runs (commit only on success). Returns 0 = started, -1 = refused (reason copied to why). */
int dsl_apply_mods(const char *const *ids, int n, char *why, size_t cap);
const char *dsl_busy_reason(void);              /* session busy / soft restart running / NULL */

/* mods of one world (Load list "Mods: ... Change"): ids of its gameplay set; set = remember another set for it
   (takes effect the next time it is loaded: the "Load it with them?" question then offers that set). */
int dsl_world_mods(const char *guid, const char **ids, int max);    /* count; an unknown world = the running set; 0 = vanilla */
int dsl_world_set_mods(const char *guid, const char *const *ids, int n);
void dsl_reg_note_loaded_world(void);                               /* LoadCampaign ran (distinguishes load vs New Game) */
int dsl_reg_apply_newgame_last(const char *const *ids, int n, const char *settings_lines, char *why, size_t cap);

/* last new-game mod configuration (ui/dsl_newgame.c, persisted in <data>/Mods/newgame.json) */
int dsl_newgame_last_mods(const char **ids, int max);               /* count; -1 = never recorded */
int dsl_newgame_last_settings(char *out, size_t cap);               /* '\n'-joined "<mod>/<set>@<v>"; returns length */
int dsl_newgame_last_differs(void);                                 /* 1 = recorded last_mods/settings differ from running set */
int dsl_newgame_save_last_mods(const char *const *ids, int n, const char *settings_lines);
void dsl_newgame_record_current(void);                              /* record currently enabled mods + running settings */
void dsl_win_open_newgame(void) __attribute__((weak));              /* Mods window opened from New Game [Change] */

/* crash reports (dsl_crash.c): -2 = not in this start, -1 = not asked yet, 0 = no, 1 = yes */
int dsl_crash_consent(void);
void dsl_crash_set_consent(int yes);
const char *dsl_crash_privacy_url(void);
/* mod settings (src/dsl_settings.c; mod.json "settings", SDK API 5). i = the setting's index in its mod's list. */
enum { DSL_SET_TOGGLE = 0, DSL_SET_INT = 1, DSL_SET_CHOICE = 2 };
typedef struct DSLSettingInfo {
    const char *id, *label, *help;               /* texts in the current language (help "" = none) */
    int type, gameplay;                          /* gameplay 1: changes apply with Apply; 0 (local): at once */
    int min, max, step, nchoices, dflt;          /* toggle 0..1, choice 0..nchoices-1 (dflt = index) */
    int number;                                  /* int with mod.json "input": "number": a typed field, not a slider */
} DSLSettingInfo;
int dsl_settings_count(const char *mod);                         /* declared settings of that mod (0 = no Settings button) */
const DSLSettingInfo *dsl_settings_at(const char *mod, int i);
const char *dsl_settings_choice_label(const char *mod, int i, int c);
void dsl_settings_value_label(const char *mod, int i, int v, char *out, size_t cap);   /* On / Off, the number, the choice */
int dsl_settings_value(const char *mod, int i);                  /* what the page shows (a gameplay draft or the value) */
int dsl_settings_running(const char *mod, int i);                /* the value this game runs with */
int dsl_settings_parse(const char *mod, int i, const char *text, int *out);   /* number field text: 0 ok, -1 refused */
int dsl_settings_set(const char *mod, int i, int v);             /* local: saved + live; gameplay: draft for Apply */
int dsl_settings_pending(const char *mod);                       /* gameplay drafts not applied (mod NULL = all mods) */
void dsl_settings_undo(void);                                    /* drop the gameplay drafts */
int dsl_settings_changes(char *out, size_t cap);                 /* "Label: value, ..." of the drafts; returns how many */
/* multiplayer "Get the host's mods": the host's "<mod>/<setting>@<value>" lines become the drafts (the next Apply
   starts with them). Returns how many values were taken. */
int dsl_settings_take_lines(const char *lines);

/* ---- provided by L2 (loader/ui); weak in L1 */
void dsl_win_init(void) __attribute__((weak));            /* after il2cpp_init, once */
void dsl_win_open(const char *tab_id) __attribute__((weak));  /* NULL = Mods tab; from the title button / menu_open */
void dsl_win_close(void) __attribute__((weak));
int dsl_win_is_open(void) __attribute__((weak));
void dsl_win_frame(void) __attribute__((weak));           /* every frame from L1's tick (main thread) */
/* Mods tab bound to one world (from its "Change"): switches show that world's set; the Apply button reads "Save for
   this world" and calls dsl_world_set_mods. Missing: L1 opens the normal Mods tab. */
void dsl_win_open_world(const char *guid, const char *world_name) __attribute__((weak));
void dsl_win_relang(void) __attribute__((weak));               /* the game's language changed: an open window is built again */
