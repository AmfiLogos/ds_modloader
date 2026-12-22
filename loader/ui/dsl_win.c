// dsl_win.c - the Mods window (work package L2, ~/ds_multiplayer/research/MASTER_PLAN.md; owner 2026-10-15: "the mods
// is fine and save these mods as group. I would want a tab just to control the mods"; logo: Mud Slogel idle).
//
// Contract: ../src/dsl_menu.h (lane L1 owns it). L1 gives the widget kit (DSLUi, game-style clones), the mod list,
// groups, Apply (soft restart) and the module tabs; this file draws the window with that kit only:
//   title band with the Mud Slogel idle animation, the tab strip (Mods first, then the module tabs by order),
//   the Mods tab (one switch per mod, "Save these mods as a group", the groups, Undo changes, Apply),
//   module tabs (their open / update / close / can_close), Esc and X close the window.
// Built when it opens, destroyed when it closes. Shared C: no game address, Unity calls by name (dsl_internal.h).
//
// Test only: DSL_UI_TEST=<dir> runs one command at a time from <dir>/cmd.json (open / close / click / type / state /
// shot) and answers in <dir>/result.json. "click" calls the named control's own callback (the kit's click path is
// lane L1's test); shots are the game's own frame (ScreenCapture) as PNG.
#include "../src/dsl_internal.h"
#include "../src/dsl_menu.h"
#include "dsl_win_assets.h"
#include "dsl_modtags.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#include <shellapi.h>
#define mkdir_(p) _mkdir(p)
#else
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#define mkdir_(p) mkdir(p, 0755)
#endif

typedef void *Obj;
#define CALL(mi, R, ...) ((R (*)(__VA_ARGS__, const void *))(*(void **)(mi)))
#define CALL0(mi, R) ((R (*)(const void *))(*(void **)(mi)))

#define WIN_W 1040.0f
#define WIN_H 720.0f
#define BAND_H 88.0f
#define TAB_Y 100.0f
#define TAB_W 176.0f
#define TAB_H 40.0f
#define BODY_Y 156.0f
#define GOLD 0xD9BE8FFFu
#define SUB 0xA69085FFu
#define WARN 0xEA9F3DFFu

static const DSLUi *U;
/* dsl_reg.c: the scene (1 title, 2 world) and the switches for the prewarm (n < 0 = drop) */
int dsl_reg_scene(void);
void dsl_mods_draft(const char *const *ids, int n);
static int read_only;                                                  /* in a world: mods change only at the title (owner #10) */
static int is_open, want_open, cur = -1, ntabs_shown;
static char want_tab[48];
static DSLObj w_back, w_win, w_body, w_tab[17], w_mark, w_slogel[SLOGEL_FRAMES];
static int slogel_shown = -1;
static char slogel_dir[1100];

/* ---------------------------------------------------------------- Unity by name (time, shot, flat panels) */
static void *m_time, *m_shot, *m_png, *m_destroy,
            *m_go_get, *m_img_sprite, *m_gr_color, *k_image;
static void *(*x_get_methods)(void *, void **); static const char *(*x_mname)(void *); static uint32_t (*x_pcount)(void *);
static void *(*x_param)(void *, uint32_t); static char *(*x_tname)(void *); static void (*x_free)(void *);
static void *(*x_class_type)(void *); static void *(*x_type_obj)(void *);
/* a method by name + parameter types (overloads with the same argument count), e.g. "System.Type" */
static void *mth_sig(const char *ns, const char *k, const char *m, int argc, const char *sig) {
    void *c = dsl_find_class(ns, k), *it = NULL, *mi;
    while (c && x_get_methods && (mi = x_get_methods(c, &it))) {
        if (strcmp(x_mname(mi), m) || (int)x_pcount(mi) != argc) continue;
        char got[256] = ""; size_t o = 0;
        for (int i = 0; i < argc && o < sizeof got; i++) { char *t = x_tname(x_param(mi, (uint32_t)i)); o += (size_t)snprintf(got + o, sizeof got - o, "%s%s", i ? "," : "", t ? t : "?"); if (t && x_free) x_free(t); }
        if (!strcmp(got, sig)) return mi;
    }
    dsl_log("win: %s.%s.%s(%s) not found", ns, k, m, sig);
    return NULL;
}
static void *mth(const char *ns, const char *k, const char *m, int argc) {
    void *c = dsl_find_class(ns, k), *mi = c ? dsl_find_method(c, m, argc) : NULL;
    if (!mi) dsl_log("win: %s.%s.%s/%d not found", ns, k, m, argc);
    return mi;
}
static void unity_init(void) {
    m_time = mth("UnityEngine", "Time", "get_realtimeSinceStartup", 0);
    *(void **)&x_get_methods = dsl_il2cpp_fn("il2cpp_class_get_methods"); *(void **)&x_mname = dsl_il2cpp_fn("il2cpp_method_get_name");
    *(void **)&x_pcount = dsl_il2cpp_fn("il2cpp_method_get_param_count"); *(void **)&x_param = dsl_il2cpp_fn("il2cpp_method_get_param");
    *(void **)&x_tname = dsl_il2cpp_fn("il2cpp_type_get_name"); *(void **)&x_free = dsl_il2cpp_fn("il2cpp_free");
    *(void **)&x_class_type = dsl_il2cpp_fn("il2cpp_class_get_type"); *(void **)&x_type_obj = dsl_il2cpp_fn("il2cpp_type_get_object");
    m_go_get = mth_sig("UnityEngine", "Component", "GetComponent", 1, "System.Type");
    m_img_sprite = mth("UnityEngine.UI", "Image", "set_sprite", 1); m_gr_color = mth("UnityEngine.UI", "Graphic", "set_color", 1);
    k_image = dsl_find_class("UnityEngine.UI", "Image");
}
static Obj comp_of(Obj any_comp, void *k) {                           /* GetComponent(typeof(k)) */
    if (!any_comp || !k || !m_go_get || !x_class_type || !x_type_obj) return NULL;
    return CALL(m_go_get, Obj, Obj, Obj)(any_comp, x_type_obj(x_class_type(k)), m_go_get);
}
typedef struct { float r, g, b, a; } Col;
/* a kit panel as a flat colour (no frame sprite): backdrop, bands, lines, markers */
static DSLObj flat(DSLObj panel, uint32_t c) {
    Obj im = comp_of(panel, k_image);
    if (im && m_img_sprite && m_gr_color) {
        CALL(m_img_sprite, void, Obj, Obj)(im, NULL, m_img_sprite);
        CALL(m_gr_color, void, Obj, Col)(im, (Col){ (c >> 24) / 255.f, (c >> 16 & 255) / 255.f, (c >> 8 & 255) / 255.f, (c & 255) / 255.f }, m_gr_color);
    }
    return panel;
}
static double now_s(void) { return m_time ? CALL0(m_time, float)(m_time) : 0; }

/* ---------------------------------------------------------------- test registry: named controls */
typedef struct { char name[80]; DSLObj w; dsl_ui_cb cb; void *ud; int kind; char text[160]; } Reg;   /* kind 0 button, 1 toggle, 2 field, 3 text, 4 value row, 5 slider, 6 number field */
#define NREG 384
static Reg reg[NREG]; static int nreg;
static DSLObj named(DSLObj w, int kind, const char *name, dsl_ui_cb cb, void *ud, const char *text) {
    if (!w || nreg >= NREG) return w;
    Reg *r = &reg[nreg++]; memset(r, 0, sizeof *r);
    snprintf(r->name, sizeof r->name, "%s", name); r->w = w; r->cb = cb; r->ud = ud; r->kind = kind;
    snprintf(r->text, sizeof r->text, "%s", text ? text : "");
    return w;
}
static void set_text(DSLObj w, const char *s) {
    U->set_text(w, s);
    for (int i = 0; i < nreg; i++) if (reg[i].w == w) snprintf(reg[i].text, sizeof reg[i].text, "%s", s);
}
static void unreg_all(void) { nreg = 0; }
/* the Import window (ui/dsl_pack.c) registers its controls here ("pack-..."): a name again = the same entry */
DSLObj dsl_win_named(DSLObj w, int kind, const char *name, dsl_ui_cb cb, void *ud, const char *text) {
    for (int i = 0; i < nreg; i++) if (!strcmp(reg[i].name, name)) {
        reg[i].w = w; reg[i].cb = cb; reg[i].ud = ud; reg[i].kind = kind; snprintf(reg[i].text, sizeof reg[i].text, "%s", text ? text : ""); return w; }
    return named(w, kind, name, cb, ud, text);
}
void dsl_win_named_text(DSLObj w, const char *text) { for (int i = 0; i < nreg; i++) if (w && reg[i].w == w) snprintf(reg[i].text, sizeof reg[i].text, "%s", text ? text : ""); }
void dsl_win_named_drop(const char *prefix) { size_t n = strlen(prefix); for (int i = 0; i < nreg; i++) if (!strncmp(reg[i].name, prefix, n)) reg[i].w = NULL; }

/* ---------------------------------------------------------------- the Mods tab */
#define NM 64
static struct { const DSLModInfo *m; int on, base; DSLObj row, warn, allw; } mods[NM]; static int nmods;   /* base: running set, or the world's; warn: save warning line (owner item 9); allw: a fix's "On in all worlds" */
static struct { const DSLModInfo *m; int on; } gmods[NM]; static int ngmods;   /* read-only global mods shown in world_mode (client mods, launcher features, active custom difficulty) */
static int world_mode, newgame_origin; static char world_guid[80], world_name[120];   /* Mods tab bound to one world (Load list "Change"), or opened from New Game [Change] */
static DSLObj m_status, m_apply, m_undo, m_save, m_field, m_fsave, m_fcancel, m_glist, m_gmark, m_gnone, m_share, m_import;
static DSLObj g_row[32], g_del[32]; static int ng_rows, naming, applying, applying_seen_busy;
static double applying_t;
static char carry_note[600];                                           /* shown when the window opens (failed Apply, boot guard) */
static int slogel_files(void);
static void destroy_all(void);
static void keep_switches(void);
static void mods_tab_reload(void);
static void settings_values(void);
static void num_commit_all(int quiet);
static char m_note[600];                                               /* last refusal / failure, cleared by a change */
static float m_lw, m_rw, m_rx;

static int m_tab;                                                      /* Mods window tab: 0 Game mods, 1 Fixes, 2 Launcher mods (owner 2026-10-20, 2026-10-24) */
static DSLObj m_sub[3];                                                /* the three tab buttons in the window's tab strip (title, not world) */
static int tab_of(const DSLModInfo *m) { return m->feature ? 2 : m->fix ? 1 : 0; }
/* a world's Mods window (owner 2026-10-24): "Show only active mods" under the status line, on by default; the choice is
   kept in <data>/Mods/modswin.json. The rows are filtered when the window opens and when the toggle changes, never on a
   switch (a row never goes from under the click). */
