// dsl_progress.c - the progress overlay of a soft restart (styled to match Dungeon Settlers' Box windows:
// crisp 2px copper border, dark body, slate header band, Cinzel title, recessed well and beveled bronze/gold bar).
//   Apply at the title: bottom strip (D_STRIP) or centered banner (D_ORNAMENT), chosen from apply time in handoff.
//   Flow K (a world with other mods, restart straight into it): centered panel (D_PANEL) with "Your world opens when this is done."
// Long mod lists ("Loading <mods>") split onto their own wrapped, dynamically measured row so text never overlaps the bar
// or footer. The log line stays unchanged ("progress: N% <english step>") for deterministic tests. Shared C: Mac & Windows.
#include "../src/dsl_internal.h"
#include "../src/dsl_menu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int dsl_soft_progress_view(int *pct, char *text, size_t cap, char *arg, size_t acap, int *panel, long *seed);   /* src/dsl_soft.c */
void dsl_ui_flat(DSLObj o, uint32_t rgba);                                  /* src/dsl_ui.c */
void dsl_ui_raise(DSLObj o, int order);
void dsl_ui_fit_screen(DSLObj w, float wd, float h, float ay);

#define TITLE_C    0xEFE6D6FFu
#define GOLD_C     0xD9BE8FFFu
#define BODY_C     0xCFC4B4FFu
#define MUTED_C    0xA69085FFu
#define COPPER_C   0xB6835AFFu
#define BORDER_C   0xB6835AFFu
#define BORDER_IN  0x5A3D2BFFu
#define BRONZE_DK  0x7A5134FFu
#define BRONZE_HI  0xDFC496CCu
#define WELL_C     0x141218FFu
#define WELL_SHAD  0x09080CFFu
#define PANEL_BG   0x222025FFu
#define STRIP_BG   0x222025F0u
#define BAND_BG    0x2D2A31FFu

static const DSLUi *U;
enum { D_STRIP, D_PANEL, D_ORNAMENT };

static DSLObj root, card, card_bg, band_bg, hdr_line, bdr_l, bdr_r, bdr_t, bdr_b;
static DSLObj bar_bdr, bar_well, bar_shad, fill, fill_hi, fill_lo;
static DSLObj title_t, step_t, pct_t, sub_t, foot_t;
static int built_panel = -1, last_pct = -1, last_fit = -1;
static float fill_x, fill_y, fill_h, fill_w;
static char last_text[160], last_arg[512];
static unsigned last_gen;

static DSLObj flat_at(DSLObj parent, float x, float y, float w, float h, uint32_t c) {
    DSLObj p = U->panel(parent, x, y, w, h, c);
    if (p) dsl_ui_flat(p, c);
    return p;
}
static float text_h(DSLObj t, float w) { return (t && U->text_height) ? U->text_height(t, w) : 0.f; }
static void destroy_ui(void) {
    if (root) U->destroy(root);
    root = card = card_bg = band_bg = hdr_line = bdr_l = bdr_r = bdr_t = bdr_b = NULL;
    bar_bdr = bar_well = bar_shad = fill = fill_hi = fill_lo = NULL;
    title_t = step_t = pct_t = sub_t = foot_t = NULL;
    built_panel = -1; last_fit = -1; last_pct = -1; last_text[0] = 0; last_arg[0] = 0;
}

/* 2px explicit border stays razor-sharp on all 4 sides at every resolution (including 960x540 = 0.5x canvas scale) */
static void card_frame_build(float x, float y, float w, float h, uint32_t bg) {
    card = flat_at(root, x, y, w, h, 0x00000001u);
    if (!card) return;
    card_bg = flat_at(card, 2, 2, w - 4, h - 4, bg);
    bdr_t = flat_at(card, 0, 0, w, 2, BORDER_C);
    bdr_b = flat_at(card, 0, h - 2, w, 2, BORDER_C);
    bdr_l = flat_at(card, 0, 0, 2, h, BORDER_C);
    bdr_r = flat_at(card, w - 2, 0, 2, h, BORDER_C);
}
static void card_frame_place(float x, float y, float w, float h) {
    if (card) U->place(card, x, y, w, h);
    if (card_bg) U->place(card_bg, 2, 2, w - 4, h - 4);
    if (bdr_t) U->place(bdr_t, 0, 0, w, 2);
    if (bdr_b) U->place(bdr_b, 0, h - 2, w, 2);
    if (bdr_l) U->place(bdr_l, 0, 0, 2, h);
    if (bdr_r) U->place(bdr_r, w - 2, 0, 2, h);
}

