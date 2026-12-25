# dsload: one native mod loader for the Mac launcher (launcher step 2)

Plan: `~/ds_multiplayer/research/plan_launcher.md` (step 2, "One hook engine"). Started 2026-10-14.
Nothing in `~/ds_multiplayer/src`, `rig`, `build`, `win` or `~/DungeonSettlersMods` was changed. The real Steam
install, the owner's saves and prefs were only read (prefs checked byte-identical before/after every game run).

## What it is

`build/dsload.dylib` is injected FIRST in `DYLD_INSERT_LIBRARIES`. It owns the only hook engine in the process and
loads code modules from `<app>/Contents/Resources/mods/<id>/` (the launcher's play-copy layout, `copy_mac.rs`).

| Part | File | Notes |
|---|---|---|
| Hook engine | `src/dsl_engine.c` | Merge of `dsl_hook.c` (dsmods) and `rig_hook.c` (MP). Same 24-byte stub shape. ONE region mapped right after GameAssembly's image (1365 early stubs, 682 late stubs, 2048 slots), ONE registry with owner per site. The `__TEXT` zero tail (static patches + old dsmods cave) is never used. Stubs are written through a second RW mapping, so RX stub pages never become non-executable (both old engines toggled them). |
| Loader | `src/dsl_main.c` | Build from the GameAssembly FILE's arm64 LC_UUID (before it is mapped), mods scan, profile, sha256, requires / conflicts / version ranges, per-build tables, dependency order, crash guard per module and phase, `DYLD_INSERT_LIBRARIES` pass-through. |
| SDK | `sdk/dsl_sdk.h` | API 2 = API 1 + appended `DSLHost` fields (`hook_rva`, `table`, `module_dir`, `ga_path`, `module_loaded`) + two optional entry points. API 1 plugins load unchanged. |
| Name lookups | `src/dsl_il2cpp.c` | Copied from dsmods unchanged. |
| JSON | `src/dsl_json.c` | Small reader for mod.json / profile.json. |

### Module life cycle
1. `dsl_module_load(host, self)`: right after dlopen, before GameAssembly is mapped (env, logs).
2. `dsl_module_early(host, self)`: GameAssembly mapped, none of its code ran yet (dyld add-image time). RVA hooks.
3. `dsl_plugin_init(host, self)`: after `il2cpp_init` returned (loader hooks it). Name lookups. API 1 entry point.
After phase 3 the engine puts new stubs on the late page (game threads may be running).
A non-zero return removes every hook of that module; a crash inside a phase turns the module OFF at the next start
until its file changes (`<log dir>/dsload_state/<id>.disabled`).

### mod.json (fields read by dsload; superset of CONTRACT.md and the plan)
`id` (= folder name), `version`, `kind` or `type` (`code` is loaded; `data` / `patch` / `builtin` only count as
installed for `requires`), `api` (1 or 2), `game_builds` (list) or `game_build` (string), `"*"` = any,
`platforms.mac-arm64.entry` (default `<id>.dylib`), `platforms.mac-arm64.files` {name: sha256} (checked),
`tables` (or `hooks`): {build: {"mac-arm64": "rva/<build>_mac.tsv"}} with lines `name<TAB>0xRVA` (a module with
tables but none for this build is refused), `requires` / `optional` / `conflicts`: see "Dependencies" below.
Profile `<mods>/profile.json` (or `DSL_PROFILE`): `enabled`, `order`, `provided` (ids applied outside the loader,
e.g. `notch-fix`). No profile = every installed mod enabled.
Conflict: the module later in the profile order is dropped and both names are logged.

### Environment
`DSL_MODS_DIR`, `DSL_PROFILE`, `DSL_GA_PATH` (tests), `DSL_LOG_DIR` (else `DSRIG_DIR`, else the game's data folder).
Log: `<log dir>/dsload.log` (previous run: `dsload.prev.log`).

### Coexisting with other loaders
- `DYLD_INSERT_LIBRARIES`: dsload removes ONLY its own entry and keeps every other entry in order (old dsrig did
  `unsetenv`). Proven in host test and in the game (foreign test dylib saw the variable with its own entry).
- A function whose first instruction is a branch or PC-relative (another loader's detour, a static patch) is refused
  with a log line, never overwritten. Proven in the host test with an absolute-jump detour (`ldr x16,#8; br x16`).
- Our engine writes 4 bytes per site (MelonLoader's 16-byte hook broke a 4-byte export, PLAN.md).
- Another hook engine in the same process (old `dsrig.dylib` / `dsmods.dylib`, Doorstop) is logged as a warning.
  Hooks on the SAME function by two engines are refused by ours, not chained. Chaining with Harmony/Dobby is not done.
  (Windows since v0.1.16: chained over an `E9` / `FF 25` jump, see "Harmony + our MinHook on one function, Windows".)
  Two MODULES on one function: chained by our engine (next section).

## Hook chaining: several modules on one function (kit 0.1.30, owner 2026-10-24)
Owner: "can't we modify the loader to allow multiple mods modifying similar functions ? Isn't this a better idea than
modifying the mods ?". Before, the engine refused a second hook on a function ("already hooked by").
- ONE implementation for both engines: `src/dsl_chain.h` (included by `src/dsl_engine.c` and
  `start/win/dsl_engine_win.c`; each engine only writes its counting veneer). Never chain by hand in an engine.
- Order = install order (= load order): the newest hook runs first, its `orig` calls the next older one, the oldest
  calls the game. A site with one owner is unchanged (orig = the plain stub / trampoline).
- A link over another gets a veneer (`count += 1; jump [next]`, Mac 24 B stub + 16 B slot memory, Windows 32 B after
  the thunks); a chained site's slot points at an entry veneer that counts calls. Veneers are never freed: a call
  still in flight in an unhooked mod keeps going down the chain.
- Unhook, a failed phase (`dsl_unhook_owner`) or the crash guard taking a module off = only that link goes; the
  `next` of every veneer of the site is recomputed oldest first, then the entry. Log: `<hook>: <rva>: <mod> taken off
  the chain: runs <mod> > ... > game`; a new link logs `chained over <mod>: runs <mod> > <mod> > game`.
- GUARD (skip): `chain <rva>: <mod> (<hook>) did not call the original in N calls: <mods> below it did not run`, once
  per link, N >= 50 calls (checked every 2 s while a chained site exists, at each unhook, at exit). Not blocked.
- Still refused: the same module twice on one function; two different methods with one body (identical-code
  folding; only when both came by `hook_method`, which passes `ns.Class.Method/argc`). Mac: `hook_rva` / raw hooks have
  no method name and are chained (no folded bodies). WINDOWS (kit 0.1.31, review 2026-11-02 finding 6; CH_FOLD_RISK):
  a second mod's hook on a body another mod already hooks is refused when either link has no method name (MSVC folds
  ~660 bodies that a multiplayer hook_rva shares with other methods: one mod's code would run for another method), as
  v0.1.29 did. The loader's own links are exempt (checked for shared bodies at build time: hooklist check +
  tools/hooks/shared_ok.tsv; test/win/chain_vm.py chains a mod over the loader's nameless EventSystem.Update hook).
- ORDER (review 2026-11-02 finding 4): `*orig` is written BEFORE anything points at the new hook (Mac first link: the
  slot stays NULL = the stub runs the original until ch_add has set `*orig`; a link over another and a re-armed link:
  `*orig` before ch_relink). Else a thread entering the hook at once calls a NULL orig.
- docs/hooks.json: a site may list several owners (6 sites have two today, all guarded by platform / env / the other
  mod's presence, e.g. custom-modes hooks the wheel only without multiplayer).
- Tests: `test/run_tests.sh` T0c (`test/chain_test.c`, no game: the ORDER on all three paths, built twice: the Windows
  rule compiled in on the Mac and the Mac default), T1h (three test mods on one function: order B > M > A > game, middle then oldest unhook,
  skip logged, same mod twice and folded method refused) and T1 (a failing module chained over floor-logger is taken
  off, floor-logger and the game keep running). Real game (2026-11-01, Mac hidden copy NVC): `test/chainprobe`
  chained over the loader's EventSystem.Update, 600 frames, unhooked itself, the loader's tick kept running.

## Loader events (SDK API 7, kit 0.1.31, owner 2026-11-02 PLAN_v013 items 3 + 32) - `src/dsl_events.c`, `src/dsl_evreg.h`
Owner: "the thing that we were supposed to do for [tModLoader] ... Make a good plan ... and then just do it" (the
tModLoader study's idea 1: the loader owns one hook per event, mods subscribe). Plan: ds_multiplayer ext/nvevents/PLAN.md.
THE RULE (EVENT RULE / FRAME RULE, every mod now and later; also in the mod skill): a mod that needs a frame tick, a
scene / world / language change or a game window shown / hidden LISTENS with `dsl_on_event`; it never hooks a game
Update method for a tick and never polls for these.
- API (sdk/dsl_sdk.h, the block above DSLHost): `dsl_on_event(host, self, type, flags, klass, cb, ud)`,
  `dsl_off_event(host, self, type, cb, ud)`, `dsl_view_shown(host, klass)`. Types: DSL_EV_FRAME (flags DSL_EVF_TITLE /
  DSL_EVF_WORLD: never while a scene or map loads), DSL_EV_SCENE, DSL_EV_WORLD_LOADED / _CLOSED, DSL_EV_VIEW_CREATED /
  _SHOWN / _HIDDEN (klass filter: that class or a subclass), DSL_EV_LANG. Every event carries scene + loading. Older
  loader: the wrappers return -1 / 0, keep the old path there.
- Timing fact (Mac run 2026-11-02): a load from the title starts (SceneLoader busy, ev->loading 1) about 1.2 s before
  the scene event says world; TitleMenuView is hidden 0.4 s before it. A window that must go the moment a load starts
  checks ev->loading (or the title check), not the scene event alone.
- Sources: views from 5 game sites per platform (UI_Base.InitOnCreateUI / Activate / Deactivate, both containers'
  ClearOnSceneMove; on Windows Activate / Deactivate are folded code: the hook acts only for the one call in
  PopUpViewContainer.ActivateView / DeactivateView, found at install). Frame / scene / world / language at the kit tick
  (end of `dsl_frame_hook`). View events run right after the game's call (before the window is drawn): keep them short.
- Records check (every frame, no search): the game's PopUp / Static ActiveUIs against what was sent; what a hook
  missed is sent there one frame late. That is also the fallback when a hook is refused (or DSL_EV_NOHOOK=1 in a test
  copy). GUARD: a test copy logs `EVENT-RULE missed <shown|hidden|created> <class> ...` when a hook that is on missed a
  window; `test/events_test.py` fails on it.
- GUARD (FRAME RULE): `tools/hooks/hooklist.py check` fails on a hook of a game `*$$Update / LateUpdate / FixedUpdate`
  unless `tools/hooks/frame_ok.tsv` names it with why an event cannot do it (multiplayer lockstep steps, the kit tick).
  A third-party mod's `hook_method` of an Update method logs a hint line (not refused).
- Not reported: SystemViewContainer views (FX, cursor, fog: no windows). Objects in an event are valid during the call
  only (ask dsl_view_find later; a shown view primes its cache).
- Tests: `test/run_tests.sh` T0e (registry), `test/events_test.py` (Mac hidden copy, hook mode + fallback mode),
  Windows VM run (ext/nvevents/NOTES.md).
- SLOW RULE (time meter, tModLoader study idea 2, lane nvtiming 2026-11-02): an event callback must be cheap. In a test
  copy (dsl_soft_test_copy) the loader reads the clock before and after each callback it calls (`evm_call` in
  `src/dsl_evreg.h`; exclusive time: the callbacks of an event a callback caused, a window it opened, count for their own
  modules). A module over 20 ms per second (2 % of the main thread; 0.33 ms a frame at 60 fps) over a 10 s window, after a
  state's first 5 s, at the title or in a world (loading is never judged) logs once per state
  `SLOW-MOD <id> <ms per s> <title|world> (...)`. Each state's end and every 30 s: `modtime: <state> <secs> s: <id> <x> ms/s
  (<calls> calls, max <ms> ms), ...`. Start (idea 8): EVERY dsload.log has, after the last init, `start times: <id> <ms> ms
  (open, load, early, init), ...; slowest <id> <ms> ms; ...` (a module's own time = load + early + init; dlopen = the
  system's file checks); a test copy logs `SLOW-MOD <id> <ms> start (...)` over 2000 ms. A player's copy never reads the
  clock in the dispatch. Not covered: a mod's own game hooks (the meter only sees what the loader calls).
  GUARD: `test/events_test.py` and `test/scan_rate_test.py` FAIL on any SLOW-MOD line and when "modtime: meter on" is
  missing; `test/run_tests.sh` T0e (fake clock: a slow mod is named, a fast one not, a nested event charged to the right
  mod, nothing judged while loading); `events_test.py --slow` (probe made slow on purpose) fails unless SLOW-MOD names it.

## Owner rules 2026-10-14 ~19:45: mods per world, scope, custom difficulty (PLAN.md "Mods per world + scope + difficulty")
- **Profile per world.** The launcher passes the world's profile path in `DSL_PROFILE` (enabled / order / provided).
  The loader has no global mod list: it loads exactly that profile.
- **Scope.** mod.json `"scope": "gameplay" | "client"`. The default is gameplay, the same as the launcher's `model.rs`.
  RULE (owner 2026-11-01, weapon slot: "it's client only"): a `scope: client` mod never writes game data (no sim state,
  no save field, no AI choice); it changes views only, and may answer a read the stock game cannot make (weapon-slot:
  GetSkillAt index 4). Its actions go through the game's own orders. Guard: weapon_slot_pair.py (a player with the mod +
  a player without it, 0 desyncs).
  After the modules start, the loader writes `<log dir>/dsload_modset.json` with the gameplay and client modules
  that really run (id, version, sha256 of each file in `platforms.mac-arm64.files`, else of the dylib) plus the
  `provided` (data / patch) ids. Modules read the same JSON with `host->gameplay_mods()`, for example for the HELLO
  join check. It is compared with the launcher's `modset_lines` from `DSML_SESSION` (recipe `core/src/join.rs`
  `modset_lines`: `<id>@<version>:<sorted file sha256s>[:<patch hash>]`). A difference is logged. It does not stop the game.
- **Mod tags** (owner 2026-11-02, PLAN_v013 item 33: "icons depending on if a mod is client only ... a regular slogel
  for vanilla and vanilla plus mods ... an Abyss slogel" for gameplay changes). RULE: a mod row in any loader mod list
  shows its tags with the template `ui/dsl_modtags.h` (`dsl_modtags_row`, once per list `dsl_modtags_legend`), never
  icons of its own. The rule is `src/dsl_modtag_rule.h`: kind = Vanilla & Vanilla+ (the game's Mud Slogel) for a fix,
  `vanilla_plus` or scope client, else Changes the gameplay (the game's Abyss Mud Slogel); side = Only your game (one
  person) for scope client, else Every player needs it (the game's population icon). The Load list's world kind
  (`dsl_world_is_modded`) uses the same rule. Icons are made at run time from the game's own sprites by name
  (`ResourceLoader.LoadUnitObject("UNIT_MudSlogel")`, `LoadAbyssObject("UNIT_AbyssMudSlogel")` through its material's
  values, loaded sprites `Icon_Population` and `PortraitNone`), read back through a RenderTexture, written to
  `<profile dir>/.cache/modtag_*.png`; no game file ships. Guards: `test/modtags_test.py --static` in `build.sh` (a
  mod.json tag the loader cannot read fails the build) and its game run (every row has both tags, the legend, "modtags:
  4 of 4 icons", no `MODTAG-MISSING`: a game update that renames a sprite or prefab fails it).
- **World check** (`src/dsl_world.c`, contract with the launcherbuild lane). It is on only when `DSML_SESSION` is set.
  It hooks `CampaignLoadingEventHandler.LoadCampaign(string)` 0xD6C900 by name. Load, Continue (QuickLoadWithNotice),
  rig loads and MP loads all go through it (checked by BL scan). It reads the guid with the game's
  `TryGetSaveHeader`. If `worlds[guid]` differs from `DSML_MODSET`, the load is refused: the coroutine's state is
  set to finished and the game's `CancelIronModeLoad(notice, log)` is called with the notice "This world uses other
  mods. Start it from the launcher." An unknown guid is allowed. A module exporting `dsl_world_check_skip()` that
  returns 1 lets the load through. The multiplayer module returns 1 on a guest (`mp_server_port() == 0`), because
  the HELLO check covers that case.
- **Engine: in-place code patches.** `host->patch_rva(self, rva, old, new, n, name)`. It checks the expected bytes,
  never overlaps a hook or another module's patch (hooks also refuse a patched site), and the original bytes come
  back when the module fails. This is how byte-patch mods go through the one engine.
- **Hell difficulty = module `hell-difficulty` 2.0.0** (`modules/hell-difficulty/`). This is its code half:
  - the 20 instruction patches of `apply_hell.py` (table `rva/25846389_mac_patches.tsv`, generated from the owner's script);
  - the recruit staff strip, ported from the cave to a C hook on `RecruitHelper.ParseItems`. It filters only when
    called from `DetermineInitialEquipments`+0xA4 and when CombatDifficulty == 5.

  Its table half (difficulty rows, texts) is in the module too (`hell_data.c`): at start it rebuilds the Hell table
  bundle from the player's own stock bundle and a shipped delta (`rva/<build>_<mac|win>_tables.dsdelta`, made by
  `tools/hell_delta.py` from the owner's `apply_hell.py` table edits; no game file ships) and loads it instead of the
  stock one. No delta, or a stock bundle that is not the expected one = Hell off. Details: `modules/NOTES_crossmods.md`.
  The mod.json has `"difficulty": {"value": 5}` for the launcher's difficulty list.

## Modules built here (`./build.sh` -> `build/`)
| Module | Source | API | What |
|---|---|---|---|
| multiplayer 0.10.0 | `modules/multiplayer/mp_module.c` + `vendor/mp` (snapshot of `~/ds_multiplayer/src` + `win/math`, 2026-10-14 19:14, `vendor/mp/SNAPSHOT_TAKEN.txt`) | 2 | Every MP source compiled unchanged EXCEPT `rig_main.c` and `rig_hook.c`, which `mp_module.c` replaces: `rig_hook(rva,...)` -> `host->hook_rva`, `rig_init` -> `dsl_module_load` (no `unsetenv`), `on_image` -> `dsl_module_early`. `det_ranges.tsv` ships next to the dylib. |
| gcd-cdr 2.0.0 | `modules/gcd-cdr/` | 2 | The owner's GCD byte patch rewritten as a runtime hook for build 25846389: hooks `SkillComponent.SetGlobalCooldown()` by name, divides `_globalCooldownValue` by (1 + stat 28 / 100), applies it with the game's own `SetGlobalCooldown(float)`. Generic `GetComponent<StatusReader>` + its MethodInfo slot + the runtime-metadata init function come from the per-build table `rva/25846389_mac.tsv` (from dump.cs + disassembly of `CooldownCondition` MoveNext 0x8A4FE4). `sim: true`. |
| hell-difficulty 2.0.0 | `modules/hell-difficulty/` | 2 | Code half of Hell (see above). `sim: true`, scope gameplay. |
| floor-logger 1.0.0 | `~/DungeonSettlersMods/mods/floor-logger` binary, copied unchanged | 1 | Proves API 1 compatibility. |

To refresh the MP snapshot: re-copy `~/ds_multiplayer/src` (+ `win/math/{math_mac.c,*.h,build/libdsmath_arm64.a}`,
`build/det_ranges.tsv`) into `vendor/mp`, then `./build.sh`. If a later MP version adds code to `rig_main.c` or
`rig_hook.c`, port it into `mp_module.c`. Best long-term: MP's own `build.sh` gets a second target that links
`mp_module.c` instead of those two files (owner of src decides; not done here).

## Tests
- `test/run_tests.sh`: host test, fake GameAssembly, never the game. 20 checks (one engine, refusal of a second hook
  on the same function, foreign detour detected, early / init phases, API 1 plugin, order, sha256, conflicts,
  requires, other build, missing table, env pass-through in 3 orders, crash guard, unknown build). Result: 20/20.
- Game copy: `test/make_instance.sh L` (copy of rig's make_instance.sh: APFS clone, stock GameAssembly + Steam gate,
  own bundle id, background-only) + `test/install_mods.sh <App> test/profile_game.json` (launcher layout, re-seal).
  `test/lrig.py` = copy of rig.py with own instance folder (`test_env/instances`), injects
  `dsload.dylib` (+ `LRIG_EXTRA_INSERT`); hidden `-batchmode`, guard process, no lease used.
- `test/game_test.py`: single-player rig smoke through dsload. `test/mp_host_test.py`: single-copy multiplayer host
  session through dsload (see Results).

## Results (2026-10-14)
- Host test: 20/20 PASS (`test/run_tests.sh`).
- Game copy L, hidden `-batchmode`, guard never saw a window, owner prefs identical before/after every run.
  `dsload.log`: build 25846389 from the file, load order multiplayer, gcd-cdr, floor-logger; engine region at
  GameAssembly+0x6c90000, stubs through the RW alias; multiplayer 131 hooks (same count as the release dsrig in
  instance C), gcd-cdr 1, floor-logger 1.0.0 (API 1 binary) 2, loader 2 (`il2cpp_init`, `_utf16`): 136 hooks, 0 refused,
  "modules: 3 loaded of 3 opened". `DYLD_INSERT_LIBRARIES`: our entry removed, the foreign test dylib kept (it saw
  only its own entry).
- `game_test.py` (single-player rig smoke): title, load save, order_move, fingerprints advance, screenshot: PASS.
- `mp_host_test.py` (SOAK_S=600): host session up, lockstep locked; 4 orders through the capture path (ord_inject ->
  ord -> dsnet host) -> mp orders 8, 4/4 units moved; 10 min soak: alive, tick 8940925 -> 8975583, det tick_errors 0,
  16 enemies -> 0 killed, clean exit, PASS. `test_env/smoke_out/*/mp_host_results.json`.
- gcd-cdr: hook installed at 0xDDBA18 and module loaded, but **no global cooldown happened in the 10 min fight**
  (0 calls logged), so its in-game effect is NOT proven yet. Its only caller is `TickEventApplier.Apply(GlobalCooldownApplyData)`
  (tail call at 0xAC71CC), fed by `CooldownCondition` skills. The fight above probably used no such skill [U].
- Found while porting [V: disassembly, not an in-game test]: build 25846389 now HAS
  `Refactor.Combat.SkillCooldownCalculator.GetAdjustedGlobalCooldown` (0x8A54B8 / 0x8ABF6C) = base / (1 + stat 28 / 100),
  the same formula as the owner's patch. `CooldownCondition` MoveNext computes it (0x8A5208) and puts it in
  `GlobalCooldownApplyData`, but `Apply` only checks its sign and then calls `SetGlobalCooldown()`, which uses the
  unadjusted `_globalCooldownValue`. So stock still ignores CDR for GCD in practice and the module is still needed;
  if a later build passes the adjusted value through, the module would divide twice. Owner check in game needed.

## Open points
- A real 2-copy multiplayer pair through dsload (mp2_test-style) is NOT run yet: the pairs were busy with the
  release. To run it: build two copies (`make_instance.sh M`, `N`), set `MP2_PAIR`-style mapping in a copy of
  mp2_test.py onto lrig. Expected to pass because the MP code and its 131 hooks are byte-for-byte the same and go
  through the same stub shape, but that is a conclusion, not a test.
- Windows: the `baselib.dll` proxy still has its own MinHook engine; the same module API is not ported yet.
- The 4-byte site write still makes one GameAssembly page non-executable for a moment (both old engines did the
  same). Safe before game code runs; late hooks (MP ui_teams fallback) carry the same small risk as before.
- `math_mac.c` (MP) still patches GameAssembly's libm lazy pointers from its own constructor. Data pointers, not
  code: it does not touch the engine's region or any hook site.
- The launcher (step 1) still injects `dsrig.dylib` from the multiplayer release entry; switching `launch.rs` /
  the index to `dsload.dylib` + modules is the next step.

## Night 2026-10-15 (loader lane)

### Future-build guard (task 2) - done, host-tested
- Pinned build = the launcher's build for this world when given (`DSML_BUILD`, or `"build"` in the `DSML_SESSION`
  file; the launcher does not send it yet, see MORNING_QUESTIONS) AND one of the builds in `src/dsl_builds.h`.
- Different or unknown build: no module is opened, no hook and no code patch is written, the world check is not
  installed, the game runs unmodded. Three places say why: `dsload.log` ("GAME BUILD CHECK FAILED (<reason>)"),
  stderr ("dsload: ..."), `<log dir>/dsload_status.json` (`active`, `reason` = `unknown_build` / `not_pinned_build` /
  `mapped_image_differs`, `uuid`, `found_build`, `pinned_build`, `loader_builds`, `message`) for the launcher, plus
  one macOS notice "Dungeon Settlers: mods are off" in a normal start (not with `-batchmode` or `DSL_NO_ALERT`).
  On the pinned build the same file says `"active":true,"reason":"ok"`.
- Second layer: the engine itself refuses `hook` / `patch` while `dsl_build_id` is NULL (a module that tries later
  gets a refusal line, nothing is written).
- Host test: 31/31 (T6: env pin differs, session pin differs, pin equal; T5: unknown build says why).

### gcd-cdr proven in game (task 1) - 2026-10-15 05:45, copy L, lease CD, `test/gcd_world_test.py`
Probe = `test/probe/gcd-probe` (test only, never shipped): hooks `SubtractGlobalCooldown` + `HasGlobalCooldown`; a
global cooldown is measured as the sum of the game's own dt from its first count-down tick until it reaches 0.
The save's units used no skill in 150 s, so the probe started 8 global cooldowns per run through the game's public
`SetGlobalCooldown()` (the call `TickEventApplier.Apply` makes after a skill, and the function gcd-cdr hooks) on
units that have cooldown reduction. Base (combat table) 5.000 s. Results (game seconds; last tick adds ~0.01 s):

| Cooldown reduction | Without the mod | With gcd-cdr | Rule 5 / (1 + CDR/100) |
|---|---|---|---|
| 2.4 | 5.01 | 4.893 | 4.883 |
| 2.76 | 5.01 | 4.876 | 4.866 |
| 7.2 | 5.01 | 4.676 | 4.664 |
| 8.7 | 5.01 | 4.609 | 4.600 |
| 9.9 | 5.01 | 4.559 | 4.550 |
| 11.7 | 5.01 | 4.492 | 4.476 |
| 12.9 | 5.01 | 4.442 | 4.429 |

gcd-cdr logged each call ("global cooldown #1: 5.000 s, cooldown reduction 2.8 -> 4.866 s"). Not seen yet: a
global cooldown started by a real skill cast (none happened in these runs). Logs: `test_env/gcd_out/20261015-054549/`.

### World check in game (task 3) - same runs
- Address verified for build 25846389 (Steam buildid 25846389, arm64 UUID 3C5DD8BD-...): dump.cs
  `CampaignLoadingEventHandler.LoadCampaign(string)` RVA 0xD6C900, `TryGetSaveHeader` 0xD6CA44,
  `CancelIronModeLoad` 0xD6CE14; the loader resolves it by name and logged "hooked 0xd6c900". Direct callers
  (BL scan): 0xD75F84, 0xD764BC.
- Session file says the save's world (f816ebc6-...) uses mod set bbb, this copy aaa: "world check: REFUSED ...",
  the game stayed on the title screen (scene 1, no crash). Session changed to aaa: same save "allowed" and loaded.
- [U] The notice text on screen is not verified: batchmode, and the rig screenshot shows only the camera, not the UI.
  `CancelIronModeLoad` takes a TEXT KEY; our plain sentence may show as-is or not resolve. Check in a window run.

### Pair test (task 4) - `test/pair_soak.py` = the MP team's soak_test.py on our copies M (host) + N (guest)
MP snapshot refreshed to lan_v10 src at 06:16 (+ mp_fog.c 06:16 fix; `vendor/mp/SNAPSHOT_TAKEN.txt`), equal to src
at 07:40. The driver waits for "title Y" and the auto-joining guest is past the title before it is polled
(run 1 hung there 22 min), so the shim also accepts scene 2.
| Run | Profile | Result |
|---|---|---|
| 06:29 (1) | multiplayer, gcd-cdr, hell-difficulty, floor-logger | joined, 40 full checks equal, 0 desyncs in 20 min; driver hung (no orders): not counted |
| 07:30 (3), 07:41 (4) | same 4 modules | HOST CRASH at the join-point reload (SIGBUS in mp_fog.c `rebuild` <- `decide` <- `h_eov_set_visible`, LoadCampaign.WorldAndVisionRequested). Reported to corenext. |
| 07:46 (5) | multiplayer only | PASS 3/3: 10.0 min, 0 desyncs, 0 partials, 21 full-state checks equal, orders 37 + 37 (`test_env/build/core_test/soak_20261015-074636`) |
Open: whether gcd-cdr / hell-difficulty / floor-logger change the odds of the fog crash, or it is the MP fog bug alone
(the stack is only MP code + game code; run 1 with the 4 modules got past the same reload).
| 08:54 (7) | multiplayer, gcd-cdr, hell-difficulty, floor-logger (4 loaded, 174 hooks each copy), MP with corenext's 08:05 fog reload fix | PASS 3/3: 10.0 min, 0 desyncs, 0 partials, 21 full-state checks equal, orders 37 + 37 (`test_env/build/core_test/soak_20261015-085425`) |
The 07:30 / 07:41 host crashes were the MP fog bug (stale VisionDataHandler after reload), fixed in src 08:05 by corenext.
No run of this lane used the shared build/dsrig.dylib (our copies load the multiplayer module built here).
Lead decision 10:45: the 08:54 run (all 4 modules = the brief's set plus hell-difficulty, after the fog fix) covers
task 4; no rerun. The MP snapshot was then resynced to src 09:35 (taken while src_merge.lock was held; host tests
31/31, no pair run on it). Next pair run of this lane should resync src first if a merge was in progress.

## Soft restart (plan_modloader.md row 3 / section 2) - 2026-10-15, branch `softrestart`

Owner's words: apply mods without a visible restart; a loading screen like entering a dungeon, the game relaunches
behind it with the fluff cut, the player is put back exactly where they were.

### What is built (`src/dsl_soft.c`, in dsload itself, so it works whatever the new mod set is)
- API: `host->soft_restart(profile, env_lines)` (SDK, appended field) = `dsl_soft_restart()`. The Mods window
  (`modmenu`, other lane) calls it on Apply. `env_lines` replaces env keys for the new process (`DSML_MODSET` of the
  new set; for a set with data mods: `DSL_SOFT_EXE=<that play copy's exe>` + its `DYLD_INSERT_LIBRARIES`).
  It refuses (log line, returns -1) while the game is loading, not at the title / in a world, or already restarting.
  It does not know about multiplayer: the caller must not offer it inside a running multiplayer session (plan).
- A (running game): world case: pause + the game's own `AutoSaveRequested` (the normal autosave of that world; the
  newest file in `<persistentDataPath>/Saves` is the one B loads). The game's own loading screen
  (`ScreenFadeEffectView.AnimateFadeOut(null, showLoadingUI: true)`). Writes `<log dir>/softrestart/handoff.json`
  (scene, save, speed, window frame, camera) and starts B AT ONCE with the same executable, arguments, start folder and
  environment it was started with (taken before dsload edits `DYLD_INSERT_LIBRARIES`), `DSL_PROFILE` = the new profile.
  B "ready" + A's fade done -> A yields activation to B (macOS 14+), writes "go". B "shown" -> A orders its windows out
  and `Application.Quit()`. B dead or no "ready" in `DSL_SOFT_TIMEOUT` s (90): A kills B, fades back in, restores the
  speed, keeps its mods (tested: two runs hit it during development, A stayed usable).
- B (`DSL_SOFT_HANDOFF` set): `TransformProcessType` to UIElement before AppKit, Accessory policy before
  `finishLaunching`, every NSWindow alpha 0 / lowest level / no mouse / never key-main / no activation from creation.
  Fluff cut while hidden: the Unity splash screen is cancelled (icall `SplashScreen::CancelSplashScreen`: it WAS
  running, 3.9 s), frame cap + vsync off (the Entry boot is frame bound: one loading step per frame), background
  loading priority High; the game's own values come back before the swap. At the title: `LoadCampaignRequested(<save>)`
  (the game's Load path; the world check of `dsl_world.c` applies), pause, the same loading screen, "ready". "go":
  window on A's frame, normal level, alpha 1, front, Regular policy, activate, "shown", speed back, the game's fade in.
  B never stays as an invisible process: A gone before the swap, or soft restart unusable, or 120 s -> B quits.
- Game objects by name (il2cpp), hooks only on `MainFlow.Awake` and `ScreenFadeEffectView.Awake` (object capture;
  the live fade view is kept by GC handle and checked through `m_CachedPtr`: a destroyed copy made the fade do nothing
  in one run). GC handles are pointer size in this il2cpp (uint32 crashed).
- Test-only switches (never set by a player's start): `DSL_SOFT_TEST=1` (apply by `softrestart/apply_request.json`,
  optional camera nudge), `DSL_SOFT_STAGE=x,y` (every window kept far off every display), `DSL_SOFT_NOACTIVATE=1`,
  `DSL_SOFT_CAPTURE=<dir>` (the game's own frame, ~10/s, `ScreenCapture.CaptureScreenshotAsTexture`). Every step goes
  to dsload.log with the time since process start; the window state every tick to `softrestart/softrestart_frames_*.log`.

### Proof (copy S = APFS clone, Steam gate off, lease AB; owner prefs identical before/after; nothing on his screen)
`test/soft/soft_test.py <out>`: round 1 = A at the title with multiplayer -> apply multiplayer + gcd-cdr; round 2 = that
B in a loaded world, camera target moved +3,+2, speed Fast -> apply multiplayer only. Final 3 runs (18:54-18:56):

| | apply -> B on screen | B start -> MainFlow.Awake | -> title | -> world loaded |
|---|---|---|---|---|
| title case | 7.23 / 7.42 / 7.56 s | 0.45-0.47 s | 6.15-6.47 s | - |
| world case | 13.68 / 13.74 / 14.02 s | 0.46 s | 6.2-6.5 s | 12.6-12.9 s |
| before the fluff cut (run 4) | 14.8 s / 21.9 s | 4.4 s (splash) | 13.5 s | 21 s |

- (a) B's window: alpha 0.00 in every tick before "go" (1064 ticks logged in one run), and the window server agrees
  (1/s samples: 0.0 before, 1.0 after, every run). Guard (alpha > 0 inside a display, or frontmost): 0 violations.
- (b) What the player sees (frames captured from both games, `soft_out/run12/round{1,2}_player.png`): the world
  fades out (0.3 s) into the game's loading screen (NOW LOADING, Slogel, a tip), it stays ~7 s (title) / ~14 s (world),
  then B's loading screen is shown in the same window place and fades into the same place. No logo, no title, no blank frame.
- (c) B's dsload.log: round 1 "2 loaded" (multiplayer, gcd-cdr), round 2 "1 loaded"; A exited every time (no crash report).
- (d) Same save (A's fresh autosave), camera target 447.50,108.50 zoom 19 in A and in B (exact), speed Fast (2) back.
  In A the nudged target had not moved the visible camera yet (the game moves the view on its next camera input);
  with real player input both agree.
- Dock (`test/soft/dock_test.py`, copy T WITHOUT LSUIElement like a player's copy): LaunchServices lists B as a
  Dock app ("Foreground") for 17 ms (29 ms without `TransformProcessType`), then UIElement until the swap.
  Not visible in any test, but a one-frame Dock icon flicker cannot be ruled out without filming his Dock.
  If he sees it: the copy maker sets LSUIElement in the play copy and dsload sets Regular at a normal start.

### Not proven / open
- Steam: test copies run with the Steam gate off. Two processes with the same app id for ~7-14 s and Steam's
  overlay in B are NOT tested (owner may be in Steam; not tried on his account).
- Real activation at the swap (`yieldActivationToApplication` + `activate`) is not run in tests (it would take focus).
  The Regular switch + Dock icon swap at that moment (B's icon appears, A's goes) is expected, not observed.
- Full-screen modes: the owner plays Windowed (prefs mode 3); a full-screen Space swap is not handled.
- Times are on this Mac under load average 5-9 from other lanes.

### Windows (how; not built: dsload is not ported to the baselib.dll proxy yet, plan row 8)
Same file protocol and the same game calls (il2cpp exports and icalls are the same on Windows). Differences:
start B with `CreateProcessW(GetModuleFileNameW, GetCommandLineW, env block from GetEnvironmentStringsW with
DSL_PROFILE / DSL_SOFT_HANDOFF replaced, same folder)`; in B the proxy hooks `CreateWindowExW` for Unity's window
(class `UnityWndClass`): add `WS_EX_TOOLWINDOW` (no taskbar button) + `WS_EX_LAYERED` alpha 0, never activate
(`ShowWindow` / `SetWindowPos` get `SW_SHOWNOACTIVATE` / `SWP_NOACTIVATE`); swap: A calls
`AllowSetForegroundWindow(B pid)`, B removes the two styles, `SetWindowPos` to A's rect + `HWND_TOP`,
`SetForegroundWindow`. Risk [U]: a layered window may stop DXGI flip-model presents; fallback = window kept visible
but off every monitor (like the Mac test stage). Start once the proxy runs dsload's loader + engine.

## dsl_ui widget kit (lane L1 / agent l1uikit, 2026-10-15) - `src/dsl_ui.c`
Implements every `DSLUi` function of `sdk/dsl_sdk.h` API 3 + `dsl_ui_install()`, `dsl_ui_kit()`, `dsl_ui_title_add()` and the
frame tick (hook `UnityEngine.EventSystems.EventSystem.Update`, once per `Time.frameCount`, then `dsl_frame_hook()`; a weak
empty default is in dsl_ui.c so the loader links before dsl_reg.c defines it). Look ported from mpmenu.c / ui_tip.c.
- Names only: every game function by il2cpp name (+ parameter type names where overloads share name and argc), every field
  by name. No game RVA. Fixed offsets are il2cpp runtime layouts only (object header, array, string, delegate fields).
- Clicks without hooks: buttons / toggles / value arrows are clones of `SubUI_TitleMenuButton` with `Init(crafted Action)`;
  the notice is `CommonNoticeView.Show_Select / Show_Confirm` with crafted Actions. A crafted Action only queues; the
  module callback runs in the frame tick. Field submit = Enter while the field had focus (polled). Tooltip hover polled
  (`Input.mousePosition` vs the screen rect).
- Tooltip = the game's `TooltipUI.ShowTooltipAtScreenPosition` with a stock key, then the shown `Tooltip_ETC`'s texts are
  replaced (no hook: MP owns `Tooltip_ETC.Show`). While ours shows, the pooled window has `CanvasGroup.blocksRaycasts`
  off (else the stock screen clamp pushed it over a low title button and it took the click; found in run 2), restored on hide.
  `TooltipContext` is 0xB8 bytes in this build (MP used a 0xC0 buffer; passed by reference, both work).
- Templates (button, image, text) are cloned from `TitleMenuView._creditButton` the first time the title is seen, kept under
  a hidden DontDestroyOnLoad holder; the text field from the load list prefab (`UIFactory._prefabs.GetUIPrefab(5)._saveNameInputField`,
  no popup flash). Widgets need the title to have been seen once (always true: the game starts there).
- Text look (owner 2026-10-24: "not the same as the rest of the menus"; replaces the plain-material rule of 2026-10-13):
  body text, buttons, toggles, value rows = the language's body font + LanguageSetting.GetMaterial(EasyRead, SoftOutline16)
  ("Lora-Regular SDF OutLine16", as the game's title column, Options and Load Campaign); DSL_TXT_TITLE under 24 = the title
  font + its SoftOutline16 (section heads, as Options' "Language"); titles of 24 and up and text fields = the font's own
  plain material (as the Options title and the game's name fields). Measured with ds_custommodes home/test/font_probe.
- `parent == NULL` = the kit's own screen layer: overlay canvas, sorting 30900 (under MP panels 31000+), scaler copied from
  the game UI (ScaleWithScreenSize 1920x1080). The notice view is raised to 32040, the tooltip canvas to 32050 when shown.
- Title buttons: clone of the stock Credits button, label size 22 (as MP's clones), always the LAST children of the stock
  column, sorted by `order`; shown only while the stock buttons show (MP's pages hide the stock column, ours follow).
  Re-created when the title view is new. Placement: below Quit, below MP's "Multiplayer" (MP inserts after Load).
- Test-only exports (used by the uikit-demo module only): `dsl_ui_test_rect / _label / _title / _notice_button / _type /
  _hover / _tip`.

Test: `python3 test/uikit_test.py [out] [--no-build] [--run=1|2]` on copy L (lease first). Builds with
`EXTRA_CFLAGS=src/dsl_ui.c` until build.sh lists it. Test module `test/mods_src/uikit-demo` (title button "UI Kit Demo" ->
one panel with every widget). Input: a fake mouse in `UnityEngine.Input` (GetMouseButton/Down/Up, mousePosition) and
`BaseInput.mouseScrollDelta` (Unity reads the pointer from the global cursor, which a test must never move), the
EventSystem told it has focus (StandaloneInputModule drops events without focus), Enter as a real key NSEvent, typing via
`TMP_InputField.ProcessEvent`. Clipboard to a file (demo hook without MP, MP's DSMP_TEST hook with MP).
Traps found: (1) without MP the copy's persistentDataPath is `home/Library/Application Support/com.CanOpener.Dungeon-Settlers.mpL`
whose UserSetting.json was borderless full screen: the window covered the display at 18:59 and the guard killed it (about 1 s
visible on the owner's screen); the test now seeds that folder with the windowed 960x540 settings and asserts it.
Result 2026-10-15 19:21 (`~/ds_launcher/loader/test_env/uikit_out/final2/summary.json`): 67/67 pass, 0 guard violations,
0 "refused" lines in both dsload.logs. Run 1 kit alone, run 2 with multiplayer: MP's "Multiplayer" clone opens its page
(our button hides), MP "Back" returns, all widgets work, notice OK goes through MP's OnClick_Confirm hook. Frames in
`run1/drv/cap`, `run2/drv/cap`.
Open: the toggle's empty box is faint when off (owner to judge the look); in-world use not tested (title only);
Windows untested (names only, should port).

## L1 loader core (branch l1-core, 2026-10-15) - MASTER_PLAN 5.2 L1

### What is built
- SDK API 3 (`sdk/dsl_sdk.h`, fixed 18:40, told l2modswin + l3win): soft_restart, set_session_busy / session_busy,
  menu_add_tab / menu_open, title_add_button, loadrow_add / loadlist_filter / loadlist_refresh, `ui` (DSLUi kit), data_dir;
  `dsl_*` inline wrappers check `host->size` (API 1-2 modules load unchanged: host tests 31/31).
- `src/dsl_menu.h` = L1/L2 contract (tabs, kit, installed mods, groups, Apply, world mods; L2's `dsl_win_*` are weak).
- `src/dsl_ui.c` kit (helper agent, 67/67 on copy L), `src/dsl_reg.c` (registries, Apply = `<data>/Mods/pending.json` +
  soft restart, B copies it to active.json once on screen; groups.json; worlds.json; flow K), `src/dsl_rows.c` (Load list
  rows + filters, by POLLING the open SaveLoadView (the New Game screen's mods: `ui/dsl_newgame.c`): multiplayer owns the three row hooks until it uses
  this API; the engine allows one owner per site). The filter only re-shows rows it hid itself.
- Mods per world: key = sorted gameplay ids joined by "+" ("vanilla"). A world gets the running key the first time it is
  open; Apply inside a world gives that world the new key (else the restart's own reload would be refused).
- Flow K: `dsl_world.c` refuses, then "This world uses: <names>. Load it with them?" [Load] = soft restart with the world's
  set + `DSL_SOFT_LOAD=<save>` (now allowed from a world too: the stock Load also discards unsaved play).
- Pinned build: `mp_pin.txt` (or `MP_PIN=`) = one ds_multiplayer commit, exported with `git archive` to build/pin/<sha>;
  source list read from that tree's `src/build.sh`; det_ranges.tsv from `~/ds_multiplayer/build` (game-derived, never in
  git). `custom/build_module.sh` of the pinned tree is run when it exists (M4). vendor/mp untracked, moved to loader/old/.
- App: no forced "modmenu" module (the Mods window is in the loader); default active.json = multiplayer; the app test
  never quarantines a copy. app/test/run.sh 0 failures (first copy 7.4 s).

### Proof (copy S, lease AB, windows on a stage far off every display, guard: 0 violations in every run)
| Test | Result |
|---|---|
| `test/l1_test.py` (run5, MP from pinned main 6e65e66, 150 hooks, none refused) | 15/15: title "Mods"; Load list "Mods: ... Change"; flow K 15.0 s request -> on screen, B runs gcd-cdr+multiplayer, pending -> active.json; flow J in a world 14.6 s, world re-registered, active.json multiplayer |
| `test/l1_rows_test.py` (rows3, test module rows-demo) | 8/8: module API 3 calls, tab, filter hides / toggle shows, row text, Apply refused while busy |
| `test/run_tests.sh` host | 31/31 |
Frames: `~/ds_launcher/loader/test_env/l1_out/{run5,rows3}/*.png`.

### Open
- No Mods window yet (L2): the title button and "Change" log only. Multiplayer does not call set_session_busy yet (M2/M4).
- Steam with two game processes during a restart: still not tested (softrestart notes). Full-screen Space swap not handled.
- loader/build/*.dylib are tracked in this public repo from before; I did not commit new binaries.

## v13 loaderui (branch loaderui, 2026-10-16) - PLAN_V13 WP LUI, owner feedback v12 items 1-3, 6, 7, 9, 10, 14
Helpers (opus): soft restart work in `test/soft/NOTES_v13.md` (branch loaderui-soft, merged here); notice cause in
`../app/stub/NOTES_bg.md` (branch loaderui-bg, merged here; its patch for dsl_soft_mac.c applied by hand).

### What changed
- Title (dsl_reg.c, dsl_ui.c): "Mods" has no hover card. The loader's title buttons sit right below the multiplayer
  module's "Multiplayer" button, by order (Mods 100, then other modules' buttons such as "Custom Modes"); without
  "Multiplayer" right below the stock "Load Campaign" button, the same place (2026-10-20, branch modspos: they were last
  in the column, below Quit; test `test/l1_titlepos_test.py`, 4 cases: all on, multiplayer off, both off, Units
  Laboratory off).
- Hover cards (dsl_ui.c): the card's top-left = the panel's right edge (+8 px), level with the element's top. Panel =
  the widest ancestor narrower than 3/4 of the screen (title column, Mods window, Load list). After layout, a card that
  leaves the screen on the right or was pushed back over the panel by the stock clamp moves outside the panel's left edge.
  2026-10-25 (owner: the filter card covered the filter panel, "barely usable"): that move never happened. The stock card
  places itself 2 frames after the show (`Tooltip_Base.DelayedAlignment`: parked, layout, 2 frames, `SetTooltipAlignment`,
  `_alignmentRoutine` = null; no room on the right -> flipped left of the position = over the panel), and a second
  `ShowTooltipAtScreenPosition` with the same id is ignored (`TooltipUI._tooltipHolder` has it). Now the kit waits for
  `_alignmentRoutine` = null and MOVES the card (Transform.position) right before the UI is drawn (h_cur_perform), so the
  stock place never shows. Sides in order: right, left, below the panel (its left edge), above; a side counts when the
  card is inside the screen there and covers neither the panel nor any ancestor narrower than 3/4 of the screen (the Load
  window around the filter panel); no free side = the one that covers least. `dsl_ui_tip_below(target)` (the filter
  boxes): below first, then the free side nearest the box. Tests: `l1_filter_test.py` runs `tips` (5 sizes / UI scales /
  languages) and `tiplangs` (10 languages), old placement 12 overlap FAILs, new 104/104 + 204/204; `tip_sweep_test.py`
  (every card of the title, Mods window, a mod's settings, a world's mods window, the Load list). At 4:3 with UI 1.4 the
  big cards have no free side (Mods window, Load list rows): they cover the least (measured 20 px of the Mods window's
  top; the Load window's right 111 px, never the filter panel). Load list row cards still sit right of the Load window,
  over the filter panel while the row is hovered (not changed: not asked).
- World rows (dsl_rows.c): right half of the world row: "Mods: <short names> · ... +N" (as many as fit), "Change" at the
  end; the hover card "Mods of this world" lists every mod, one per line. Short name = mod.json "short_name" (new,
  optional), else the name cut at a word before 22 characters. The left half keeps the world name + multiplayer tag.
- Apply only at the title: dsl_soft.c refuses scene 2; dsl_reg.c refuses Apply outside the title ("Go back to the title
  screen to change mods."); the old in-world worlds.json rewrite is gone. Mods window in a world: switches, groups and
  "Save as a group" disabled, Apply / Undo hidden, status "Go back to the title screen to change mods.". Load list in a
  world: no "Change". dsl_world.c: a world with other mods loaded from the in-world Load list is refused with the game's
  own notice "This world uses other mods. Go back to the title screen to load it." (no "Load it with them?"). Flow K at
  the title is unchanged.
- Prewarm (dsl_reg.c + ui/dsl_win.c): every switch / group / Undo change reports the switches (dsl_mods_draft); 1.5 s after
  the last change the set is prepared exactly like an Apply (pending.json + env lines) and dsl_soft_prewarm starts a
  hidden game; switches back to the running set or the window closed without Apply stop it; Apply uses it when the set
  is the same. Not for a set that must download BepInEx or prepare it the first time. DSL_PREWARM=0 turns it off.
  Default ON (MORNING_QUESTIONS v13 loaderui).
- Mods window: only the Mods tab (owner #14: nothing but mods); module tabs stay registered but are not shown (log line).
  "MelonLoader" mark for mod kind "melon", like the "BepInEx" mark.
- Kit (dsl_ui.c): the widget templates are taken at the first title seen, even hidden. Before, a B of flow K (title ->
  straight into a world) could not build any kit widget in that world (Mods window did not open). Found by l1_v13_test.
- "App Running in Background" (macOS 27): cause = B posix_spawned inside A's launchd job; B's AutoFill XPC helper is
  booked on A's app; when A quits, A's Dock tile "runs in the background" and ~30 s later macOS posts the notice (owner's
  log 2026-10-15 23:57:41, 33 s after his first Apply; not at app start). Fix: dsl_soft_mac.c starts B through
  LaunchServices (NSWorkspace openApplicationAtURL, new instance, no activation, same env + args; posix_spawn fallback),
  dsl_start_mac.c chdir to DSL_SOFT_CWD. Proof: toy apps (before: notice; posix_spawn + disclaim: notice; LaunchServices:
  none). A game test copy cannot show it (LSUIElement rule). Check on a player copy: `log show --predicate 'process ==
  "Dock" AND category == "tile"'` must show no "Tile started running in background" at a soft restart.
- Test-only (DSL_SOFT_TEST=1): reg requests "title", "hover" (title:<label> | row:<i> | win:<control>; logs card + panel
  rects), "draft". A hidden B never takes the test request files (A answers them).

### Proof (copy S hidden + muted + staged, leases loaderui, 0 guard violations in every run)
| Test | Result |
|---|---|
| `test/run_tests.sh` host | 31/31 |
| `start/win/build_win.sh` (read only) | baselib.dll + starter + kit built (one old warning) |
| `test/l1_v13_test.py` runs 2, 3, 4 | 17/17 each. Prewarmed Apply 0.83 / 0.83 / 0.82 s, flow K 15.31 / 14.51 / 14.74 s, prewarm start 1.74 / 1.74 / 1.73 s after the switch. Run 2: Multiplayer index 3, Mods 4; no card on Mods; Mods window card x 749-901 vs window x 220-740; row line "Mods: Global cooldown uses..." card x 658-810 vs list panel x 311-649 (960x540 frame); prewarm starts 1.74 s after the switch, B ready 6.3 s later, prewarmed Apply 0.83 s (B shown 0.767 s after Apply in A's log); flow K 15.31 s; in the world: window read-only, Apply refused, no new process, other-mods load refused with no question |
| `test/l1_test.py` | 13/13 (flow J in a world replaced by "Apply refused in a world") |
| `test/l1_rows_test.py` | 8/8 |
| `test/uikit_test.py` | run 1 66/67 (only fail = the old "demo button last" rule); expectation updated (Mods then demo right below Multiplayer): run 2 35/35 |
Shots: `~/ds_launcher/loader/test_env/l1_out/v13_run2/*.png`. Soft restart timings (3 runs each, cold + prewarmed): `test/soft/NOTES_v13.md`.

### Open
- Dock: B is now started by LaunchServices. A player copy has no LSUIElement, so B may show a Dock icon for a moment
  before it turns itself into a UIElement (with posix_spawn this was 17 ms). Not testable here (test copies must have
  LSUIElement). With prewarm, B starts while the player is in the Mods window.
- Multiplayer module ctl.sock: a prewarm B unlinks and re-binds `<DSRIG_DIR>/ctl.sock` (MP src, lane mpfix told via
  orchestrator13).
- Steam with a second process (prewarm, up to 30 min): not tested.

## Mods per world (owner v13 feedback #4, #5; branch worldmods, 2026-10-16)
- Data was already per world (worlds.json key = the save header's CampaignGuid). The break was the display: Load list
  "Change" passed the save FILE name, so the Mods window read "Mods for ElvenExpedition__AutoSave_<hash>_0" and overflowed.
  Now: the world's name as its row shows it (rich text and the multiplayer tag removed), cut at 30 characters.
- worlds.json keys that name a save file (old format) move to their world's guid at start; two entries of one world: a
  guid entry wins, else the newer save file.
- Hover card (#5): it listed only the world's gameplay set; Multiplayer (left out of the key on purpose) was missing.
  Owner's data: Elven Expedition = gcd-cdr + Multiplayer; Moonlight Brigade (no saved set) = the running set, same two;
  Custom Modes off. Now the card lists every mod on when the world plays (its set + multiplayer / client mods that are
  on), one per line; the row shows short names (cut near 16 characters) and "+N".
- Proof `test/l1_world_test.py` (copy S, run world3): 14/14, 0 guard violations. Per-save entry -> guid; row
  "Mods: Global cooldown  +1", card "Global cooldown uses cooldown reduction" / "Multiplayer"; heading "Mods for Elven
  Expedition"; "Save for this world" -> world set; set unchanged after an Apply (soft restart); the autosave loads with
  it (flow K); a second save of the world written in game (CampaignSaveLoader.Save; this seed world is Ironman, so the
  game takes only the autosave kind) has the same world and the same set.

## Test copies never full screen (owner v13.3; branch testwin, 2026-10-16)
- Owner: a test copy that opened full screen switched his screen / Space (the installed app may stay as it is).
  mpZ (a test copy domain, update / crossmods tests) read FullScreenWindow at 3456x2234.
- dsload (start/mac/dsl_start_mac.c): an app with LSBackgroundOnly (every test copy, never a player's copy) gets its own
  preferences domain set windowed 960x540 before Unity reads it, and stops at once if it still says full screen;
  DSL_NOTCH=0 unless set. The owner's domains (com.CanOpener.Dungeon-Settlers, .Modded) are never written.
- lrig.py: require_windowed() refuses a start whose prefs still say full screen; DSL_NOTCH=0 by default (notch_test
  sets 1). l1_test.start_a the same. MP rig/rig.py: the same refusal (ds_multiplayer branch testwin).
- Test stage (dsl_soft_mac.c): staged windows are transparent, ignore the mouse and stay out of Spaces / Mission
  Control at all times, so a move the stage does not catch (2 guard kills today: 20:29 at an apply, 20:48 at a quit;
  cause not found, likely the system placing an off-display window back on a display) shows nothing.
- The soft-restart B takes A's live window mode (handoff "fsmode").
- Proof `test/l1_screen_test.py` (screen3): 6/6, 0 guard violations: full-screen prefs -> refused; with the python check
  skipped dsload sets 960x540 windowed, DSL_NOTCH=0; handoff fsmode; owner's domains byte-identical. l1_v13_test 18/18
  with the transparent stage (shots still render).

## Soft restart progress bar (owner v13.3; branch softprogress, 2026-10-16)
- Designs "Reload" B (bottom strip on the game's NOW LOADING screen, Apply at the title) and A (centered framed panel,
  flow K into a world). Drawn by `ui/dsl_progress.c` with the kit (game fonts), above the loading screen (own canvas 32100).
- Real steps only (src/dsl_soft.c): A: "Starting the game with the new mods" (cold) / "Switching to the new mods"
  (prewarmed, 95 % when ready); B writes <handoff>.progress at each step: "Loading <mods>" (modules loaded), the game's
  boot coroutines (LoadSheets "Loading game data", LoadFont "Loading fonts", LoadCursor/LoadTiles, LoadUIPrefabs "Loading
  menus"), "Opening the title screen", flow K "Opening your world" with the game's own LoadingUI percent (50-95 %),
  "Done". Flow K: the boot is the first half. A reads the file every 0.1 s; never backwards.
- The boot coroutine hooks are now installed in every B (logging still only with DSL_SOFT_BOOTLOG); MainFlow.Start only
  with the log. Kit sprite scan also at most once a second (a hidden B is uncapped: it scanned 30 times in its boot).
- Proof `test/l1_progress_test.py` (copy S, prog3): 8/8, 0 guard violations; cold Apply 6.42 s, flow K 14.57 s (as before);
  shots `~/ds_launcher/loader/test_env/l1_out/prog3/shot_{1_strip_low,2_strip_mid,3_panel_world}.png`.
  Windows (DSMP bottle, w_pkg_test run, -nographics so no picture): dsload.log "progress: bottom strip shown", 0 -> 10
  (mods) -> 20 -> 30 % until the test stops.
- Owner change: Apply at the title shows design B (strip) or C (ornament bar: title, thin bar between two copper
  diamonds, "Step n of 7 · <step>", a plate in the loading screen's colour over its tip) at random: the parity of the
  apply second, read by A and by B from the handoff, so both draw the same. Test-only DSL_PROGRESS_DESIGN=strip|ornament.
  Proof: l1_progress_test DESIGN=strip 8/8, DESIGN=ornament 8/8 (prog_ornament2); shots in
  ~/ds_launcher/loader/test_env/l1_out/prog_strip/ and prog_ornament2/ (shot_*_low, shot_*_mid, shot_3_panel_world).
- Trap: with DSL_SOFT_CAPTURE on, one run (prog1) had A's staged window moved on screen at the apply (guard kill in
  0.5 s). Not seen without the capture (prog2, prog3); the test takes its pictures with the "shot" request instead.

## Game saves in the modded game (owner 2026-10-16 / 10-17; branch savesync, replaces "Import a save")
- Owner: "make sure that the modlauncher connects to my regular saves ... so i can move forward on my saves in the
  modloader"; the import button "doesn't fulfill the function I wanted". Now the Load list of the modded game shows the
  game's own save folder (`DSML_GAME_SAVES`, set by both starters) next to the modded saves, and a game world is played
  IN PLACE: loaded from and saved back to the game's folder. No copy. `src/dsl_saves.c`.
- Hooks by name (Mac + Windows), all in `Refactor.SaveLoadHelper` (decompile 25846389: every reader, writer and delete
  of `CampaignSaveLoader` and the header cache goes through them): `GetAllSavePaths` (modded files + game files),
  `GetCampaignSavePath` (game folder for a game save), `SaveFile` (a new save name of a game world: game folder; the
  world guid comes from the autosave name, the header, or the load seen by `dsl_world.c`), `TryQuarantineCorruptSaveFile`
  (never moves a game file). Hooks: all or none.
- Modded-only worlds (multiplayer, started in the modded game) stay in `<DSML_DATA>/Saves`: hidden from the normal game,
  Steam Cloud backup by `dsl_cloud.c` as before. The starters no longer copy `Saves` at the first start (settings only).
- Old first-start copies (a modded save with the name of a game save): moved to `<DSML_DATA>/Mods/save_copies/`
  (never deleted); different bytes = one notice at the title with the folder. The game's save is the one listed.
- Load list (`dsl_rows.c` groups_apply): two groups with a gold title-font header each, "Game saves: also in Dungeon
  Settlers" first, then "Modded saves: only in Dungeon Settlers Modded" (rows moved with Transform.SetSiblingIndex in the
  list's own layout). No game save listed = the list as before. REMOVED 2026-10-25 (owner: one list, as the normal game
  shows it): the stock order stays (SaveLoadView.RefreshLoadPanel: worlds OrderByDescending by their newest save time,
  a world's saves OrderByDescending by save time; disassembly of RefreshLoadPanel, build 25846389). The rebuild log still
  counts "groups: N game, M modded" (shown world rows of game saves / modded-only saves).
- Warning: a game save loaded while a mod with mod.json `"save_dependent": true` runs (data check 2026-10-17: only
  hell-difficulty, combat difficulty 5 + new table rows in the save; gcd-cdr, multiplayer, custom-modes write nothing the
  stock game cannot read) asks first in the game's notice box: Load / Cancel. Hooked at `EventQueue.AddEvent
  (LoadCampaignRequested)` (no loading screen yet); `dsl_world.c` holds loads that did not come that way. Asked once per
  world and mod set: worlds.json `"save_warned": {guid: "a+b"}` (`dsl_reg.c`). A world registered with another set is
  left to the world check (flow K) first.
- Backup (owner 2026-10-18, ZET-U; branch zetu-saves): opt-in per mod, mod.json `"save_backup": true` next to
  `"save_dependent": true` (`dsl_running_save_backup`, `dsl_reg.c`; Hell difficulty has no backup and keeps its text).
  With such a mod running, the warning is a shorter text that ends with the backup folder (the stock box is a fixed
  520 x 109: the old text + a path ran over its buttons in en/de/ru). Its Load first makes byte copies (read back and
  compared, file times kept) of the loaded save + every other game save with the same world guid into
  `<DSML_DATA>/Mods/save_backups/<YYYY-MM-DD_HHMM>_<clan name, file-safe>/` (the folder named in the question; `_2`.. when
  it exists; never inside game_d or mod_d: the game lists Saves recursively). Copies, never a move or delete. A copy
  that fails = NOT loaded, not marked answered (asked again), a one-button notice with the reason 3 frames later.
  Asked once per world and mod set, so copied once. Rig test `test/l1_savebackup_test.py` (copy W; LANGTYPE=3/4/7 for
  the box in de/ru/ja).
- Delete (owner 2026-10-17, branch savesync2): a game save is the normal game's file too. After the game's own delete
  confirm, a game world (`SaveLoadView.CompleteDeleteConfirmation`, the world's delete button) or a game save
  (its `RemoveFileRequested` event at `EventQueue.AddEvent`) asks once more in the game's notice box: "This save is also
  used by Dungeon Settlers without mods. Delete it there too?" Delete / Cancel (Cancel = the view's own "not confirmed",
  nothing deleted).
  Fix 2026-10-20 (branch fixfoc-del; a Windows player: "Remove File" in Host a world did not delete as expected): the
  old hook was on `SaveLoadView.ConfirmRemove`, but build 25846389 INLINES it into the stock box's Yes callback
  (`<>c__DisplayClass57_0.<CheckRemoveSlot>b__0` builds UIInput SaveLoadUI_RemoveCampaign itself; Mac disassembly at
  0x862040), so the question never showed on the player's path and the old rig test passed only because it called
  ConfirmRemove directly. Every remove reaches the game as `RemoveFileRequested(name)` through `IEventQueue.AddEvent`
  (`InputDispatcher.<Update>b__8_0`, an interface call: not inlinable) -> `InputEventHandler.OnEvent(RemoveFileRequested)`
  -> `CampaignSaveLoader.Delete`. A game save's event is held (strong GC handle) and the question shows 3 frames later
  from the frame tick (the kit reuses the game's CommonNoticeView that just closed); Delete puts the held event back in
  the queue, Cancel drops it. Rig test `test/l1_savedel_test.py` clicks the save row + Remove File and the game's own box
  (CommonNoticeView.OnClick_*) in Load Campaign and in Multiplayer > Host a world.
  Modded-only saves: the stock flow. Build 25846389 has the world's delete OFF (`CampaignSaveDeletionService.IsAvailable`
  returns false: no world delete button), so the save's remove is the delete players see; the world hooks wait for a
  build that turns it on (untested in the game until then). Before this, a game world's delete removed nothing: the stock
  `CampaignSaveDeletionService` lists one folder (`GetCampaignSavePath(<name>)`'s); `DeleteCampaignSaves` of a game
  world now routes that one lookup to the game folder. Autosave pruning (`CleanupAutoSaves`, `KeepOnlyRetained...`)
  is not asked (the normal game prunes the same way).
- Set-aside notice: per world, which file is newer (file times) and where the copy is (one copy: its file; more: the
  folder). The kit's box holds 1 KB: lines past that become "(and N more)".
- Test requests (DSL_SOFT_TEST): `<log dir>/softrestart/saves_request.json` `{"cmd":"del_world","guid":..}` /
  `{"cmd":"del_save","name":..}` (the game's own box answered Yes on the open Load list); answers: warn_load / warn_cancel.
- Removed: the title button "Import a save", its code and texts (14 keys pruned from lang/). Kept: the cloud backup.
- Multiplayer temporary saves (bug 2026-10-18, Windows VM): names `mp_*` (mp_sync join point, mp_fullcheck full-state
  check, test saves) are never game saves: not listed from the game folder, never added as a new game save name by
  `SaveFile`, so never routed there. Before, a guest whose game save had the host world's guid wrote mp_fullcheck.json
  (4.4 MB) into the game's Saves folder (Steam Cloud synced); the mod read it from `<DSML_DATA>/Saves`, logged "save
  failed" and never deleted it.
  The Steam Cloud backup (`dsl_cloud.c`) uses the same rule (`dsl_save_is_mp_temp`, dsl_internal.h): mp_* saves are
  never uploaded or downloaded. Before 0.1.15 the backup uploaded them (Windows VM: dsmodded_mp_sync.json queued on a
  join, plus a test world), so a pass now deletes any remote `dsmodded_mp_*` file it lists (FileDelete, only that
  prefix; log line "cloud: removed dsmodded_mp_... from the cloud"). Host test: `loader/test/cloud/run.sh` section 14.
- Packaging: `modules/scan_saves.py` fails a build when a save or player file is inside (folders Saves / profiles /
  instances ..., player file names, any .json with "CampaignSaveHeader"): `package_mods.sh`, `app/build_app.sh`,
  `start/win/build_win.sh` (kit), `start/win/installer/make_installer.sh`. The released packages checked: none has one.

- Tutorial progress (owner 2026-10-20, v0.1.20 test: advanced players got every tutorial notice again). The game keeps it
  in `OutGame.json` of its data folder, `TutorialSaveData` = `OccurredConditions` + `CompletedTutorials`
  (`Refactor.Main.TutorialSaveData`, read once into `TutorialContainer`; `AlertEvaluator.IsTutorialAlreadySeen` takes
  `ALERT_Tutorial_<id>` -> `tutorial.complete.<id>`). The starters copy that file on the FIRST start only. Now
  `dsl_saves_tutorial_import` (dsl_core_start, before GameAssembly, any build) adds on every start each key the normal
  game's file (`dirname(DSML_GAME_SAVES)/OutGame.json`: Mac `~/Library/Application Support/CanOpener/Dungeon Settlers`,
  Windows `%USERPROFILE%\AppData\LocalLow\CanOpener\Dungeon Settlers`) has and `<DSML_DATA>/OutGame.json` lacks. Only
  adds; never writes the normal game's file; an unreadable modded file is left alone; a missing one = a copy. Tests:
  `run_tests.sh` T8 (host), `l1_tutorial_test.py` (hidden copy, a PvP base world made by a test, never an owner save).

## Hidden worlds: a count, never a silent gap (owner 2026-10-18; branch hiddenworlds)
- Owner: a player whose worlds are not in the Load list must see that they are hidden, not lost: a line with how many
  and why. Every case where worlds are on disk but not listed:
  - Load list, mods on (`dsl_rows.c hidden_apply`, one wrapped text line, rebuilt with the list). Top, where the game
    saves would be: the game-saves hooks off this session (`dsl_saves.c`: names missing / a hook refused;
    `DSL_TEST_SAVES_OFF=1` in tests) "N of your game worlds are not listed ..."; a game save the game could not read
    (`TryQuarantineCorruptSaveFile` keeps it in the game folder, so it is not listed) "N game saves could not be read
    ...". Bottom: world rows a filter hides. Kind from the module that hides them: a module may export
    `int dsl_loadlist_hidden(int *kind)` (dsl_sdk.h; multiplayer's list filter, ds_multiplayer branch hiddenworlds):
    "N multiplayer worlds are hidden. Tick the box under the list to show them." (single-player on Your save); the
    loader's own filter toggles, or a module without the export: "N worlds are hidden by a filter under the list."
  - Mods off this session (unknown game build, launcher pin of another build, mapped image differs, the Windows
    save-folder redirect failed, the crash guard): no hook is written, so no line in the list. The start notice
    ("Dungeon Settlers: mods are off", and dsload_status.json "message") gets the count: Windows (no redirect, the game
    lists its own folder) "N modded worlds are not in the Load list this session. They are not lost ..."; Mac copy (the
    modded folder is listed) "N of your game worlds are not in the Load list ...". The crash guard had no notice: it now
    shows one when worlds are hidden.
  - Counted per world (distinct CampaignGuid: autosave name, else the header), `mp_*` temporary saves and files with no
    readable header left out, worlds listed from the other folder left out (`dsl_saves_hidden_worlds`).
  - Not a hidden world: a modded file named like a game save (the game's save of that world is listed); `mp_*` files.
    Not reachable: the normal game (no loader) never lists modded-only worlds.
- Filter strip (bug 2026-10-20, v0.1.15-0.1.17): the loader's strip for its own filter toggles (`dsl_rows.c toggles_build`)
  was built for ANY registered filter and drawn with rgba 0 (= the kit's default tint: the game's dark Box panel).
  custom-modes registers a filter with no label (its test worlds), so with Units Laboratory on, every Load list (Load
  Campaign, Host a world / Your save, Esc Load) could show an empty dark bar on top of the multiplayer box "Show
  single-player worlds" / "Show multiplayer worlds": the hidden-worlds line said "tick the box" and no box was seen.
  Now the strip exists only while one of our toggles has a label, and it is see-through (alpha 0).
  `l1_hidden_test.py` M runs with custom-modes and checks the box's pixels in the frame (fails on the old loader).
- Tests: `test/saves_hidden/run.sh` (host; the Windows and Mac branches of the notice count: 3 checks);
  `test/l1_hidden_test.py` (copy Y, hidden): M multiplayer filter + unreadable game save, EN and DE, box ticked = line
  gone; F hooks off; B other build (status message); G crash guard: 19 + 2 checks, screenshots M_en / M_de / F_en / F_de.
## Load list filter panel (owner 2026-10-24, kit v0.1.23, branch feat/load-filters) - `src/dsl_rows.c`
Owner: "add filters for worlds, on the right of the load campaign window ... vanilla & vanilla+ worlds (with changes not
modifying gameplay), modded, & multiplayer worlds. Also make a toggle to show multiple saves or only the latest one."
- Panel (kit widgets, a child of the Load window `Panel_SaveLoadUI`): title "Filters", boxes Vanilla & Vanilla+, Modded,
  Multiplayer, then Latest save only; each with a hover card. Place from the screen each poll: right of the window, top
  level with the list's top (`ScrollView_SettingData`), below the title corner when they would overlap
  (`dsl_update_corner_rect`: Auto-update switch, version, status line, buttons), inside the screen; too narrow = scaled
  down (min 0.5; measured 0.89 at 16:10 UI 1.4). Measured fits: 960x540 UI 0.75 / 1.4, 960x600 UI 1.0 / 1.4.
- 2026-10-25 (owner): the panel = the three kinds, the title menu's ornament line (the stock title column's child
  "PlaceHolder", 100 x 16, cloned once into the kit's template holder: `dsl_ui_menu_divider`), then the view options
  Latest save only and Show tags (on by default, `show_tags` in loadlist.json). Show tags on: the world row's name, then
  "Modded" (`dsl_world_is_modded`, the Modded box's rule) and the multiplayer mod's tag with its "Remove tag" (that mod
  writes both at the row's Init; kept per world while off; the link moved after the new name width); off: the name alone,
  no link. All three kind boxes off = every world shows (not an empty list), no hidden-worlds line.
- Remove tag (owner, next version after v0.1.27: it sat under [Change], over the world's detail box): moved onto the
  title line, right after the multiplayer tag (`tags_apply` / `tag_fit`: centre 11 units under the row's top, 10 units
  after the name text). When the name + tags + link would pass the "Mods:" line's minimum (64 units before [Change]),
  the tag's "with <names>" part is cut ("…"), then left out; with no room left the "Mods:" line goes (the [Change] card
  lists the mods). Test: l1_filter_test main (en) + look (de/ru/ja) `rm_checks`; the old placement fails it.
- Solo FILTER (owner 2026-10-25, next version: "i don't want a solo tag but a solo filter - which is the opposite of
  multiplayer worlds"; the Solo row tag of that morning is gone). Two groups of boxes: Mods = Vanilla & Vanilla+ /
  Modded (the world's mods, multiplayer worlds too) and Play = Solo / Multiplayer (the multiplayer mod's tag). A world
  shows when the box of its mods AND the box of its play are on; a group with every box off does not filter. Defaults
  (owner 2026-10-15, next version after kit 0.1.29: "should only show single player by default with maybe a toggle to
  show multiplayer worlds"): Vanilla & Vanilla+, Modded and Solo on, Multiplayer OFF. loadlist.json is written only by a
  click and holds every box; `"filters_v": 2` marks a file of this rule. An older file (0.1.28 / 0.1.29 wrote all four
  on by default) cannot tell a chosen Multiplayer on from the old default: its `multiplayer` is not read (off), its other
  boxes are kept, Solo on if absent (`solo` key). Test: l1_filter_test main (fresh profile: Moonlight hidden, the box on
  shows it) and layout (a 0.1.28 file with all four on). No multiplayer mod = no Play boxes. A thin
  line between the groups; the ornament line stays above Latest save only / Show tags. A removed multiplayer tag makes
  the world Solo at once (`list_sig` takes the world names' text objects: the multiplayer mod's rewrite rebuilds the
  rows). lf_state: "kind" as before (2 = multiplayer), "mods" / "play" for each group.
- 2026-10-25 (owner): the hidden-worlds line lay over the last save row. Cause: Latest save only set a world row's
  `_buttonCount` to 1 only for the SHOWN rows; a row hidden by a filter while Latest save only went off kept 1, and shown
  again its second save row hung out of its row (under the next row or the line). Now every row the loader shrank goes
  back to its save count, hidden or not (latest_apply, `fitted`).
- 2026-10-25 (owner): the first open after a start showed the whole list for about 0.5 s, then the filtered one (the new
  SaveLoadView was only found by the 30-frame search, then the 6-frame poll). Now the panel and rows are made right after
  SaveLoadPresenter.OpenLoad / Refresh (hooks; both are called through the presenter's update table, so never inlined)
  and every frame right before the UI is drawn (`dsl_rows_late` from dsl_ui.c h_cur_perform). Test: DSL_ROWS_OPEN_TEST=1
  (with DSL_SOFT_TEST=1) logs the 30 frames after each opening ("rows test: open frame N: ... hidden by the filters").
- Kinds, one per world: Multiplayer = the multiplayer mod's tag (its export `dsl_loadlist_world_mp`), else Modded = a mod
  of the world's set with scope gameplay or not installed (`dsl_world_is_modded`, dsl_reg.c), else Vanilla & Vanilla+.
  Fixes (mod.json `"category": "fix"`, kit v0.1.26) never count: a world with only fixes is Vanilla & Vanilla+.
  2026-10-25 (owner): mod.json `"vanilla_plus": true` (Weapon skill slot) = a small gameplay mod that keeps a world
  Vanilla & Vanilla+. The world KIND only (filter, counts, tags): the world check, flow K, the HELLO mod-set hash
  (binaries' sha256 only, not mod.json) and the save warning still treat it as the gameplay / save_dependent mod it is.
  A world shows when its kind's box is ticked; the world being played always shows. Defaults = the old list: Vanilla &
  Modded on, Multiplayer off. Choices in `<data>/Mods/loadlist.json` (vanilla, modded, multiplayer, latest_only).
- The multiplayer mod's box "Show multiplayer worlds" under the single-player list is replaced: with a loader that
  exports `dsl_loadlist_panel`, multiplayer 0.1.22 shows every world there and draws no box (its filter stays for Your
  save and the Expedition pick, which export `dsl_loadlist_own` = 1: the panel is hidden then). Its box was off at every
  opening, so there was no saved value to carry over. Old multiplayer + new loader: the panel has no Multiplayer box and
  the old box stays; new multiplayer + old loader: no box, every world shows.
- Latest save only: per open world row, save rows after the first off (the game lists a world's saves newest first:
  `SaveLoadView.<RefreshLoadPanel>b__31_1` orders by save time), and `SubUI_SettlerNameCase._buttonCount` = 1 + its
  `RefreshSize` so the row leaves no empty band (RefreshSize turns the save rows on: it runs first). Checked every frame
  while on (a world the player opens shows its older saves for one frame at most). Off: the stock count back.
- Hidden line: "N worlds are hidden by the filters on the right." (rows the panel hid); the toggles under the list keep
  "by a filter under the list"; the multiplayer mod's own modes keep their lines.
- A filter with no label (dsl_sdk.h loadlist_filter label NULL / ""; owner 2026-10-25) hides a mod's own worlds: the
  multiplayer hub / PvP worlds (multiplayer 0.1.28, mp_worldsave.h), Units Laboratory's test worlds. No box can show them,
  so they are not on the hidden-worlds line (it said "N worlds are hidden by a filter under the list" with no box there);
  the log line "rows: hidden-worlds lines" counts them. Such a filter wins over the panel and the toggles (dsl_rows.c why 3).
  Test: ds_multiplayer ext/dsmphide/hub_hide_test.py (fails on a loader without it).
  ONE test of "a mod's own world" for every user: `dsl_rows_mod_world(guid, save, list)` (dsl_rows.c, main thread). The
  Load list (filters_apply) and the Steam Cloud backup (dsl_cloud.c, owner 2026-10-26: Test Fights / DPS Check worlds
  were uploaded, 5.7 MB each) both call it; a new place that must leave a mod's worlds alone calls it too, never a list
  of names of its own. Cloud: such a save is never uploaded or downloaded and its cloud copy is never deleted; the log
  says "cloud: N mod worlds in the cloud are ignored" (copies from loaders before 0.1.29; the owner decides about them).
  The filters are module code for the main thread: a pass hands its file names (guid "", save = name without .json) to
  the frame (dsl_cloud_frame, from the 60th frame at the title or in a world: Units Laboratory reads its test-world list
  on its first frames; a scene the loader cannot read: after 3600 frames) and waits up to DSL_CLOUD_ASK_WAIT s (20); no
  answer = the pass is skipped (nothing synced). Game check: `loader/test/l1_cloud_test.py` (copy K, fake cloud, MPHub_ /
  MPPvP_ files; MP pin with ds_multiplayer ee9a39f+).
  Units Laboratory's filter (tfw_is_test) knows its test worlds for good since ds_custommodes 52532d3 (0.1.45): their
  campaign guid carries the mark 7e57f167-xxxx-0xxx and every test world made is recorded in
  Mods/custom-modes/test_worlds_made.txt (never cleared). Not covered: a test world made before the mark whose list entry
  (test_worlds.json, cleared at the title) was already gone, and another computer's test worlds made before the mark.
  Test: `loader/test/cloud/run.sh` sections 0 (no frame yet) and 15 (fails on 0.1.28's dsl_cloud.c).
- Data guard (the one real break): Load and Remove File act on `SaveLoadPresenter._selectedSaveName` (set by a click on a
  save row), not on the view's selected row; `SaveLoadView.UnselectAllSlots` + `LockLoadButtons` change only the view. So:
  (1) a selected save that a filter or Latest save only hides is unselected and both buttons locked (each apply + each
  poll); (2) hooks on `SaveLoadPresenter.ClickRemoveButton` / `ClickLoadButton` (delegates of its update table, never
  inlined) refuse the click while `_selectedSaveName` is hidden by the filters (no box, no load; log "rows: Remove File
  refused"). Without (2) the first test run removed the hidden game save after the view was unselected.
- Test requests (DSL_SOFT_TEST, reg_request.json): `{"cmd":"lf", "vanilla"|"modded"|"multiplayer"|"latest_only": 0/1}`,
  `lf_select` (name), `lf_remove`, `lf_state`; each writes `<log dir>/softrestart/lf_state.json`.
- Tests: `test/l1_filter_test.py` (copy V): guard (filter + Latest save only, Remove File then Yes to every box: the
  hidden saves stay), kinds, defaults, MP box gone, Latest save only (newest shown, row count 1), restart keeps the
  choices, place at 4 sizes / UI scales in en/de/ru/ja: 50 + 28 checks. `test/l1_hidden_test.py` M ported to the panel.
- World row "Mods:" line (owner 2026-10-24, kit v0.1.25): it starts after the header's left part = the name text's own
  one-line width (the multiplayer mod writes its "Multiplayer" tag and "with <names>" into that text) and that mod's
  "Remove tag" link when it sits on the line's height (a row child whose text starts "<u>"); at least the row's middle as
  before. It is always one line: the most names that fit at the kit's smallest size (measured at 0.75, CJK widths do not
  scale exactly), then the first name cut with "…", then "Mods: +N"; the other modules' row texts only while they fit.
  No room at all: no line, the [Change] card lists the mods. Before: it ran over "with <names>", and a Russian name took
  3 lines out of the row. Test: l1_filter_test row_checks (text left of the line >= the left part's end, TMP rendered
  height one line), every language (LF_RUNS=langs): 99/99 with main.
- Copy signing trap: codesign refuses a test copy whose Frameworks holds `lang/` (not code); a copy whose Info.plist
  changed after its last signature is then killed at start (Code Signature Invalid, no log). l1_filter_test puts lang
  aside while it signs.

## Mod settings (v0.1.14, lane modsettings, 2026-10-18)
Owner: "add a way to adjust mod settings in the modloader". First user: ZET-U Mod Suite.
- mod.json `"settings"`: list of {id, type toggle | int (min, max, step) | choice (choices [{id, label, i18n}]), default,
  scope gameplay (default) | local, label, help, i18n {code: {label, help}}}. Label / help may also be {"en": .., "ja": ..}.
  Ids a-z 0-9 _ . - (bad entries are skipped with a log line). Schema comment: `sdk/dsl_sdk.h` above `settings_get_bool`.
- `src/dsl_settings.c` (pure C, host test `test/settings/run.sh`): values in `<data>/Mods/settings.json`
  {mod: {id: value}} (only values the player set; members of mods not installed now are kept).
  Gameplay values are frozen per process: the profile's `"settings"` member (written by Apply into pending.json, so a
  prewarm with other values is another set), else settings.json, else the default. B commits them to settings.json
  with pending.json -> active.json (`commit_pending`). Local values: settings.json, changed live, `settings_on_change`
  callbacks run on the main thread.
- SDK API 5 (DSLHost appended): settings_get_bool / _int / _choice (with a default for an older loader or an undeclared
  id), settings_on_change; wrappers dsl_get_bool / dsl_get_int / dsl_get_choice / dsl_on_setting_change. Kit: DSLUi.slider
  (clone of the Options window's SubUI_Slider, polled; NULL = use value_row). DSL_LOADER_VERSION 3.1.0.
- Multiplayer: `set_lines` adds "<mod>/<setting>@<value>" (on/off, number, choice id) for each gameplay setting of each
  running gameplay mod to modset_lines, so the HELLO hash differs when a value differs. ds_modcheck.h names the setting
  (label + values through the loader's exported `dsl_setting_text`). "Get the host's mods": `dsl_settings_take_lines`
  (src/dsl_menu.h) turns the host's lines into the drafts of the next Apply.
- Mods window: a Settings button on rows of mods with settings (not in the world-bound mode); the Settings page shares
  the bottom bar (status lists the gameplay drafts, Undo changes drops them, Apply applies switches + settings).
  Rig proof: `test/settings/ui_settings_test.py <out>` (copy T, lease, cap, hidden).
- Number field (branch numfield, 2026-10-20): an int setting with `"input": "number"` shows a typed field (label left,
  the kit's TMP_InputField clone right; `dsl_ui_field_number` sets TMP ContentType.IntegerNumber + a character limit)
  instead of the slider. A slider cannot pick an exact port (multiplayer `host_port`, 1024..65535). Explicit key, not
  automatic: every setting without it keeps its slider. The typed text is taken on Enter, when the field loses the
  keyboard, and before Apply / Back / close (`num_commit`); not a whole number or outside min..max = refused, the field
  shows the value again and the status line says "Type a whole number from %d to %d." (10 languages). Then it is saved
  like the slider (`dsl_settings_set`: local = settings.json at once; gameplay = a draft for Apply). Parse rule:
  `dsl_settings_parse` (pure C). Test driver: `{"op":"type","target":"set:<id>","text":"..","keys":true}` types through
  `TMP_InputField.ProcessEvent` (the field's own validation); `click` on the field = Enter.
  Rig proof: `test/settings/numfield_test.py <out>` (one copy, multiplayer kit: type, refuse, reopen, host on the port).

## Dependencies (v0.1.16, lane starter, 2026-10-18): `requires`, `optional`, `conflicts`
One rule, `src/dsl_deps.h` (header only), used by the loader core (`dsl_main.c`), the Mods window's Apply
(`dsl_reg.c` prepare), the Windows starter and soft restart (`start/win/bie_win.c` bie_prepare) and the Mac stub
(`app/stub/ds_modded.c` kind_dirs). Checked kinds: `code` and `bepinex`. Other kinds (`data` / `patch` / `builtin`,
`melon`) are never switched off by it, but count as mods others need.
```json
"requires":  ["Core>=0.5.0", "loader>=3.0.0"],
"optional":  ["Extras>=1.2"],
"conflicts": ["OldCore<0.5"]
```
- Entry: `"id"` or `"id<op><version>"`, op `>=`, `>`, `<=`, `<`, `=` (`==`), `!=`; dotted numbers. `loader` = the
  loader's internal API (`DSL_LOADER_VERSION`), in `requires` only.
- `requires`: the mod runs only when each named mod is installed, switched on, can run itself and its version fits.
- `optional` (new): the named mod may be missing or off; when it is on, its version must fit, else this mod does not
  run. A code module's optional mod that loads is loaded first (load order).
- `conflicts`: never runs with the named mod (when its version fits): the one later in the profile order is off; a mod
  the launcher provides (profile `provided`, any version) is never the one switched off.
- Repeated until stable: a mod switched off by the rule can switch off the mods that need it.
- Where the player sees it: the mod stays enabled in the profile (it runs as soon as its requirement is met), is not
  run, and the Mods window says why ("Not running: needs Core >= 0.5.0, but version 0.4.0 is installed"; 7 reasons,
  10 languages). Its BepInEx folder is not copied (Windows) / not in `BEPINEX_PLUGIN_DIRS` (Mac), and it is not in the
  mod set (`dsload_modset.json` "bepinex").
- The starters do not know which code modules fit the game build: they count an enabled code module as running. The
  loader decides again in the game with the build known (a BepInEx mod already started then keeps running).
- Host test: `test/run_tests.sh` (bie-core 0.4.0 too old for a BepInEx mod, a code mod, an optional user).

## Start safety: cascade, crash-guard notice, boot guard (kit 0.1.32, lane nvsafety, 2026-11-02; tModLoader study ideas 3 + 4) - `src/dsl_main.c`
Source: `~/ds_multiplayer/research/tmodloader_study.md` rows 3 + 4 (tML `ModLoader.cs` CollectEnabledDependents with
includeWeak false; `Core/ModOrganizer.cs` skip load).
- CASCADE (idea 3a): a code mod that did not start (load / early / init returned non-zero, no binary or entry point,
  the crash guard turned it off) takes every code mod that REQUIRES it off too, recursively (`cascade_off`). A dependent
  already opened loses its hooks like a failed one. `optional` never cascades. The Mods window row says "needs <mod>,
  which cannot run" (`dsl_mod_dep_text`). Log: `<id>: OFF this session: it requires <id>, which did not start`.
- CRASH-GUARD NOTICE (idea 3b): at the first idle title (`dsl_safety_frame`, dsl_reg.c frame list), when no other notice
  or window shows, ONE kit notice names the mods the crash guard turned off at this start: buttons "Mods" (opens the
  Mods window) and "OK" (Escape). Log `SAFETY-NOTICE crash-guard: <names>`.
- BOOT GUARD (idea 4): `dsload_state/_boot.pending` is written once the modules' init is done (a module runs); the first
  idle title and a normal quit (atexit) remove it. A start that finds it adds one to `_boot.count`; the title removes the
  count. At 2 (two starts in a row died after the modules started, before the title) the start runs with every code mod
  off (state 3, row reason "off for this start: ..."), the loader's own parts (Mods window) still run, the count is
  reset, and at the title the Mods window OPENS BY ITSELF with the reason as its status line (owner 2026-11-02, "Ok" to
  "the Mods window should open by itself, with the message shown on it"; lane nvboot): no notice box first, so one
  Escape closes it. Any loader part opens it with a reason through `dsl_win_open_note(tab, note)` (ui/dsl_win.c; the
  failed-Apply note's path: carry_note -> status line, kept until the player changes something). Log
  `BOOT GUARD: ...`, `SAFETY-NOTICE boot-guard`, `win: opens with the note: ...`. Off in test copies (-batchmode, `DSRIG_CTL`, `DSRIG_PORT`) and in a soft
  restart B (a prewarmed B that A drops dies on purpose); `DSL_BOOTGUARD=1` forces it on, `=0` off.
- Not covered: BepInEx / MelonLoader plugins (the OS start part decides them) and deaths inside a module's load / early /
  init (the per-module crash guard above has those).
- GUARDS: host test `test/run_tests.sh` T1 (cascade after a failed init), T4 (cascade after the crash guard; an optional
  user still loads), T11 (boot guard: 1 dead start = counted only, 2 = mods off, then on again); game test
  `test/safety_test.py` on a hidden copy (boot and crash runs; `RESULT safety PASS|FAIL`; boot fails when the Mods window
  does not open by itself, when its status line (window test driver DSL_UI_TEST "state") lacks the reason, or when a
  notice box comes first).

## Mod data folder + multiplayer sync (v0.1.16, lane moddata, 2026-10-18)
Owner: give each mod its own data folder that survives mod updates, and let multiplayer send it to guests on join.
First user: a BepInEx mod (Delvers) that keeps settings and campaign markers next to the saves.
- Folder: `<data>/ModData/<mod id>/`, `<data>` = the modded game's save folder = `Application.persistentDataPath`
  (Mac `<profile>/data`, Windows `ROOT\profiles\modded\data`). It is outside the mods folder: a mod update (the old
  mod folder is moved to a backup) and turning a mod off / on never touch it. Files a mod writes into its own mod folder
  (`module_dir`) are still lost on an update: use this folder instead.
- Native modules: SDK API 6, `DSLHost.mod_data_dir(self)` / wrapper `dsl_mod_data_dir(host, self)` (NULL from an
  older loader). DSL_LOADER_VERSION 3.2.0 (a mod that needs it: `"requires": ["loader>=3.2"]`).
- .NET / BepInEx / MelonLoader mods (no C SDK): environment variable `DSML_MOD_DATA` = `<data>/ModData` (set by the
  loader before any runtime starts), else `Path.Combine(Application.persistentDataPath, "ModData")`; then `<id>` =
  the id in the mod's mod.json. `<data>/ModData/moddata.json` (rewritten at each start and session change):
  `{"format": 1, "dir", "session": "none" | "guest", "mods": {"<id>": {"dir", "sync": [patterns]}}}`.
  C#: `var dir = Path.Combine(Environment.GetEnvironmentVariable("DSML_MOD_DATA") ?? Path.Combine(Application.persistentDataPath, "ModData"), "<id>");`
- mod.json `"sync": ["campaign/*.json", "markers/**"]`: files of that folder that are gameplay (every multiplayer
  player needs the same). Relative, `/` only; `*` and `?` inside one name, `**` = any number of folders. Names: A-Z a-z
  0-9 `. _ -` and inner spaces, not starting with `.`, no Windows device names (con, nul, com1 ...), no program files
  (.dll .exe .dylib .so .bat .cmd .sh .ps1 .js .py ...). Links are never followed. Only running gameplay-scope mods
  sync. Bad patterns are skipped with a log line.
- Multiplayer (block `MDAT` in the join point save, ds_multiplayer `src/mp_moddata.c`):
  host: every sync file of every such mod, at each join point (so files changed during play reach a later joiner).
  Limit per mod: 1 MB and 256 files; over = only the list is sent, the log says `over the limit`, and guests are
  refused ("the mod X has more data files than can be sent").
  guest: the loader checks the whole block first (mod runs here with "sync", every name safe AND inside this copy's
  own patterns, sha256 of each file, the list against the host's fingerprint). Then it puts its own matching files
  aside (`<data>/ModData/.mp_stash/<id>/`), writes the host's, reads its folder again and compares the data
  fingerprint (sha256 of the sorted `<id>/<path>@<sha256>` lines) with the host's. Any failure: the save does not load,
  the join ends with "Could not join: ..." (translated), the own files are back at once. Non-sync files of the folder
  (local settings) are never touched. Back on the title with no session, the files of the session go and the own
  files come back; a game that ended inside a session gets them back at its next start (before any mod loads). The
  marker `.mp_stash/session.json` (phase stashing / playing / back) makes each step safe to redo after a crash.
  Nothing outside ModData is ever written; nothing received is ever run.
- Fingerprint: the data lines are checked at the join (above), not in the HELLO mod-set hash: a guest's own files are
  expected to differ before the transfer, so a HELLO check would refuse every guest. The data fingerprint at start is
  also in `dsload_modset.json` `"data_fingerprint"` (`000...` = no sync file).
- A mod reads its sync files when a world loads (the guest's files change right before the host's world loads).
- Code: `src/dsl_moddata.c` (pure C). Exports for the multiplayer mod (dlsym; Windows: baselib.dll): `dsl_moddata_pack`
  / `_copy` (host), `dsl_moddata_apply` (guest; 0 ok, 1 too big, 2 bad block, 3 write failed, 4 differs after the copy),
  `dsl_moddata_session_end`.
- Tests: `test/moddata/run.sh` (host test: data kept when the mod folder is replaced, guest gets exactly the host's sync
  files and gets its own back after the session and after a crash, hostile paths / links / damaged / short / client-mod
  / over-limit blocks refused with the guest's files unchanged). `test/moddata/moddata_pair.py` (hidden Mac pair through
  the rig: host + guest with the test mod `test/moddata/demo`, files during and after the session, 30 s of play).
## Harmony + our MinHook on one function, Windows (lane mpapi_win, 2026-10-18) - `test/winharmony/`
Counterpart of `test/l1_bie_test.py`: BepInEx be.788 plugin `SameFnWin` (Harmony postfix on `Refactor.Main.MainFlow.Update`,
the multiplayer module's command-pump hook, rva 0xa3b1d0) + multiplayer, then the plugin off. The plugin also logs the
function's first bytes before / after Harmony, which engine patched first, where our MinHook trampoline returns, and the
`DOORSTOP_DISABLE` value it sees (`BepInEx\samefn_win.log`, written per line so a crash keeps it).
- Run on the real VM (lane that owns it): `./stage.sh` (KIT=<built kit> or MP_MOD=<multiplayer module folder>), then
  `python3 winharmony_test.py [out]` (guest side `wh_guest.ps1`; own test folder C:\dsm\winharmony\root, VMWARE.md rules).
- Order: ours is always first. dsload's hooks go in at GameAssembly mapping; Harmony patches in the plugin's Load, later.
  So our engine never sees Harmony's jump (no "refused" line); the question is whether Harmony's detour (Il2CppInterop,
  Dobby on Windows) survives a site that already starts with our `E9` jump.
  Dobby on Windows) survives a function we already hooked.
- Wine dry run (DSMP bottle, -nographics, the bottle's 0.1.13 loader; same MinHook engine) [V: one run]: site before =
  `e9 ..` (our jump), our trampoline copies 6 bytes and returns to site+6; Harmony's patch then CRASHED the game inside
  dobby.dll (access violation reading 0, dobby.dll+0x2b62, stack through coreclr). No chain. With the plugin off the
  next start was clean (Doorstop off, plugin folder moved out, MainFlow.Update hooked, frame counter moving).
  Not yet seen on real Windows: the VM run decides. Until then: a BepInEx plugin that Harmony-patches a function the
  multiplayer module hooks is expected to crash on Windows.
- Found on the way [V: Doorstop source, master entrypoint.c]: Doorstop sets `DOORSTOP_DISABLE=TRUE` inside the game
  process once its hooks are in. `dsl_reg.c` (Windows branch) reads that variable as "BepInEx is off", so with BepInEx
  running it logs "0 BepInEx plugin(s) running" (Wine run: yes) and the Mods window says the plugin did not start; the
  running mod-set key leaves the BepInEx mod out. Not fixed here; the VM test's "1 BepInEx plugin" check shows it.
  Real Windows VM (lane vmwin2, 2026-10-18 22:26): the same crash, `dobby.DLL+0x2b62` (write to 0), 3.6 min after start.
- Cause (lane harmonyfix, v0.1.16) [V: BepInEx be.788 decompiled, shipped dobby.dll disassembled, Dobby source]:
  BepInEx's `INativeDetour.Create` first runs `FollowExportThunks`: it follows up to 8 jumps `E9 rel32` / `FF 25
  [rip+disp32]` (meant for il2cpp export thunks). From MainFlow.Update it went site `E9` -> MinHook relay `FF 25` -> the
  dsload thunk, so Dobby patched our THUNK, not the site. The thunk block came from `VirtualAlloc(NULL)` (VM
  0x1d29def0000, Wine 0x62540000). Dobby x64 needs an 8-byte RW slot within +-2 GB of what it patches
  (`AllocIndirectStub`, for `jmp [rip+disp32]`); its search found none there, returned NULL, and the caller wrote
  through it (`dobby+0x2b62 = mov [rbx], rsi` after the "[!] Not found near forward stub" log). This is before Dobby
  reads any code: the `E9` at the site was not the cause. Mac: FollowExportThunks only knows x86 bytes, Dobby patches
  the site.
- Fix (`start/win/dsl_engine_win.c`): the thunk block is allocated next to GameAssembly (nearest free range below the
  image, then above its end, within 1 GB; dsload.log "engine: MinHook, 2048 thunks at ... (below GameAssembly)"), like
  the Mac engine's region. Dobby then reuses the slot page of BepInEx's own il2cpp_runtime_invoke detour or finds one as
  for game code. Order at run time: site -> relay -> thunk (Dobby's jump) -> Harmony -> Dobby's copy of the thunk ->
  ours -> the game. Our unhook (slot = 0) still works; Harmony keeps running.
- Reverse order (a BepInEx patch first, our hook second, e.g. a late hook): the engine no longer refuses a site that
  starts with `E9` or `FF 25` (Dobby's patch). MinHook copies that jump into our trampoline; the engine checks that the
  copy reaches the same target / slot (MinHook does not check a new disp32, and Dobby's slot can be 2 GB away) and else
  takes the hook back and refuses as before. Then ours runs first, Harmony second. `EB` and `mov rax; jmp rax` sites
  are still refused. A Harmony unpatch after that puts Dobby's saved bytes back over our jump: our hook stops firing
  there (no crash).
- `chaintest/chaintest.c` (run 0 of winharmony_test.py, no game): the engine + the pinned dobby.dll + BepInEx's
  follow logic on one function, both orders, unhook and re-arm.
- Found on the way [V: Doorstop source, master entrypoint.c]: Doorstop sets `DOORSTOP_DISABLE=TRUE` inside the game
  process once its hooks are in. `dsl_reg.c` (Windows branch) reads that variable as "BepInEx is off", so with BepInEx
  running it logs "0 BepInEx plugin(s) running" (Wine run: yes) and the Mods window says the plugin did not start; the
  running mod-set key leaves the BepInEx mod out. Fixed (harmonyfix, v0.1.16): `dsl_reg.c` reads "TRUE" (Doorstop's
  own mark, `windows/entrypoint.c` after its hooks are in) as running; only the starter's "1" (or any other value) means off.

## Launcher features vs game mods (owner 2026-10-20, branch featsplit)
Owner: Multiplayer and Units Laboratory start from the title (Multiplayer button, Units Laboratory button), never from a
world; they must not mix with the per-world mods.
- mod.json `"category": "feature" | "game"` (default "game"). No "category": the official `multiplayer` and
  `custom-modes` count as features (their released mod.json has none), everything else is a game mod.
- A feature is never in a world's key: `key_of`, `key_norm` (stored keys and `DSML_MODSET` compare without features),
  worlds.json keys are rewritten without them at start (`strip_mp`), flow K keeps the features that are on.
  So a world saved with or without Units Laboratory loads with no "This world uses other mods".
- Multiplayer: the HELLO mod-set lines (`set_lines`) are unchanged: a feature with `scope: gameplay` (Units Laboratory)
  is still in the hash, so every player needs it; `scope: client` features are not. The multiplayer mod stays out (its
  HELLO checks build + protocol). The notch fix is built into the Mac start part (always on, not in the Mods window).
- Mods window (owner 2026-10-20, branch modtabs): two tabs in the window's tab strip, "Game mods" (opens first) and
  "Launcher mods" (category feature), each listing only its mods with one line on how they work. One `mods[]` list
  holds both tabs (rows of the other tab are NULL), so a switch changed on one tab stays when the other opens, the status
  line lists every pending change, and Apply / Undo / groups act on both. A tab change keeps the switches like Settings
  / Refresh (`keep_switches` + rebuild). A tab with no mods says "No launcher mods installed." / "No game mods installed.".
  A world's Mods tab ([Change]) lists only game mods, with the old single "Mods" tab and no tabs of its own. World rows: the line names only game mods; the hover card names
  the features that are on in a block of their own.
- Proof: host test T1c (fails on the old code: world refused); rig `test/featsplit_test.py` 13/13 on copy S.

## Fixes (owner 2026-10-24, kit v0.1.26, branch feat/fixes-tab)
Owner: "some of the mods that we have can be considered not even mods but more game fix ... put them in a different
category like bug fixes"; Modded off in the Load list filters hid every world (each had Global cooldown fix on).
- mod.json `"category": "fix"` (absent = a game mod; `"feature"` = launcher mod, above). Fixes today: Global cooldown
  fix (gcd-cdr 0.1.7, scope gameplay), Sound settings fix (sound-fix 0.1.1, scope client) and Live building HP (live-hp
  0.1.0, scope client; section below). No built-in id list: an
  older mod.json without the field is a game mod (pre-launch, no compatibility work).
- A fix is per world like a game mod (in a world's key if scope gameplay; in the HELLO lines as before), but the Load
  list filter counts it as Vanilla & Vanilla+ (`dsl_world_is_modded` skips it). Tooltips say so.
- Mods window, title: a third tab, order Game mods | Fixes | Launcher mods (`tab_of`, one `mods[]` list as before), with
  its own line on top. Each fix of scope gameplay has the box "On in all worlds" under its text (default ticked);
  ticking it also switches the fix on (an Apply change), so new worlds start with it. A fix of scope client has the
  line "The same in all worlds." (its switch is already one value for every world; it is not in any key).
- "On in all worlds": `<data>/Mods/fixes.json` `{"all_worlds": {"<id>": bool}}` (absent = ticked; written at once,
  temp + fsync + rename). Every world plays with a ticked fix, old saves and new ones, unless its own Change window turned
  it off: worlds.json `"fix_off": {guid: "<ids joined by +>"}` (a member of its own, so older loaders keep it and the
  multiplayer mod, which reads the first `"modset"`, never sees it). The set a world plays with = its stored key + the
  ticked fixes - its offs (`key_eff`); `world_key` returns it, and dsl_world.c's check asks `dsl_world_key_eff`, so the
  Load list label, the filter kind, the world check / flow K and the multiplayer set (the running set after flow K)
  agree. A fix that fails in this start (`active == -1`) is not added (else every load would ask "Load it with them?"),
  unless it is in the running key: after flow K that key is the set asked for (`DSML_MODSET`), failed fix included.
- Offs: a world's Change window (`dsl_world_set_mods`) records an off for a fix switched off there when the fix is on in
  all worlds or was on in that world (the world plays as the window showed it, also a world never opened yet, whose
  window shows the running set); an off stays while the fix stays off; switched on = no off. Offs of fixes not installed now are kept. A new world
  (first open, `world_frame`) gets an off for each ticked fix the running set lacks, so it keeps the set it was made with.
  Unticked = each world as before (stored key only; offs then change nothing).
- A world's Change window: no tabs; a "Fixes" title over its fixes of scope gameplay, then a "Mods" title over its game
  mods (a title only over a part with rows). Under the status line the toggle "Show only active mods" (default on,
  `<data>/Mods/modswin.json` `world_active_only`): on = only the mods switched on for that world. Rows are filtered when
  the window opens, when the toggle changes, and after a group pick or Undo (clicks that are not on a row), never on a
  switch. Nothing on = "No mods are on for this world. Switch off "Show only active mods" to see every mod.".
- Log: `reg: fixes: gcd-cdr (on in all worlds), sound-fix (client: the same in all worlds)` at start; `reg: world <guid>
  set to <key>, fixes off: <ids>`; the world check logs the set it compares (with the fixes).

## Live building HP (owner 2026-10-25, branch feat/live-hp) - `modules/live-hp/live_hp.c`
Owner's pick: the DPS Check dummy's live HP (Units Laboratory 0.1.26) for ALL buildings, as a Fix like Sound settings fix.
- Stock bug (decomp 25846389): a building's bottom panel (EntitySummaryUIView: UpdateBuildingEntityUI -> SetDurabilityUI)
  and its Inspect window rows (SubUI_EntityInspectionStatus.SetBuildingStatus) are filled when the selection changes or the
  window opens, never after (UpdateOnStatusChanged refreshes units only; RefreshOnFrame refreshes a building's work text,
  not its durability). Damage or repair while it stays selected: the old number and bar stay.
- Fix (client, category fix, default on): one hook, EntitySummaryUIPresenter.RefreshOnFrame (the panel's per-frame refresh,
  a delegate target: not inlined on Windows). For one selected BuildingEntity (summary Building / Storage / WorkPlan /
  Research) or FarmEntity (Farming), it reads Durability / MaxDurability from the entity's own StatusReader
  (EntityComponent._components -> ComponentList.TryGetReader(Status), weak handle per guid, looked up again every 120
  frames) and, on a change (and once more 10 frames after a new selection or window), calls the game's own
  UpdateBuildingEntityUI(reader) and, while the Inspect window shows (_currentToggled = EntityInspect), SetBuildingStatus(
  reader, quality as RefreshBuilding works it out). Game calls through il2cpp_runtime_invoke (an exception is caught).
- One owner per site: custom-modes hooks UpdateBuildingEntityUI and SetBuildingStatus (the DPS Check's number form and
  fit); this mod only calls them, so that form runs on every live change. custom-modes' own per-frame copies of the
  follow (tf_dps.c live_tick / ins_tick) are not needed with this fix.
- Proof: `test/live_hp_test.py` (one hidden copy, base map, test module `test/hp_probe.c`: selects the support wagon the
  game's way, changes its durability with StatusComponent.AddValue, and logs per frame when the panel / window first match).
  Stock: no match in 3 s (damage, repair, window, second building); with the fix: match in 33 ms each (one frame).

## Hell always loaded, New Game switch shows it (owner 2026-10-25, branch feat/hell-toggle) - `ui/dsl_newgame.c`, `src/dsl_reg.c`
Owner, first ask: "a toggle in the difficulty selection screen, to its right ... which then keeps turned on the custom
difficulty for the newly created world"; then (final): "We can keep it always on & have the toggle just activate its
display. It's not evident to me that not loading a game in hell mode should require a reload." "Hell is a custom
difficulty. We don't HAVE to use it because it's a possibility." No restart anywhere.
- **Always loaded.** A mod whose mod.json has `"difficulty": {"value": N}` (Hell difficulty: 5) runs whenever it is
  installed, switched on in the profile or not (`dsl_mf_difficulty`, `dsl_deps.h`: the loader core, the Mac stub and the
  Windows starter decide the same way). Log: `hell-difficulty: custom difficulty: runs whenever installed`.
- **Neutral for every other world** (checked before this was built; lane dshell2, full tables in PLAN_v013.md):
  - the 20 Mac / 23 Windows code patches give the stock result for levels 0..4 (gameplay: treatment mood + dungeon
    stay, the fall-through only 4 reached; tooltips: only the > 4 branch); the New Game selector's top level moves 4 -> 5
    (that is what shows Hell; the switch below locks it again);
  - the staff strip (`is_hell`: combat == 5) and the environment swap (`difficulty == 5`) act on 5 only;
  - tables: AffecterTable / TextKeyTable / CampaignStartingTable only get rows at their end; 5 GameSystemTable arrays get a
    6th entry, and every game reader indexes them by level after a bounds check; the save header's
    StatusBalanceFingerprint differs (it hashes all AffecterTable rows), the stock game only logs that
    (CampaignDataContainer.Deserialize -> LogStatusBalanceFingerprintChange, void);
  - a Hell host and a guest without Hell on a world not on Hell: 0 desyncs (`test/hell_mp_pair.py`).
- **Only worlds on Hell use it.** A world uses a difficulty mod only when its combat OR management level is N, read from
  the world's save header (`dsl_hdr_levels`, CampaignSaveHeader by field name: the Load list rows, the world check, the save
  warning) or from the open world (MainFlow._campaignSetting -> CampaignStartSetting); levels are kept per world guid
  while the game runs (`dsl_world_note_level`). Old worlds work the same way. Then:
  - `key_eff` (every reader: "Mods:" label, Modded filter, `dsl_world_mods`): the mod in the world's set only on its level,
    whatever its stored key says (a world registered with Hell while it was on, at Very Hard, is Vanilla+ now);
  - world check / flow K: `dsl_world_key_match` compares the world's set with this game's set as for that world (Hell
    counts only when the world is on Hell and Hell runs): a world not on Hell loads with no restart in any game; a Hell
    world in a game where Hell does not run is refused (flow K), never loaded into a game that cannot read it;
  - new worlds are registered with the running set as that world uses it (`key_diff`); a world's Change window has no
    Hell row (its level decides) and its Save keeps Hell for a Hell world;
  - save warning (`dsl_world_save_dependent`): Hell asks only for a world on Hell;
  - multiplayer set (worlds.json "modset" / "modset_lines", read by multiplayer when a session starts): Hell only while
    the open world, or the one starting to load (`dsl_world_hello` from the world check), is on Hell; at the title only
    when the profile switches it on. "Get the host's mods" (`dsl_hostmods.c`, `dsl_mod_in_hello`) switches it on for a host
    on Hell and off for one that is not, so a guest joins either; a guest without Hell joins every host on a world not on
    Hell.
  - a guest with Hell joins a host on a Hell world with no refusal and no restart (owner 2026-10-25, multiplayer 0.1.26):
    `dsl_mp_optional_lines` (exported, Mac + Windows) gives multiplayer the lines of the difficulty mods that run but are
    not in the set now (Hell at the title); the HELLO carries them and the host's server lets the guest in when its
    lines plus those are exactly the host's (same version + sha256s). The world the guest then loads puts Hell in its set.
    Tests: run_tests T1f (offered when not counted, not when counted, never when it does not run), pair
    `test/hell_join_pair.py` (Hell guest joins a Hell host in the same process, 0 desyncs; a guest without Hell refused).
- **New Game switch** (`ui/dsl_newgame.c`): a "Custom difficulty" panel right of the New Game window, fixed whatever the
  scroll (section "New Game side panels" below), one switch per difficulty mod. It only shows or hides level N
  in the combat and management selectors: saved at once in `<data>/Mods/newgame.json` `{"show": {"<id>": bool}}`, off by
  default. Hidden: after the presenter's own RefreshDifficultyIncreaseButtonState (hooked, "loader New Game screen custom
  difficulty lock") the "+" at N-1 is locked with the game's SetDifficultyIncreaseLocked (as at its top level; not while
  Devastation is still locked: the game's own lock and card stay); a level N chosen anyway (switch turned off with Hell
  chosen, a key) falls back to N-1 at once. A mod that does not run: its switch is greyed, its card says why. The New
  Game screen's "Mods of this world" follows the chosen levels. The presenter by a weak GC handle (OnActivateView
  hooked), fields and methods by name, C# bool returns as uint8_t: one source, Mac and Windows.
- **Mods window**: the difficulty mod's row is on and greyed (no switch: never in an Apply, a group or a world's set by
  hand) with one gold line: "Always on. Only worlds on Hell use it. To show Hell on the New Game screen, turn on its switch
  under "Custom difficulty"." (not shown when it does not run: the row says why). Its mod.json `default_on: false` stays:
  it keeps Hell out of the first profile, so the title's multiplayer set leaves it out.
- Logs: `reg: custom difficulty hell-difficulty (level 5, Hell): runs; ...`, `reg: multiplayer set for <guid|the title>:
  <hash>`, `newgame: hell-difficulty ON on the New Game screen (level 5 shown, no restart)`, `newgame: a hidden level was
  chosen: combat 4, management 4 now`.
- Tests: host `run_tests.sh` T1f (a Hell world refused where Hell does not run, worlds not on Hell load although
  registered with Hell, the multiplayer set with / without Hell by the loading world's level); hidden copy
  `test/hell_toggle_test.py` (one process all along: switch off = no Hell, switch on = Hell, a Hell world keeps Hell after a
  reload, a Very Hard world has none; `LANGTYPE=3|4|7` = Mods window row + settings panel shots, text fit); pair
  `test/hell_mp_pair.py` (Hell host, guest without Hell, 0 desyncs). l1_savewarn / l1_saves / l1_filter use ZET-U as their
  save_dependent / game mod now (Hell counts only on Hell); hostmods_pair expects Hell out of both sets on its seed world.

## New Game side panels (owner 2026-10-25, branch fix/newgame-ui) - `ui/dsl_newgame.c`
Owner: "Custom difficulty toggle moves at the same time as the scroll." "Mods for this world appear atop the interface -
should likely be below or on the side below custom difficulty." (the line lay over "Even small waste can lead to downfall",
Seed and Time Limit; the panel followed the combat row as the settings list scrolled).
- One column outside the New Game window on its right, one width (the widest one-line need of both, 300..600 units), both
  panels children of the settings panel (SubUI_CampaignSetting: they show and go with it): "Custom difficulty" (the
  switches) with its top level with the settings list's top (`Viewport`), the same place whatever the scroll; right under
  it (16 units) "Mods of this world" (the kit's dark panel, the existing translated title): the mods a world made here
  plays with (`dsl_newworld_names`, dsl_reg.c: the running set for the chosen levels, Hell only on Hell), one name per
  line, long names wrap; more than 7 lines: the first names and "+N" (the Load list's rule), "+N" alone when even one name
  does not fit; the hover card then lists them all; Change (right, its label's width) = the Mods window. The old line in
  dsl_rows.c is gone (and its key "Mods for this world: %s", pruned from the 10 languages).
- Place, every 2 frames, from the screen (the Load list filter panel's rules): x = the window's right edge + 16 units; top =
  the list's top, at most under the title corner (`dsl_update_corner_rect`) when the column runs under it, at most the
  screen top; too low for its height: moved up (never over the corner), then scaled down; too narrow: scaled down. Measured
  (`test/newgame_side_test.py`): scale 1.0 at 960x540 / 960x600 / 800x600 UI 1.0, 0.97 (de) / 0.86 (ja) at UI 1.4 16:9 /
  16:10, 0.48 at 800x600 UI 1.4 (the window takes most of the width there; the column stays inside the screen).
- Without the switches (a name missing in a future game build) the mods panel still shows: the settings panel is then
  found with FindObjectOfType every 30 frames, as the old line did.
- Test requests (DSL_SOFT_TEST): `{"cmd":"newgame","op":"scroll","pos":0..1}` (ScrollRect.verticalNormalizedPosition),
  `{"op":"mods_lines","n":N}` (fewer lines allowed: the "+N" path; 0 = back to 7); state: `side_now`, `mods`, `list`,
  `frame`, `corner`, `side_scale`, `mods_fit` (TMP rendered size vs the box, Change inside the panel, the text).
- Test `test/newgame_side_test.py` (copy W): 3 window sizes x UI 1.0 / 1.4, en / de / ru / ja, every gameplay mod on, combat
  Hell, the list at the top / middle / bottom: the panel keeps its rect, the mods are off the window, both inside the
  screen and off the corner, the mods under the switches, text inside its box, "+N" with 2 lines. On the old code (with
  only the test requests added) a. and b. fail at every size (12 FAILs).

## Startup time: stock vs patched file vs loader vs BepInEx / MelonLoader (lane modguide, 2026-10-20)
Mac M4 Max, one hidden copy (BT), 3 rounds round-robin, process start -> title ready (MainFlow scene Title + `_bootReady`,
read by `test/boottime/boot_probe.c`; equals dsload's "boot done (title ready)" within 0.01 s). Script: `test/boottime/boot_compare.py`.
| Case | Runs (s) | Median |
|---|---|---|
| stock (Steam-gate instruction only) | 10.52 11.27 9.96 | 10.5 |
| patched GameAssembly file (Hell's 20 patches in the file), no loader | 11.64 12.16 11.30 | 11.6 (the +1 s = a cold read of the swapped file) |
| loader, no mods, boot speed-up off | 11.96 12.13 11.84 | 12.0 |
| loader, no mods | 2.04 2.49 2.86 | 2.5 |
| loader, default mods | 3.50 2.49 3.08 | 3.1 |
| + BepInEx mod, first start / next | 29.7 59.6 66.3 / 3.2 4.8 4.0 | 59.6 / 4.0 |
| + MelonLoader mod, first start / next | 49.6 55.8 60.7 / 4.6 4.2 6.0 | 55.8 / 4.6 |
Patching the file gives no speed: it starts like stock. The gain is the boot speed-up (no Unity splash wait, frames
uncapped, loading priority High until the title); the loader itself costs at most ~1.4 s. Windows (older VM logs):
default mods 7.0-10.3 s, BepInEx first start 286 s / next 16 s; stock and MelonLoader not measured there.
Details and the comparison with BepInEx / MelonLoader: `../docs/MODDING.md`.

## Bug report window (owner 2026-10-20, branch bugreport) - `src/dsl_bugrep.c`, `src/dsl_bugrep_fmt.c`
The owner wants "an in-game bug report: text + screenshot + logs", reaching him through the private receiver page and a
Discord ping (receiver side: lane bugrecv; its spec is crashrep/README.md "kind bug").
- The game's own Bug Report buttons are REPLACED in the modded game: `TitleMenuView.OnBugReportPressed` (title) and
  `SystemMenuView.OnReportBugPressed` (Esc menu in a world) are hooked by name in `dsl_reg_ready` (before the modules)
  and never run (stock = `Application.OpenURL` of the developers' form; the title one also opens the saves folder).
  The Esc menu already has the entry: no new button.
- Screenshot = the frame just before the window: title = the next frame; world = the Esc menu scaled to 0 for 3 frames
  (no OnDisable, the game stays paused), shot, scale back, the window opens over the Esc menu (Esc / X / Cancel close it,
  the Esc menu is still there). `CaptureScreenshotAsTexture` -> `GetPixels32` -> box scale to <= 1600 x 900 -> JPEG
  with stb_image_write (`src/third_party/stb`, public domain; this IL2CPP build has no `EncodeToJPG`), quality 85 -> 65
  -> 45 until <= 1 MB -> `<crash>/bugs/shot.jpg`, previewed in the window (`image_png`, LoadImage reads JPEG).
- Window (kit only, Mods window look): multi-line text (kit `dsl_ui_field_multiline`: TMP LineType MultiLineNewline,
  8000 chars, top-left, wrapped, no text fit), contact (optional, one line, 200), "Include a screenshot" (on; off and
  grey when no shot), "Include logs" (on), privacy line + "Privacy note" (opens `ds-crashrep.vercel.app/privacy`), Send /
  Cancel, a status line, "Send saved reports (n)" when some were not sent. No consent question: Send is the consent;
  nothing is sent without it.
- Send (thread): `<crash>/bugs/<time>-<n>/report.txt.gz` is written FIRST (+ screenshot.jpg), then POST
  `/api/report` with `X-DSCR-Kind: bug` (same key / install id as crash reports; a random id when crash reports are not
  in this start). 2xx: "Thanks, your report was sent (id <random part of the receiver's path>)" + sent.txt; 429:
  "Too many reports, try later" (saved); else the error + the folder (saved). 10 newest folders kept. `<crash>` =
  ROOT/crash (DSML_ROOT) else `<log dir>/crash`.
- Wire format (agreed with bugrecv, client side): gzip, `DSCRASH 1`, the crash header lines (install, loader,
  game_build, platform, os, cpu, sent, mods, + scene), `kind: bug`, `contact: <as typed, not scrubbed>`,
  `reason: player bug report`, `===== bug.txt (N of N bytes) =====` (scrubbed), `===== screenshot.jpg.b64 (N of N bytes,
  base64) =====` (76-char lines, NEVER scrubbed or cut), then dsload.log, dsload.prev.log, rig.log, player.log,
  starter.log (Mac `~/Library/Logs/DungeonSettlersModded.log`, Windows `<profile>\starter.log`), ErrorLog.txt (scrubbed
  tails, crash caps). Over 3.5 MB gzip: log tails cut to 1/2 .. 1/16, then the screenshot is dropped (text kept).
- Test switches (no player start sets them): `DSL_BUGREP_DRY=1` (write, no POST), `DSL_BUGREP_ADMIN=<token>`
  (X-DSCR-Admin: receiver rate limits off), `DSL_BUGREP_TEST=<dir>` (cmd.json driver).
- Tests: `test/crashrep/run.sh` runs `bugrep_test.c` (format: base64 survives the scrubber byte for byte, text scrubbed,
  too big -> screenshot dropped; fails when the base64 is scrubbed). Rig: `test/bugrep_test.py [out] [--send]
  [--title-only]` on copy R with test module `bugrep-probe` (fake mouse on the stock buttons; OpenURL and
  OpenSavesFolder counted, never run): title + world, fails on the old loader (the stock button calls OpenURL).

## Escape (owner 2026-10-25: "make sure Escape works to close our custom windows"; kit 0.1.28, lane dsesc) - `src/dsl_ui.c` "Escape"
THE RULE, for every window of every mod, now and later (owner: "make sure to put a rule so the escape button works like this
in all future windows"; also in the mod skill, "ESCAPE RULE"):
- One press acts on the TOP window of ours only, as that window's own button does, with the same cleanup:
  - a sub-page with a Back button (a mod's Settings page, the Gallery's Details): Back one level; the next press closes;
  - a confirm / notice box: Cancel (one button: OK); the crash-report consent box is the only exception (no answer);
  - a text field with the keyboard: the press only leaves the field (and the field lets go of the selection); in an edit
    row or box (DSL_ESC_EDIT) it also cancels the row; the next press closes the window;
  - otherwise: the window's own Close / X / Cancel.
- The game never gets that press: no pause menu, the stock window under ours stays. Only when none of ours shows does
  Escape go to the game.
How a module registers (dsl_sdk.h, beside esc_push): `dsl_esc_push(ui, win, close, ud, flags)` where the window is built or
shown, `dsl_esc_drop(ui, win)` where it hides (a destroyed window drops itself). A box inside a window: push the box when it
shows. A sub-page: push its body (close = its Back), or let the window's close run the Back while the sub-page is open
(Units Laboratory cm_win.c `cmw_set_back`: the window keeps its place on the stack). The kit's notice box: nothing to do.
A HUD panel with no Close (a meter, a log, a loading overlay): `dsl_esc_push(ui, panel, NULL, NULL, DSL_ESC_HUD)`. A module
that reads Escape itself (multiplayer's title pages) skips a press when the loader export `dsl_esc_taken()` says 1.
How it works: windows push themselves on a stack (weak GC handles); the kit reads the key in its frame tick
(Input.GetKeyDown) and calls the close of the top shown entry, once per press. The game's own reader is
KeyInputDispatcher.<GetInputOnKeyDown>d__18.MoveNext (List.AddRange in UpdateInputStream, an interface call: not inlined
on Windows either); the kit's hook there (mac 0xd43494, win 0xa67620, by name) skips KeyCode.Escape while one of ours shows
or the kit used this frame's press, so no EscapeActionRequested is made. Picked over InputEventHandler.OnEvent (multiplayer
owns it; it would not stop the other Escape-made events) and IsTextInputFocused / UpdateKeyStream (multiplayer owns them;
they block every hotkey).
The guard (hard to forget): in test copies (background-only or DSRIG_CTL=1) every root panel of the kit (parent NULL) that
shows 30 frames after it was made must be pushed (itself or a part of it), be made in the same frame as a pushed one (its
dim backdrop), or be pushed as DSL_ESC_HUD; else dsload.log gets `ESC-MISSING "<its first text>"` and the esc tests fail
(loader test/esc_test.py, Units Laboratory units/test/esc_test.py, multiplayer rig/esc_kit_test.py sweep the log). It does
not see a window built from a mod's own clones (multiplayer's mk_* windows): those follow the rule by review and their test.
Pick (logged): no default registration. The kit cannot know a window's own Close (the Unit Builder's Cancel asks first, the
home page goes Back, Bring Units runs its callback, a HUD panel has none), so a wrong default would be worse than the log.
Tests (real Escape key events on the game's view, hidden copies): loader esc_test 44/44 (title + world: demo panel, field,
notice, Mods window, name row, Settings page Back, Load list + a world's Mods window, Bug report; Esc menu / Load list under
ours stay), Units Laboratory esc_test 46/46, multiplayer esc_kit_test 37/37 + esc_mini_pair 5/5.

## New window? use dsl_window_std (the templates + the UI-RULE guard; owner 2026-10-25 "templated rules / pattern to keep applying everywhere"; kit 0.1.28, lane dskit) - `src/dsl_ui.c` "the templates"
Every owner rule for our windows lives in ONE template; new work starts from it, never from scratch:
- `dsl_window_std(ui, &o, &parts)` (DSLWinStd: size, kind, w, h, title, close, back, ud, flags, move_key, x, y, band_h,
  title_x, title_size; DSLWinParts: win, backdrop, close_x, title, body_y). DSL_WIN_MODAL: dim click-blocking backdrop,
  centred, header (title in the game's title font over the copper line, band 0x2D2A31, body 0x222025), the game's red X,
  Escape (o->back first: a sub-page open -> Back one level, return 1; then o->close), UI Scale (DSL_WIN_OWN_SCALE when
  the window scales itself). DSL_WIN_PANEL (in-game panel): no backdrop, at o->x, o->y, right-drag move with the place
  kept under o->move_key, Escape never takes it (HUD), UI Scale, a red X when o->close is set. o->close ends with
  `dsl_window_close(ui, win)` (window + backdrop + Escape entry); close NULL = the kit closes it. The red X runs the Close
  (never Back).
- `dsl_card_toggle(ui, card, check, click, ud)` (CARD RULE): a transparent full-card click layer under the card's content
  (its texts and images stop taking clicks; its own buttons, toggles and fields keep theirs) = a click on the kit toggle
  `check` (or click(ud, card)). Kit hover cards work by the pointer's place, so they still show. Call it after the content.
  The click layer is a clone of the game's title button (SubUI_TitleMenuButton : DASButton). DASButton.DoStateTransition
  sets the colour of every Image in its `_targets` to the state colour (hover 0.90 grey, pressed / selected white), whatever
  Selectable.m_Transition says; DASButton.Init fills `_targets` with GetComponentsInChildren<Image>. The template gives it an
  EMPTY Image[] (strong handle, read with `I.gchandle_get_target`: an array is no Unity object, `hget`'s alive() says
  "dead" for it). Up to kit 0.1.28 it used hget, so the targets stayed full: the cleared frame turned into a white block on
  hover and stayed white / grey after a click (owner 2026-10-25, Test Fights > World units, left of each card).
- `dsl_rules_own(ui, win, DSL_RULE_SCALE | DSL_RULE_MOVE | DSL_RULE_X)`: the window applies that rule by its own code (Units
  Laboratory's own UI Scale until it moves onto the template). DSL_RULE_X only for a popup that is not a window.
- The guard: in test copies, each root panel of ours with an Escape registration, 30 frames after it showed, logs
  `UI-RULE <rule> "<its first text>": <what to use>` for: red-x (a window without the red X), close-text-x (a text "X" as a
  window's close, logged when the button is made), ui-scale (no scale_follow and
  no rules_own), move (an in-game panel that is not full screen and not movable), card (a bare check box, no label, in a
  card panel without card_toggle; a labelled toggle is a full-row click already), font (a text whose font is not the game's:
  LanguageSetting fonts, the title font, the kit's text template). Loading overlays (full-screen HUD) are skipped.
  card-look (every 5 frames, each card of dsl_card_toggle, once per card): a graphic under its click layer shows (alpha >
  0: the white / grey block), or the card or its click layer has another scale than when it was made (a zoom on hover or
  click). Probe: `dsl_ui_test_tree(w, out, cap)` (test export: the object tree under a widget with components, colours,
  DASButton targets; uikit-demo api op "tree").
  loader esc_test and kitlook_test fail on any UI-RULE line; other repos' esc tests should sweep it too (as ESC-MISSING).
- Trap (dsuxcm, 2026-10-25): `dsl_ui_flat` / img_set turn a panel's clicks OFF ("never a click target"). The template
  turns them back on for its backdrop (d529f52 missed it: a click beside a modal reached the title page). A flat panel
  that must block clicks needs its raycast on again. kitlook_test: "a click beside the window does nothing" (template and
  Mods window).
- The loader's own windows are on it: the Mods window (title left at 104, band 88, its Mud Slogel on top) and the bug
  report (title left at 32, band 80). Units Laboratory and multiplayer move in their own lanes.
Test: kitlook_test template_cases (template window: red X, Escape Back then close, X closes without Back, card click on its
text ticks the box, again unticks, the box itself works, hover card shows, UI Scale 1.4x; template panel: red X, Escape
passes it, right-drag + kept place; the probe "Bad Window" / "Bad Panel" (uikit-demo op badwin) logs red-x, ui-scale,
card, font, move): 49/0 with en/de/ru; main 83636d0: 17 FAIL.

## Red X, UI Scale, right-drag move (owner 2026-10-25, UX review L1 L2 L4 + MOVE RULE; kit 0.1.28, lane dskit) - `src/dsl_ui.c` "the game's look"
Three DSLUi calls appended after esc_drop (dsl_sdk.h; wrappers `dsl_close_x`, `dsl_ui_scale`, `dsl_scale_follow`, `dsl_movable`
give NULL / 1 / -1 with an older kit):
- `close_x(parent, x, y, size, win)`: the game's red X. A copy of the Load Campaign window's own close button (popup prefab 5,
  `SaveLoadView._closeButton`: 32 x 32, frame sprite topLineButton_Frame1 + child Img_cross) with its Button off, inside a kit
  title button whose frame is off: the copy draws, its images take the click, the kit button gets it (crafted Action) and
  its DASButton transition drives the copy's images with the close button's own colours (hover / press as the game's).
  A click runs the close that `win` registered with esc_push: the same action as Escape, cleanup included (one place to
  get it right). NULL when the game's button is not found: the caller keeps its text "X".
  Used on: the Mods window (title and a world's), the bug report. Units Laboratory and multiplayer take it in their repos.
- `ui_scale()` = UIScaleManager.Instance.Scale (Settings > UI Scale, 0.75 .. 1.4), 1 when unknown.
- `scale_follow(win)`: OPT-IN per window (Units Laboratory and Bring Units apply UI Scale themselves; a global scale of the
  kit layer would scale them twice). localScale = UI Scale, smaller when the window would not fit in its parent; applied
  at once, on a UI Scale change (polled every frame, two calls) and every 30 frames (game window resized). Used on: the
  Mods window, the bug report, the title corner (one group, dsl_ui_group, scaled from the top-right corner). The Load
  list's filter panel and the New Game panels sit inside the game's own windows and already follow it.
- `movable(panel, key)`: OPT-IN. A right press on the panel (the newest movable one under the pointer) and a move of 6 px
  starts the drag (a right-click alone stays a click); the panel follows the pointer (rt_move_screen: any canvas), is kept
  on the screen (all of it; its top-left when bigger), and on release its anchoredPosition is kept under key in
  `<DSML_DATA>/Mods/ui_places.tsv` (key, x, y). The next movable() with that key puts it back (then on the screen). All
  movable panels are put back on the screen every 30 frames (a smaller game window).
- L2: the title corner (Auto-update switch, version, notice line, buttons) hides while a window of the game shows (any active
  `Refactor.UI.PopUpUI_Base`: Options, Load Campaign, New Game, Credits, a notice), checked every 5 frames; it crossed the
  Options window's red X at UI Scale 1.4.
Test: `test/kitlook_test.py` (hidden copy KIT, uikit-demo driver: rdrag / rclick fake right mouse, api follow / movable /
uiscale): 19/19 on this kit; main 5e213f1: 13 FAIL (no red X, nothing follows UI Scale, the corner over Options, no move).
The close rule's guard (owner rule "templates + guards", 2026-10-25): in test copies a kit button labelled "X" / "x" / "×"
put straight on a root panel of ours (a window's close, not a list's delete "x") logs `UI-RULE close-text-x "<window text>"`;
kitlook_test fails on it (en, de, ru runs). Other repos' tests can sweep their dsload.log for the same line.
UX L3 (2026-10-25): a world's Mods window leaves out every mod of scope client (Multi-unit view, the test uikit-demo), as it
did for client fixes: a world's set holds gameplay mods only (dsl_reg.c key_of), so their switch said "Saved" and was
lost. kitlook_test world_l3: every switch the window shows is kept by "Save for this world" (main 185b860: 2 FAIL).
UX L5: a mod's local settings are tagged "This computer" ("Settings for this computer change at once."), not "Display".
UX L6: the reason line names the needed mod as the list does (dsl_reg.c dsl_mod_name_of, current language) and a mod that is
turned off adds "Turn it on." (key "%s. Turn it on.").
UX L7: ru "Privacy" = "Конфиденциальность" (the game's word, Политика конфиденциальности), as the bug report's; that button
220 wide; the group-name row's Save / Cancel 100 wide (field 216 shorter).

## New in-game panel? dsl_movable + dsl_panel_size (SIZE RULE: owner 2026-10-25 "allow to both make the chat and the DPS check window smaller or bigger with a plus or minus"; kit 0.1.29, lane dspanelzoom) - `src/dsl_ui.c` "SIZE RULE"
One template, next to `movable`: `dsl_panel_size(ui, panel, key, x, y, flags)` (DSLUi `panel_size` + `panel_size_get`, appended
after rules_own; wrappers give NULL / 1 with an older kit = no buttons, size 100 %).
- Two kit buttons "-" (U+2212 when the game's body font has it, else U+2013, else "-") and "+", 22 x 22 units, 2 apart, in a
  holder (a plain RectTransform) anchored to the panel's top-right corner, x / y units in from it: they stay in the corner
  when the panel's width changes. Labels 20, the body font (txt_body; the UI-RULE font check covers them). Each click =
  the size 10 % down / up, 60 % .. 150 % (tenths 6 .. 15), the button greyed at its end; the click leaves the EventSystem
  selection (esc_deselect), so Space / Enter stay the game's (the chat's read state pauses with Space).
- Kept as the row `<key>@size<TAB><size><TAB>0` of `<DSML_DATA>/Mods/ui_places.tsv`, beside the place rows (an older kit
  never asks for such a key). Keys up to 58 bytes. Put back by the next panel_size call with that key (next game start,
  a rebuilt panel).
- Who draws it: a panel that follows UI Scale through the kit (scale_follow, window_std) is drawn at UI Scale x size by
  sf_apply (smaller when it would not fit its parent); flags `DSL_SIZE_OWN` = the panel scales itself and multiplies its
  scale by `panel_size_get(panel)` (read every frame: it changes on a click); any other panel gets localScale = size.
  For 10 frames after a change (2 frames' wait for an own scale) a movable panel is put back on the screen (mv_clamp).
- ANCHOR (kit 0.1.30, lane nvanchor; owner 2026-11-01: "the - + should stay in the same place so i can click multiple
  time"): sz_click notes the clicked button's screen centre; at the click (a size the kit draws) and in each of the 8
  settle checks (an own scale lands later) sz_anchor moves the panel so that centre is back on the same point, THEN
  mv_clamp (the screen wins at an edge), and the last check keeps the new place (mv_keep -> ui_places.tsv). A panel that
  places itself (registered `dsl_movable_own`: the chat) is never moved by the kit: it reads `dsl_panel_size_shift(ui,
  panel, &dx, &dy)` each frame (DSLUi `panel_size_shift`, screen px, y up; handed again for a rest >= 1 px, at most 3
  times a click), adds it to its own place, clamps and saves (mpmenu.c, mp_esc.c mpesc_size_shift). Log: "ui: size: <key>:
  button x, y px from the click" after each click. Guard: panelsize_test.py anchor_cases ("+" x3 and "-" x3 at ONE point
  with the fake mouse held there, uikit-demo api click_xy; < 2 px; place kept after close/open): kit without it 2 FAIL
  (the button moved 14 px). Chat: ds_multiplayer ext/nvanchor/chat_anchor_test.py.
- FOLD RULE (kit 0.1.30, lane nvanchor; owner 2026-11-01: "the size of the dps check window changes depending on collapsed
  expanded toggles... It shouldn't"): folding / opening a section (or any change of a window's own size) never changes
  its scale or width, only its height. sf_apply (windows that follow UI Scale) fits to the parent with the window's size
  from the last REFIT (first apply, UI Scale change, "-" / "+" click, parent resized); the 30-frame pass keeps that scale.
  A window opened taller than the screen stays at its scale (mv_clamp keeps its top on the screen). Own-scale panels
  (DSL_SIZE_OWN: the DPS meter's auto-fit) follow the rule in their own code (Units Laboratory, lane nvulmeter).
  Guard: panelsize_test.py fold_cases (start 2, UI Scale 1.4: uikit-demo api secfit, 300 high folded / 900 open; width
  < 1 % both ways).
- SIZE KEYS (kit 0.1.30, lane nvanchor; owner 2026-11-01 "configurable keys" for the "-" / "+" resize; kit 0.1.31, lane
  nvkit2, owner 2026-11-02 "No, just do press any key to capture."): a "Smaller" key and a "Bigger" key (Unity KeyCode +
  Ctrl 1 | Shift 2 | Alt 4; default Ctrl + "-" 45 / Ctrl + "=" 61) size the panel_size panel drawn on top under the
  mouse, through the same sz_step as a click (step, limits, kept size, ANCHOR on the matching button). The held modifiers
  must match exactly. Not while a text field has the keyboard (esc_focused) or while a key is being captured.
  Kept as the rows "kit@size_key_minus" / "kit@size_key_plus" of ui_places.tsv (x = KeyCode, 0 = off; y = mods); a kit
  0.1.30 row "kit@size_keys" (0 Ctrl + - / =, 1 Ctrl + keypad 269 / 270, 2 off) is read when they are missing.
  CAPTURE (dsl_ui_size_key_capture, dsl_menu.h): the Mods window's Global settings rows "Smaller" / "Bigger" (dsl_win.c
  "size-key-minus" / "size-key-plus" + "...-clear"): a click = "Press a key...", szk_capture_frame (kit tick, BEFORE
  esc_tick) takes the next KeyCode 8..296 (not Escape, modifiers, locks, mouse) with the Ctrl / Shift / Alt held;
  Escape cancels and is marked used (the Mods window stays open, the game never sees it); a mouse press cancels;
  Command held = ignored. One key, one action: the other row lets go of the same key. "Clear" = off. The window only
  shows the kit's state (dsl_ui_size_key_serial, relabel in mods_update).
  TOP UNDER THE MOUSE (review 2026-11-02, finding 3): the keys act only when nothing covers the panel there:
  ui_cover_at = the EventSystem's own RaycastAll at the mouse (fresh PointerEventData + List<RaycastResult>, element 0's
  m_GameObject) = what a left click there reaches; not inside the panel and not drawn below it (ord_cmp, the TOP RULE's
  order: a see-through part of the panel over the game) = covered (the Mods window, a game popup, a plain kit window).
  No raycast in a build: the old rule (the top panel_size panel under the mouse). The right-drag (mv_pick) uses it too
  (kit 0.1.32, lane nvdrag; TOP RULE below).
  Free keys checked 2026-11-01: the game's KeySettingData binds no Minus 45 / Equals 61 / Keypad 269 / 270; Ctrl alone is
  its EntityHover hold (stays).
  KEPT FROM THE GAME (kit 0.1.32, lane nvdrag; lead 2026-11-02: "A captured size key that the game also uses does both
  actions over a panel"): when a size key sizes a panel, the game does not get that press. ONE decision per game frame
  (szk_decide, keyed on Time.frameCount) is asked by the kit tick (sz_keys_frame sizes the panel) and by the game's two key
  readers (the Escape rule's hook on KeyInputDispatcher.<GetInputOnKeyDown>d__N.MoveNext and a second one on
  <GetInputOnKeyPressed>d__N.MoveNext, the held keys: camera W A S D); szk_keeps(key) skips the key there. So the frame
  order of the game's input and the kit tick does not matter (as for Escape). A press that sized a panel stays the kit's
  until the key is let go (szk_eat: a held camera key never starts the camera mid-press, also after the mouse left the
  panel). Off every panel (or covered, or a text field has the keyboard) the game gets the key as before. Why there: the
  game's bindings (KeySettingData.Bindings: KeyCode + IsKeyDown + ModifierKey) are all read by those two iterators
  (dump 25846389: KeyInputDispatcher.UpdateKeyStream = AddRange over both + CheckModifierAvailable); multiplayer's
  IsTextInputFocused hook stops ALL keys (wrong tool for one key). NOT kept (read outside the dispatcher): Space in the
  story intro (NarrativeIntroView), Shift held for unit shortcuts (PlayerUnitShortCutView), Escape in the research panel
  (never a size key), the Mac F1 / F2 native monitor (MacFunctionKeyInputSource). The row's hover text still says to pick
  a key the game does not use (off a panel the game gets it). No frame clock (Time.frameCount missing): the game gets it.
  Guard: panelsize_test.py world_cases (Bigger = Space, Smaller = W).
  Guard: panelsize_test.py key_cases (real AppKit events: uikit-demo "key" ctrl 1 = flagsChanged Control + key, code 40 =
  K; ctrl 0 code -1 = Control up): default keys one step each way, button < 2 px; mouse off every panel: nothing; a
  focused text field: nothing; capture Ctrl + K resizes, old key nothing; Escape keeps the key and the window; Clear =
  off; the Mods window / a kit window ("kp") over the panel: nothing ("is covered by" in dsload.log); start 2: an old
  "kit@size_keys" 1 shows "Ctrl + Keypad -" / "Ctrl + Keypad +".
- LAYOUT (kit 0.1.30, lane nvanchor; owner 2026-11-01 "add a global settings + save current options + reset all"; kit
  0.1.31, lane nvkit2, PLAN_v013 item 27, owner's pick "Sizes only"): the Mods window's "Global settings" block (right
  column, title page only): the two size key rows + "Save current layout" + "Reset all" (confirm notice). Save = every
  "<key>@size" row of ui_places.tsv copied to ui_layout_saved.tsv next to it: no place, no "@fold", no "kit@" row.
  Reset with a saved file = the size rows replaced by the saved ones (a panel not in it: 100 %), every open panel's size
  set at once; every place stays where the player put it (place rows of a kit 0.1.30 saved file are not used). Reset
  with none saved (unchanged): every place and size row removed, every open panel back to 100 % and the place the mod
  gave it before a kept one (mvs[].dfx/dfy, read in mv_reg), then mv_clamp. movable_own panels (the chat) keep their
  place, their size is reset.
  Guard: panelsize_test.py layout_cases (start 1: the saved file holds only @size rows; move + resize + reset = the
  saved size, the open and the closed panel stay where they were moved; start 2 after a restart: the saved file is
  used; file moved away: reset = mod place + 100 %).
- SHARED STUB RULE (kit 0.1.30, lane nvanchor; lead 2026-11-02 after nvrel found Units Laboratory's hook on
  DefaultMode.ActivateMode = Windows rva 0x50d900 "ret 0", the code of 8696 methods): on Windows a mod's hook_method
  refuses a target whose code is a <= 4-byte "ret" stub (src/dsl_stub.h dsl_x64_ret_stub; refused in dsl_main.c
  h_hook_method, log "[mod] hook Class.Method refused: on Windows its code is a N-byte stub ..."). Hook a method that
  calls it instead. tools/hooks/hooklist.py check fails on any listed hook whose code start is shared with other methods
  (hooks.json shared_with / methods) unless tools/hooks/shared_ok.tsv names its key with why it is safe; the 13 shared
  hooks of 2026-11-02 (loader 1, multiplayer 11, multi-bar 1) are listed there, to be confirmed by their owners.
  Guards: test/stub_test.c (run_tests T0s, real dll bytes); hooklist check (fails on custom-modes b74bcdf: ActivateMode).
- window_std: `DSL_WIN_SIZE` (DSLWinStd.flags, DSL_WIN_PANEL) puts them left of the red X, key = move_key; the title then
  keeps 120 units free on each side (76 without a red X).
- Users: multiplayer chat (`multiplayer.chat`, DSL_SIZE_OWN: the chat's root at its bottom-left corner is drawn at the size,
  the box keeps its own units, so its layout and drags stay; mpmenu.c, bridge mp_esc.c mpesc_size); Units Laboratory's DPS
  meter (`custom-modes.dps_meter`, DSL_SIZE_OWN: tf_meter.c place_now, UI Scale x size, kept on the screen) and its own DPS
  log panel when there is no chat (`custom-modes.dps_log`, scale_follow). Could take it later (owner's word first): the
  Players panel, Teams window, PvP match / bring / result windows (multiplayer), the Test Fights restart panel
  (`custom-modes.tf_restart`), the Multi-unit view cards.
- No UI-RULE line for a panel without "-" / "+" (lead 2026-10-26: the owner named the chat and the DPS Check window only).
Test: `test/panelsize_test.py` (hidden copy KIT, uikit-demo api stdpanel a:1 = the template panel with DSL_WIN_SIZE, targets
stdp_size.minus / .plus): start 1 at 960x540 UI 1.0: buttons in the game's font, "+" 110 %, "-" "-" 90 %, stops at 60 %,
each size kept; start 2 at 800x600 UI 1.4: back at the kept 130 %, "+" "+" 150 % and the whole panel on the screen (its
first place runs past the window), no UI-RULE line: 14/0; main 7f901f5: 2 FAIL (no buttons, nothing kept).
Units Laboratory's dps_test checks the meter and the chat in a DPS Check world (size_checks).

### Kit 0.1.30 (lane nvkit, 2026-11-01): HOVER rule, TOP rule, dsl_section (PLAN_v013 items 2, 4, 6)
- HOVER RULE (owner: if you do not want to change anything, having them on screen is redundant): the "-" / "+" of every
  panel_size panel show ONLY while the mouse is over the panel or the buttons (8 units more), and stay 18 frames (~0.3 s)
  after it leaves: crossing the edge onto the buttons never flickers; while its right-drag runs they stay. sz_frame sets the
  holder active every frame while the panel shows: a module never set_active's the holder. No mouse reading = shown.
  Tests that click "-" / "+" hover the panel first (Units Laboratory dps_test size_checks: hover the meter / chat first).
- TOP RULE (owner: "all of the windows that are under the right click irrespective of whether it's on top or below they all
  move at the same time"): a right press goes to the ONE panel drawn on top under the mouse: the sorting order of its
  canvas (nearest root or override-sorting canvas), then the hierarchy order under it (a later sibling or a child is
  above); same order on different canvases = the newest registered (as before). It was "the newest registered", which is
  wrong once a window is raised. A panel with its OWN drag code joins the choice with `dsl_movable_own(ui, panel, key)`
  (the kit never moves or keeps it) and arms its drag only while `dsl_drag_owner(ui) == panel` (callable any time in the
  frame; the pick is keyed on Time.frameCount, so a caller before the kit's frame tick sees the same pick).
  COVERED (kit 0.1.32, lane nvdrag; lead 2026-11-02: "Right-drag still moves a mod panel that the Mods window or a game
  popup covers"): the top registered panel takes the press only when ui_cover_at (SIZE KEYS: the EventSystem raycast + this
  order) finds nothing over it at the mouse; covered = no panel moves and dsl_drag_owner says none (log "ui: move: right
  press on <key>: covered there by <name>"). One raycast per right press, not per frame. Guard: panelsize_test.py key_cases
  (the Mods window over the panel: a right-drag moves nothing) + world_cases (a right-drag in a world still moves it). NOT done yet:
  the multiplayer chat (mpmenu.c) and Players panel (ui_game.c plist_mouse) have their own right-drag code and still move
  under a kit window until they call these two.
- SECTION RULE (owner, Units Laboratory test window: "otherwise they just take a lot of space for no reason"): new
  `dsl_section(ui, parent, x, y, w, title, key, flags, cb, ud)` = a header DSL_SECTION_H (32) units high: the kit's chevron
  (right = folded, down = open) and the title in the game's title font, gold 0xD9BE8F; a click ANYWHERE on it (the card
  template's full-area click) folds / unfolds, keeps `<key>@fold<TAB>1|0<TAB>0` in ui_places.tsv (key
  "<mod id>.<window>.<section>", <= 58 bytes) and calls cb(ud, header, open) LAST (it may destroy and paint again).
  `dsl_section_open(ui, key, dflt)` = draw the body or not; DSL_SEC_FOLDED = folded until first opened. Every collapsible
  section of a window uses it; never a hand-made fold arrow (Units Laboratory's team-row fold_arrow is a row, not a section).
Test: `test/panelsize_test.py` (own copy: DSL_TEST_COPY=<yours>): hover hidden / shown / no flicker onto "+" / hidden after
leaving, clicks after a hover; uikit-demo `ov` (A registered last but drawn below B: a right-drag on the overlap moves only
B; with an own-drag C on top nothing moves and drag_owner = C); `secpanel` (fold, close + open, game restart: still folded).

## Game-view lookups: dsl_view_find, never a FindObjectOfType poll (the template + the SCAN-RULE guard; owner rule 2026-10-25 "TEMPLATES + GUARDS"; FPS audit 2026-10-26, lane fpsscan) - `src/dsl_view.c`
RULE: a game object of a class (a view, a MonoBehaviour) is got ONLY through the lookup helper: loader code
`dsl_view_get(klass, flags)` (arrays: `dsl_view_all`, loaded assets: `dsl_view_assets`, "a game window shows":
`dsl_view_popup_shown`), modules `dsl_view_find(ui, klass, flags)` (DSLUi.view_find, kit 0.1.29; NULL on an older kit).
Never call Object.FindObjectOfType / FindObjectsOfType / FindAnyObjectByType / Resources.FindObjectsOfTypeAll from a
frame, a tick or a timer. WHY: each walks every object of the scene (2-10 ms on a Mac, more on Windows and in a big
world). The 2026-10-26 audit (ds_multiplayer ext/fpsaudit core.md rows 2, 5, 6, 7, 13) found the loader's FPS loss in
such polls: the Load list's SaveLoadView every 30 frames in every world, the title corner's window check every 5 frames
(8.6 % of the idle title's main thread), the notice box, the language picker, the title menu during loading.
The helper, in this order: (1) the object found before while it lives (weak GC handle + op_Implicit, traps T1); (2) the
game's records: the View of every presenter (MainFlow._viewPresenters: title menu, notice box, tooltip, Load window,
language picker ...), the popup container (Active / InactiveUIs, its UIFactory) and the static view container; a game
window (PopUpUI_Base) is never searched in the scene while these can be read (only a DSL_VIEW_NOW call searches);
(3) a real search: at most one a frame for all callers, never while loading (MainFlow scene not 1 / 2), a TITLE class
only at the title, a WORLD class only in a world, a miss kept for the scene (next search after 2, 4 ... 60 s; a new
EventSystem or scene clears it). DSL_VIEW_NOW = an event or a player action says it exists now: no frame limit, no wait.
The object may be hidden: check it. Do not keep the pointer past the frame: ask again (a handle read).
Callers moved onto it: title_view, lang_open, notice_view, tooltip_view + the tooltip card (the last one while it has our
id, else one search on a hover), ui_prefab's UIFactory, field_source, the splash logos, the assets scan (also at most 3 a
scene), the title corner (`dsl_ui_game_window_shown` = the popup container, every frame), the Load list (dsl_rows: the
SaveLoadPresenter's view in OpenLoad / Refresh; the 30-frame poll is gone: the records every 6 frames, no search), the
new-game fallback (dsl_newgame side_set), the test-only Load list and saves probes, the BepInEx / MelonLoader
first-start tip on the loading screen (dsl_reg loading_tip: the fade view dsl_soft holds from its Awake, `dsl_soft_fade()`;
l1_bie_test checks that the tip is set and that the loader makes no search there). The crash report asks for the notice
box only when it is about to ask its question. The title column's layout rebuild (brand_frame) runs when what it depends
on changed, else every 2 s (was every 10 frames).
GUARD (test copies only, the same gate as UI-RULE: background-only app or DSRIG_CTL=1, never a player's start, traps T7):
the 14 non-generic UnityEngine.Object.Find*Object* / Resources.FindObjectsOfTypeAll methods are hooked and count each call
by its caller's image (return address: "loader", "game" = GameAssembly / UnityPlayer, else the module's file name). In the
steady states title (idle), list (the Load list open), world, after the state's first 5 s, more than 6 calls of one module
within 60 s logs `SCAN-RULE <module> <n>/min <state> (... last <method> <class>)` once per state; `scan: <state> <secs> s:
<module> <n>, ...` every 30 s, at each state's end and when a soft restart's old process (A) quits. Start line
`scan guard: on (test copy, <why>): 14 of 14 ...`.
Known limits: a search tail-called straight from a hook body, or made by the game inside one of these (FindObjectOfType
calls FindObjectsOfType), counts as the game's.
Test: `test/scan_rate_test.py <out> [--mods none|default]` (one hidden copy, default FSC; title idle 60 s, Load list 30 s,
world idle 60 s with the wiki's base save, world with a key a second 30 s): FAILS on any SCAN-RULE line or without the
guard. Results (hidden copy FSC, 60 fps): main behaviour (69dfbde, guard only) FAIL, 3 lines (title PopUpUI_Base 1019 loader
searches in 63.6 s, list StartLanguageSelectView 454 in 32.5 s, world SaveLoadView; 15651 searches in the 3.6 s boot);
with the helper (e9b8842) PASS: loader 0 searches at the title, in the list and in 150 s of world, 1 at boot. With the
default mods it still fails on custom-modes (FindAnyObjectByType(TitleMenuView) ~240/min) and multiplayer
(FindObjectOfType(QuickSlotUI / SystemMenuView) 30-56/min): their repos' lanes. Details: ds_multiplayer ext/fpsaudit/fpsscan.md.

## CHANGELOG.md + the "What's new" window (owner 2026-10-25, "All three"; kit 0.1.28, lane dschangelog) - `src/dsl_whatsnew.c`, `tools/changelog/changelog.py`
Rule: every release (the kit `v<ver>`, each mod `<id>-v<ver>`, in all three repos) has an entry in its repo's
`CHANGELOG.md`, and its GitHub notes are built from that entry. A merge that players notice adds its bullets under
`### Unreleased (<next version>)` in plain player English (describe what the player sees; no code names, compiler/internal
terms, raw Steam build numbers, raw internal mod IDs, lane names, or commit hashes; technical notes meant for mod authors
start with `- For mod makers:`). Format and commands: the docstring of `tools/changelog/changelog.py` (same file for all
three repos; `lint`, `check`, and `roadmap` enforce both format and plain player wording from 2026-12-01 onward).
- Template: `changelog.py fill --tag <tag> --head <notes head>`: the head's line `<!-- CHANGELOG -->` becomes the entry.
- Guards: `tools/release_sign/sign_release.sh` refuses to sign a release without a final entry (`### <ver> (<date>)`;
  ds_multiplayer / ds_custommodes: read from their public main) and a kit whose loaders lack it; the gate's
  `changelog.py check --tag v<ver> --binary <dmg> --binary <Windows.zip> --binary <Setup.exe>` (gate0127 `g027_changelog`);
  `--notes <file>` checks the notes hold the entry.
- In the game: the loader holds the kit entry of its own release (`build.sh` / `build_win.sh` run `changelog.py cheader`
  -> `build/gen/dsl_whatsnew_data.h`, git-ignored). Not a file next to it: the Windows auto-update copies no text files
  (`dsl_update_win.c`: baselib.dll, the starter, RELEASE, mods). So the kit is built AFTER its entry is final; renaming
  the heading (Unreleased -> dated) does not change the loader (only the text is in it).
- Window: `dsl_whatsnew.c` on `dsl_window_std` (dim backdrop, title "What's new" in 10 languages, the game's red X,
  Escape, UI Scale), "Dungeon Settlers Modded v<ver>" (not translated), the entry in English in a scroll list, OK. It
  shows ONCE: at the idle title (menu column shown, nothing loading, no soft restart, no window of the game or of ours,
  no notice box) for 30 frames in a row; `<data>/Mods/whatsnew.txt` = the last kit version shown, written when it
  shows. A missing file shows it too (an update from 0.1.27 has no file; pick logged in PLAN_v013.md). A loader whose
  release has no entry shows nothing. Never in a test copy (background-only or DSRIG_CTL=1); `DSL_WHATSNEW_TEST=1` = shown.
- Test: `test/whatsnew_test.py` (own hidden copy WNW, three starts): shows after a version change with the entry's bytes,
  on the Escape stack, one Escape closes it, title menu stays; same version again = no window; a test copy without
  DSL_WHATSNEW_TEST = no window; no UI-RULE / ESC-MISSING line. 19/0 (0.1.26 entry, and the long 0.1.28 entry); the
  main loader fails it (no window).

## ROADMAP.md: a to-do anybody can read (owner 2026-10-16: "a clear to-do on all GitHub projects ... so that anybody can know what's next"; PLAN_v013 item 12) - `tools/changelog/changelog.py roadmap`
Rule: each of the three repos has a ROADMAP.md for players: Now / Next / Later / Done / Needs help / Known issues, plain
English, no lane names, hashes, internal paths or the owner's name. Each Now / Next bullet ends with `<!-- id: <name> -->`;
the CHANGELOG bullet that ships it ends with `<!-- roadmap: <name> -->` (both invisible on GitHub; `display()` strips
them from the in-game What's new text). Each release moves what it shipped to Done and sets the "Updated: YYYY-MM-DD" line.
- Template: the three ROADMAP.md of 2026-11-01 (same sections, same "three repos" header).
- Guard: `changelog.py roadmap --file CHANGELOG.md --roadmap ROADMAP.md` fails on a shipped id still under Now / Next, a
  Now / Next bullet without an id, an "Updated:" date older than the newest dated CHANGELOG entry, or developer jargon in
  Now / Next / recent Done bullets. `sign_release.sh` runs both `changelog.py check` and `changelog.py roadmap` for every
  release (ds_multiplayer / ds_custommodes: their public main) and refuses to sign; gate0127 `g027_roadmap` runs it for
  the three repos. Test: `tools/changelog/roadmap_test.py` (MP_REPO / CM_REPO = the other two trees, to also check their
  real changelogs and roadmaps).

## The loader never changes the player's VSync or frame cap (FPS audit 2026-10-26 rows 1, 10; kit 0.1.29, lane fpsvsync) - `src/dsl_soft.c` force_fps / fast_end
Rule (lead brief 2026-10-26): "Fix the mod loader so it never changes the player's VSync / frame cap." Every frame cap or
vsync the loader forces (A's boot speed-up, a soft-restart B, a prewarm B) goes through `force_fps` and comes back through
`fast_end`: new code that needs another frame cap uses those two, never its own `set_targetFrameRate` / `set_vSyncCount`.
- What the game sets itself (build 25846389, Mac and Windows binaries): `MainFlow.Awake` sets `Application.targetFrameRate
  = 60`; the `GraphicSetting` ctor (MainFlow.Start), `SetGraphicSetting` and `SetVSync` set `QualitySettings.vSyncCount =
  GraphicSettingData.VSyncEnabled` (Settings > VSync). The speed-up's first read comes before the ctor: vsync 1 (Unity's
  default) with the player's setting OFF.
- The bug (row 1): the speed-up forces vsync 0, so a 0 written by the game looks like its own; it restored the first value
  read, 1. Every player with VSync OFF had VSync ON all session, up to v0.1.28 (Mac and Windows logs: "frame cap 60
  vsync 1 restored").
- Now: vsync at the restore = the player's setting read by name (`MainFlow._userSetting` -> `UserSettingContainer.GraphicSetting`
  -> `GraphicSettingData` -> `VSyncEnabled`); setting not made yet (a restore before MainFlow.Start) = the value before the
  speed-up (the game's ctor sets its own later). Those names not found (another build) = vsync is never touched (the
  speed-up then only lifts the frame cap). Frame cap: the value the game wrote last (any value but ours), as before.
- Row 10: A's speed-up also ends when the game leaves the title (scene >= 2: a save opened before an idle title was seen)
  and DSL_FB_MAX s after the process start (default 120); MainFlow.Awake not hooked = no speed-up at all. Log line
  "A: boot done (<why>, scene <n>): frame cap, vsync and loading priority restored" + "A: frame cap 60 vsync 0 restored
  (vsync: the player's VSync setting)".
- Row 8 (Mac: a prewarm B boots uncapped beside the player's title for ~3 s): NOT changed (owner 2026-10-26: "i personally
  didn't have any issue on the title"). A 10 fps prewarm boot was tried (merge d5c8710) and undone: it made a prewarm
  ready after ~28 s instead of ~3 s, and an Apply 3 s after the prewarm started showed the new game 2.5 s after the click
  instead of ~1 s. The ~90 ms LaunchServices wait at spawn stays too (the handover checks B's pid).
- Guard: `test/vsync_test.py` (copy Y, batchmode, no multiplayer: its rig mode sets fps + vsync itself; probe
  `test/vsync_probe.c`): base run (speed-up off) = the game's own values; VSync OFF and ON with the speed-up on: vSyncCount
  = the setting and the game's frame cap, at the title and in a world.

## Name check: a mod's game names are checked at START (kit 0.1.32, tModLoader idea 9, lane nvnames) - `src/dsl_main.c` h_need, `sdk/dsl_sdk.h` dsl_need_*
RULE: a module looks up EVERY game name it needs (class, method, method code, field) in `dsl_plugin_init`, through
`dsl_need_class / dsl_need_method / dsl_need_code / dsl_need_field` (DSLHost.need, appended after API 7). A name the
game version does not have is logged `NAME-MISS <id> <name>` (every miss), and when `dsl_plugin_init` returns the
module is OFF for this start: dsload.log says `<id>: not for this game version: <name> missing`, its hooks and patches
are removed (the `fail()` path, so a rule that turns off the mods needing a failed mod covers it too), and the Mods
window says "not loaded: not made for this game version or this computer". A name the module can do WITHOUT (an
optional feature, a probe) keeps using find_class / find_method / field_offset: those never turn a module off.
A `dsl_need_*` miss AFTER dsl_plugin_init (a lookup at use time) does not turn the module off; it logs
`NAME-RULE <id> late <name>`: move that lookup into dsl_plugin_init. In dsl_module_early names do not work yet
(`NAME-RULE <id> early`). An older loader (no `need`): the wrappers do the plain lookups (NULL / -1, no check).
WHY: tModLoader forces the compile of every mod method at load, so a mod that uses a member the game lost fails at
load, named, "likely outdated" (tModLoader Core/AssemblyManager.cs JITAssembliesAsync, ModLoader.cs load error). Our
lookups made at use time failed in the middle of a world instead (study ~/ds_multiplayer/research/tmodloader_study.md
row 9). GUARD: test/run_tests.sh T1n (a fake missing class, method and field: the mod must be off at start with the
name and its hook removed; a mod whose names all exist must run). Existing official mods move onto dsl_need_* at their
next change.

## "Get these mods": ONE helper brings mods to a player's machine; mod packs (owner 2026-11-02 "share a MOD PACK", PLAN_v013 item 36; lane nvpack) - `src/dsl_hostmods.c`, `ui/dsl_pack.c`
Rule (lead brief 2026-11-02): downloads only through the "Get the host's mods" path: official signed releases of
MOD_REPOS (`dsl_update.c`), sha256 checked, every file move recorded and rolled back on any failure. Never a URL from a
code, a host or a chat; never a second downloader.
- Template: `dsl_hostmods.c` plan (`make_plan` rows) + get (`get_start`: refusals, jobs, the download thread) + checks
  (`check_installed`) with two ends: JOIN (`dsl_hostmods_get`: the host's settings as drafts, Apply, soft restart; the
  multiplayer mod's ABI unchanged) and PACK (`dsl_pack_import`: the group is saved, nothing switched). A new feature that
  brings mods (a mod browser, a "missing required mod" download) adds an end here; it never calls the download functions.
- Mod pack code: `DSPACK1.<std base64 of the lines>.<crc32 8 hex>`; lines `kit <loader release>`, `name <group name>`,
  sorted `<id>@<version>` and `<id>/<setting>@<value>` (gameplay mods only, as host lines; no client mods, launcher
  features, multiplayer, custom difficulty). The reader is strict: any other line, a bad check value or base64 = "damaged";
  DSPACK2+ or a newer kit = "update the mod loader". Spaces and line breaks inside a code are skipped (chat apps wrap).
- Mods window: Groups header "Share" (the switches that are on + the next Apply's values; a group that matches the
  switches gives its name) and "Import" (title only; the Import window `ui/dsl_pack.c`, window_std modal, Escape = Cancel).
  The import's end runs in `dsl_win_frame` while the Mods window is open (keep_switches, finish, reload: the mods list
  strings change), else in `dsl_hostmods_frame`. Apply waits while an import installs. A running mod whose files an
  import replaced counts as a change ("<mod> new version"): Apply is active even with the same switches.
- groups.json: optional `"settings": ["<mod>/<setting>@<value>", ...]` per group (old loaders ignore it); picking such a
  group makes them the drafts; the current-group mark compares them too.
- Test copies: the clipboard is the file `DSL_PACK_CLIP`; a test copy without it never touches the clipboard.
- Guard: `test/update/getmods_test.sh` section 9: round trip (share -> import -> the same group, exact versions), a
  pack name clash keeps the player's group, foreign id / wrong sha256 / missing release / failed group save change
  nothing and save no group, damaged / cut / DSPACK2 / newer kit / URL codes request nothing; a static check fails when a
  file other than dsl_hostmods.c, dsl_update.c and the starters calls `dsl_update_fetch`, `dsl_update_find_mod_release`
  or `dsl_uos_mod_install` (27/0). In the game: `test/pack_test.py` (hidden copy NPK; Share -> code -> Import -> plan ->
  "Save as a group" -> the group; Escape closes the Import window first; no UI-RULE / ESC-MISSING; the switch rule with
  two data mods): 16/16 on 2026-11-02.

## Switch rule: ON turns on what a mod requires, OFF asks about the mods that need it (tModLoader study idea 5; lead 2026-11-02; lane nvpack) - `src/dsl_deps.h` dsl_deps_turn_on / _off
- Only `requires` (never `optional` / `conflicts`), recursive; `loader` and launcher-provided mods are never switched.
  A required mod that is not installed is named ("X needs Y, which is not installed."), nothing else changes.
  OFF: a game notice box "... Turn them off too?" (Turn off / Keep on); Keep on leaves them on (their row then says why
  they do not run). `dsl_main.c dsl_deps_switch` reads every installed mod.json (as `dsl_deps_for_set` does).
- Guard: `test/run_tests.sh` T0d (`test/deps/switch_test.c`): chain on, missing named, dependents through another mod
  offered, optional / off ones not, cycles end. UI test op `dep_answer {"yes": true|false}` answers the question.

## Mod data when a mod is off, uninstalled or back on (owner 2026-11-02, PLAN_v013 item 37, lane nvsavekeep)
Owner: "keep a removed or turned-off mod's save data" (tModLoader keeps a missing mod's world data and gives it back when
the mod returns: `Default/UnloadedSystem.cs`, `IO/WorldIO.cs` SaveModData / LoadModData).
- RULE: a mod's data for a world comes back when the mod is on again, also after the world was played without it.
  Keep it OUTSIDE the save, in `dsl_mod_data_dir` (`<data>/ModData/<id>/`), keyed by the world guid; never drop or
  ignore an entry because the world moved on (more ticks, more saves). Data keyed per SAVE (a world's history): take the
  newest entry at or before the loaded save, never a later one, never "too old" (template: ds_multiplayer
  `src/mp_owners_pick.h`). A mod that must write into the save itself sets `save_dependent` (world refused where it does
  not run; Load warning; `save_backup`).
- The loader's side: ModData and `Mods/<id>/` are never touched by off / on / update; worlds.json keeps a world's set,
  fix offs and warnings of mods that are off or missing; settings of mods not installed are kept (dsl_settings.c); a
  world whose set has a mod that does not run is refused (flow K, "Install the missing mods to load it").
- Audit of every shipped mod (2026-11-02): ds_multiplayer `ext/nvsavekeep/AUDIT.md`. One loss found and fixed:
  multiplayer unit claims were reset by any single-player play between two sessions (owner table kept only 1200 ticks);
  guard `make -C src/mp_test owners` (ds_multiplayer). ZET-U off with 8 units on an expedition: proven fine on a hidden
  copy (stock result window shows 4 of 8 portraits; all 8 kept).
- Hell gap (lane nvboot 2026-11-02; choice: ds_multiplayer ext/nvboot/QUESTION.md, default built = warn):
  - Mods-off start (unknown game build, the launcher's pin of another build, a failed start condition, the loader's own
    crash guard): no hook is written in that session, so nothing can refuse a load. The start notice ("Dungeon Settlers:
    mods are off") warns BEFORE: it names the worlds the game lists now that an installed save_dependent mod marks as its
    own (a custom difficulty: the world is on its level, from the save header; any other save_dependent mod: the world's
    set in worlds.json has it), then the mod's own words where it does not run (dsl_save_warning: "Saves made with Hell
    difficulty may not work without the mod loader."). `dsl_saves_off_marked` (dsl_saves.c, files only), added by
    hidden_note (dsl_main.c). Log `saves: mods off: N listed world(s) a save_dependent mod marks as its own (<ids>)`.
  - Boot-guard / crash-guard start (the loader runs, mods off): a Hell world NOT in worlds.json (file lost, saves from
    another machine) is refused like a registered one (`dsl_world_diff_missing`, dsl_world.c; flow K asks "Load it with
    them?" with this game's set + Hell).
  - GUARDS: run_tests.sh T6 (the mods-off notice names worlds on combat or management Hell and the world of a
    save_dependent mod, not a level-4 world registered with Hell, not a world of a mod that is not save_dependent) and T1f
    (an unregistered Hell world refused where Hell does not run); both fail on the code before.
  - Still open: a Units Laboratory test world left by a quit inside a fight shows on the mods-off path; covered by the
    game-update design (version switch).

## Slim fonts: the letter pictures of other scripts load when a text needs them (branch win/dsl-slim-fonts, 2026-12-25) - `src/dsl_slimfonts.h`
- The game loads all 83 font pictures (1217 MB) at every start, in every language. From the second start on (fast boot must
  have the fonts bundle on its list) it gets `<log dir>/slimfonts.bundle` (21 MB, made from the player's own file, checked
  byte by byte at each start): 71 pictures are empty and come back one by one, about 20 ms each, when a text finds a letter
  in that font (hook on TMPro.MaterialReference.AddMaterialReference). Rows, widths and fallback order are untouched.
- Every doubt = the game's own file, same start. Saved language Korean, Japanese or Chinese = the game's own file.
- On on the Mac, off on Windows (never run there). `DSL_FB_FONTS=0` turns it off, `=1` on.
- New game build: only what fast boot needs anyway (its SITE row); another layout only gives the log line `fastboot: fonts: the game's own file (...)`.
- Test: `test/slimfonts_test.py` (one hidden copy; names in every script pixel for pixel against the own bundle, a change to
  Japanese and back, a slim file that cannot be written, memory at the title and in a world).