static int w_active_only = -1;
static int active_only(void) {
    if (w_active_only >= 0) return w_active_only;
    w_active_only = 1;
    char p[1300]; snprintf(p, sizeof p, "%s/modswin.json", dsl_reg_data_dir());
    FILE *f = fopen(p, "rb"); if (!f) return w_active_only;
    char b[1024]; size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0;
    JNode *j = json_parse(b), *v = json_get(j, "world_active_only");
    if (v && v->t == JN_BOOL) w_active_only = v->b != 0;
    json_free(j);
    return w_active_only;
}
static void active_only_save(void) {
    char p[1300], tmp[1340]; snprintf(p, sizeof p, "%s/modswin.json", dsl_reg_data_dir()); snprintf(tmp, sizeof tmp, "%s.tmp", p);
    FILE *f = fopen(tmp, "w"); int bad = !f || fprintf(f, "{\"world_active_only\": %s}\n", w_active_only ? "true" : "false") < 0;
    if (f) bad |= fclose(f) != 0;
    if (bad || rename(tmp, p)) dsl_log("win: %s not saved", p);
}
static char set_page[64];                                              /* the Settings page of this mod is open ("" = the list) */
static size_t cols_at(const char *s, int cols);
static int stale(int i) { return !world_mode && mods[i].on && mods[i].base && dsl_mod_stale(mods[i].m->id); }   /* a pack import replaced its files */
static int changed(void) {
    for (int i = 0; i < nmods; i++) if (mods[i].on != mods[i].base || stale(i)) return 1;
    return !world_mode && dsl_settings_pending(NULL) > 0;              /* a gameplay setting waits for Apply */
}
static void draft(void) {                                              /* unapplied changes: the loader prewarms that set */
    if (world_mode || read_only || applying) return;
    if (!changed()) { dsl_mods_draft(NULL, -1); return; }
    const char *ids[NM]; int n = 0;
    for (int i = 0; i < nmods; i++) if (mods[i].on) ids[n++] = mods[i].m->id;
    dsl_mods_draft(ids, n);
}
static int group_is_current(int g) {
    const char *ids[NM]; int n = dsl_group_mods(g, ids, NM);
    for (int i = 0; i < nmods; i++) {
        if (dsl_mod_is_difficulty(mods[i].m->id)) continue;            /* no switch: never part of a group */
        int in = 0; for (int k = 0; k < n; k++) if (!strcmp(ids[k], mods[i].m->id)) in = 1;
        if (in != mods[i].on) return 0;
    }
    const char *gs = dsl_group_settings(g);                            /* a mod pack's group: its settings too */
    return !gs || !*gs || world_mode || dsl_settings_lines_match(gs);
}
static void mods_sync(void) {
    for (int i = 0; i < nmods; i++) {
        if (mods[i].row) U->toggle_set(mods[i].row, mods[i].on);       /* NULL: the mod is on the other tab */
        if (!mods[i].warn) continue;
        U->set_active(mods[i].warn, mods[i].on);                       /* test state: the line's text only while it shows */
        for (int k = 0; k < nreg; k++) if (reg[k].w == mods[i].warn) {
            if (!mods[i].on) reg[k].text[0] = 0;
            else { const char *one = mods[i].m->id; int dsl_save_warning(const char *const *, int, char *, size_t); dsl_save_warning(&one, 1, reg[k].text, sizeof reg[k].text); }
        }
    }
    const char *busy = dsl_busy_reason();
    int ch = changed();
    char s[600];
    if (read_only) snprintf(s, sizeof s, "%s", TR("Go back to the title screen to change mods."));
    else if (applying) snprintf(s, sizeof s, "%s", TR("Applying mods..."));
    else if (m_note[0]) snprintf(s, sizeof s, "%s", m_note);
    else if (busy && ch && !world_mode) snprintf(s, sizeof s, TR("Mods cannot change now: %s"), busy);
    else if (!ch && world_mode) snprintf(s, sizeof s, "%s", TR("Switch mods on or off, then Save. The world loads with these mods."));
    else if (!ch) snprintf(s, sizeof s, "%s", TR("Switch mods on or off, then Apply."));
    else {
        char list[500] = "", one[200], t[500]; int k = 0;
        for (int i = 0; i < nmods; i++) if (mods[i].on != mods[i].base || stale(i)) {
            if (mods[i].on == mods[i].base) snprintf(one, sizeof one, TR("%s new version"), mods[i].m->name);
            else snprintf(one, sizeof one, mods[i].on ? TR("%s on") : TR("%s off"), mods[i].m->name);
            if (k++) { snprintf(t, sizeof t, TR("%s, %s"), list, one); snprintf(list, sizeof list, "%s", t); }
            else snprintf(list, sizeof list, "%s", one);
        }
        char sc[400];
        if (!world_mode && dsl_settings_changes(sc, sizeof sc)) {
            if (k++) { snprintf(t, sizeof t, TR("%s, %s"), list, sc); snprintf(list, sizeof list, "%s", t); }
            else snprintf(list, sizeof list, "%s", sc);
        }
        /* many changes (a group picked): the list is cut so the line keeps to its three lines over Undo / Apply (it ran
           past the window's bottom edge) */
        size_t c = cols_at(list, 140);
        if (c < strlen(list)) { size_t sp = c; while (sp + 24 > c && sp > 0 && list[sp] != ' ') sp--; if (list[sp] == ' ') c = sp;
                                snprintf(list + c, sizeof list - c, " \xE2\x80\xA6"); }
        snprintf(s, sizeof s, world_mode ? TR("Changes: %s. Save for this world to keep them.") : TR("Changes: %s. Apply to use them."), list);
    }
    dsi_utf8_fix_end(s);
    set_text(m_status, s);
    int pk = dsl_pack_state(NULL, NULL, 0, NULL, 0), pk_busy = pk >= 1 && pk <= 3;   /* a pack import installs files: no Apply now */
    U->set_enabled(m_apply, ch && (world_mode || !busy) && !applying && !read_only && !pk_busy);
    U->set_enabled(m_undo, ch && !applying && !read_only);
    U->set_enabled(m_save, !applying && !read_only);
    if (m_import) U->set_enabled(m_import, !applying && !read_only);
    if (m_share) U->set_enabled(m_share, !applying);
    for (int i = 0; i < nmods; i++) {
        if (mods[i].row) U->set_enabled(mods[i].row, !applying && !read_only);
        if (mods[i].allw) U->set_enabled(mods[i].allw, !applying && !read_only);
    }
    void settings_sync(void); settings_sync();
    for (int g = 0; g < ng_rows; g++) { U->set_enabled(g_row[g], !read_only); U->set_enabled(g_del[g], !read_only); }
    int cur_g = -1;
    for (int g = 0; g < ng_rows; g++) if (group_is_current(g)) { cur_g = g; break; }
    if (m_gmark) { U->set_active(m_gmark, cur_g >= 0); if (cur_g >= 0) U->place(m_gmark, 0, cur_g * 48.0f + 4, 4, 32); }
}
/* the switch rule (owner 2026-11-02, tModLoader study idea 5; src/dsl_deps.h dsl_deps_turn_on / _off): ON turns on
   what the mod requires (recursive) and names what is not installed; OFF asks to turn off the mods that need it */
static char dq_ids[NM][64]; static int ndq;                            /* the mods the question would turn off */
static void switch_set(int i, int on) {
    mods[i].on = on;
    for (int k = 0; k < nreg; k++) if (reg[k].w && reg[k].w == mods[i].row) snprintf(reg[k].text, sizeof reg[k].text, "%s", on ? "on" : "off");
}
static void dep_off_yes(void *ud, DSLObj w) {
    (void)ud; (void)w;
    for (int q = 0; q < ndq; q++) for (int i = 0; i < nmods; i++) if (!strcmp(mods[i].m->id, dq_ids[q])) switch_set(i, 0);
    dsl_log("win: %d mod(s) that need it turned off too", ndq);
    ndq = 0; mods_sync(); draft();
}
static void dep_off_no(void *ud, DSLObj w) { (void)ud; (void)w; dsl_log("win: the mods that need it stay on"); ndq = 0; }
static void deps_after_switch(int i) {
    const char *on_ids[NM * 2]; int n = 0;
    for (int k = 0; k < nmods; k++) if (mods[k].on) on_ids[n++] = mods[k].m->id;
    for (int k = 0; k < dsl_mods_count() && n < NM * 2; k++) { const DSLModInfo *m = dsl_mods_at(k); if (m && m->hidden && m->enabled) on_ids[n++] = m->id; }
    static char out[NM][64], miss[8][96]; int nmiss = 0;
    int c = dsl_deps_switch(mods[i].m->id, on_ids, n, out, NM, miss, &nmiss, 8);
    char list[400] = "", t[500];
    if (mods[i].on) {
        for (int q = 0; q < c; q++) for (int k = 0; k < nmods; k++) if (!strcmp(mods[k].m->id, out[q]) && !mods[k].on) {
            switch_set(k, 1);
            if (list[0]) { snprintf(t, sizeof t, TR("%s, %s"), list, mods[k].m->name); snprintf(list, sizeof list, "%s", t); } else snprintf(list, sizeof list, "%s", mods[k].m->name);
        }
        if (nmiss) {                                                   /* not installed: said, nothing else changes */
            char ml[300] = ""; for (int q = 0; q < nmiss; q++) { if (q) strlcat(ml, ", ", sizeof ml); strlcat(ml, miss[q], sizeof ml); }
            snprintf(m_note, sizeof m_note, TR("%s needs %s, which is not installed."), mods[i].m->name, ml);
        } else if (list[0]) snprintf(m_note, sizeof m_note, TR("Also turned on: %s (needed by %s)."), list, mods[i].m->name);
        dsi_utf8_fix_end(m_note);
        return;
    }
    ndq = 0;
    for (int q = 0; q < c; q++) for (int k = 0; k < nmods; k++) if (!strcmp(mods[k].m->id, out[q]) && mods[k].on && ndq < NM) {
        snprintf(dq_ids[ndq++], 64, "%s", mods[k].m->id);
        if (list[0]) { snprintf(t, sizeof t, TR("%s, %s"), list, mods[k].m->name); snprintf(list, sizeof list, "%s", t); } else snprintf(list, sizeof list, "%s", mods[k].m->name);
    }
    if (!ndq) return;
    char q[600];
    if (ndq == 1) snprintf(q, sizeof q, TR("%s needs %s and does not run without it. Turn %s off too?"), list, mods[i].m->name, list);
    else snprintf(q, sizeof q, TR("These mods need %s and do not run without it: %s. Turn them off too?"), mods[i].m->name, list);
    dsi_utf8_fix_end(q);
    U->notice(q, TR("Turn off"), TR("Keep on"), dep_off_yes, dep_off_no, NULL);
}
static void mod_change(void *ud, DSLObj w) {
    int i = (int)(intptr_t)ud;
    mods[i].on = U->toggle_get(w);
    m_note[0] = 0;
    for (int k = 0; k < nreg; k++) if (reg[k].w == w) snprintf(reg[k].text, sizeof reg[k].text, "%s", mods[i].on ? "on" : "off");
    deps_after_switch(i);
    mods_sync(); draft();
}
/* a fix's "On in all worlds" (Fixes tab): saved at once (it changes the set of every world that did not turn the fix off).
   Ticked: the fix's own switch goes on too (waits for Apply), so new worlds start with it. */
static void allw_change(void *ud, DSLObj w) {
    int i = (int)(intptr_t)ud, on = U->toggle_get(w) != 0;
    if (dsl_fix_set_all_worlds(mods[i].m->id, on)) { U->toggle_set(w, !on); on = !on; snprintf(m_note, sizeof m_note, "%s", TR("The setting could not be saved.")); }
    else {
        m_note[0] = 0;
        if (on && !mods[i].on) {
            mods[i].on = 1;
            for (int k = 0; k < nreg; k++) if (reg[k].w && reg[k].w == mods[i].row) snprintf(reg[k].text, sizeof reg[k].text, "on");
        }
    }
    for (int k = 0; k < nreg; k++) if (reg[k].w == w) snprintf(reg[k].text, sizeof reg[k].text, "%s", on ? "on" : "off");
    dsl_log("win: fix %s: %s in all worlds", mods[i].m->id, on ? "on" : "not on");
    mods_sync(); draft();
}
static void groups_build(void);
static void group_pick(void *ud, DSLObj w) {
    (void)w; int g = (int)(intptr_t)ud;
    const char *ids[NM]; int n = dsl_group_mods(g, ids, NM);
    for (int i = 0; i < nmods; i++) { int in = 0; for (int k = 0; k < n; k++) if (!strcmp(ids[k], mods[i].m->id)) in = 1; mods[i].on = in && !dsl_mod_is_difficulty(mods[i].m->id); }
    m_note[0] = 0;
    const char *gs = dsl_group_settings(g);                            /* a mod pack's group: its gameplay values become the drafts */
    if (gs && *gs && !world_mode) { dsl_settings_undo(); int k = dsl_settings_take_lines(gs); settings_values(); dsl_log("win: group %s: %d setting value(s) taken", dsl_group_name(g), k); }
    dsl_log("win: group %s chosen", dsl_group_name(g));
    if (world_mode && active_only()) { keep_switches(); mods_tab_reload(); return; }   /* the list shows the group's mods */
    mods_sync(); draft();
}
static char del_name[80];
static void del_ok(void *ud, DSLObj w) {
    (void)ud; (void)w;
    if (dsl_group_delete(del_name)) snprintf(m_note, sizeof m_note, "%s", TR("The group could not be deleted."));
    else dsl_log("win: group %s deleted", del_name);
    groups_build(); mods_sync();
}
static void del_click(void *ud, DSLObj w) {
    (void)w; int g = (int)(intptr_t)ud;
    snprintf(del_name, sizeof del_name, "%s", dsl_group_name(g));
    char q[200]; snprintf(q, sizeof q, TR("Delete the group \"%s\"? The mods stay installed."), del_name); dsi_utf8_fix_end(q);
    U->notice(q, TR("Delete"), TR("Cancel"), del_ok, NULL, NULL);
}
static void groups_build(void) {
    for (int g = 0; g < ng_rows; g++) { U->destroy(g_row[g]); U->destroy(g_del[g]); }
    for (int k = 0; k < nreg; k++) if (!strncmp(reg[k].name, "group:", 6) || !strncmp(reg[k].name, "group-del:", 10)) reg[k].w = NULL;
    ng_rows = dsl_groups_count(); if (ng_rows > 32) ng_rows = 32;
    for (int g = 0; g < ng_rows; g++) {
        const char *ids[NM]; int n = dsl_group_mods(g, ids, NM);
        char lb[120], nm[100], tip[600] = ""; size_t o = 0;
        snprintf(lb, sizeof lb, "%s (%d)", dsl_group_name(g), n);
        for (int k = 0; k < n && o < sizeof tip; k++) {
            const char *show = ids[k];
            for (int i = 0; i < nmods; i++) if (!strcmp(mods[i].m->id, ids[k])) show = mods[i].m->name;
            o += (size_t)snprintf(tip + o, sizeof tip - o, "%s%s", k ? ", " : "", show);
        }
        g_row[g] = U->button(m_glist, 10, g * 48.0f, m_rw - 70, 40, lb, group_pick, (void *)(intptr_t)g);
        snprintf(nm, sizeof nm, "group:%s", dsl_group_name(g)); named(g_row[g], 0, nm, group_pick, (void *)(intptr_t)g, lb);
        const char *gs = dsl_group_settings(g); int nset = gs && *gs ? 1 : 0; for (const char *c = gs; c && *c; c++) nset += *c == '\n';
        if (nset && o < sizeof tip) { char sc[80]; snprintf(sc, sizeof sc, TRN("%d setting", "%d settings", nset), nset); snprintf(tip + o, sizeof tip - o, " (+ %s)", sc); }
        U->tooltip(g_row[g], dsl_group_name(g), n ? tip : TR("No mods: the game without mods."));
        g_del[g] = U->button(m_glist, m_rw - 54, g * 48.0f, 40, 40, "x", del_click, (void *)(intptr_t)g);
        snprintf(nm, sizeof nm, "group-del:%s", dsl_group_name(g)); named(g_del[g], 0, nm, del_click, (void *)(intptr_t)g, "x");
        U->tooltip(g_del[g], NULL, TR("Delete this group"));
    }
    U->scroll_height(m_glist, ng_rows * 48.0f);
    if (!m_gmark) m_gmark = flat(U->panel(m_glist, 0, 4, 4, 32, 0), GOLD);
    if (m_gnone) U->set_active(m_gnone, ng_rows == 0);
    else U->place(m_gmark, 0, 4, 4, 32);
}
static void naming_show(int on);
static void naming_esc(void *ud) { (void)ud; naming_show(0); }
static void naming_show(int on) {
    naming = on;
    U->set_active(m_field, on); U->set_active(m_fsave, on); U->set_active(m_fcancel, on); U->set_active(m_save, !on);
    if (on) { U->field_set(m_field, ""); for (int k = 0; k < nreg; k++) if (reg[k].w == m_field) reg[k].text[0] = 0; }
    if (on) U->esc_push(m_field, naming_esc, NULL, DSL_ESC_EDIT);      /* Escape = Cancel, also while typing the name */
    else U->esc_drop(m_field);
}
static void save_click(void *ud, DSLObj w) { (void)ud; (void)w; naming_show(1); }
static void fcancel_click(void *ud, DSLObj w) { (void)ud; (void)w; naming_show(0); }
static void fsave_click(void *ud, DSLObj w) {
    (void)ud; (void)w;
    char name[80]; U->field_get(m_field, name, sizeof name);
    size_t a = 0, b = strlen(name); while (name[a] == ' ') a++; while (b > a && name[b - 1] == ' ') b--;
    memmove(name, name + a, b - a); name[b - a] = 0;
    if (!name[0]) return;                                              /* no name: the field stays open */
    const char *ids[NM]; int n = 0;
    for (int i = 0; i < nmods; i++) if (mods[i].on) ids[n++] = mods[i].m->id;
    if (dsl_group_save(name, ids, n)) snprintf(m_note, sizeof m_note, "%s", TR("The group could not be saved."));
    else { m_note[0] = 0; dsl_log("win: group %s saved (%d mods)", name, n); }
    naming_show(0);
    groups_build(); mods_sync();
}
/* Share (owner 2026-11-02, mod packs): the switches that are on (gameplay mods, exact versions) + the gameplay values
   the next Apply uses, as a short code on the clipboard; a group that matches the switches gives its name */
