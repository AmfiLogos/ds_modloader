// dsl_progress.c - the progress overlay of a soft restart, styled directly from Dungeon Settlers' native UI:
//   - Centered modes (D_PANEL, D_ORNAMENT): transparent 1920x1080 root + oversized full-bleed #19171D backdrop child so
//     every aspect ratio (16:10, 16:9, 21:9, 4:3) fills edge-to-edge with zero letterbox seam, zero LoadingUI tip text
//     bleeding past the card edges, and zero double-loading clash with NOW LOADING.
//   - Outer frame: Tooltip_ETC Box 138x200 9-slice at 2x pixel scale (notched copper rim + #241E1F inner groove) over a
//     soft layered shadow, with darker #222025 header/footer around a lighter #312D36 inset well.
//   - Native Devider / Devider_LowLevel copper dividers and Options HorizontalNumbericBar slim track + bronze fill.
//   - D_STRIP blends seamlessly into LoadingUI (#222025) above NOW LOADING with tapered native hairlines (no heavy box).
// Long mod lists ("Loading <mods>") wrap cleanly inside the inset well; the card resizes so text never overlaps.
// The log line stays unchanged ("progress: N% <english step>") for deterministic tests. Shared C: Mac & Windows.
#include "../src/dsl_internal.h"
#include "../src/dsl_menu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int dsl_soft_progress_view(int *pct, char *text, size_t cap, char *arg, size_t acap, int *panel, long *seed);   /* src/dsl_soft.c */
void dsl_ui_raise(DSLObj o, int order);
void dsl_ui_fit_screen(DSLObj w, float wd, float h, float ay);

#define CLEAR_C     0x01000000u   /* non-zero uint32 so rgba_col() uses alpha=0 rather than default white */
#define BG_CANVAS   0x19171DFFu   /* full-bleed warm obsidian-plum backdrop matching native #222025 palette */
#define SH_OUTER    0x09070C66u
#define SH_INNER    0x050408AAu
#define TITLE_C     0xEFE6D6FFu
#define GOLD_C      0xD9BE8FFFu
#define BODY_C      0xDCD0C0FFu
#define MUTED_C     0xA69085FFu
#define OUTER_DARK  0x222025FFu
#define STRIP_BG    0x1D1B20E8u
#define WELL_CARD   0x312D36FFu
#define WELL_GROOVE 0x1A171DFFu
#define BAR_TRACK   0x17141AFFu
#define BAR_FILL    0xC48A55FFu
#define FALL_RIM    0x915847FFu
#define FALL_DIV    0x8C6245FFu

static const DSLUi *U;
enum { D_STRIP, D_PANEL, D_ORNAMENT };

static DSLObj root, scrim, sh_out, sh_in, card, card_inner, hdr_div, foot_div, well_rim, well_bg;
static DSLObj f_bt, f_bb, f_bl, f_br; /* fallback 1px muted rim only when native Box sprite is not yet loaded */
static DSLObj bar_track, bar_fill;
static DSLObj title_t, step_t, pct_t, sub_t, foot_t;
static int built_panel = -1, last_pct = -1, last_fit = -1, has_box_spr = 0, has_hbar_spr = 0;
static float fill_x, fill_y, fill_h, fill_w;
static char last_text[160], last_arg[512];
static unsigned last_gen;

static DSLObj flat_at(DSLObj parent, float x, float y, float w, float h, uint32_t c) {
    DSLObj p = U->panel(parent, x, y, w, h, c);
    if (p) dsl_ui_flat(p, c);
    return p;
}
static DSLObj nspr_at(DSLObj parent, float x, float y, float w, float h, int kind, uint32_t tint, uint32_t fallback_c, int *used_spr) {
    DSLObj p = U->panel(parent, x, y, w, h, 0);
    int ok = p ? dsl_ui_native_sprite(p, kind, tint) : 0;
    if (p && !ok) dsl_ui_flat(p, fallback_c);
    if (used_spr) *used_spr = ok;
    return p;
}
static float text_h(DSLObj t, float w) { return (t && U->text_height) ? U->text_height(t, w) : 0.f; }
static void destroy_ui(void) {
    if (root) U->destroy(root);
    root = scrim = sh_out = sh_in = card = card_inner = hdr_div = foot_div = well_rim = well_bg = NULL;
    f_bt = f_bb = f_bl = f_br = NULL;
    bar_track = bar_fill = NULL;
    title_t = step_t = pct_t = sub_t = foot_t = NULL;
    built_panel = -1; last_fit = -1; last_pct = -1; has_box_spr = 0; has_hbar_spr = 0;
    last_text[0] = 0; last_arg[0] = 0;
}