static void bar_build(DSLObj parent, float x, float y, float w, float h) {
    bar_bdr = flat_at(parent, x, y, w, h, BORDER_IN);
    bar_well = flat_at(parent, x + 2, y + 2, w - 4, h - 4, WELL_C);
    bar_shad = flat_at(parent, x + 2, y + 2, w - 4, 2, WELL_SHAD);
    fill_x = x + 4; fill_y = y + 4; fill_h = h - 8; fill_w = w - 8;
    fill = flat_at(parent, fill_x, fill_y, 0, fill_h, COPPER_C);
    fill_hi = flat_at(parent, fill_x, fill_y, 0, 2, BRONZE_HI);
    fill_lo = flat_at(parent, fill_x, fill_y + fill_h - 2, 0, 2, BRONZE_DK);
}
static void bar_place(float x, float y, float w, float h, int pct) {
    if (bar_bdr) U->place(bar_bdr, x, y, w, h);
    if (bar_well) U->place(bar_well, x + 2, y + 2, w - 4, h - 4);
    if (bar_shad) U->place(bar_shad, x + 2, y + 2, w - 4, 2);
    fill_x = x + 4; fill_y = y + 4; fill_h = h - 8; fill_w = w - 8;
    float fw = fill_w * (float)(pct < 0 ? 0 : pct > 100 ? 100 : pct) / 100.f;
    int show = fw > 0.5f;
    if (fill) { U->set_active(fill, show); U->place(fill, fill_x, fill_y, fw, fill_h); }
    if (fill_hi) { U->set_active(fill_hi, show && fill_h >= 6); U->place(fill_hi, fill_x, fill_y, fw, 2); }
    if (fill_lo) { U->set_active(fill_lo, show && fill_h >= 6); U->place(fill_lo, fill_x, fill_y + fill_h - 2, fw, 2); }
}

/* design B: bottom strip matching the game's dark framed panels (NOW LOADING sits below right) */
static void build_strip(void) {
    root = flat_at(NULL, 0, 0, 1920, 1080, 0x00000001u); if (!root) return;
    U->esc_push(root, NULL, NULL, DSL_ESC_HUD);
    float w = 1664, h = 140;
    card_frame_build((1920 - w) / 2, 1080 - 94 - h, w, h, STRIP_BG);
    if (!card) return;
    band_bg = flat_at(card, 2, 2, w - 4, 54, BAND_BG);
    hdr_line = flat_at(card, 2, 56, w - 4, 2, BORDER_IN);
    title_t = U->text(card, 32, 10, 520, 38, TR("Applying mods"), 26, DSL_TXT_LEFT | DSL_TXT_TITLE, TITLE_C);
    step_t = U->text(card, 560, 12, w - 692, 34, "", 22, DSL_TXT_RIGHT, BODY_C);
    pct_t = U->text(card, w - 124, 12, 92, 34, "", 22, DSL_TXT_RIGHT | DSL_TXT_TITLE, GOLD_C);
    bar_build(card, 32, 74, w - 64, 24);
    sub_t = U->text(card, 32, 108, w - 64, 24, "", 17, DSL_TXT_LEFT | DSL_TXT_WRAP, MUTED_C);
    U->set_active(sub_t, 0);
}

/* design C: centered banner matching window_std */
static void build_ornament(void) {
    root = flat_at(NULL, 0, 0, 1920, 1080, 0x00000084u); if (!root) return;
    U->esc_push(root, NULL, NULL, DSL_ESC_HUD);
    float w = 960, h = 264;
    card_frame_build((1920 - w) / 2, (1080 - h) / 2, w, h, PANEL_BG);
    if (!card) return;
    band_bg = flat_at(card, 2, 2, w - 4, 78, BAND_BG);
    hdr_line = flat_at(card, 2, 80, w - 4, 2, COPPER_C);
    title_t = U->text(card, 32, 4, w - 64, 74, TR("Applying mods"), 36, DSL_TXT_CENTER | DSL_TXT_TITLE, TITLE_C);
    bar_build(card, 68, 114, w - 136, 28);
    step_t = U->text(card, 68, 158, w - 244, 34, "", 23, DSL_TXT_LEFT, BODY_C);
    pct_t = U->text(card, w - 176, 158, 108, 34, "", 23, DSL_TXT_RIGHT | DSL_TXT_TITLE, GOLD_C);
    sub_t = U->text(card, 68, 200, w - 136, 24, "", 18, DSL_TXT_LEFT | DSL_TXT_WRAP, MUTED_C);
    U->set_active(sub_t, 0);
}