static void share_click(void *ud, DSLObj w) {
    (void)ud; (void)w;
    num_commit_all(1);
    const char *ids[NM]; int n = 0, cur_g = -1;
    for (int i = 0; i < nmods; i++) if (mods[i].on) ids[n++] = mods[i].m->id;
    for (int g = 0; g < ng_rows; g++) if (group_is_current(g)) { cur_g = g; break; }
    static char code[24000]; char why[400] = "";
    int k = dsl_pack_code(ids, n, cur_g >= 0 ? dsl_group_name(cur_g) : "", code, sizeof code, why, sizeof why);
    if (k < 0) snprintf(m_note, sizeof m_note, "%s", why);
    else if (k == 0) snprintf(m_note, sizeof m_note, "%s", TR("No game mods are on. Turn on the mods you want to share, then click Share."));
    else {
        dsl_pack_clip_set(code);
        snprintf(m_note, sizeof m_note, TRN("Mod pack code copied (%d mod). Paste it in a chat. Your friends click Import in their Mods window.",
                                            "Mod pack code copied (%d mods). Paste it in a chat. Your friends click Import in their Mods window.", k), k);
        dsl_log("win: Share: %d mod(s)%s%s, %zu characters", k, cur_g >= 0 ? ", group " : "", cur_g >= 0 ? dsl_group_name(cur_g) : "", strlen(code));
    }
    dsi_utf8_fix_end(m_note);
    mods_sync();
}
static void import_click(void *ud, DSLObj w) { (void)ud; (void)w; num_commit_all(1); m_note[0] = 0; mods_sync(); dsl_pack_win_open(); }
/* "Open mods folder": the player's mods folder (Mac: ROOT/mods from the app, Windows: the loader's mods folder) */
static void folder_click(void *ud, DSLObj w) {
    (void)ud; (void)w;
    const char *d = getenv("DSML_USER_MODS_DIR"); if (!d || !*d) d = dsl_mods_dir();
    if (!d || !*d) return;
    mkdir_(d); dsl_log("win: open mods folder %s", d);
#ifdef _WIN32
    { wchar_t w[2048]; if (!dsl_u8_to_w(d, w, 2048)) ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL); }
#else
    pid_t pid; int st; char *av[] = { "/usr/bin/open", (char *)d, NULL };
    if (posix_spawn(&pid, av[0], NULL, NULL, av, environ) == 0) waitpid(pid, &st, 0);
#endif
}
/* crash reports (owner 2026-10-18, src/dsl_crash.c): the switch changes the answer of the first-start question */
static void crash_change(void *ud, DSLObj w) { (void)ud; dsl_crash_set_consent(U->toggle_get(w) != 0); }
/* Size keys (owner 2026-11-02: "No, just do press any key to capture."): a "Smaller" and a "Bigger" row; a click on the
   key = "Press a key...", the kit takes the next key press with the Ctrl / Shift / Alt held (Escape cancels), "Clear" =
   off. The kit holds the keys and the capture (dsl_ui_size_key_*); this window only shows them. */
static DSLObj m_szk_btn[2]; static int m_szk_shown = -1;
static void key_text(int k, int mods, char *out, size_t n) {         /* "Ctrl + -", "Shift + F5", "Ctrl + Keypad +" */
    char key[80];
    static const char *const kp[] = { ".", "/", "*", "-", "+", "", "=" };
    const char *nm = k == 32 ? TR("Space") : k == 8 ? TR("Backspace") : k == 9 ? TR("Tab") : k == 13 ? TR("Enter") : k == 19 ? TR("Pause")
                   : k == 127 ? TR("Delete") : k == 273 ? TR("Up arrow") : k == 274 ? TR("Down arrow") : k == 275 ? TR("Right arrow")
                   : k == 276 ? TR("Left arrow") : k == 277 ? TR("Insert") : k == 278 ? TR("Home") : k == 279 ? TR("End")
                   : k == 280 ? TR("Page Up") : k == 281 ? TR("Page Down") : NULL;
    if (k >= 97 && k <= 122) snprintf(key, sizeof key, "%c", k - 32);
    else if ((k >= 33 && k <= 64) || (k >= 91 && k <= 96) || (k >= 123 && k <= 126)) snprintf(key, sizeof key, "%c", k);
    else if (k >= 256 && k <= 265) snprintf(key, sizeof key, "%s %d", TR("Keypad"), k - 256);
    else if (k >= 266 && k <= 272) snprintf(key, sizeof key, "%s %s", TR("Keypad"), k == 271 ? TR("Enter") : kp[k - 266]);
    else if (k >= 282 && k <= 296) snprintf(key, sizeof key, "F%d", k - 281);
    else if (nm) snprintf(key, sizeof key, "%s", nm);
    else snprintf(key, sizeof key, "#%d", k);
#ifdef __APPLE__
    const char *alt = TR("Option");
#else
    const char *alt = TR("Alt");
#endif
    snprintf(out, n, "%s%s%s%s%s%s%s", mods & 1 ? TR("Ctrl") : "", mods & 1 ? " + " : "", mods & 2 ? TR("Shift") : "", mods & 2 ? " + " : "",
             mods & 4 ? alt : "", mods & 4 ? " + " : "", key);
}
static void szk_label(int w, char *out, size_t n) {
    int mods = 0, k = dsl_ui_size_key(w, &mods);
    if (dsl_ui_size_key_capturing() == w) snprintf(out, n, "%s", TR("Press a key..."));
    else if (!k) snprintf(out, n, "%s", TR("Off"));
    else key_text(k, mods, out, n);
}
static void szk_relabel(void) {                                        /* the window shows what the kit holds */
    m_szk_shown = dsl_ui_size_key_serial();
    for (int w = 0; w < 2; w++) if (m_szk_btn[w]) { char t[120]; szk_label(w, t, sizeof t); set_text(m_szk_btn[w], t); }
}
static void szk_click(void *ud, DSLObj w) { (void)w; dsl_ui_size_key_capture((int)(intptr_t)ud); szk_relabel(); }
static void szk_clear(void *ud, DSLObj w) { (void)w; dsl_ui_size_key_capture(-1); dsl_ui_size_key_set((int)(intptr_t)ud, 0, 0); szk_relabel(); }
/* Global settings (owner 2026-11-01: "add a global settings + save current options + reset all"; 2026-11-02, item 27: the
   saved layout = the "-" / "+" SIZES only, "Sizes only"): save the mod windows' sizes as the player's own layout; reset =
   back to those sizes (places stay), or with none saved to each mod's own place and 100 % */
static void lay_save_click(void *ud, DSLObj w) {
    (void)ud; (void)w; int n = dsl_ui_layout_save();
    U->notice(n < 0 ? TR("The layout could not be saved.") : TR("Sizes saved. \"Reset all\" now puts every mod window back to these sizes."), TR("OK"), NULL, NULL, NULL, NULL);
}
static void lay_reset_ok(void *ud, DSLObj w) { (void)ud; (void)w; dsl_ui_layout_reset(); }
static void lay_reset_click(void *ud, DSLObj w) {
    (void)ud; (void)w;
    U->notice(dsl_ui_layout_saved() ? TR("Put every mod window back to the size of your saved layout? The windows stay where they are.")
                                    : TR("Put every mod window back to its first place and size?"),
              TR("Reset all"), TR("Cancel"), lay_reset_ok, NULL, NULL);
}
int dsl_newgame_unlock_devastation(void);
int dsl_newgame_unlock_devastation_set(int on);
static void udev_change(void *ud, DSLObj w) {
    (void)ud; int on = U->toggle_get(w) != 0;
    if (dsl_newgame_unlock_devastation_set(on)) { U->toggle_set(w, !on); return; }
    for (int k = 0; k < nreg; k++) if (reg[k].w == w) snprintf(reg[k].text, sizeof reg[k].text, "%s", on ? "on" : "off");
}
static void privacy_click(void *ud, DSLObj w) {
    (void)ud; (void)w;
    const char *u = dsl_crash_privacy_url(); dsl_log("win: open the privacy note %s", u);
#ifdef _WIN32
    { wchar_t wu[512]; if (!dsl_u8_to_w(u, wu, 512)) ShellExecuteW(NULL, L"open", wu, NULL, NULL, SW_SHOWNORMAL); }
#else
    pid_t pid; int st; char *av[] = { "/usr/bin/open", (char *)u, NULL };
    if (posix_spawn(&pid, av[0], NULL, NULL, av, environ) == 0) waitpid(pid, &st, 0);
#endif
}
static void settings_values(void);
static void undo_click(void *ud, DSLObj w) {
    (void)ud; (void)w;
    for (int i = 0; i < nmods; i++) mods[i].on = mods[i].base;
    dsl_settings_undo(); settings_values();
    m_note[0] = 0;
    if (world_mode && active_only()) { keep_switches(); mods_tab_reload(); return; }   /* the list shows the world's mods again */
    mods_sync(); draft();
}
static void num_commit_all(int quiet);
static void apply_click(void *ud, DSLObj w) {
    (void)ud; (void)w;
    num_commit_all(1);
    if (!changed() || applying || read_only) return;
    const char *ids[NM]; int n = 0;
    for (int i = 0; i < nmods; i++) if (mods[i].on) ids[n++] = mods[i].m->id;
    if (world_mode) {                                                  /* no restart: the world remembers its set */
        if (dsl_world_set_mods(world_guid, ids, n)) snprintf(m_note, sizeof m_note, "%s", TR("The mods for this world could not be saved."));
        else { for (int i = 0; i < nmods; i++) mods[i].base = mods[i].on; snprintf(m_note, sizeof m_note, world_name[0] ? TR("Saved. %s loads with these mods.") : TR("Saved. This world loads with these mods."), world_name); dsi_utf8_fix_end(m_note); }
        dsl_log("win: world %s: %d mods saved", world_guid, n);
        mods_sync(); return;
    }
    char why[300] = "";
    if (newgame_origin) {
        static char sl[16384]; sl[0] = 0;
        for (int i = 0; i < n; i++) {
            char one[4096];
            if (dsl_settings_lines_edit(ids[i], one, sizeof one) > 0 && one[0]) {
                if (sl[0]) strlcat(sl, "\n", sizeof sl);
                strlcat(sl, one, sizeof sl);
            }
        }
        dsl_newgame_save_last_mods(ids, n, sl);
    }
    dsl_soft_reopen_request(newgame_origin ? "newgame" : "mods");      /* the new game opens the caller again (handoff) */
    if (dsl_apply_mods(ids, n, why, sizeof why)) { dsl_soft_reopen_request(NULL); snprintf(m_note, sizeof m_note, TR("The mods did not change: %s"), why[0] ? why : TR("the game did not allow the change")); dsi_utf8_fix_end(m_note); mods_sync(); return; }
    newgame_origin = 0;
    applying = 1; applying_seen_busy = 0; applying_t = now_s(); m_note[0] = 0;
    dsl_log("win: Apply: %d mods, soft restart started: the window closes (the loading screen covers the screen)", n);
    destroy_all();                                                     /* the game's loading screen must be on top */
}
/* new mod packages (ui/dsl_pkg.c): looked for when the Mods tab opens and with "Refresh"; switches the player already
   changed are kept across the rebuild */