/* Native Box 138x200 outer shell (notched copper rim + #241E1F inner groove) + soft layered drop shadow */
static void native_box_build(float x, float y, float w, float h) {
    sh_out = flat_at(root, x - 12, y - 8, w + 24, h + 22, SH_OUTER);
    sh_in  = flat_at(root, x - 4,  y - 2, w + 8,  h + 8,  SH_INNER);
    card = nspr_at(root, x, y, w, h, DSL_NSPR_BOX, 0xFFFFFFFFu, OUTER_DARK, &has_box_spr);
    if (!card) return;
    if (has_box_spr) {
        /* Keep outer 6 units (notched copper rim + 1px dark groove) intact, darken body behind header/footer to #222025 */
        card_inner = flat_at(card, 6, 6, w - 12, h - 12, OUTER_DARK);
    } else {
        /* Fallback before sprites finish loading: subtle muted copper rim + dark inner body */
        f_bt = flat_at(card, 0, 0, w, 2, FALL_RIM);
        f_bb = flat_at(card, 0, h - 2, w, 2, FALL_RIM);
        f_bl = flat_at(card, 0, 0, 2, h, FALL_RIM);
        f_br = flat_at(card, w - 2, 0, 2, h, FALL_RIM);
        card_inner = flat_at(card, 4, 4, w - 8, h - 8, OUTER_DARK);
    }
}
static void native_box_place(float x, float y, float w, float h) {
    if (sh_out) U->place(sh_out, x - 12, y - 8, w + 24, h + 22);
    if (sh_in)  U->place(sh_in,  x - 4,  y - 2, w + 8,  h + 8);
    if (card) U->place(card, x, y, w, h);
    if (has_box_spr) {
        if (card_inner) U->place(card_inner, 6, 6, w - 12, h - 12);
    } else {
        if (f_bt) U->place(f_bt, 0, 0, w, 2);
        if (f_bb) U->place(f_bb, 0, h - 2, w, 2);
        if (f_bl) U->place(f_bl, 0, 0, 2, h);
        if (f_br) U->place(f_br, w - 2, 0, 2, h);
        if (card_inner) U->place(card_inner, 4, 4, w - 8, h - 8);
    }
}

static void bar_build(DSLObj parent, float x, float y, float w, float h) {
    bar_track = nspr_at(parent, x, y, w, h, DSL_NSPR_HBAR, 0xFFFFFFFFu, BAR_TRACK, &has_hbar_spr);
    fill_x = x + 3; fill_y = y + 3; fill_h = h - 6; fill_w = w - 6;
    if (fill_h < 4.f) { fill_y = y + 2; fill_h = h - 4; }
    int okf = 0;
    bar_fill = nspr_at(parent, fill_x, fill_y, 0, fill_h, DSL_NSPR_HFILL, BAR_FILL, BAR_FILL, &okf);
}
static void bar_place(float x, float y, float w, float h, int pct) {
    if (bar_track) U->place(bar_track, x, y, w, h);
    fill_x = x + 3; fill_y = y + 3; fill_h = h - 6; fill_w = w - 6;
    if (fill_h < 4.f) { fill_y = y + 2; fill_h = h - 4; }
    float fw = fill_w * (float)(pct < 0 ? 0 : pct > 100 ? 100 : pct) / 100.f;
    int show = fw > 0.5f;
    if (bar_fill) { U->set_active(bar_fill, show); U->place(bar_fill, fill_x, fill_y, fw, fill_h); }
}