/* design A: centered Flow K panel matching window_std (2px copper border + header band + copper line + framed bar) */
static void build_panel(void) {
    root = flat_at(NULL, 0, 0, 1920, 1080, 0x00000090u); if (!root) return;
    U->esc_push(root, NULL, NULL, DSL_ESC_HUD);
    float w = 880, h = 310;
    card_frame_build((1920 - w) / 2, (1080 - h) / 2, w, h, PANEL_BG);
    if (!card) return;
    band_bg = flat_at(card, 2, 2, w - 4, 82, BAND_BG);
    hdr_line = flat_at(card, 2, 84, w - 4, 2, COPPER_C);
    title_t = U->text(card, 32, 4, w - 64, 78, TR("Applying mods"), 38, DSL_TXT_CENTER | DSL_TXT_TITLE, TITLE_C);
    bar_build(card, 68, 120, w - 136, 30);
    step_t = U->text(card, 68, 168, w - 256, 34, "", 24, DSL_TXT_LEFT, BODY_C);
    pct_t = U->text(card, w - 188, 168, 120, 34, "", 24, DSL_TXT_RIGHT | DSL_TXT_TITLE, GOLD_C);
    sub_t = U->text(card, 68, 210, w - 136, 26, "", 18, DSL_TXT_LEFT | DSL_TXT_WRAP, MUTED_C);
    U->set_active(sub_t, 0);
    foot_t = U->text(card, 68, 250, w - 136, 28, TR("Your world opens when this is done."), 20, DSL_TXT_CENTER, MUTED_C);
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
        float w = 880, sw = w - 136, sh = 0;
        if (sub_t) {
            U->set_active(sub_t, has_sub);
            if (has_sub) { U->set_text(sub_t, sub); sh = text_h(sub_t, sw); if (sh < 24.f) sh = 24.f; U->place(sub_t, 68, 210, sw, sh); }
        }
        float fy = has_sub ? 210.f + sh + 26.f : 226.f;
        float h = fy + 28.f + 28.f;
        card_frame_place((1920 - w) / 2, (1080 - h) / 2, w, h);
        if (foot_t) U->place(foot_t, 68, fy, sw, 28);
        bar_place(68, 120, w - 136, 30, pct);
    } else if (design == D_ORNAMENT) {
        float w = 960, sw = w - 136, sh = 0;
        if (sub_t) {
            U->set_active(sub_t, has_sub);
            if (has_sub) { U->set_text(sub_t, sub); sh = text_h(sub_t, sw); if (sh < 24.f) sh = 24.f; U->place(sub_t, 68, 200, sw, sh); }
        }
        float h = has_sub ? 200.f + sh + 30.f : 226.f;
        card_frame_place((1920 - w) / 2, (1080 - h) / 2, w, h);
        bar_place(68, 114, w - 136, 28, pct);
    } else {
        float w = 1664, sw = w - 64, sh = 0;
        if (sub_t) {
            U->set_active(sub_t, has_sub);
            if (has_sub) { U->set_text(sub_t, sub); sh = text_h(sub_t, sw); if (sh < 22.f) sh = 22.f; U->place(sub_t, 32, 108, sw, sh); }
        }
        float h = has_sub ? 108.f + sh + 20.f : 118.f;
        card_frame_place((1920 - w) / 2, 1080 - 94 - h, w, h);
        bar_place(32, 74, w - 64, 24, pct);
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
        dsl_log("progress: %s shown", design == D_PANEL ? "centered panel" : design == D_ORNAMENT ? "ornament bar" : "bottom strip");
    }
    if (tick % 30 == 0 || built_panel != last_fit) {
        dsl_ui_fit_screen(root, 1920, 1080, design == D_STRIP ? 0.f : 0.5f);
        last_fit = built_panel;
    }
    if (pct == last_pct && !strcmp(key, last_text) && !strcmp(arg, last_arg)) return;
    last_pct = pct; snprintf(last_text, sizeof last_text, "%s", key); snprintf(last_arg, sizeof last_arg, "%s", arg);
    char head[400], sub[600], line[500];
    step_display(key, arg, head, sizeof head, sub, sizeof sub);
    if (design == D_ORNAMENT) step_of(key, head, line, sizeof line);
    else snprintf(line, sizeof line, "%s", head);
    layout_state(design, pct, line, sub);
    { char en[700]; step_text(key, arg, en, sizeof en, 1); dsl_log("progress: %d%% %s", pct, en); }   /* the log stays English */
}