int dsl_pkg_refresh(char *fail, size_t fcap);
static char keep_ids[NM][64]; static int keep_on[NM], nkeep = -1;
static void mods_tab_reload(void);
static void refresh_note(int n, const char *fail) {
    if (fail[0]) snprintf(m_note, sizeof m_note, "%s", fail);
    else if (n > 0) snprintf(m_note, sizeof m_note, TRN("Found %d new mod. Turn it on, then click Apply.", "Found %d new mods. Turn them on, then click Apply.", n), n);
}
static void refresh_click(void *ud, DSLObj w) {
    (void)ud; (void)w;
    nkeep = 0; for (int i = 0; i < nmods && nkeep < NM; i++) { snprintf(keep_ids[nkeep], 64, "%s", mods[i].m->id); keep_on[nkeep++] = mods[i].on; }
    char fail[400]; int n = dsl_pkg_refresh(fail, sizeof fail);
    dsl_log("win: Refresh: %d new or changed mod(s)%s%s", n < 0 ? 0 : n, fail[0] ? "; " : "", fail);
    mods_tab_reload();
    if (n == 0 && !fail[0]) snprintf(m_note, sizeof m_note, "%s", TR("The mods folder has no new mods."));
    else refresh_note(n, fail);
    mods_sync();
}
/* byte index where the text passes `cols` columns (a CJK / Hangul / fullwidth character = 2, others 1); strlen if never */
static int wide_at(const unsigned char *p) { return (p[0] >= 0xE3 && p[0] <= 0xED) || (p[0] == 0xEF && (p[1] == 0xBC || p[1] == 0xBD)); }
static size_t cols_at(const char *s, int cols) {
    const unsigned char *p = (const unsigned char *)s; int c = 0;
    while (*p) { int n = *p < 0x80 ? 1 : *p >= 0xF0 ? 4 : *p >= 0xE0 ? 3 : *p >= 0xC0 ? 2 : 1, wd = wide_at(p) ? 2 : 1;
                 if (c + wd > cols) break; c += wd; for (int k = 0; k < n && *p; k++) p++; }
    return (size_t)((const char *)p - s);
}
static void settings_open(DSLObj root, float w, float h);
static void bottom_bar(DSLObj root, float w, float h);
/* the line on how the open tab's mods work, at the top of its list; returns its height */
static float tab_desc(DSLObj list, int tab) {
    const char *d = tab == 2 ? TR("One setting for all worlds. They start from the title screen, never from inside a world.")
                  : tab == 1 ? TR("Fixes for bugs in the game. On in all worlds: every world uses the fix, unless that world turns it off.")
                             : TR("Each world keeps its own set of these mods.");
    float dw = m_lw - 56, dh = 20;
    DSLObj dt = U->text(list, 12, 6, dw, dh, d, 14, DSL_TXT_LEFT | DSL_TXT_WRAP, SUB);   /* 6 px under the box's top border (CJK ink touched it at 960) */
    { float ph = dt && U->text_height ? U->text_height(dt, dw) : 0; if (ph > dh + 2) { dh = ph; U->place(dt, 12, 6, dw, dh); } }
    named(dt, 3, tab == 2 ? "section-desc:features" : tab == 1 ? "section-desc:fixes" : "section-desc:game", NULL, NULL, d);
    return dh + 18;
}
static void keep_switches(void);
/* "Game mods" / "Fixes" / "Launcher mods": the switches of every tab stay as the player left them (one mods[] list, one Apply) */
static void subtab_click(void *ud, DSLObj w) {
    (void)w; int t = (int)(intptr_t)ud;
    if (t == m_tab && !set_page[0]) return;
    keep_switches(); set_page[0] = 0; m_tab = t; m_note[0] = 0;
    dsl_log("win: Mods tab %s", t == 2 ? "launcher" : t == 1 ? "fixes" : "game");
    mods_tab_reload();
}
#define SUB_W 236.0f
/* the window's tab strip: "Mods" in a world's Mods tab (game mods and fixes there), else the three tabs; gold mark under the open one */
static void subtabs_show(void) {
    if (w_tab[0]) U->set_active(w_tab[0], world_mode);
    if (world_mode) { if (w_mark) U->place(w_mark, 24, TAB_Y + TAB_H + 3, TAB_W, 3); return; }
    static const char *const ids[3] = { "tab-mods:game", "tab-mods:fixes", "tab-mods:launcher" };
    for (int t = 0; t < 3; t++) {
        const char *l = t == 2 ? TR("Launcher mods") : t == 1 ? TR("Fixes") : TR("Game mods");
        m_sub[t] = named(U->button(w_win, 24 + t * (SUB_W + 8), TAB_Y, SUB_W, TAB_H, l, subtab_click, (void *)(intptr_t)t), 0, ids[t], subtab_click, (void *)(intptr_t)t, l);
    }
    if (w_mark) U->place(w_mark, 24 + m_tab * (SUB_W + 8), TAB_Y + TAB_H + 3, SUB_W, 3);
}
static void settings_click(void *ud, DSLObj w);
static float mod_row(DSLObj list, int i, float y);
static float global_mod_row(DSLObj list, int g, float y);
/* the mod tags' legend (owner 2026-11-02 item 33; template dsl_modtags.h) at the list's top: what the row badges mean */
static float tags_legend(DSLObj list, float y) {
    DSLObj lg[DSL_TAG_N] = { 0 };
    float h = dsl_modtags_legend(U, list, 12, y, m_lw - 56, lg);
    static const char *const ln[DSL_TAG_N] = { "legend:slogel", "legend:abyss", "legend:one", "legend:all" };
    for (int t = 0; t < DSL_TAG_N; t++) if (lg[t]) named(lg[t], 3, ln[t], NULL, NULL, ln[t] + 7);
    return h + 8;
}
static void diff_click(void *ud, DSLObj w) { (void)ud; U->toggle_set(w, 1); }   /* greyed; a click never turns it off */
static void mods_open(DSLObj root, float w, float h) {
    m_szk_btn[0] = m_szk_btn[1] = NULL;
    nmods = 0; ngmods = 0; naming = 0; ng_rows = 0; m_gmark = m_gnone = NULL;
    read_only = dsl_reg_scene() == 2;
    snprintf(m_note, sizeof m_note, "%s", carry_note); carry_note[0] = 0;
    if (!world_mode && nkeep < 0) { char fail[400]; int n = dsl_pkg_refresh(fail, sizeof fail); if (n || fail[0]) refresh_note(n, fail); }
    const char *wid[NM]; int nwid = world_mode ? dsl_world_mods(world_guid, wid, NM) : 0;
    /* game mods, fixes, then launcher mods (owner 2026-10-20: Multiplayer, Units Laboratory start from the title, never
       from a world; 2026-10-24: fixes for bugs of the game apart); each has its own tab, all in one list so a change on
       one tab stays when another opens. A world's Mods tab edits its gameplay mods and fixes, and shows global mods
       (client mods, launcher features, active custom difficulty) as read-only rows so every active mod shown on the Load
       Campaign summary is also visible here without ever writing client/feature mods into worlds.json. */
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < dsl_mods_count() && nmods < NM; i++) {
            const DSLModInfo *m = dsl_mods_at(i);
            if (!m || m->hidden || tab_of(m) != pass) continue;
            if (m->fix && m->wrong_build) continue;                      /* bug-fix mod for another game build (or fixed natively here): hidden */
            if (world_mode && (pass == 2 || (m->scope && !strcmp(m->scope, "client")) || dsl_mod_is_difficulty(m->id))) {
                if (ngmods < NM) {
                    int on = m->enabled != 0;
                    if (dsl_mod_is_difficulty(m->id)) { on = 0; for (int k = 0; k < nwid; k++) if (!strcmp(wid[k], m->id)) { on = 1; break; } }
                    gmods[ngmods].m = m; gmods[ngmods].on = on; ngmods++;
                }
                continue;
            }
            /* a custom difficulty runs always (owner 2026-10-25): its row has no switch of its own, so it is never in an
               Apply's set (the profile keeps it off: the title's multiplayer set leaves it out, dsl_reg.c hello_has) */
            mods[nmods].m = m; mods[nmods].base = m->enabled != 0 && !dsl_mod_is_difficulty(m->id); mods[nmods].row = mods[nmods].warn = mods[nmods].allw = NULL; nmods++;
        }
    if (world_mode) {                                                  /* gameplay mods: the world's set */
        for (int i = 0; i < nmods; i++) {
            int in = 0; for (int k = 0; k < nwid; k++) if (!strcmp(wid[k], mods[i].m->id)) in = 1;
            mods[i].base = in;
        }
    }
    for (int i = 0; i < nmods; i++) mods[i].on = mods[i].base;
    if (nkeep >= 0) {                                                  /* after Refresh: the switches as the player left them */
        for (int i = 0; i < nmods; i++) for (int k = 0; k < nkeep; k++) if (!strcmp(keep_ids[k], mods[i].m->id)) mods[i].on = keep_on[k];
        nkeep = -1;
    }
    m_sub[0] = m_sub[1] = m_sub[2] = NULL;
    subtabs_show();
    if (set_page[0] && !world_mode) { settings_open(root, w, h); return; }
    m_lw = 620; m_rx = 650; m_rw = w - m_rx;
    float tb = world_mode ? 42 : 0;                                    /* a world's bottom bar has "Show only active mods" */
    float lh = h - 40 - 76 - tb;
    /* the world's name, cut to fit the heading box (620 wide, size 20: about 40 characters with "Mods for ") */
    char wn[160]; snprintf(wn, sizeof wn, "%s", world_name[0] ? world_name : TR("this world"));
    { int c = 0; for (char *p = wn; *p; p++) if ((*p & 0xC0) != 0x80 && ++c > 30) { *p = 0; strcat(wn, "..."); break; } }
    char hd[200]; if (world_mode) snprintf(hd, sizeof hd, TR("Mods for %s"), wn); else snprintf(hd, sizeof hd, "%s", TR("Installed mods")); dsi_utf8_fix_end(hd);
    named(U->text(root, 0, 0, world_mode ? m_lw : m_lw - 344, 32, hd, 20, DSL_TXT_LEFT | DSL_TXT_TITLE, GOLD), 3, "heading", NULL, NULL, hd);   /* left of Refresh */
    if (!world_mode) {
        DSLObj of = named(U->button(root, m_lw - 200, 0, 200, 34, TR("Open mods folder"), folder_click, NULL), 0, "mods-folder", folder_click, NULL, TR("Open mods folder"));
        U->tooltip(of, TR("Open mods folder"), TR("Put the mod's .zip file in this folder. Click Refresh to add it to this list. Then turn it on and click Apply."));
        DSLObj rf = named(U->button(root, m_lw - 336, 0, 128, 34, TR("Refresh"), refresh_click, NULL), 0, "mods-refresh", refresh_click, NULL, TR("Refresh"));
        U->tooltip(rf, TR("Refresh"), TR("Check the mods folder for new mods."));
    }
    U->panel(root, 0, 40, m_lw, lh, 0);
    flat(U->panel(root, 4, 44, m_lw - 8, lh - 8, 0), 0x2D2A31FFu);     /* one colour inside the frame (its sprite has a lighter top band that ended mid-list) */
    DSLObj list = U->scroll(root, 8, 48, m_lw - 16, lh - 16);
    float y = 0;
    int shown = 0;
    if (!world_mode) {                                                 /* the open tab's mods; another tab's rows stay NULL */
        for (int i = 0; i < nmods; i++) if (tab_of(mods[i].m) == m_tab) shown++;
        if (shown) { y = tab_desc(list, m_tab); y += tags_legend(list, y); }
        for (int i = 0; i < nmods; i++) if (tab_of(mods[i].m) == m_tab) y += mod_row(list, i, y);
    } else {                                                           /* "Fixes", "Mods", then read-only "Every world (global)" */
        int any = 0;
        for (int i = 0; i < nmods; i++) any += !active_only() || mods[i].on;
        for (int g = 0; g < ngmods; g++) any += !active_only() || gmods[g].on;
        if (any) y = 6 + tags_legend(list, 6);
        for (int sec = 1; sec >= 0; sec--) {
            int n = 0; for (int i = 0; i < nmods; i++) n += tab_of(mods[i].m) == sec && (!active_only() || mods[i].on);
            if (!n) continue;
            const char *st = sec ? TR("Fixes") : TR("Mods");
            named(U->text(list, 12, y + 6, m_lw - 56, 28, st, 18, DSL_TXT_LEFT | DSL_TXT_TITLE, GOLD), 3, sec ? "section:fixes" : "section:mods", NULL, NULL, st);
            y += 40;
            for (int i = 0; i < nmods; i++) if (tab_of(mods[i].m) == sec && (!active_only() || mods[i].on)) y += mod_row(list, i, y);
            shown += n;
        }
        int gn = 0; for (int g = 0; g < ngmods; g++) gn += !active_only() || gmods[g].on;
        if (gn) {
            const char *gt = TR("Every world (global)");
            named(U->text(list, 12, y + 8, m_lw - 56, 28, gt, 18, DSL_TXT_LEFT | DSL_TXT_TITLE, GOLD), 3, "section:global", NULL, NULL, gt);
            y += 38;
            const char *gd = TR("Same for all worlds. Change these in the title Mods window.");
            float dh = 20;
            DSLObj dt = U->text(list, 12, y, m_lw - 56, dh, gd, 13, DSL_TXT_LEFT | DSL_TXT_WRAP, SUB);
            { float ph = dt && U->text_height ? U->text_height(dt, m_lw - 56) : 0; if (ph > dh + 2) { dh = ph; U->place(dt, 12, y, m_lw - 56, dh); } }
            y += dh + 8;
            for (int g = 0; g < ngmods; g++) if (!active_only() || gmods[g].on) y += global_mod_row(list, g, y);
            shown += gn;
        }
    }
    if (!shown) { const char *e = world_mode && (nmods || ngmods) ? TR("No mods are on for this world. Switch off \"Show only active mods\" to see every mod.")
                                : world_mode ? TR("No mods are installed.") : m_tab == 2 ? TR("No launcher mods installed.")
                                : m_tab == 1 ? TR("No fixes installed.") : TR("No game mods installed.");
                  DSLObj et = U->text(list, 12, 8, m_lw - 56, 40, e, 16, DSL_TXT_LEFT | DSL_TXT_WRAP, SUB);
                  { float ph = et && U->text_height ? U->text_height(et, m_lw - 56) : 0; if (ph > 40) U->place(et, 12, 8, m_lw - 56, ph); }
                  named(et, 3, "mods-empty", NULL, NULL, e); }
    U->scroll_height(list, y);
    /* groups */
    m_share = m_import = NULL;
    U->text(root, m_rx, 0, world_mode ? m_rw : m_rw - 236, 32, TR("Groups"), 20, DSL_TXT_LEFT | DSL_TXT_TITLE, GOLD);
    if (!world_mode) {                                                 /* mod packs: share a group with friends, import theirs */
        m_share = named(U->button(root, m_rx + m_rw - 228, 0, 110, 34, TR("Share"), share_click, NULL), 0, "group-share", share_click, NULL, TR("Share"));
        U->tooltip(m_share, TR("Share"), TR("Copy a code of the game mods that are on, with their versions and settings. "
                                            "Paste it in a chat: friends click Import to get the same mods. Pick a group first to share that group."));
        m_import = named(U->button(root, m_rx + m_rw - 110, 0, 110, 34, TR("Import"), import_click, NULL), 0, "group-import", import_click, NULL, TR("Import"));
        U->tooltip(m_import, TR("Import"), TR("Paste a mod pack code from a friend. The missing mods are downloaded from the official releases and saved as a group."));
    }
    m_save = named(U->button(root, m_rx, 40, m_rw, 40, TR("Save these mods as a group"), save_click, NULL), 0, "group-new", save_click, NULL, TR("Save these mods as a group"));
    m_field = named(U->field(root, m_rx, 40, m_rw - 216, 40, TR("Group name"), "", fsave_click, NULL), 2, "group-name", fsave_click, NULL, "");
    m_fsave = named(U->button(root, m_rx + m_rw - 208, 40, 100, 40, TR("Save"), fsave_click, NULL), 0, "group-save", fsave_click, NULL, TR("Save"));
    m_fcancel = named(U->button(root, m_rx + m_rw - 100, 40, 100, 40, TR("Cancel"), fcancel_click, NULL), 0, "group-cancel", fcancel_click, NULL, TR("Cancel"));
    naming_show(0);
    m_gnone = U->text(root, m_rx + 10, 100, m_rw - 20, 60, TR("No groups yet. Set the switches, then save them as a group."), 15, DSL_TXT_LEFT | DSL_TXT_WRAP, SUB);
    int crash = !world_mode && dsl_crash_consent() > -2;               /* crash reports: the switch the column's width, Privacy under it
                                                                          (side by side, ru / fr wrapped the switch's label on its frame) */
    float kh = world_mode ? 0 : 196;                                   /* Global settings (kit 0.1.30+): above the crash switch */
    float ch = crash ? 88 : 0;                                         /* crash reports block (Send crash reports + Privacy) */
    m_glist = U->scroll(root, m_rx, 92, m_rw, h - 92 - 76 - tb - ch - kh);
    groups_build();
    if (kh) {   /* size keys, layout save/reset (sizes only), and optional Devastation unlock */
        float y0 = h - 76 - tb - ch - kh, bw = (m_rw - 8) / 2, lw = 100, cw = 76, kw = m_rw - lw - cw - 12;
        U->text(root, m_rx, y0 + 2, m_rw, 26, TR("Global settings"), 18, DSL_TXT_LEFT | DSL_TXT_TITLE, GOLD);
        const char *tip = TR("With the mouse over a mod window that has the \"-\" and \"+\" size buttons, these keys make it smaller or bigger. "
                             "Click a key, then press the new one (with Ctrl, Shift or Alt if you want). Escape cancels. Pick a key the game does not use.");
        for (int w = 0; w < 2; w++) {
            float y = y0 + 30 + 40 * w; char t[120]; szk_label(w, t, sizeof t);
            const char *lb = w ? TR("Bigger") : TR("Smaller");
            U->text(root, m_rx, y, lw, 34, lb, 16, DSL_TXT_LEFT, 0);
            m_szk_btn[w] = named(U->button(root, m_rx + lw + 6, y, kw, 34, t, szk_click, (void *)(intptr_t)w), 0, w ? "size-key-plus" : "size-key-minus",
                                 szk_click, (void *)(intptr_t)w, t);
            U->tooltip(m_szk_btn[w], TR("Size keys"), tip);
            DSLObj cb = named(U->button(root, m_rx + m_rw - cw, y, cw, 34, TR("Clear"), szk_clear, (void *)(intptr_t)w), 0, w ? "size-key-plus-clear" : "size-key-minus-clear",
                              szk_clear, (void *)(intptr_t)w, TR("Clear"));
            U->tooltip(cb, TR("Clear"), TR("No key for this: it is off until you pick one."));
        }
        m_szk_shown = dsl_ui_size_key_serial();
        DSLObj sb = named(U->button(root, m_rx, y0 + 110, bw, 34, TR("Save current layout"), lay_save_click, NULL), 0, "layout-save", lay_save_click, NULL, TR("Save current layout"));
        U->tooltip(sb, TR("Save current layout"), TR("Keep the size of every mod window as your own layout. \"Reset all\" puts them back to these sizes; the windows stay where you put them."));
        DSLObj rb = named(U->button(root, m_rx + bw + 8, y0 + 110, bw, 34, TR("Reset all"), lay_reset_click, NULL), 0, "layout-reset", lay_reset_click, NULL, TR("Reset all"));
        U->tooltip(rb, TR("Reset all"), TR("Put every mod window back to the sizes of your saved layout, or to its first place and size when none is saved."));
        int udev = dsl_newgame_unlock_devastation();
        DSLObj ud = named(U->toggle(root, m_rx, y0 + 150, m_rw, TR("Unlock Devastation"), udev, udev_change, NULL), 1,
                          "unlock-devastation", udev_change, NULL, udev ? "on" : "off");
        U->tooltip(ud, TR("Unlock Devastation"), TR("Allow choosing Devastation difficulty on the New Game screen without clearing Very Hard first. Off by default (vanilla rules)."));
    }
    if (crash) {
        DSLObj ct = named(U->toggle(root, m_rx, h - 156, m_rw, TR("Send crash reports"), dsl_crash_consent() == 1, crash_change, NULL), 1,
                          "crash-reports", crash_change, NULL, dsl_crash_consent() == 1 ? "on" : "off");
        U->tooltip(ct, TR("Send crash reports"), TR("After a crash, a freeze, a desync or a failed join, the next start sends the logs and versions, without names or IP addresses. At most 3 a day."));
        DSLObj pb = named(U->button(root, m_rx + m_rw - 220, h - 116, 220, 36, TR("Privacy"), privacy_click, NULL), 0, "crash-privacy", privacy_click, NULL, TR("Privacy"));   /* ru: the game's long word */
        U->tooltip(pb, TR("Privacy"), TR("Open the privacy note in your browser."));
    }
    bottom_bar(root, w, h);
}
/* one mod's row in the list at y: its switch (+ Settings), its description or why it does not run, the save warning,
   and for a fix in the Fixes tab "On in all worlds"; returns the row's height */