/* design B: LoadingUI-native bottom strip (blends into the game's #222025 loading screen above NOW LOADING) */
static void build_strip(void) {
    root = flat_at(NULL, 0, 0, 1920, 1080, CLEAR_C); if (!root) return;
    U->esc_push(root, NULL, NULL, DSL_ESC_HUD);
    float w = 1520, h = 114;
    card = flat_at(root, (1920 - w) / 2, 1080 - 112 - h, w, h, STRIP_BG);
    if (!card) return;
    hdr_div = nspr_at(card, 0, 0, w, 4, DSL_NSPR_DIVLO, 0xFFFFFFFFu, FALL_DIV, NULL);
    foot_div = nspr_at(card, 0, h - 4, w, 4, DSL_NSPR_DIVLO, 0xFFFFFFFFu, FALL_DIV, NULL);
    title_t = U->text(card, 28, 12, 480, 36, TR("Applying mods"), 25, DSL_TXT_LEFT | DSL_TXT_TITLE, TITLE_C);
    step_t = U->text(card, 520, 14, w - 656, 32, "", 21, DSL_TXT_RIGHT, BODY_C);
    pct_t = U->text(card, w - 128, 14, 100, 32, "", 21, DSL_TXT_RIGHT | DSL_TXT_TITLE, GOLD_C);
    bar_build(card, 28, 56, w - 56, 16);
    sub_t = U->text(card, 28, 80, w - 56, 24, "", 17, DSL_TXT_LEFT | DSL_TXT_WRAP, MUTED_C);
    U->set_active(sub_t, 0);
}

/* design C: native Dungeon Settlers centered popup (full-bleed backdrop, dark header, copper divider, inset well) */
static void build_ornament(void) {
    root = flat_at(NULL, 0, 0, 1920, 1080, CLEAR_C); if (!root) return;
    U->esc_push(root, NULL, NULL, DSL_ESC_HUD);
    scrim = flat_at(root, -4000, -4000, 9920, 9080, BG_CANVAS);
    float w = 880, h = 250;
    native_box_build((1920 - w) / 2, (1080 - h) / 2, w, h);
    if (!card) return;
    title_t = U->text(card, 40, 22, w - 80, 44, TR("Applying mods"), 34, DSL_TXT_CENTER | DSL_TXT_TITLE, TITLE_C);
    hdr_div = nspr_at(card, 40, 76, w - 80, 6, DSL_NSPR_DIV, 0xFFFFFFFFu, FALL_DIV, NULL);
    well_rim = flat_at(card, 40, 96, w - 80, 104, WELL_GROOVE);
    well_bg = flat_at(card, 42, 98, w - 84, 100, WELL_CARD);
    step_t = U->text(card, 68, 114, w - 252, 32, "", 22, DSL_TXT_LEFT, BODY_C);
    pct_t = U->text(card, w - 180, 114, 112, 32, "", 22, DSL_TXT_RIGHT | DSL_TXT_TITLE, GOLD_C);
    bar_build(card, 68, 156, w - 136, 16);
    sub_t = U->text(card, 68, 184, w - 136, 24, "", 18, DSL_TXT_LEFT | DSL_TXT_WRAP, MUTED_C);
    U->set_active(sub_t, 0);
}

