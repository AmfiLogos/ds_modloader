// slimfonts-probe: TEST ONLY module for slimfonts_test.py (never shipped). At the title it shows names in every script on an
// opaque panel, in the body and the title font of the game's current language, and changes the game's language with the
// game's own event (SetStartLanguageRequested: every text on screen changes too). Requests: <DSRIG_DIR>/slimfonts_probe_req.txt, one line:
//   text         the panel, built again       lang <n>   the game's LanguageType n
//   load <save name>   LoadCampaignRequested (the game's own Load path)
//   quit         Application.Quit (the copy has no control socket without the multiplayer module)
// Each is answered by a dsload.log line "slimfonts-probe: <request> done". Every game call by il2cpp name.
#include "dsl_sdk.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

DSL_PLUGIN();
static const DSLHost *H;
static DSLPlugin *ME;
typedef void *Obj;
#define AT(o, off, T) (*(T *)((char *)(o) + (off)))

static void (*o_update)(Obj, const void *);
static Obj (*obj_new)(void *); static Obj (*str_new)(const char *); static void *k_lang, *k_load; static void (*ctor_lang)(Obj, int32_t, const void *), (*ctor_load)(Obj, Obj, const void *), (*eq_add)(Obj, Obj, const void *), (*app_quit)(const void *);
static int32_t off_scene = -1, off_boot = -1, off_eq = -1;
static char req_path[1024];
static DSLObj panel;

static int32_t fofs(const char *ns, const char *k, const char *f) {
    void *c = H->find_class(ns, k); int32_t o = c ? H->field_offset(c, f) : -1;
    if (o < 0) H->log(ME, "slimfonts-probe: field %s.%s.%s not found", ns, k, f);
    return o;
}
static int show(void) {
    static const char *const L[] = { "Yamada 山田太郎 さくら ミズキ", "Wang 王小明 张伟 龙凤", "Chen 陳怡君 臺灣 龜", "Kim 김민수 홍길동 뷁", "12 · 34 Fire · Żółć Привет é ß" };
    const DSLUi *u = dsl_ui(H); if (!u) return 0;
    if (panel) u->destroy(panel);
    panel = u->panel(NULL, 40, 40, 1100, 620, 0x201810FFu); if (!panel) return 0;
    for (int i = 0; i < 5; i++) {
        u->text(panel, 30, 30 + i * 56, 1040, 50, L[i], 32, DSL_TXT_LEFT, 0xFFFFFFFFu);
        u->text(panel, 30, 320 + i * 56, 1040, 50, L[i], 32, DSL_TXT_LEFT | DSL_TXT_TITLE, 0xFFE0A0FFu);
    }
    return 1;
}
static void my_update(Obj self, const void *mi) {
    o_update(self, mi);
    static unsigned frames; static int said;
    int up = AT(self, off_scene, int32_t) == 1 && AT(self, off_boot, uint8_t);
    if (up && !said) { said = 1; H->log(ME, "slimfonts-probe: title"); }
    if (AT(self, off_scene, int32_t) == 2 && said == 1) { said = 2; H->log(ME, "slimfonts-probe: world"); }
    if (!said || ++frames % 10) return;
    FILE *f = fopen(req_path, "r"); if (!f) return;
    char line[256] = ""; if (!fgets(line, sizeof line, f)) line[0] = 0; fclose(f); line[strcspn(line, "\r\n")] = 0;
    if (!line[0]) return;
    if ((f = fopen(req_path, "w"))) fclose(f);                         /* emptied = taken */
    int ok = 0;
    if (!strcmp(line, "text")) ok = show();
    else if (!strncmp(line, "lang ", 5) || !strncmp(line, "load ", 5)) {
        int lang = line[1] == 'a'; Obj eq = AT(self, off_eq, Obj), e = eq ? obj_new(lang ? k_lang : k_load) : NULL;
        if (e) { if (lang) ctor_lang(e, atoi(line + 5), NULL); else ctor_load(e, str_new(line + 5), NULL); eq_add(eq, e, NULL); ok = 1; }
    }
    H->log(ME, "slimfonts-probe: %s %s", line, ok || !strcmp(line, "quit") ? "done" : "FAILED");
    if (!strcmp(line, "quit")) app_quit(NULL);
}

DSL_EXPORT int dsl_plugin_init(const DSLHost *host, DSLPlugin *self) {
    H = host; ME = self;
    const char *d = getenv("DSRIG_DIR"); if (!d) { H->log(ME, "slimfonts-probe: no DSRIG_DIR (test copies only)"); return 1; }
    snprintf(req_path, sizeof req_path, "%s/slimfonts_probe_req.txt", d);
    off_scene = fofs("Refactor.Main", "MainFlow", "_currentScene"); off_boot = fofs("Refactor.Main", "MainFlow", "_bootReady");
    off_eq = fofs("Refactor.Main", "MainFlow", "_eventQueue"); *(void **)&obj_new = H->il2cpp_fn("il2cpp_object_new"); *(void **)&str_new = H->il2cpp_fn("il2cpp_string_new");
    k_lang = H->find_class("Refactor.Main.Event", "SetStartLanguageRequested");
    *(void **)&ctor_lang = H->find_method_address("Refactor.Main.Event", "SetStartLanguageRequested", ".ctor", 1);
    k_load = H->find_class("Refactor.Main.Event", "LoadCampaignRequested"); *(void **)&ctor_load = H->find_method_address("Refactor.Main.Event", "LoadCampaignRequested", ".ctor", 1);
    *(void **)&eq_add = H->find_method_address("Refactor.Main", "EventQueue", "AddEvent", 1);
    *(void **)&app_quit = H->find_method_address("UnityEngine", "Application", "Quit", 0);
    if (off_scene < 0 || off_boot < 0 || off_eq < 0 || !obj_new || !str_new || !k_lang || !ctor_lang || !k_load || !ctor_load || !eq_add || !app_quit) return 2;
    return H->hook_method(ME, "Refactor.Main", "MainFlow", "Update", 0, (void *)my_update, (void **)&o_update) ? 3 : 0;
}