static float mod_row(DSLObj list, int i, float y) {
    float rh = 74;
    const DSLModInfo *m = mods[i].m;
    char lb[160], nm[100];
    snprintf(lb, sizeof lb, m->version && m->version[0] ? "%s  (v%s)" : "%s", m->name, m->version);
    int has_set = !world_mode && dsl_settings_count(m->id) > 0;      /* mod.json "settings": a Settings button (owner 2026-10-18) */
    int diff = dsl_mod_is_difficulty(m->id);
    /* the mod's tags (owner 2026-11-02 item 33: what it changes, who needs it): two badges right of the switch */
    float tgx = m_lw - 32 - (has_set ? 132 : 0) - DSL_MODTAGS_W + DSL_MODTAG_GAP;
    if (diff) {                                                        /* custom difficulty: on and greyed, its line says why */
        DSLObj t = U->toggle(list, 0, y, tgx - DSL_MODTAG_GAP, lb, 1, diff_click, NULL); U->set_enabled(t, 0);
        snprintf(nm, sizeof nm, "mod:%s", m->id); named(t, 3, nm, NULL, NULL, "always");
    } else
    mods[i].row = U->toggle(list, 0, y, tgx - DSL_MODTAG_GAP, lb, mods[i].on, mod_change, (void *)(intptr_t)i);
    {
        DSLObj tk = NULL, ts = NULL;
        dsl_modtags_row(U, list, tgx, y + 2, m, &tk, &ts);
        int k = dsl_modtag_kind(m->fix, m->vanilla_plus, m->scope), sd = dsl_modtag_side(m->scope);
        if (tk) { snprintf(nm, sizeof nm, "tag-kind:%s", m->id); named(tk, 3, nm, NULL, NULL, dsl_modtags_kind_id(k)); }
        if (ts) { snprintf(nm, sizeof nm, "tag-side:%s", m->id); named(ts, 3, nm, NULL, NULL, dsl_modtags_side_id(sd)); }
    }
    if (has_set) {
        DSLObj sb = U->button(list, m_lw - 32 - 124, y, 124, 36, TR("Settings"), settings_click, (void *)(intptr_t)i);
        snprintf(nm, sizeof nm, "settings:%s", m->id); named(sb, 0, nm, settings_click, (void *)(intptr_t)i, TR("Settings"));
        U->tooltip(sb, m->name, TR("Change the settings of this mod."));
    }
    if (!diff) { snprintf(nm, sizeof nm, "mod:%s", m->id); named(mods[i].row, 1, nm, mod_change, (void *)(intptr_t)i, mods[i].on ? "on" : "off"); }
    int bad = m->enabled && m->active != 1 && m->reason && m->reason[0];
    char d[1200];
    if (bad) snprintf(d, sizeof d, TR("Not running: %s"), TR(m->reason));   /* reason: an English key (or a starter's text) */
    else snprintf(d, sizeof d, "%s", m->description ? m->description : "");
    dsi_utf8_fix_end(d);                                          /* the whole text: the row grows to it (it was cut at two lines) */
    /* owner: BepInEx plugins with a small mark; MelonLoader mods (kind "melon") the same way */
    const char *mk = !m->kind ? NULL : !strcmp(m->kind, "bepinex") ? "BepInEx" : !strcmp(m->kind, "melon") ? "MelonLoader" : NULL;
    float mw = mk && mk[0] == 'M' ? 100 : 64;
    if (mk) { snprintf(nm, sizeof nm, "mark:%s", m->id); named(U->text(list, 12, y + 38, mw, 18, mk, 13, DSL_TXT_LEFT, GOLD), 3, nm, NULL, NULL, mk); }
    float dx = mk ? 16 + mw : 12, dw = m_lw - (mk ? 60 + mw : 56), dh = rh - 40;
    DSLObj t = U->text(list, dx, y + 38, dw, dh, d, 14, DSL_TXT_LEFT | DSL_TXT_WRAP, bad ? WARN : SUB);
    /* the game's way for long text: the box grows to the text (two CJK lines are taller than two Lora lines) */
    { float ph = t && U->text_height ? U->text_height(t, dw) : 0; if (ph > dh) { dh = ph; U->place(t, dx, y + 38, dw, dh); rh = 40 + dh; } }
    snprintf(nm, sizeof nm, "desc:%s", m->id); named(t, 3, nm, NULL, NULL, d);
    /* owner item 9: a mod whose saves need the loader (mod.json "save_dependent"): one orange line under the
       description while it is switched on */
    int dsl_save_warning(const char *const *ids, int n, char *out, size_t cap);
    char wr[300]; const char *one = m->id;
    if (diff && !bad) {                                               /* one gold line: how a world gets it */
        char dl[400]; const char *dn = dsl_mod_difficulty_name(m->id);
        snprintf(dl, sizeof dl, TR("Always on. Only worlds on %s use it. To show %s on the New Game screen, turn on its switch under \"Custom difficulty\"."), dn, dn);
        dsi_utf8_fix_end(dl);
        float wh = 20;
        DSLObj dt = U->text(list, 12, y + rh, m_lw - 56, wh, dl, 14, DSL_TXT_LEFT | DSL_TXT_WRAP, GOLD);
        { float ph = dt && U->text_height ? U->text_height(dt, m_lw - 56) : 0; if (ph > wh + 2) { wh = ph; U->place(dt, 12, y + rh, m_lw - 56, wh); } }
        snprintf(nm, sizeof nm, "always:%s", m->id); named(dt, 3, nm, NULL, NULL, dl);
        rh += wh + 4;
    } else if (dsl_save_warning(&one, 1, wr, sizeof wr)) {
        float wh = 20;                                            /* one line; wraps and grows when longer (de / fr / ru) */
        mods[i].warn = U->text(list, 12, y + rh, m_lw - 56, wh, wr, 14, DSL_TXT_LEFT | DSL_TXT_WRAP, WARN);
        { float ph = mods[i].warn && U->text_height ? U->text_height(mods[i].warn, m_lw - 56) : 0; if (ph > wh + 2) { wh = ph; U->place(mods[i].warn, 12, y + rh, m_lw - 56, wh); } }
        snprintf(nm, sizeof nm, "savewarn:%s", m->id); named(mods[i].warn, 3, nm, NULL, NULL, wr);
        rh += wh + 2;
    }
    /* a fix (Fixes tab of the title's window): "On in all worlds" under its text; a fix of scope client is on or off for
       every world together with its switch, so it has no box, only that line */
    if (!world_mode && m->fix) {
        float ay = y + rh + 4;
        if (m->scope && !strcmp(m->scope, "client")) {
            const char *s = TR("The same in all worlds.");
            snprintf(nm, sizeof nm, "allworlds:%s", m->id); named(U->text(list, 12, ay, m_lw - 56, 20, s, 14, DSL_TXT_LEFT, GOLD), 3, nm, NULL, NULL, s);
            rh += 26;
        } else {
            const char *l = TR("On in all worlds"); int on = dsl_fix_all_worlds(m->id);
            mods[i].allw = U->toggle(list, 12, ay, 400, l, on, allw_change, (void *)(intptr_t)i);
            U->tooltip(mods[i].allw, l, TR("Every world uses this fix, old saves and new ones. A world's Change window can still turn it off for that world. Not ticked: each world keeps its own choice."));
            snprintf(nm, sizeof nm, "allworlds:%s", m->id); named(mods[i].allw, 1, nm, allw_change, (void *)(intptr_t)i, on ? "on" : "off");
            rh += 44;
        }
    }
    return rh;
}
static void global_noop_on(void *ud, DSLObj w) { (void)ud; U->toggle_set(w, 1); }
static void global_noop_off(void *ud, DSLObj w) { (void)ud; U->toggle_set(w, 0); }
static float global_mod_row(DSLObj list, int g, float y) {
    float rh = 66;
    const DSLModInfo *m = gmods[g].m;
    int on = gmods[g].on;
    char lb[160], nm[100];
    snprintf(lb, sizeof lb, m->version && m->version[0] ? "%s  (v%s)" : "%s", m->name, m->version);
    float tgx = m_lw - 32 - DSL_MODTAGS_W + DSL_MODTAG_GAP;
    DSLObj t = U->toggle(list, 0, y, tgx - DSL_MODTAG_GAP, lb, on, on ? global_noop_on : global_noop_off, NULL);
    U->set_enabled(t, 0);
    snprintf(nm, sizeof nm, "gmod:%s", m->id); named(t, 3, nm, NULL, NULL, on ? "on" : "off");
    {
        DSLObj tk = NULL, ts = NULL;
        dsl_modtags_row(U, list, tgx, y + 2, m, &tk, &ts);
        int k = dsl_modtag_kind(m->fix, m->vanilla_plus, m->scope), sd = dsl_modtag_side(m->scope);
        if (tk) { snprintf(nm, sizeof nm, "tag-kind:%s", m->id); named(tk, 3, nm, NULL, NULL, dsl_modtags_kind_id(k)); }
        if (ts) { snprintf(nm, sizeof nm, "tag-side:%s", m->id); named(ts, 3, nm, NULL, NULL, dsl_modtags_side_id(sd)); }
    }
    int bad = m->enabled && m->active != 1 && m->reason && m->reason[0];
    char d[1200];
    if (bad) snprintf(d, sizeof d, TR("Not running: %s"), TR(m->reason));
    else if (dsl_mod_is_difficulty(m->id)) snprintf(d, sizeof d, TR("Always on. Only worlds on %s use it."), dsl_mod_difficulty_name(m->id));
    else snprintf(d, sizeof d, "%s", m->description ? m->description : "");
    dsi_utf8_fix_end(d);
    float dw = m_lw - 56, dh = rh - 40;
    DSLObj tx = U->text(list, 12, y + 38, dw, dh, d, 14, DSL_TXT_LEFT | DSL_TXT_WRAP, bad ? WARN : SUB);
    { float ph = tx && U->text_height ? U->text_height(tx, dw) : 0; if (ph > dh) { dh = ph; U->place(tx, 12, y + 38, dw, dh); rh = 40 + dh; } }
    snprintf(nm, sizeof nm, "gdesc:%s", m->id); named(tx, 3, nm, NULL, NULL, d);
    return rh + 4;
}
/* "Show only active mods" (a world's window): the list is built again with the switches as the player left them */
static void active_only_change(void *ud, DSLObj w) {
    (void)ud; w_active_only = U->toggle_get(w) != 0; active_only_save();
    dsl_log("win: show only active mods %s", w_active_only ? "on" : "off");
    keep_switches(); mods_tab_reload();
}
static void bottom_bar(DSLObj root, float w, float h) {
    float tb = world_mode ? 42 : 0;                                    /* a world: "Show only active mods" under the status line */
    flat(U->panel(root, 0, h - 66 - tb, w, 1, 0), 0x633D33FF);
    /* Undo 250 wide: the long texts (fr, de) wrapped to two lines at 134 (zetu lane 2026-10-18); de now "Änderungen verwerfen" */
    float ux = w - 200 - 10 - 250;
    m_status = named(U->text(root, 0, h - 58 - tb, ux - 12, 58, "", 15, DSL_TXT_LEFT | DSL_TXT_WRAP, SUB), 3, "status", NULL, NULL, "");
    if (tb) {
        const char *l = TR("Show only active mods");
        DSLObj t = named(U->toggle(root, 0, h - 40, 420, l, active_only(), active_only_change, NULL), 1, "active-only", active_only_change, NULL, active_only() ? "on" : "off");
        U->tooltip(t, l, TR("On: the list shows only the mods that are on for this world. Off: every mod."));
    }
    m_undo = named(U->button(root, ux, h - 52, 250, 44, TR("Undo changes"), undo_click, NULL), 0, "undo", undo_click, NULL, TR("Undo changes"));
    const char *al = world_mode ? TR("Save for this world") : TR("Apply");
    m_apply = named(U->button(root, w - 200, h - 52, 200, 44, al, apply_click, NULL), 0, "apply", apply_click, NULL, al);
    if (read_only) { U->set_active(m_apply, 0); U->set_active(m_undo, 0); U->set_active(m_save, 0); }
    else if (world_mode) U->tooltip(m_apply, al, TR("This world loads with these mods. The mods running now do not change."));
    else U->tooltip(m_apply, al, TR("Turns these mods on behind a loading screen and brings you back here."));
    mods_sync();
}
/* ---------------------------------------------------------------- the Settings page of one mod (mod.json "settings")
   Opened by the mod's Settings button; it takes the place of the list in the Mods tab, with the same bottom bar (the
   switches the player changed stay). Gameplay settings are drafts until Apply (and only at the title); local ones are
   saved and used at once. Toggle = the kit's switch, number = the game's own slider (else < value >), choice = < value >.
   A number with mod.json "input": "number" (exact values in a wide range, e.g. a port) = a typed field: digits only,
   taken on Enter or when the field loses the keyboard (also before Apply / Back / close); outside min..max = refused. */