/* design A: Flow K centered popup matching NEW GAME SETTINGS / CommonNotice */
static void build_panel(void) {
    root = flat_at(NULL, 0, 0, 1920, 1080, CLEAR_C); if (!root) return;
    U->esc_push(root, NULL, NULL, DSL_ESC_HUD);
    scrim = flat_at(root, -4000, -4000, 9920, 9080, BG_CANVAS);
    float w = 840, h = 276;
    native_box_build((1920 - w) / 2, (1080 - h) / 2, w, h);
    if (!card) return;
    title_t = U->text(card, 40, 24, w - 80, 44, TR("Applying mods"), 34, DSL_TXT_CENTER | DSL_TXT_TITLE, TITLE_C);
    hdr_div = nspr_at(card, 40, 78, w - 80, 6, DSL_NSPR_DIV, 0xFFFFFFFFu, FALL_DIV, NULL);
    well_rim = flat_at(card, 40, 98, w - 80, 104, WELL_GROOVE);
    well_bg = flat_at(card, 42, 100, w - 84, 100, WELL_CARD);
    step_t = U->text(card, 68, 116, w - 248, 32, "", 23, DSL_TXT_LEFT, BODY_C);
    pct_t = U->text(card, w - 176, 116, 108, 32, "", 23, DSL_TXT_RIGHT | DSL_TXT_TITLE, GOLD_C);
    bar_build(card, 68, 158, w - 136, 16);
    sub_t = U->text(card, 68, 186, w - 136, 24, "", 18, DSL_TXT_LEFT | DSL_TXT_WRAP, MUTED_C);
    U->set_active(sub_t, 0);
    foot_t = U->text(card, 48, 222, w - 96, 28, TR("Your world opens when this is done."), 19, DSL_TXT_CENTER, MUTED_C);
}

/* full step string for the log (exact English format preserved for tests) */
static void step_text(const char *key, const char *arg, char *out, size_t cap, int english) {
    const char *f = english ? key : TR(key);
    if (strstr(key, "%s")) snprintf(out, cap, f, arg); else snprintf(out, cap, "%s", f);
    dsi_utf8_fix_end(out);
}
/* split display text so long mod lists ("Loading %s") sit cleanly on a dedicated wrapped subtitle row */
static void step_display(const char *key, const char *arg, char *head, size_t hcap, char *sub, size_t scap) {
    if (!strcmp(key, "Loading %s") && arg && arg[0]) {
        snprintf(head, hcap, "%s", TR("Loading mods"));
        snprintf(sub, scap, "%s", arg);
        dsi_utf8_fix_end(sub);
        return;
    }
    step_text(key, arg, head, hcap, 0);
    sub[0] = 0;
}
/* "Step n of m" of the title Apply: the steps dsl_soft.c reports (by their keys), in their order */
static void step_of(const char *key, const char *text, char *out, size_t cap) {
    static const char *const order[] = { "Preparing mods", "Loading %s", "Loading game data", "Loading fonts", "Loading menus", "Almost done", "Done" };
    int n = (int)(sizeof order / sizeof order[0]), k = 0;
    for (int i = 0; i < n; i++) if (!strcmp(key, order[i])) k = i + 1;
    if (!k && !strcmp(key, "Loading mods")) k = 2;
    if (k) snprintf(out, cap, TR("Step %d of %d \xC2\xB7 %s"), k, n, text); else snprintf(out, cap, "%s", text);
    dsi_utf8_fix_end(out);
}