#define NSET 64
static struct { DSLObj w; int type, focused; } st[NSET]; static int nst;
static DSLObj st_note;
static void keep_switches(void) { nkeep = 0; for (int i = 0; i < nmods && nkeep < NM; i++) { snprintf(keep_ids[nkeep], 64, "%s", mods[i].m->id); keep_on[nkeep++] = mods[i].on; } }
static void settings_click(void *ud, DSLObj w) {
    (void)w; int i = (int)(intptr_t)ud; if (i < 0 || i >= nmods) return;
    keep_switches(); snprintf(set_page, sizeof set_page, "%s", mods[i].m->id); m_note[0] = 0;
    dsl_log("win: Settings of %s", set_page);
    mods_tab_reload();
}
static void num_commit_all(int quiet);
static void back_click(void *ud, DSLObj w) { (void)ud; (void)w; num_commit_all(1); keep_switches(); set_page[0] = 0; mods_tab_reload(); }
static void set_esc(void *ud) { back_click(ud, NULL); }               /* the page's body is destroyed by the reload: off the Escape stack */
static int st_enabled(int i) { const DSLSettingInfo *in = dsl_settings_at(set_page, i); return in && !applying && (!in->gameplay || !read_only); }
/* the controls show the values (after Undo / Default values) */
static void settings_values(void) {
    if (!set_page[0]) return;
    for (int i = 0; i < nst; i++) {
        int v = dsl_settings_value(set_page, i);
        if (!st[i].w) continue;
        if (st[i].type == 1) U->toggle_set(st[i].w, v);
        else if (st[i].type == 5) U->slider_set(st[i].w, v);
        else if (st[i].type == 6) { char b[32]; snprintf(b, sizeof b, "%d", v); U->field_set(st[i].w, b); }
        else { const DSLSettingInfo *in = dsl_settings_at(set_page, i); U->value_set(st[i].w, in && in->type == DSL_SET_INT ? (v - in->min) / in->step : v); }
        char vt[200]; dsl_settings_value_label(set_page, i, v, vt, sizeof vt);
        for (int k = 0; k < nreg; k++) if (reg[k].w == st[i].w) snprintf(reg[k].text, sizeof reg[k].text, "%s", vt);
    }
}
void settings_sync(void) {
    if (!set_page[0]) return;
    for (int i = 0; i < nst; i++) if (st[i].w) U->set_enabled(st[i].w, st_enabled(i));
}
static void set_change(void *ud, DSLObj w) {
    int i = (int)(intptr_t)ud; const DSLSettingInfo *in = dsl_settings_at(set_page, i); if (!in) return;
    int v = st[i].type == 1 ? U->toggle_get(w) : st[i].type == 5 ? U->slider_get(w) : st[i].type == 6 ? 0 : U->value_get(w);
    if (st[i].type == 4 && in->type == DSL_SET_INT) v = in->min + v * in->step;
    if (st[i].type == 6) { char t[64]; U->field_get(w, t, sizeof t); if (dsl_settings_parse(set_page, i, t, &v)) return; }
    if (dsl_settings_set(set_page, i, v)) snprintf(m_note, sizeof m_note, "%s", TR("The setting could not be saved."));
    else m_note[0] = 0;
    char vt[200]; dsl_settings_value_label(set_page, i, dsl_settings_value(set_page, i), vt, sizeof vt);
    for (int k = 0; k < nreg; k++) if (reg[k].w == w) snprintf(reg[k].text, sizeof reg[k].text, "%s", vt);
    dsl_log("win: setting %s/%s -> %s (%s)", set_page, in->id, vt, in->gameplay ? "gameplay: waits for Apply" : "local: saved, live");
    mods_sync(); draft();
}
/* number field (type 6): the typed text becomes the value, or is refused (the field shows the value again) */
static void num_commit(int i, int quiet) {
    const DSLSettingInfo *in = dsl_settings_at(set_page, i); if (!in || i >= nst || st[i].type != 6 || !st[i].w) return;
    char t[64]; U->field_get(st[i].w, t, sizeof t);
    int cur = dsl_settings_value(set_page, i), v;
    char ct[32]; snprintf(ct, sizeof ct, "%d", cur);
    if (!strcmp(t, ct)) return;                                       /* nothing typed */
    if (!st_enabled(i)) { U->field_set(st[i].w, ct); return; }
    if (dsl_settings_parse(set_page, i, t, &v)) {
        U->field_set(st[i].w, ct);
        dsl_log("win: setting %s/%s: \"%s\" refused (%d..%d)", set_page, in->id, t, in->min, in->max);
        if (quiet) return;
        snprintf(m_note, sizeof m_note, TR("Type a whole number from %d to %d."), in->min, in->max); dsi_utf8_fix_end(m_note);
        mods_sync(); return;
    }
    char b[32]; snprintf(b, sizeof b, "%d", v); U->field_set(st[i].w, b);
    set_change((void *)(intptr_t)i, st[i].w);
}
static void num_submit(void *ud, DSLObj w) { (void)w; num_commit((int)(intptr_t)ud, 0); }
static void num_commit_all(int quiet) { if (set_page[0]) for (int i = 0; i < nst; i++) if (st[i].type == 6) num_commit(i, quiet); }
static void num_focus_frame(void) {                                    /* the field lost the keyboard: take what was typed */
    if (!set_page[0]) return;
    for (int i = 0; i < nst; i++) if (st[i].type == 6 && st[i].w) {
        int f = dsl_ui_field_focused(st[i].w);
        if (st[i].focused && !f) num_commit(i, 0);
        st[i].focused = f;
    }
}
static void defaults_click(void *ud, DSLObj w) {
    (void)ud; (void)w;
    for (int i = 0; i < nst; i++) { const DSLSettingInfo *in = dsl_settings_at(set_page, i); if (in && st_enabled(i)) dsl_settings_set(set_page, i, in->dflt); }
    dsl_log("win: %s: default values", set_page);
    settings_values(); m_note[0] = 0; mods_sync(); draft();
}
static void settings_open(DSLObj root, float w, float h) {
    m_lw = 620; m_rx = 650; m_rw = w - m_rx;
    m_save = m_field = m_fsave = m_fcancel = m_glist = m_gmark = m_gnone = NULL; ng_rows = 0; nst = 0;
    const char *mname = set_page; for (int i = 0; i < nmods; i++) if (!strcmp(mods[i].m->id, set_page)) mname = mods[i].m->name;
    int n = dsl_settings_count(set_page), ng = 0, nl = 0;
    if (n > NSET) n = NSET;
    for (int i = 0; i < n; i++) { if (dsl_settings_at(set_page, i)->gameplay) ng++; else nl++; }
    char hd[200]; snprintf(hd, sizeof hd, TR("Settings: %s"), mname); dsi_utf8_fix_end(hd);
    named(U->text(root, 0, 0, w - 420, 32, hd, 20, DSL_TXT_LEFT | DSL_TXT_TITLE, GOLD), 3, "heading", NULL, NULL, hd);
    DSLObj df = named(U->button(root, w - 412, 0, 200, 34, TR("Default values"), defaults_click, NULL), 0, "set-defaults", defaults_click, NULL, TR("Default values"));
    U->tooltip(df, TR("Default values"), TR("Puts every setting of this mod back to its default value."));
    named(U->button(root, w - 200, 0, 200, 34, TR("Back"), back_click, NULL), 0, "set-back", back_click, NULL, TR("Back"));
    U->esc_push(root, set_esc, NULL, 0);                               /* Escape = Back first (owner 2026-10-25), then the window */
    /* what the two kinds mean (owner: no restart wording; Apply = the loading screen) */
    char note[600] = "";
    if (ng && read_only) snprintf(note, sizeof note, "%s", TR("Gameplay settings change only at the title screen."));
    else if (ng) snprintf(note, sizeof note, "%s", TR("Gameplay settings change when you click Apply. In multiplayer, every player needs the same values."));
    if (nl && note[0]) { char t[600]; snprintf(t, sizeof t, TR("%s %s"), note, TR("Settings for this computer change at once.")); snprintf(note, sizeof note, "%s", t); }
    else if (nl) snprintf(note, sizeof note, "%s", TR("Settings for this computer change at once."));
    dsi_utf8_fix_end(note);
    st_note = named(U->text(root, 0, 38, w, 22, note, 14, DSL_TXT_LEFT | DSL_TXT_WRAP, SUB), 3, "set-note", NULL, NULL, note);
    float nh = 22; { float ph = st_note && U->text_height ? U->text_height(st_note, w) : 0; if (ph > nh + 2) { nh = ph; U->place(st_note, 0, 38, w, nh); } }
    float ly = 38 + nh + 8, lh = h - 66 - 8 - ly;
    U->panel(root, 0, ly, w, lh, 0);
    flat(U->panel(root, 4, ly + 4, w - 8, lh - 8, 0), 0x2D2A31FFu);
    DSLObj list = U->scroll(root, 8, ly + 8, w - 16, lh - 16);
    float y = 0, rw = w - 48;
    int has_slider = U->size >= offsetof(DSLUi, slider_set) + sizeof U->slider_set && U->slider;
    for (int i = 0; i < n; i++) {
        const DSLSettingInfo *in = dsl_settings_at(set_page, i);
        int v = dsl_settings_value(set_page, i);
        char nm[120], vt[200]; snprintf(nm, sizeof nm, "set:%s", in->id);
        dsl_settings_value_label(set_page, i, v, vt, sizeof vt);
        DSLObj c = NULL; int kind = 4;
        if (in->type == DSL_SET_TOGGLE) { c = U->toggle(list, 0, y, rw, in->label, v, set_change, (void *)(intptr_t)i); kind = 1; }
        else if (in->type == DSL_SET_INT && in->number && (c = U->field(list, rw - 200, y, 200, 40, "", vt, num_submit, (void *)(intptr_t)i))) {
            int nd = 1; for (int m = in->max; m >= 10; m /= 10) nd++;
            dsl_ui_field_number(c, nd);
            U->text(list, 12, y, rw - 220, 40, in->label, 15, DSL_TXT_LEFT, SUB);
            kind = 6;
        }
        else if (in->type == DSL_SET_INT && has_slider && (c = U->slider(list, 0, y, rw, in->label, in->min, in->max, in->step, v, set_change, (void *)(intptr_t)i))) kind = 5;
        else {
            int cnt = in->type == DSL_SET_INT ? (in->max - in->min) / in->step + 1 : in->nchoices;
            if (cnt > 1000) cnt = 1000;                              /* < value > only: very long ranges are cut */
            char **vals = calloc((size_t)cnt, sizeof *vals); char b[32];
            for (int k = 0; k < cnt; k++) {
                if (in->type == DSL_SET_INT) { snprintf(b, sizeof b, "%d", in->min + k * in->step); vals[k] = strdup(b); }
                else vals[k] = strdup(dsl_settings_choice_label(set_page, i, k));
            }
            int idx = in->type == DSL_SET_INT ? (v - in->min) / in->step : v;
            c = U->value_row(list, 0, y, rw, in->label, (const char *const *)vals, cnt, idx, set_change, (void *)(intptr_t)i);
            for (int k = 0; k < cnt; k++) free(vals[k]);
            free(vals);
        }
        st[nst].w = c; st[nst].type = kind; nst++;
        named(c, kind, nm, kind == 6 ? num_submit : set_change, (void *)(intptr_t)i, vt);
        y += in->type == DSL_SET_TOGGLE ? 40 : 48;
        /* help under the control, and which kind of setting it is (gold, right) */
        const char *kd = in->gameplay ? TR("Gameplay") : TR("This computer");   /* UX L5: a port is not a display setting */
        snprintf(nm, sizeof nm, "set-kind:%s", in->id);
        named(U->text(list, rw - 140, y - 4, 140, 18, kd, 13, DSL_TXT_RIGHT, GOLD), 3, nm, NULL, NULL, kd);
        if (in->help && in->help[0]) {
            float hh = 20; DSLObj t = U->text(list, 12, y - 4, rw - 170, hh, in->help, 14, DSL_TXT_LEFT | DSL_TXT_WRAP, SUB);
            { float ph = t && U->text_height ? U->text_height(t, rw - 170) : 0; if (ph > hh + 2) { hh = ph; U->place(t, 12, y - 4, rw - 170, hh); } }
            snprintf(nm, sizeof nm, "set-help:%s", in->id); named(t, 3, nm, NULL, NULL, in->help);
            y += hh + 10;
        } else y += 18;
    }
    if (!n) U->text(list, 12, 8, rw, 40, TR("This mod has no settings."), 16, DSL_TXT_LEFT, SUB);
    U->scroll_height(list, y);
    bottom_bar(root, w, h);
}
static void mods_update(void) {
    static const char *busy_last = (const char *)1;
    const char *b = dsl_busy_reason();
    if (b != busy_last) { busy_last = b; mods_sync(); }
    if ((m_szk_btn[0] || m_szk_btn[1]) && dsl_ui_size_key_serial() != m_szk_shown) szk_relabel();   /* a key captured / cancelled */
}
/* after Apply the window is closed; this process only lives on if the soft restart failed: say so in the window */
static void apply_watch(void) {
    if (!applying) return;
    const char *b = dsl_busy_reason();
    if (b) applying_seen_busy = 1;
    if (!b && (applying_seen_busy || now_s() - applying_t > 5)) {
        applying = 0;
        char why[240] = "", fp[1200]; const char *ld = getenv("DSL_LOG_DIR");          /* the loader writes the reason there */
        if (ld) { snprintf(fp, sizeof fp, "%s/softrestart/handoff.json.failed", ld);
                  FILE *f = fopen(fp, "r"); if (f) { size_t n = fread(why, 1, sizeof why - 1, f); why[n] = 0; fclose(f);
                                                       while (n && (why[n - 1] == '\n' || why[n - 1] == '\r')) why[--n] = 0; } }
        snprintf(carry_note, sizeof carry_note, TR("The mods did not change: %s"), why[0] ? TR(why) : TR("the mods could not be applied."));
        dsi_utf8_fix_end(carry_note);
        dsl_log("win: the soft restart ended here without a swap: window opens with the reason");
        dsl_soft_reopen_request(NULL);
        dsl_win_open("mods");
    }
}

/* ---------------------------------------------------------------- window, tabs */
static void tab_close(void); static void tab_select(int t);
static void mods_tab_reload(void) { tab_close(); tab_select(0); }
static const DSLTab *tab_at(int t) { return t > 0 ? dsl_tab_at(t - 1) : NULL; }     /* 0 = Mods, 1.. = module tabs */
static void tab_close(void) {
    m_szk_btn[0] = m_szk_btn[1] = NULL; dsl_ui_size_key_capture(-1);   /* the size key rows go with the body; a capture ends */
    if (cur < 0) return;
    if (cur > 0) { const DSLTab *t = tab_at(cur); if (t && t->close) t->close(t->ud); }
    U->destroy(w_body); w_body = NULL;
    for (int t = 0; t < 3; t++) if (m_sub[t]) { U->destroy(m_sub[t]); m_sub[t] = NULL; }
    for (int k = 0; k < nreg; k++) if (strncmp(reg[k].name, "tab:", 4) && strcmp(reg[k].name, "close") && strncmp(reg[k].name, "pack-", 5)) reg[k].w = NULL;
    cur = -1;
}
static int tab_can_close(void) {
    if (cur == 0) return !applying;
    const DSLTab *t = tab_at(cur);
    return !t || !t->can_close || t->can_close(t->ud);
}
static void tab_select(int t) {
    if (t < 0 || t >= ntabs_shown || t == cur) return;
    if (cur >= 0 && !tab_can_close()) { dsl_log("win: the open tab keeps the focus"); return; }
    tab_close();
    float bw = WIN_W - 48, bh = WIN_H - BODY_Y - 24;
    w_body = U->panel(w_win, 24, BODY_Y, bw, bh, 0xFFFFFF00);         /* invisible holder: everything of the tab */
    cur = t;
    U->place(w_mark, 24 + t * (TAB_W + 8), TAB_Y + TAB_H + 2, TAB_W, 3);
    if (t == 0) mods_open(w_body, bw, bh);
    else { const DSLTab *x = tab_at(t); if (x && x->open) x->open(x->ud, w_body, bw, bh); }
    dsl_log("win: tab %s open", t == 0 ? "mods" : tab_at(t) ? tab_at(t)->id : "?");
}
static void tab_click(void *ud, DSLObj w) { (void)w; tab_select((int)(intptr_t)ud); }
static void close_click(void *ud, DSLObj w) { (void)ud; (void)w; dsl_win_close(); }

static int slogel_files(void) {                                       /* the idle frames as files (image_png reads files) */
    const char *p = getenv("DSL_PROFILE");
    const char *s = p ? strrchr(p, '/') : NULL, *b = p ? strrchr(p, '\\') : NULL;
    if (b > s) s = b;
    if (!s) return -1;
    snprintf(slogel_dir, sizeof slogel_dir, "%.*s/.cache", (int)(s - p), p);
    mkdir_(slogel_dir);
    for (int k = 0; k < SLOGEL_FRAMES; k++) {
        char f[1200], tmp[1300]; struct stat st;
        snprintf(f, sizeof f, "%s/mudslogel_idle_%d.png", slogel_dir, k);
        if (!stat(f, &st) && st.st_size == (off_t)slogel_frames[k].len) continue;
        snprintf(tmp, sizeof tmp, "%s.tmp", f);
        FILE *o = fopen(tmp, "wb"); if (!o) return -1;
        fwrite(slogel_frames[k].png, 1, slogel_frames[k].len, o); fclose(o); rename(tmp, f);
    }
    return 0;
}
static void win_esc(void *ud);
static void build(void) {
    unreg_all();
    /* the window template (kit window_std): dim backdrop, header, the game's red X, Escape (= the X; a mod's Settings page
       pushes its own Back), UI Scale; a tall game window: smaller, never cut */
    DSLWinStd o = { .size = sizeof o, .kind = DSL_WIN_MODAL, .w = WIN_W, .h = WIN_H, .title = "Dungeon Settlers Modded", .close = win_esc,
                    .band_h = BAND_H, .title_x = 104, .title_size = 32 };
    DSLWinParts pt; w_win = U->window_std(&o, &pt); w_back = pt.backdrop;
    if (!w_win) return;
    memset(w_slogel, 0, sizeof w_slogel); slogel_shown = -1;
    if (!slogel_files())
        for (int k = 0; k < SLOGEL_FRAMES; k++) {
            char f[1200]; snprintf(f, sizeof f, "%s/mudslogel_idle_%d.png", slogel_dir, k);
            w_slogel[k] = U->image_png(w_win, 24, 10, SLOGEL_W * 2, SLOGEL_H * 2, f, 1);
            if (w_slogel[k]) U->set_active(w_slogel[k], 0);
        }
    named(pt.title, 3, "title", NULL, NULL, "Dungeon Settlers Modded");
    DSLObj x = named(pt.close_x, 0, "close", close_click, NULL, "X");
    U->tooltip(x, NULL, TR("Close (Esc)"));
    ntabs_shown = 1;                                                   /* nothing but mods in this window (owner 2026-10-16 #14) */
    if (dsl_tab_count()) dsl_log("win: %d module tab(s) not shown: the Mods window shows only mods", dsl_tab_count());
    for (int t = 0; t < ntabs_shown; t++) {
        const char *title = t == 0 ? TR("Mods") : tab_at(t)->title, *id = t == 0 ? "mods" : tab_at(t)->id;
        char nm[80]; snprintf(nm, sizeof nm, "tab:%s", id);
        w_tab[t] = named(U->button(w_win, 24 + t * (TAB_W + 8), TAB_Y, TAB_W, TAB_H, title, tab_click, (void *)(intptr_t)t), 0, nm, tab_click, (void *)(intptr_t)t, title);
    }
    flat(U->panel(w_win, 24, TAB_Y + TAB_H + 7, WIN_W - 48, 1, 0), 0x633D33FF);
    w_mark = flat(U->panel(w_win, 24, TAB_Y + TAB_H + 3, TAB_W, 3, 0), GOLD);   /* under the open tab */
}
static void destroy_all(void) {
    dsl_pack_win_close();                                              /* the Import window belongs to this window */
    tab_close();
    if (w_win) U->window_close(w_win);                                 /* the window and its backdrop */
    w_win = w_back = w_mark = NULL; memset(w_tab, 0, sizeof w_tab);
    unreg_all();
    is_open = 0;
}
static int open_tries; static double open_retry_at;
static void win_esc(void *ud) { (void)ud; dsl_win_close(); }          /* the red X and Escape (the window template) */
static void open_now(void) {
    want_open = 0;
    if (!U) U = dsl_ui_kit();
    if (!U) { dsl_log("win: no widget kit: the Mods window cannot open"); return; }
    if (!is_open) {
        build(); is_open = w_win != NULL;
        if (!is_open) {                                                /* the kit's templates come with the title screen: try again */
            destroy_all();
            if (++open_tries < 120) { want_open = 1; open_retry_at = now_s() + 0.5; }   /* up to a minute */
            else { dsl_log("win: the window could not be built (%d tries)", open_tries); open_tries = 0; }
            return;
        }
        open_tries = 0;
        dsl_log("win: Mods window open");
    }
    int t = 0;
    for (int i = 1; i < ntabs_shown; i++) if (tab_at(i) && !strcmp(tab_at(i)->id, want_tab)) t = i;
    tab_select(t);
}

/* "put people back exactly where they were" (owner): Apply came from this window, so the new game opens it again.
   The request travels in the soft restart's handoff (dsl_soft_reopen_request / dsl_soft_take_reopen), never in a file. */