static void layout_state(int design, int pct, const char *head, const char *sub) {
    char pb[32]; snprintf(pb, sizeof pb, "%d%%", pct);
    if (step_t) U->set_text(step_t, head);
    if (pct_t) U->set_text(pct_t, pb);
    int has_sub = sub && sub[0] != 0;
    if (design == D_PANEL) {
        float w = 840, sw = w - 136, sh = 0;
        if (sub_t) {
            U->set_active(sub_t, has_sub);
            if (has_sub) { U->set_text(sub_t, sub); sh = text_h(sub_t, sw); if (sh < 24.f) sh = 24.f; U->place(sub_t, 68, 186, sw, sh); }
        }
        float inner_h = has_sub ? (186.f - 100.f) + sh + 22.f : 100.f;
        float fy = 100.f + inner_h + 22.f;
        float h = fy + 28.f + 26.f;
        native_box_place((1920 - w) / 2, (1080 - h) / 2, w, h);
        if (well_rim) U->place(well_rim, 40, 98, w - 80, inner_h + 4);
        if (well_bg) U->place(well_bg, 42, 100, w - 84, inner_h);
        if (foot_t) U->place(foot_t, 48, fy, w - 96, 28);
        bar_place(68, 158, sw, 16, pct);
    } else if (design == D_ORNAMENT) {
        float w = 880, sw = w - 136, sh = 0;
        if (sub_t) {
            U->set_active(sub_t, has_sub);
            if (has_sub) { U->set_text(sub_t, sub); sh = text_h(sub_t, sw); if (sh < 24.f) sh = 24.f; U->place(sub_t, 68, 184, sw, sh); }
        }
        float inner_h = has_sub ? (184.f - 98.f) + sh + 22.f : 100.f;
        float h = 98.f + inner_h + 30.f;
        native_box_place((1920 - w) / 2, (1080 - h) / 2, w, h);
        if (well_rim) U->place(well_rim, 40, 96, w - 80, inner_h + 4);
        if (well_bg) U->place(well_bg, 42, 98, w - 84, inner_h);
        bar_place(68, 156, sw, 16, pct);
    } else {
        float w = 1520, sw = w - 56, sh = 0;
        if (sub_t) {
            U->set_active(sub_t, has_sub);
            if (has_sub) { U->set_text(sub_t, sub); sh = text_h(sub_t, sw); if (sh < 22.f) sh = 22.f; U->place(sub_t, 28, 80, sw, sh); }
        }
        float h = has_sub ? 80.f + sh + 18.f : 88.f;
        if (card) U->place(card, (1920 - w) / 2, 1080 - 112 - h, w, h);
        if (hdr_div) U->place(hdr_div, 0, 0, w, 4);
        if (foot_div) U->place(foot_div, 0, h - 4, w, 4);
        bar_place(28, 56, sw, 16, pct);
    }
}

void dsl_progress_frame(void) {
    static int tick; if (++tick % 3) return;
    int pct = 0, panel = 0; long seed = 0; char key[160] = "", arg[512] = "";
    if (!dsl_soft_progress_view(&pct, key, sizeof key, arg, sizeof arg, &panel, &seed)) { if (root) destroy_ui(); return; }
    int design = panel ? D_PANEL : (seed & 1) ? D_ORNAMENT : D_STRIP;
    const char *force = getenv("DSL_PROGRESS_DESIGN");                     /* test only: strip | ornament */
    if (!panel && force && !strcmp(force, "strip")) design = D_STRIP;
    if (!panel && force && !strcmp(force, "ornament")) design = D_ORNAMENT;
    if (!U) U = dsl_ui_kit();
    if (!U) return;
    if (root && (built_panel != design || last_gen != dsi_generation())) destroy_ui();
    last_gen = dsi_generation();
    if (!root) {
        if (design == D_PANEL) build_panel(); else if (design == D_ORNAMENT) build_ornament(); else build_strip();
        if (!root) return;
        built_panel = design; dsl_ui_raise(root, 32100);
        dsl_log("progress: %s shown (box=%d hbar=%d)", design == D_PANEL ? "centered panel" : design == D_ORNAMENT ? "ornament bar" : "bottom strip", has_box_spr, has_hbar_spr);
    }
    dsl_ui_fit_screen(root, 1920, 1080, design == D_STRIP ? 0.f : 0.5f);
    last_fit = built_panel;
    if (pct == last_pct && !strcmp(key, last_text) && !strcmp(arg, last_arg)) return;
    last_pct = pct; snprintf(last_text, sizeof last_text, "%s", key); snprintf(last_arg, sizeof last_arg, "%s", arg);
    char head[400], sub[600], line[500];
    step_display(key, arg, head, sizeof head, sub, sizeof sub);
    if (design == D_ORNAMENT) step_of(key, head, line, sizeof line);
    else snprintf(line, sizeof line, "%s", head);
    layout_state(design, pct, line, sub);
    { char en[700]; step_text(key, arg, en, sizeof en, 1); dsl_log("progress: %d%% %s", pct, en); }   /* the log stays English */
}