void dsl_win_init(void) {
    unity_init(); U = dsl_ui_kit();
    dsl_log("win: Mods window ready (%s)", U ? "kit ok" : "no kit yet");
}
static void rebind(int wm) {                                          /* the Mods tab changes its meaning: build it again */
    if (wm != world_mode && is_open && cur == 0) { world_mode = wm; tab_close(); return; }
    world_mode = wm;
}
void dsl_win_open(const char *tab_id) { if (!is_open) { set_page[0] = 0; m_tab = 0; newgame_origin = 0; } rebind(0); snprintf(want_tab, sizeof want_tab, "%s", tab_id ? tab_id : "mods"); want_open = 1; }
void dsl_win_open_newgame(void) {
    newgame_origin = 1;
    if (!is_open) { set_page[0] = 0; m_tab = 0; }
    rebind(0);
    if (dsl_newgame_last_differs()) {
        const char *want[NM]; int nw = dsl_newgame_last_mods(want, NM);
        if (nw >= 0) {
            nkeep = 0;
            for (int i = 0; i < dsl_mods_count() && nkeep < NM; i++) {
                const DSLModInfo *m = dsl_mods_at(i);
                if (!m || m->hidden || dsl_mod_is_difficulty(m->id) || (m->fix && m->wrong_build)) continue;
                int in = 0; for (int k = 0; k < nw; k++) if (!strcmp(want[k], m->id)) { in = 1; break; }
                snprintf(keep_ids[nkeep], 64, "%s", m->id); keep_on[nkeep++] = in;
            }
            static char ls[16384];
            if (dsl_newgame_last_settings(ls, sizeof ls) > 0) { dsl_settings_undo(); dsl_settings_take_lines(ls); }
            snprintf(carry_note, sizeof carry_note, "%s", TR("Defaulted to your last new world's mods. Click Apply to use them."));
            dsl_log("win: New Game [Change]: defaulted switches to last new world's %d mod(s)", nw);
        }
    }
    snprintf(want_tab, sizeof want_tab, "mods"); want_open = 1;
}
/* the window opens with a reason on its status line (the template of the failed Apply above: carry_note -> m_note); the
   note stays until the player changes something. Boot guard (dsl_main.c dsl_safety_frame, owner 2026-11-02: "the Mods
   window should open by itself, with the message shown on it"). */
void dsl_win_open_note(const char *tab_id, const char *note) {
    snprintf(carry_note, sizeof carry_note, "%s", note ? note : ""); dsi_utf8_fix_end(carry_note);
    if (is_open && cur == 0 && !world_mode) { snprintf(m_note, sizeof m_note, "%s", carry_note); carry_note[0] = 0; mods_sync(); }   /* open: now (no rebuild) */
    dsl_log("win: opens with the note: %s", note ? note : "");
    dsl_win_open(tab_id);
}
void dsl_win_open_world(const char *guid, const char *name) {
    if (!guid || !*guid) { dsl_win_open(NULL); return; }
    int same = world_mode && !strcmp(world_guid, guid);
    if (!same && is_open && cur == 0) tab_close();
    snprintf(world_guid, sizeof world_guid, "%s", guid); snprintf(world_name, sizeof world_name, "%s", name ? name : "");
    world_mode = 1;
    snprintf(want_tab, sizeof want_tab, "mods"); want_open = 1;
    dsl_log("win: Mods for world %s (%s)", guid, world_name);
}
int dsl_win_is_open(void) { return is_open; }
/* the game's language changed (only at the title, from Options): an open window is built again in the new language,
   with the switches as the player left them */
void dsl_win_relang(void) {
    if (!is_open) return;
    if (cur == 0) { nkeep = 0; for (int i = 0; i < nmods && nkeep < NM; i++) { snprintf(keep_ids[nkeep], 64, "%s", mods[i].m->id); keep_on[nkeep++] = mods[i].on; } }
    destroy_all();
    snprintf(want_tab, sizeof want_tab, "mods"); want_open = 1;
    dsl_log("win: language %s: the Mods window is built again", dsi_code());
}
void dsl_win_close(void) {
    if (!is_open) return;
    if (!tab_can_close()) { dsl_log("win: the open tab does not close now"); return; }
    num_commit_all(1);                                                 /* a typed local value (number field) is kept */
    if (!applying) { dsl_mods_draft(NULL, -1); dsl_settings_undo(); }   /* closed without Apply: the prewarmed game quits, drafts go */
    set_page[0] = 0; newgame_origin = 0;
    destroy_all();
    dsl_log("win: Mods window closed");
}

/* test only (dsl_reg.c test requests): a named control of the open window */
DSLObj dsl_win_test_control(const char *name) { for (int i = 0; i < nreg; i++) if (reg[i].w && !strcmp(reg[i].name, name)) return reg[i].w; return NULL; }

/* ---------------------------------------------------------------- test driver */
static const char *test_dir; static int test_checked;
static void test_answer(const char *seq, int ok, const char *msg, int dump) {
    static char out[65536];
    size_t o = (size_t)snprintf(out, sizeof out, "{\"seq\":\"%s\",\"ok\":%d,\"msg\":\"%s\",\"open\":%d,\"tab\":%d,\"busy\":\"%s\"", seq, ok, msg, is_open, cur,
                                dsl_busy_reason() ? "yes" : "");
    if (dump) {
        o += (size_t)snprintf(out + o, sizeof out - o, ",\"controls\":[");
        for (int i = 0, k = 0; i < nreg && o + 400 < sizeof out; i++) {
            if (!reg[i].w) continue;
            char t[200]; size_t j = 0; for (const char *c = reg[i].text; *c && j + 3 < sizeof t; c++) { if (*c == '"' || *c == '\\') t[j++] = '\\'; t[j++] = *c; } t[j] = 0;
            int on = reg[i].kind == 1 ? U->toggle_get(reg[i].w) : -1;
            if (reg[i].kind == 6) { U->field_get(reg[i].w, reg[i].text, sizeof reg[i].text); j = 0; for (const char *c = reg[i].text; *c && j + 3 < sizeof t; c++) { if (*c == '"' || *c == '\\') t[j++] = '\\'; t[j++] = *c; } t[j] = 0; }
            o += (size_t)snprintf(out + o, sizeof out - o, "%s{\"name\":\"%s\",\"kind\":%d,\"text\":\"%s\",\"on\":%d}", k++ ? "," : "", reg[i].name, reg[i].kind, t, on);
        }
        o += (size_t)snprintf(out + o, sizeof out - o, "]");
    }
    snprintf(out + o, sizeof out - o, "}\n");
    char p[1200], tmp[1300]; snprintf(p, sizeof p, "%s/result.json", test_dir); snprintf(tmp, sizeof tmp, "%s.tmp", p);
    FILE *f = fopen(tmp, "w"); if (f) { fputs(out, f); fclose(f); rename(tmp, p); }
}
static int shot(const char *path) {
    if (!m_shot) { m_shot = mth("UnityEngine", "ScreenCapture", "CaptureScreenshotAsTexture", 0); m_png = mth("UnityEngine", "ImageConversion", "EncodeToPNG", 1);
                   m_destroy = mth("UnityEngine", "Object", "Destroy", 1); }
    if (!m_shot || !m_png) return -1;
    Obj tex = CALL0(m_shot, Obj)(m_shot); if (!tex) return -1;
    Obj png = CALL(m_png, Obj, Obj)(tex, m_png);
    if (m_destroy) CALL(m_destroy, void, Obj)(tex, m_destroy);
    if (!png) return -1;
    char tmp[1300]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb"); if (!f) return -1;
    fwrite((char *)png + 0x20, 1, (size_t)*(uintptr_t *)((char *)png + 0x18), f); fclose(f);
    return rename(tmp, path);
}
static void test_frame(void) {
    char p[1200]; snprintf(p, sizeof p, "%s/cmd.json", test_dir);
    FILE *f = fopen(p, "r"); if (!f) return;
    char buf[4096]; size_t n = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[n] = 0;
    char done[1300]; snprintf(done, sizeof done, "%s/cmd.done.json", test_dir); rename(p, done);
    JNode *j = json_parse(buf);
    const char *op = json_str(j, "op"), *seq = json_str(j, "seq") ? json_str(j, "seq") : "", *target = json_str(j, "target");
    char msg[300] = ""; int ok = 1, dump = 0;
    Reg *r = NULL; if (target) for (int i = 0; i < nreg; i++) if (reg[i].w && !strcmp(reg[i].name, target)) r = &reg[i];
    if (!op) { ok = 0; snprintf(msg, sizeof msg, "bad command"); }
    else if (!strcmp(op, "open")) { dsl_win_open(json_str(j, "tab")); open_now(); }
    else if (!strcmp(op, "close")) dsl_win_close();
    else if (!strcmp(op, "open_world")) { dsl_win_open_world(json_str(j, "guid"), json_str(j, "world")); open_now(); }
    else if (!strcmp(op, "state")) dump = 1;
    else if (!strcmp(op, "shot")) { char sp[1300]; snprintf(sp, sizeof sp, "%s/%s.png", test_dir, json_str(j, "name") ? json_str(j, "name") : "shot"); ok = shot(sp) == 0; snprintf(msg, sizeof msg, "%s", sp); }
    else if (!strcmp(op, "click") || !strcmp(op, "type")) {
        if (!r) { ok = 0; snprintf(msg, sizeof msg, "no control %s", target ? target : ""); }
        else if (!strcmp(op, "type") && json_get(j, "keys")) {          /* typed keys (TMP_InputField.ProcessEvent: its validation) */
            int dsl_ui_test_type(DSLObj field, const char *chars);
            U->field_set(r->w, ""); ok = dsl_ui_test_type(r->w, json_str(j, "text") ? json_str(j, "text") : "") >= 0;
            U->field_get(r->w, r->text, sizeof r->text);
        }
        else if (!strcmp(op, "type")) { U->field_set(r->w, json_str(j, "text") ? json_str(j, "text") : ""); snprintf(r->text, sizeof r->text, "%s", json_str(j, "text") ? json_str(j, "text") : ""); }
        else {
            if (r->kind == 1) U->toggle_set(r->w, !U->toggle_get(r->w));    /* the kit flips a toggle before its callback */
            if (r->cb) r->cb(r->ud, r->w);
        }
    } else if (!strcmp(op, "value")) {                                 /* a value row's index / a slider's value, then its callback */
        JNode *v = json_get(j, "value");
        if (!r || !v || v->t != JN_NUM || (r->kind != 4 && r->kind != 5)) { ok = 0; snprintf(msg, sizeof msg, "no value control %s", target ? target : ""); }
        else { if (r->kind == 5) U->slider_set(r->w, (int)v->num); else U->value_set(r->w, (int)v->num); if (r->cb) r->cb(r->ud, r->w); }
    } else if (!strcmp(op, "dep_answer")) {                            /* the switch rule's question (a game notice box) */
        JNode *v = json_get(j, "yes");
        if (!ndq) { ok = 0; snprintf(msg, sizeof msg, "no question"); }
        else { snprintf(msg, sizeof msg, "%d", ndq); if (DSL_UI_HAS(U, notice_close)) U->notice_close();
               if (v && v->t == JN_BOOL && v->b) dep_off_yes(NULL, NULL); else dep_off_no(NULL, NULL); }
    } else if (!strcmp(op, "esc")) { if (dsl_pack_win_is_open()) dsl_pack_win_close(); else if (is_open && !naming) dsl_win_close(); else if (naming) naming_show(0); }
    else { ok = 0; snprintf(msg, sizeof msg, "unknown op %s", op); }
    test_answer(seq, ok, msg, dump);
    json_free(j);
}

void dsl_win_frame(void) {
    if (!test_checked) { test_checked = 1; test_dir = getenv("DSL_UI_TEST"); if (test_dir && !*test_dir) test_dir = NULL; }
    apply_watch();
    if (!dsl_busy_reason()) { const char *ro = dsl_soft_take_reopen();          /* B after the swap: once */
        if (ro && !strcmp(ro, "newgame")) {
            extern void dsl_newgame_reopen_request(void) __attribute__((weak));
            dsl_log("win: reopening New Game after Apply restart");
            if (dsl_newgame_reopen_request) dsl_newgame_reopen_request();
        } else if (ro) { dsl_log("win: opens again after the Apply restart (%s)", ro); dsl_win_open(ro); } }
    if (want_open && now_s() >= open_retry_at) open_now();
    if (is_open) {
        int f = (int)(now_s() * 6) % SLOGEL_FRAMES;                   /* Mud Slogel idle, 6 frames per second */
        if (f != slogel_shown && w_slogel[f]) { if (slogel_shown >= 0 && w_slogel[slogel_shown]) U->set_active(w_slogel[slogel_shown], 0); U->set_active(w_slogel[f], 1); slogel_shown = f; }
        if (dsl_pack_ready()) {                                         /* a pack import's files are in: the group is saved here */
            keep_switches(); dsl_pack_finish();                         /* the mods list is read again (its strings change) */
            char t[400] = "", g[80]; int s = dsl_pack_state(NULL, t, sizeof t, g, sizeof g);
            if (cur == 0) { mods_tab_reload(); snprintf(m_note, sizeof m_note, "%s", t); dsl_log("win: pack import ended (%d): %s", s, t); mods_sync(); }
        }
        dsl_pack_win_frame();
        { static int pk_last; char t[400] = ""; int s = dsl_pack_state(NULL, t, sizeof t, NULL, 0);   /* Apply waits while it installs */
          if (s != pk_last && cur == 0) {
              if (s == -1 && pk_last >= 1 && pk_last <= 3 && !dsl_pack_win_is_open()) snprintf(m_note, sizeof m_note, "%s", t);   /* the window is closed */
              mods_sync();
          }
          pk_last = s; }
        if (cur == 0) { mods_update(); num_focus_frame(); }
        else if (cur > 0) { const DSLTab *t = tab_at(cur); if (t && t->update) t->update(t->ud); }
    }
    if (test_dir && !dsl_soft_wanted()) { static int k; if (++k % 3 == 0) test_frame(); }   /* a hidden B (prewarm) leaves the commands to A */
}
