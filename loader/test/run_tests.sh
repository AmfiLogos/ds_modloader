#!/bin/zsh
# Host test of dsload with a fake GameAssembly (never the game). Output goes to a new temp folder each run.
# usage: test/run_tests.sh
set -u; cd "${0:A:h}"; T="$PWD"; L="${T:h}"
OUT=$(mktemp -d "${TMPDIR:-/tmp}/dsload_test.XXXXXX")
mkdir -p "$OUT"/{fw,gen,mods,log}
FW="$OUT/fw"; M="$OUT/mods"; LOGD="$OUT/log"
fails=0; pass=0
check() { if eval "$2"; then print "PASS $1"; pass=$((pass+1)); else print "FAIL $1"; fails=$((fails+1)); fi }
log() { cat "$LOGD/dsload.log" 2>/dev/null }
CC=(nice -n 19 clang -arch arm64 -mmacosx-version-min=12.0)
$CC -O0 -dynamiclib -install_name @rpath/GameAssembly.dylib -o "$FW/GameAssembly.dylib" fake_ga.c || exit 1
UUID=$(otool -l "$FW/GameAssembly.dylib" | awk '/uuid/{print $2; exit}')
print "    { \"$UUID\", \"test\" }," > "$OUT/gen/test_builds.inc"
$CC -O2 -Wall -DDSL_TEST -I"$OUT/gen" -I"$L/src" -dynamiclib -framework CoreFoundation -framework CoreGraphics -lobjc -install_name @rpath/dsload.dylib -o "$FW/dsload.dylib" \
  "$L"/src/{dsl_main,dsl_engine,dsl_il2cpp,dsl_json,dsl_util,dsl_world,dsl_saves,dsl_cloud,dsl_soft,dsl_ui,dsl_reg,dsl_rows,dsl_view,dsl_update,dsl_whatsnew,dsl_sig,dsl_sig_mc,dsl_hostmods,dsl_fastboot,dsl_settings,dsl_moddata,dsl_events,dsl_crash,dsl_bugrep,dsl_bugrep_fmt,dsl_scrub,dsl_scrub_names}.c "$L"/start/mac/dsl_start_mac.c "$L"/start/mac/dsl_update_mac.c "$L"/start/mac/dsl_soft_mac.c "$L"/start/mac/dsl_quiet_mac.c "$L"/start/mac/dsl_bie_mac.c "$L"/start/mac/dsl_notch_mac.m -fobjc-arc -framework AppKit -Wl,-U,_dsl_win_init -Wl,-U,_dsl_win_open -Wl,-U,_dsl_win_close -Wl,-U,_dsl_win_is_open -Wl,-U,_dsl_win_frame -Wl,-U,_dsl_win_open_world -Wl,-U,_dsl_win_open_newgame -Wl,-U,_dsl_win_relang || exit 1
$CC -O0 -dynamiclib -o "$FW/foreign.dylib" foreign.c || exit 1
$CC -O0 host.c -o "$OUT/host" "$FW/GameAssembly.dylib" -Wl,-rpath,"$FW" || exit 1
for f in "$FW"/*.dylib "$OUT/host"; do codesign -f -s - "$f" 2>/dev/null; done
mod() {  # mod <id> <mode> <mod.json body>
  mkdir -p "$M/$1"; print -r -- "$3" > "$M/$1/mod.json"
  [[ $2 == none ]] || { $CC -O0 -DMODE=$2 -I"$L/sdk" -dynamiclib -o "$M/$1/$1.dylib" mods_src/testmod.c && codesign -f -s - "$M/$1/$1.dylib" 2>/dev/null; }
}
mod early-mod 1 '{"id":"early-mod","version":"1.2.0","kind":"code","api":2,"game_builds":["test"],"requires":["loader>=2.0"]}'
mod clash 2 '{"id":"clash","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"requires":["early-mod>=1.0"]}'
mod plain 3 '{"id":"plain","version":"1.0.0","kind":"code","api":2,"game_build":"*","requires":["data-mod"],"tables":{"test":{"mac-arm64":"t.tsv"}}}'
print "x\t0x10" > "$M/plain/t.tsv"
mod bad-sha 3 '{"id":"bad-sha","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"platforms":{"mac-arm64":{"files":{"bad-sha.dylib":"00"}}}}'
mod conflicter 3 '{"id":"conflicter","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"conflicts":["early-mod"]}'
mod needs-missing 3 '{"id":"needs-missing","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"requires":["nope"]}'
mod other-build 3 '{"id":"other-build","version":"1.0.0","kind":"code","api":2,"game_builds":["1"]}'
mod no-table 3 '{"id":"no-table","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"tables":{"1":{"mac-arm64":"t.tsv"}}}'
mod patcher 5 '{"id":"patcher","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"scope":"client","requires":["early-mod"]}'
mod failpatch 6 '{"id":"failpatch","version":"1.0.0","kind":"code","api":2,"game_builds":["test"]}'
# a launcher feature that is a code mod with scope gameplay (Units Laboratory 0.1.10's mod.json): never in the HELLO
# mod set. Break caught: a guest refused with "Units Laboratory: same version, different files" (player report 2026-10-20).
mod lab-code 3 '{"id":"lab-code","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"scope":"gameplay","category":"feature"}'
# cascade (idea 3a): requires clash, which fails in dsl_plugin_init. Break caught: a mod runs half-broken without the mod it needs.
mod needs-clash 3 '{"id":"needs-clash","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"requires":["clash"]}'
mod data-mod none '{"id":"data-mod","version":"1.0.0","type":"data","game_build":"test"}'
# dependencies with BepInEx plugins (dsl_deps.h): bie-core 0.4.0 is too old for the three mods below
mod bie-core none '{"id":"bie-core","version":"0.4.0","kind":"bepinex"}'
mod bie-needs none '{"id":"bie-needs","version":"1.0.0","kind":"bepinex","requires":["bie-core>=0.5.0"]}'
mod needs-bie none '{"id":"needs-bie","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"requires":["bie-core>=0.5.0"]}'
mod opt-old none '{"id":"opt-old","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"optional":["bie-core>=0.5.0"]}'
mkdir -p "$M/floor-logger"; cp ~/DungeonSettlersMods/mods/floor-logger/floor-logger.dylib "$M/floor-logger/"
sed 's/"game_build": "25846389"/"game_build": "test"/' ~/DungeonSettlersMods/mods/floor-logger/mod.json > "$M/floor-logger/mod.json"
print '{"enabled":["floor-logger","plain","early-mod","clash","bad-sha","conflicter","needs-missing","other-build","no-table","data-mod","patcher","failpatch","bie-core","bie-needs","needs-bie","opt-old","lab-code","needs-clash"],"provided":["notch-fix"]}' > "$M/profile.json"

run() { env -i HOME="$OUT" PATH=/usr/bin:/bin DSL_NO_ALERT=1 DSL_LOG_DIR="$LOGD" DSL_MODS_DIR="$M" DSL_GA_PATH="$FW/GameAssembly.dylib" FOREIGN_OUT="$OUT/foreign.txt" "$@" "$OUT/host" 2>&1; }
EXPECT="orig_init=1 orig_safe=2 orig_normal=1 orig_tick=1 orig_update=2"

print "== T0s Windows hook_method refuses a shared 'ret' stub (src/dsl_stub.h, real bytes of build 25846389)"
st=$($CC -O0 -I"$L/src" stub_test.c -o "$OUT/stub_test" && "$OUT/stub_test"); src=$?
print -r -- "$st" | sed 's/^/     /'
check "stub rule: the shared 'ret' stubs are refused, normal method starts are not" '[[ $src -eq 0 && "$st" != *FAIL* ]]'

print "== T0c hook chain rules without a game (src/dsl_chain.h; review 2026-11-02): *orig before the hook is reachable; Windows rule built in"
ct=$({ $CC -O0 -Wall -DCH_FOLD_RISK=1 -I"$L/src" chain_test.c -o "$OUT/chain_win" && "$OUT/chain_win" && $CC -O0 -Wall -I"$L/src" chain_test.c -o "$OUT/chain_mac" && "$OUT/chain_mac"; } 2>&1); crc=$?
print -r -- "$ct" | sed 's/^/     /'
check "chain rules: orig set first, Windows refuses a mod hook without a method name on a hooked body, loader hooks stay chainable" '[[ $crc -eq 0 && "$ct" != *FAIL* && "$ct" == *"same method by name = chained"* && "$ct" == *"still chain"* ]]'

print "== T0d Mods window switch rule (src/dsl_deps.h dsl_deps_turn_on / _off; tModLoader study idea 5): ON turns on what it requires, OFF offers what needs it"
dt=$($CC -O0 -Wall -I"$L/src" deps/switch_test.c "$L/src/dsl_json.c" -o "$OUT/deps_switch" && "$OUT/deps_switch" 2>&1); drc=$?
print -r -- "$dt" | grep -v "^ok " | sed 's/^/     /'
check "switch rule: required chain on, missing named, dependents (through another mod) offered off, cycles end" '[[ $drc -eq 0 && "$dt" == *PASS* ]]'

print "== T0e loader events: the registry (src/dsl_evreg.h, SDK API 7)"
et=$($CC -O0 -Wall -I"$L/src" events/ev_test.c -o "$OUT/ev_test" && "$OUT/ev_test"); erc=$?
print -r -- "$et" | grep -v "^ok " | sed 's/^/     /'
check "events: order, failed modules skipped, (un)subscribe during a send, frame / class filters, time meter (SLOW-MOD)" '[[ $erc -eq 0 && "$et" == *PASS* ]]'

print "== T1 all modules, our loader first, a foreign loader second (with its own detour)"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib:$FW/foreign.dylib" FOREIGN_HOOK=1)
print -r -- "$r" | sed 's/^/     /'
check "game code runs through every stub" '[[ "$r" == *"$EXPECT"* ]]'
check "floor-logger (API 1 binary, unchanged) loaded and logs" 'log | grep -q "floor-logger 1.0.0: loaded" && log | grep -q "\[floor-logger\] floor started: normal floor (game minute 25, safe flag 0)"'
check "early-mod: load before mapping, early hook by RVA before il2cpp_init, init by name" 'log | grep -q "\[early-mod\] load: ga_base=0 build=test" && log | grep -q "\[early-mod\] early: ready=0 hook_rva=0" && log | grep -q "\[early-mod\] update hook ran 2 times" && log | grep -q "\[early-mod\] tick hook ran"'
# hook chaining (owner 2026-10-24): clash chains over floor-logger's function with a hook that never calls orig, then
# fails. Break caught: the failed mod's link stays on the chain (floor-logger and the game skipped: orig_safe in EXPECT
# drops, BAD HOOK RAN) or the chain is left broken (crash).
check "chain: a failing module chained over floor-logger is taken off, floor-logger and the game still run" 'log | grep -q "OnEnterSafeFloor: 0x[0-9a-f]* chained over floor-logger: runs clash > floor-logger > game" && log | grep -q "clash: FAILED: dsl_plugin_init returned 5" && log | grep -q "clash taken off the chain: runs floor-logger > game" && ! log | grep -q "BAD HOOK RAN"'
check "foreign loader's detour detected and not overwritten" 'log | grep -q "starts with a PC-relative instruction 58000050" && [[ "$r" == *"orig_foreign=0"* ]]'
check "dependency order: early-mod before clash, data-mod satisfies plain" 'log | grep "load order:" | grep -q "early-mod.*clash" && log | grep -q "\[plain\] plain module plain up (table x=0x"'
check "sha256 mismatch refused" 'log | grep -q "bad-sha: files do not match mod.json: not loaded"'
check "conflict refused (later one dropped)" 'log | grep -q "CONFLICT: conflicter and early-mod cannot run together; conflicter is not loaded"'
check "missing requirement refused" 'log | grep -q "needs-missing: needs nope, which is not installed / enabled"'
check "BepInEx mod needing a newer BepInEx mod: not run, not in the mod set" 'log | grep -q "bie-needs: needs bie-core>=0.5.0, which wrong version: not loaded" && grep -q "\"bepinex\":\[{\"id\":\"bie-core\"" "$LOGD/dsload_modset.json" && ! grep -q "\"bie-needs\"" "$LOGD/dsload_modset.json"'
check "code mod needing a newer BepInEx mod, and one with a too-old optional mod: not loaded" 'log | grep -q "needs-bie: needs bie-core>=0.5.0, which wrong version: not loaded" && log | grep -q "opt-old: needs bie-core>=0.5.0, which wrong version (optional): not loaded" && ! log | grep -q "needs-bie 1.0.0: loaded\|opt-old 1.0.0: loaded"'
check "other build refused" 'log | grep -q "other-build: made for game build(s) other than test"'
check "missing per-build table refused" 'log | grep -q "no-table: no mac-arm64 table for game build test"'
check "DYLD_INSERT_LIBRARIES: ours removed, foreign kept (in-process and seen by the foreign loader)" '[[ "$r" == *"ENV DYLD_INSERT_LIBRARIES=$FW/foreign.dylib"* ]] && grep -q "saw DYLD_INSERT_LIBRARIES=$FW/foreign.dylib$" "$OUT/foreign.txt"'
check "stubs written through the RW alias" 'log | grep -q "through a RW alias"'
check "late page after init" 'log | grep -q "new stubs go to the late page"'
check "patch_rva: applied, wrong bytes refused, overlap with a hook refused" '[[ "$r" == *"PATCH target=2"* ]] && log | grep -q "\[patcher\] patches: wrong=-1 ok=0 over_hook=-1" && log | grep -q "bytes are 0000000000000000\|bytes are e0008052"'
check "failing module: its patch is undone" 'log | grep -q "failpatch: FAILED: dsl_module_early returned 9; 1 hook(s) removed"'
check "modset file: gameplay vs client scope, no session" 'grep -q "\"client\":\[{\"id\":\"patcher\"" "$LOGD/dsload_modset.json" && grep -q "\"check\":\"no session\"" "$LOGD/dsload_modset.json" && grep -q "\"id\":\"early-mod\",\"version\":\"1.2.0\",\"files\":{\"early-mod.dylib\":\"[0-9a-f]\{64\}\"" "$LOGD/dsload_modset.json"'
check "launcher feature (code, scope gameplay) runs but is not in the gameplay mod set nor in modset_lines" 'log | grep -q "lab-code 1.0.0: loaded" && ! grep -o "\"gameplay\":\[[^]]*\]" "$LOGD/dsload_modset.json" | grep -q lab-code && grep -q "\"modset_lines\":" "$M/worlds.json" && ! grep -q "lab-code@" "$M/worlds.json"'
check "world check off without a session" '[[ "$r" == *"WORLD save1_state=0 save2_state=0 cancels=0"* ]] && log | grep -q "world check: off"'
check "build status for the launcher: active on the pinned build" 'grep -q "\"active\":true,\"reason\":\"ok\"" "$LOGD/dsload_status.json"'
check "codepatch guard cleared" '[[ ! -e "$LOGD/dsload_state/_codepatch.pending" ]]'
check "cascade: a mod that requires a mod failing in dsl_plugin_init is off too (idea 3a)" 'log | grep -q "needs-clash: OFF this session: it requires clash, which did not start" && ! log | grep -q "needs-clash 1.0.0: loaded" && ! log | grep -q "plain module needs-clash up"'

# hook chaining (owner 2026-10-24: "allow multiple mods modifying similar functions"). Breaks caught: a second mod on a
# function refused or run in the wrong order; after one mod unhooks (middle or oldest) the others or the game stop
# running, or the process crashes; a mod that never calls orig silently hides the mods under it; the same mod twice or
# two methods folded into one body chained (one mod's code run for another method).
print "== T1h hook chaining: three mods on one function, unhooks, a mod that skips orig"
mod chain-a 7 '{"id":"chain-a","version":"1.0.0","kind":"code","api":2,"game_builds":["test"]}'
mod chain-m 8 '{"id":"chain-m","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"requires":["chain-a"]}'
mod chain-b 9 '{"id":"chain-b","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"requires":["chain-m"]}'
mod skipper 10 '{"id":"skipper","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"requires":["chain-a"]}'
cp "$M/profile.json" "$OUT/profile.json.chain"; print '{"enabled":["chain-b","skipper","chain-m","chain-a"],"provided":["notch-fix"]}' > "$M/profile.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" HOST_CHAIN=1)
print -r -- "$r" | grep "^CHAIN" | sed 's/^/     /'
check "chain: all three run, newest first, then the game (B > M > A > game)" '[[ "$r" == *"CHAIN1 BMAoamb"* && "$r" == *"CHAIN2 BMAoamb"* ]] && log | grep -q "chained over chain-m: runs chain-b > chain-m > chain-a > game"'
check "chain: the middle mod unhooks, the others and the game still run" '[[ "$r" == *"CHAIN3 BAoab"* ]] && log | grep -q "\[chain-m\] unhook after call 2: 0" && log | grep -q "chain-m taken off the chain: runs chain-b > chain-a > game"'
check "chain: the oldest mod unhooks, the newest still runs the game, no crash" '[[ "$r" == *"CHAIN4 Bob"* && "$r" == *"CHAIN2 orig=0"* ]] && log | grep -q "\[chain-a\] unhook after call 3: 0"'
check "chain: a mod that never calls orig is logged with the mod it hides" 'log | grep -q "skipper (skipper DungeonBehaviorSimulator.ChainTarget2) did not call the original in [0-9]* calls: chain-a below it did not run"'
check "chain: the same mod twice and a second method on the same body refused" 'log | grep -q "\[chain-b\] chain hooks=0 again=-1 folded=-1" && log | grep -q "is already hooked by this module" && log | grep -q "two methods share one body"'
mv "$OUT/profile.json.chain" "$M/profile.json"; for d in chain-a chain-m chain-b skipper; do mv "$M/$d" "$OUT/$d.off"; done

# name check (kit 0.1.32, tModLoader idea 9): a mod that needs a game name this game version lacks is OFF at start,
# with the name, its hooks removed. Break caught: such a mod runs half-broken and crashes in the middle of a world.
print "== T1n name check: a missing game name turns the mod off at start"
mod names-bad 11 '{"id":"names-bad","version":"1.0.0","kind":"code","api":2,"game_builds":["test"]}'
mod names-good 12 '{"id":"names-good","version":"1.0.0","kind":"code","api":2,"game_builds":["test"]}'
cp "$M/profile.json" "$OUT/profile.json.names"; print '{"enabled":["names-bad","names-good"],"provided":["notch-fix"]}' > "$M/profile.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib")
log | grep -E "NAME-|names-|BAD HOOK" | sed 's/^/     /'
check "names: every missing class / method / field is logged with the mod" 'log | grep -q "NAME-MISS names-bad Refactor.Runtime.GoneSimulator" && log | grep -q "NAME-MISS names-bad DungeonBehaviorSimulator.GoneMethod(1 args)" && log | grep -q "NAME-MISS names-bad DungeonBehaviorSimulator._goneField"'
check "names: the mod is off at start with the first missing name, its hook removed and never run" 'log | grep -q "names-bad: not for this game version: Refactor.Runtime.GoneSimulator missing (3 game name(s) missing" && log | grep -q "names-bad: FAILED: dsl_plugin_init (name check) returned -1; 1 hook(s) removed" && ! log | grep -q "names-bad 1.0.0: loaded" && ! log | grep -q "BAD HOOK RAN"'
check "names: a mod whose names all exist runs (method, code, field offset right)" 'log | grep -q "\[names-good\] names-good class=1 method=1 code=1 field=0x80" && log | grep -q "names-good 1.0.0: loaded" && ! log | grep -q "NAME-MISS names-good"'
mv "$OUT/profile.json.names" "$M/profile.json"; for d in names-bad names-good; do mv "$M/$d" "$OUT/$d.off"; done

print "== T1b mods per world: session file from the launcher"
EH=$(shasum -a 256 "$M/early-mod/early-mod.dylib" | cut -c1-64)
print -r -- "{\"world\":null,\"modset\":\"aaa\",\"rule\":\"mods\",\"worlds\":{\"11111111-1111-1111-1111-111111111111\":\"aaa\",\"22222222-2222-2222-2222-222222222222\":\"bbb\"},\"modset_lines\":[\"early-mod@1.2.0:$EH\",\"floor-logger@1.0.0:00\",\"ghost@1.0.0:\"]}" > "$OUT/session.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session.json" DSML_MODSET=aaa)
check "same mod set loads, other mod set refused with the launcher message" '[[ "$r" == *"WORLD save1_state=0 save2_state=-2 cancels=1 text=This world uses other mods."* ]] && log | grep -q "world check: REFUSED save2 (world 22222222-2222-2222-2222-222222222222): the world.s mod set bbb, this copy aaa"'
check "modset compared with the launcher lines (floor-logger sha differs, early-mod matches)" 'grep -q "\"check\":\"differs\"" "$LOGD/dsload_modset.json" && log | grep -q "mod set: floor-logger@1.0.0 file sha256" && ! log | grep -q "mod set: early-mod"'
check "game still runs" '[[ "$r" == *"$EXPECT"* ]]'
# launcher features (owner 2026-10-20): a world saved while Units Laboratory (official, no "category" in its released
# mod.json) or a third-party "category": "feature" mod was on must load without them. Break caught: the world refused
# with "This world uses other mods" because of a launcher feature.
print "== T1c launcher features are not part of a world's mod set"
mkdir -p "$M/lab-feature"; print -r -- '{"id":"lab-feature","version":"1.0.0","type":"data","category":"feature"}' > "$M/lab-feature/mod.json"
print -r -- "{\"world\":null,\"modset\":\"aaa\",\"rule\":\"mods\",\"worlds\":{\"11111111-1111-1111-1111-111111111111\":\"aaa\",\"22222222-2222-2222-2222-222222222222\":\"aaa+custom-modes+lab-feature+multiplayer\"}}" > "$OUT/session_feat.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_feat.json" DSML_MODSET=aaa)
check "world saved with launcher features loads without them" '[[ "$r" == *"WORLD save1_state=0 save2_state=0 cancels=0"* ]] && log | grep -q "world check: save2 (world 22222222-2222-2222-2222-222222222222) uses this mod set: allowed"'
mv "$M/lab-feature" "$OUT/lab-feature.off"
# fixes (owner 2026-10-24): a fix "On in all worlds" is in every world's set unless that world's Change window turned it
# off (worlds.json "fix_off"); unticked = the stored set only. Breaks caught: an old world loads without the fix the
# player wants in all worlds (or asks "Load it with them?" at every load), or a world loads with the fix it turned off.
print "== T1d fixes on in all worlds, a world's own off"
mod fixmod none '{"id":"fixmod","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"scope":"gameplay","category":"fix"}'
print -r -- "{\"world\":null,\"modset\":\"aaa\",\"rule\":\"mods\",\"worlds\":{\"11111111-1111-1111-1111-111111111111\":\"aaa\",\"22222222-2222-2222-2222-222222222222\":\"aaa\"},\"fix_off\":{\"22222222-2222-2222-2222-222222222222\":\"fixmod\"}}" > "$OUT/session_fix.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_fix.json" DSML_MODSET=aaa+fixmod)
check "ticked (default): an old world plays with the fix; a world that turned it off plays without it" '[[ "$r" == *"WORLD save1_state=0 save2_state=-2 cancels=1"* ]] && log | grep -q "world check: save1 (world 11111111-1111-1111-1111-111111111111) uses this mod set: allowed" && log | grep -q "world check: REFUSED save2 (world 22222222-2222-2222-2222-222222222222): the world.s mod set aaa, this copy aaa+fixmod"'
print -r -- '{"all_worlds": {"fixmod": false}}' > "$M/fixes.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_fix.json" DSML_MODSET=aaa)
check "unticked: each world plays with its own set" '[[ "$r" == *"WORLD save1_state=0 save2_state=0 cancels=0"* ]]'
mv "$M/fixes.json" "$OUT/fixes.json.off"
# the start after flow K asked for the fix (DSML_MODSET) and the fix failed (no binary): the old world must still match,
# else the next start (fix off) asks again and the two starts loop on "Load it with them?"
cp "$M/profile.json" "$OUT/profile.json.keep"; print '{"enabled":["fixmod"],"provided":["notch-fix"]}' > "$M/profile.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_fix.json" DSML_MODSET=aaa+fixmod DSL_MODSET_OWN=1)
check "a fix asked for that failed to start: the old world still loads (no loop)" '[[ "$r" == *"WORLD save1_state=0 save2_state=-2 cancels=1"* ]]'
mv "$OUT/profile.json.keep" "$M/profile.json"; mv "$M/fixmod" "$OUT/fixmod.off"
# a fix mod whose game_builds excludes the running build: never injected by fix_default and stripped from stored world keys
mod oldfix none '{"id":"oldfix","version":"1.0.0","kind":"code","api":2,"game_builds":["1"],"scope":"gameplay","category":"fix"}'
print -r -- '{"world":null,"modset":"aaa","rule":"mods","worlds":{"11111111-1111-1111-1111-111111111111":"aaa","22222222-2222-2222-2222-222222222222":"aaa+oldfix"}}' > "$OUT/session_oldfix.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_oldfix.json" DSML_MODSET=aaa)
check "fix for another game build: not injected into worlds and ignored in stored world keys" '[[ "$r" == *"WORLD save1_state=0 save2_state=0 cancels=0"* ]]'
mv "$M/oldfix" "$OUT/oldfix.off"
# a world's single-player copy (multiplayer 0.1.26, owner 2026-10-25): the copy plays with the world's own mods. Break
# caught: the copy registered with the running set (a save-dependent mod missing, or "Load it with them?" at its first load).
print "== T1e a world's single-player copy keeps the world's mods"
print -r -- '{"world":null,"modset":"aaa","rule":"mods","worlds":{"22222222-2222-2222-2222-222222222222":"aaa+bbb"},"fix_off":{"22222222-2222-2222-2222-222222222222":"fixmod"}}' > "$OUT/session_copy.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_copy.json" DSML_MODSET=aaa HOST_COPY_MODS="22222222-2222-2222-2222-222222222222 33333333-3333-3333-3333-333333333333")
check "the copy gets the world's stored set and its fixes off (not the running set); the world keeps its own" '[[ "$r" == *"COPYMODS rc=0"* ]] && python3 -c "import json,sys; d=json.load(open(sys.argv[1])); w=d[\"worlds\"]; f=d.get(\"fix_off\",{}); n=\"33333333-3333-3333-3333-333333333333\"; o=\"22222222-2222-2222-2222-222222222222\"; sys.exit(0 if w.get(n)==\"aaa+bbb\" and f.get(n)==\"fixmod\" and w.get(o)==\"aaa+bbb\" and f.get(o)==\"fixmod\" else 1)" "$OUT/session_copy.json"'

# custom difficulty (owner 2026-10-25: Hell runs whenever installed; a world uses it only when its combat or management
# level is Hell, read from its save). Breaks caught: a Hell world loads in a game without Hell (the stock game cannot read
# it: the load never ends); a world not on Hell asks for Hell / a restart; the multiplayer set has Hell for a world not on
# Hell (every guest without Hell refused) or lacks it for a Hell world (a guest without Hell gets a save it cannot read).
print "== T1f custom difficulty: runs always, only worlds on its level use it"
mod hellmod 3 '{"id":"hellmod","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"scope":"gameplay","save_dependent":true,"difficulty":{"value":5,"name":"Hell"}}'
cp "$M/profile.json" "$OUT/profile.json.keep"; print '{"enabled":["early-mod"],"provided":["notch-fix"]}' > "$M/profile.json"
HSESS='{"world":null,"modset":"aaa","rule":"mods","worlds":{"11111111-1111-1111-1111-111111111111":"early-mod+hellmod","22222222-2222-2222-2222-222222222222":"early-mod+hellmod"}}'
print -r -- "$HSESS" > "$OUT/session_hell.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_hell.json" FAKE_LEVELS="5,1;4,1" HOST_OPT_LINES=1)
check "not switched on in the profile: it runs anyway" 'log | grep -q "hellmod: custom difficulty: runs whenever installed" && log | grep -q "hellmod 1.0.0: loaded"'
check "a Hell world and a level-4 world registered with Hell both load, no refusal" '[[ "$r" == *"WORLD save1_state=0 save2_state=0 cancels=0"* ]]'
check "multiplayer set while the level-4 world loads: no Hell" '! grep -q "hellmod@" "$OUT/session_hell.json"'
# multiplayer's HELLO also sends the custom difficulty mods that run but are not counted (a guest at the title joins a host
# on Hell with them, no restart). Breaks caught: Hell missing there (the guest is refused) or claimed where it does not run
check "loaded but not counted (level-4 world): Hell's line is offered to a host on Hell" '[[ "$r" == *"OPTLINES n=1 hellmod@1.0.0"* ]]'
print -r -- "$HSESS" > "$OUT/session_hell.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_hell.json" FAKE_LEVELS="4,1;1,5" HOST_OPT_LINES=1)
check "multiplayer set while a Hell world (management Hell) loads: Hell in it" '[[ "$r" == *"WORLD save1_state=0 save2_state=0 cancels=0"* ]] && grep -q "hellmod@1.0.0" "$OUT/session_hell.json"'
check "Hell counted: nothing more offered" '[[ "$r" == *"OPTLINES n=0 "* ]]'
sed -i '' 's/"game_builds":\["test"\]/"game_builds":["1"]/' "$M/hellmod/mod.json"     # Hell installed but not running here
print -r -- "$HSESS" > "$OUT/session_hell.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_hell.json" FAKE_LEVELS="5,1;0,5" HOST_OPT_LINES=1)
check "game without Hell running: a world on combat or management Hell is refused" '[[ "$r" == *"WORLD save1_state=-2 save2_state=-2 cancels=2"* ]]'
check "Hell installed but not running: never offered to a host" '[[ "$r" == *"OPTLINES n=0 "* ]]'
print -r -- "$HSESS" > "$OUT/session_hell.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_hell.json" FAKE_LEVELS="4,1;2,3")
check "game without Hell running: worlds not on Hell load, although registered with it" '[[ "$r" == *"WORLD save1_state=0 save2_state=0 cancels=0"* ]]'
# Hell gap (lane nvboot, ext/nvsavekeep/AUDIT.md): a Hell world missing from worlds.json (file lost, saves from another
# machine) in a start where Hell does not run (boot guard, crash guard). Break caught: it loads into a game that cannot read it.
print -r -- '{"world":null,"modset":"aaa","rule":"mods","worlds":{}}' > "$OUT/session_hell.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_hell.json" FAKE_LEVELS="5,1;4,1")
check "game without Hell running: an unregistered world on Hell is refused (flow K asks with Hell), an unregistered level-4 world loads" '[[ "$r" == *"WORLD save1_state=-2 save2_state=0 cancels=1"* ]] && log | grep -q "not registered, on a custom difficulty that does not run here" && log | grep -q "REFUSED save1 (world 11111111-1111-1111-1111-111111111111): the world.s mod set early-mod+hellmod"'
# shifted CampaignSaveHeader (+0x8 prefix, as build 27316807 CombatLogFormatVersion at 0x0): both guid and difficulty levels read at field_offset - 0x10
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_hell.json" FAKE_HDR_SHIFT=8 FAKE_LEVELS="5,1;4,1")
check "shifted CampaignSaveHeader (+0x8, build 27316807 layout): guid and difficulty levels still match" '[[ "$r" == *"WORLD save1_state=-2 save2_state=0 cancels=1"* ]] && log | grep -q "REFUSED save1 (world 11111111-1111-1111-1111-111111111111): the world.s mod set early-mod+hellmod"'
mv "$OUT/profile.json.keep" "$M/profile.json"; mv "$M/hellmod" "$OUT/hellmod.off"

print "== T1s test copies are silent, the owner's game is not (src/dsl_soft.c silent_install)"
# Breaks caught: the owner's own game muted (the starter sets DSRIG_DIR + DSRIG_LIVE=1, never DSRIG_CTL), or a Windows
# test copy (winrig: DSRIG_LIVE=1 + DSRIG_CTL=1) left with sound.
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSRIG_DIR="$LOGD" DSRIG_LIVE=1 DSRIG_FPS=60)
check "the owner's game (DSRIG_DIR + DSRIG_LIVE=1, no DSRIG_CTL): sound left to the game" 'log | grep -q "audio: a player.s copy" && ! log | grep -q "test copy"'
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSRIG_DIR="$LOGD" DSRIG_LIVE=1 DSRIG_CTL=1)
check "a test copy with the control channel (winrig env: DSRIG_LIVE=1 + DSRIG_CTL=1): AudioListener held at 0" 'log | grep -q "test copy (test control channel, DSRIG_CTL=1): AudioListener held at 0" && ! log | grep -q "audio: a player"'

print "== T2 foreign loader FIRST in the list"
r=$(run DYLD_INSERT_LIBRARIES="$FW/foreign.dylib:$FW/dsload.dylib")
check "game runs, modules load, foreign entry kept" '[[ "$r" == *"$EXPECT"* ]] && log | grep -q "floor-logger 1.0.0: loaded" && [[ "$r" == *"ENV DYLD_INSERT_LIBRARIES=$FW/foreign.dylib"* ]]'

print "== T3 only our loader"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib")
check "DYLD_INSERT_LIBRARIES unset for children" '[[ "$r" == *"ENV DYLD_INSERT_LIBRARIES=(unset)"* ]]'

print "== T4 crash guard (a module that dies in dsl_plugin_init)"
mod crasher 4 '{"id":"crasher","version":"1.0.0","kind":"code","api":2,"game_builds":["test"]}'
cat > "$OUT/crash.c" <<'C'
#include "dsl_sdk.h"
#include <stdlib.h>
DSL_PLUGIN();
DSL_EXPORT int dsl_plugin_init(const DSLHost *h, DSLPlugin *me) { if (!getenv("CRASHER_FIXED")) abort(); return 0; }
C
$CC -O0 -I"$L/sdk" -dynamiclib -o "$M/crasher/crasher.dylib" "$OUT/crash.c" && codesign -f -s - "$M/crasher/crasher.dylib" 2>/dev/null
# cascade (idea 3a): needs-crasher requires crasher, opt-crasher only lists it as optional
mod needs-crasher 3 '{"id":"needs-crasher","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"requires":["crasher"]}'
mod opt-crasher 3 '{"id":"opt-crasher","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"optional":["crasher"]}'
print '{"enabled":["floor-logger","crasher","needs-crasher","opt-crasher"],"provided":["notch-fix"]}' > "$M/profile.json"
run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" >/dev/null; rc=$?
check "crash leaves the pending marker" '[[ $rc -ne 0 && -f "$LOGD/dsload_state/crasher.pending" ]]'
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib")
check "next start: crasher OFF, floor-logger loads, game runs" '[[ "$r" == *"orig_safe=2"* ]] && log | grep -q "CRASH GUARD: the game stopped last time while module crasher ran (dsl_plugin_init)" && log | grep -q "floor-logger 1.0.0: loaded"'
check "cascade: the crash guard's mod takes its requiring mod off, an optional user still loads (idea 3a)" 'log | grep -q "needs-crasher: OFF this session: it requires crasher, which did not start" && ! log | grep -q "needs-crasher 1.0.0: loaded" && log | grep -q "opt-crasher 1.0.0: loaded"'

# boot guard (tModLoader study idea 4). Breaks caught: a mod hook that crashes every start after init leaves the player in
# a crash loop (no mods-off start); or a single dead start (or a normal one) turns the mods off for nothing.
print "== T11 boot guard: two starts in a row that die after the modules started -> the next start runs with mods off"
print '{"enabled":["floor-logger"],"provided":["notch-fix"]}' > "$M/profile.json"
SD="$LOGD/dsload_state"; mkdir -p "$OUT/bootaside"; for f in "$SD"/_boot.*(N); do mv "$f" "$OUT/bootaside/"; done
run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" HOST_DIE_AFTER_INIT=1 >/dev/null; rc1=$?
check "a death after init leaves the boot marker" '[[ $rc1 -ne 0 && -f "$SD/_boot.pending" ]]'
run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" HOST_DIE_AFTER_INIT=1 >/dev/null
check "one dead start: counted, the mods still start" 'log | grep -q "BOOT GUARD: the last start ended after the mods started and before the title (1 start(s) in a row)" && log | grep -q "floor-logger 1.0.0: loaded"'
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib")
check "two dead starts in a row: this start runs with mods off, game runs, says why" '[[ "$r" == *"orig_safe=2"* ]] && log | grep -q "BOOT GUARD: 2 starts in a row ended before the title: this start runs with mods off" && ! log | grep -q "floor-logger 1.0.0: loaded" && [[ ! -e "$SD/_boot.pending" && ! -e "$SD/_boot.count" ]]'
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib")
check "the start after it: mods on again, a normal end leaves no marker" 'log | grep -q "floor-logger 1.0.0: loaded" && ! log | grep -q "BOOT GUARD" && [[ ! -e "$SD/_boot.pending" ]]'

print "== T6 future build guard: the launcher pinned another build than this copy's"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_BUILD=99999999)
check "env pin differs: no module, no hook, game runs, clear reason" '[[ "$r" == *"orig_safe=2"* && "$r" == *"dsload: This game is build test, but the launcher started this world for build 99999999"* ]] && log | grep -q "GAME BUILD CHECK FAILED (not_pinned_build)" && ! log | grep -q "hooked" && ! log | grep -q "loaded (" && grep -q "\"active\":false,\"reason\":\"not_pinned_build\"" "$LOGD/dsload_status.json"'
print -r -- '{"build":"88888888","modset":"aaa","worlds":{}}' > "$OUT/session_pin.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_SESSION="$OUT/session_pin.json")
check "session pin differs: same refusal (world check not installed either)" '[[ "$r" == *"orig_safe=2"* && "$r" == *"WORLD save1_state=0 save2_state=0 cancels=0"* ]] && log | grep -q "this world for build 88888888" && ! log | grep -q "hooked"'
# mods-off start (here: pin of another build; the same for an unknown build) and the Hell gap (lane nvboot,
# ext/nvsavekeep/AUDIT.md): no hook can refuse a load in that session, so the start notice warns before. Breaks caught:
# a Hell world (or a ZET-U world) is not named and gets opened in a game that cannot read it; a world not on Hell named.
OD="$OUT/offdata"; OM="$OUT/offmods"; mkdir -p "$OD/Saves" "$OD/Mods" "$OM/hellmod" "$OM/zmod" "$OM/plainmod"
print -r -- '{"id":"hellmod","name":"Hell difficulty","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"save_dependent":true,"difficulty":{"value":5,"name":"Hell"}}' > "$OM/hellmod/mod.json"
print -r -- '{"id":"zmod","name":"Zed","version":"1.0.0","kind":"code","api":2,"game_builds":["test"],"save_dependent":true}' > "$OM/zmod/mod.json"
print -r -- '{"id":"plainmod","version":"1.0.0","kind":"code","api":2,"game_builds":["test"]}' > "$OM/plainmod/mod.json"
print -r -- '{"enabled":["zmod","plainmod"]}' > "$OM/profile.json"
osave() { print -r -- "{\"Units\":[1],\"CampaignSaveHeader\":{\"CampaignGuid\":\"$2\",\"ClanName\":\"$3\",\"SaveTime\":\"x\",\"CombatDifficulty\":$4,\"ManagementDifficulty\":$5}}" > "$OD/Saves/$1.json"; }
osave "Hellish__AutoSave_aaaaaaaa111122223333444455556666_0" aaaaaaaa-1111-2222-3333-444455556666 'Hell\u00e9 \"Home\"' 5 1
osave "Hellish__AutoSave_aaaaaaaa111122223333444455556666_1" aaaaaaaa-1111-2222-3333-444455556666 'Hell\u00e9 \"Home\"' 5 1
osave "Mine" bbbbbbbb-1111-2222-3333-444455556666 "Manager" 2 5
osave "Four__AutoSave_cccccccc111122223333444455556666_0" cccccccc-1111-2222-3333-444455556666 "Fourth" 4 4
osave "Zed__AutoSave_dddddddd111122223333444455556666_0" dddddddd-1111-2222-3333-444455556666 "Zedland" 1 1
osave "Plain__AutoSave_eeeeeeee111122223333444455556666_0" eeeeeeee-1111-2222-3333-444455556666 "Plainland" 1 1
print -r -- '{"worlds":{"dddddddd-1111-2222-3333-444455556666":"zmod","eeeeeeee-1111-2222-3333-444455556666":"plainmod","cccccccc-1111-2222-3333-444455556666":"hellmod"}}' > "$OD/Mods/worlds.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_BUILD=99999999 DSML_DATA="$OD" DSL_MODS_DIR="$OM" DSML_SESSION="$OD/Mods/worlds.json")
check "mods-off start: the notice names the worlds on Hell (combat or management) and the zmod world, in the save warning's words; not the level-4 world registered with Hell, not a world of a mod that is not save_dependent" '[[ "$r" == *"Do not load these worlds until the mods are on again: "* && "$r" == *"Saves made with Hell difficulty and Zed may not work without the mod loader."* && "$r" == *"Hellé \"Home\""* && "$r" == *Manager* && "$r" == *Zedland* && "$r" != *Fourth* && "$r" != *Plainland* ]] && grep -q "Hell difficulty and Zed may not work" "$LOGD/dsload_status.json" && log | grep -q "saves: mods off: 3 listed world(s) a save_dependent mod marks as its own (hellmod+zmod)"'
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_BUILD=test)
check "pin equal to the copy: modules load" 'log | grep -q "floor-logger 1.0.0: loaded" && grep -q "\"pinned_build\":\"test\"" "$LOGD/dsload_status.json"'

# tutorial progress (dsl_saves.c dsl_saves_tutorial_import, owner 2026-10-20): the normal game's OutGame.json has hints /
# tutorials the modded profile lacks. Break caught: advanced players get every tutorial notice again in the modded game
# (the starters copy OutGame.json on the first start only), or the import loses the modded file's other progress, removes
# a key, or writes the normal game's file.
print "== T8 tutorial progress of the normal game comes into the modded profile"
mkdir -p "$OUT/stock/Saves" "$OUT/mdata"
print -r -- '{"TutorialSaveData":{"OccurredConditions":["tutorial.condition.A","tutorial.condition.B","tutorial.condition.C"],"CompletedTutorials":["tutorial.complete.Hunger","tutorial.complete.Tooltip"]},"ItemObtainedSaveData":{"ObtainedItems":["ITEM_X"]},"CreditRollSaveData":{"PlayedRevisions":[]},"DifficultyUnlockSaveData":{"IsDownfallUnlocked":false}}' > "$OUT/stock/OutGame.json"
print -r -- '{"TutorialSaveData":{"OccurredConditions":["tutorial.condition.B","tutorial.condition.ModOnly"],"CompletedTutorials":null},"ItemObtainedSaveData":{"ObtainedItems":["ITEM_Y","ITEM_\"q\""]},"CreditRollSaveData":{"PlayedRevisions":[3]},"DifficultyUnlockSaveData":{"IsDownfallUnlocked":true}}' > "$OUT/mdata/OutGame.json"
SSHA=$(shasum -a 256 "$OUT/stock/OutGame.json")
tut() { run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSML_DATA="$OUT/mdata" DSML_GAME_SAVES="$OUT/stock/Saves" >/dev/null; }
tut
check "modded OutGame.json = union of tutorial keys, its own progress kept, normal game's file untouched" '/usr/bin/python3 -c "
import json,sys; d=json.load(open(sys.argv[1])); t=d[\"TutorialSaveData\"]
assert t[\"OccurredConditions\"]==[\"tutorial.condition.B\",\"tutorial.condition.ModOnly\",\"tutorial.condition.A\",\"tutorial.condition.C\"], t
assert t[\"CompletedTutorials\"]==[\"tutorial.complete.Hunger\",\"tutorial.complete.Tooltip\"], t
assert d[\"ItemObtainedSaveData\"][\"ObtainedItems\"]==[\"ITEM_Y\",\"ITEM_\\\"q\\\"\"] and d[\"CreditRollSaveData\"][\"PlayedRevisions\"]==[3] and d[\"DifficultyUnlockSaveData\"][\"IsDownfallUnlocked\"] is True, d
" "$OUT/mdata/OutGame.json" && [[ "$(shasum -a 256 "$OUT/stock/OutGame.json")" == "$SSHA" ]] && log | grep -q "tutorial: brought 2 seen hint(s) and 2 finished tutorial(s)"'

print "== T1g Update 4 (27498443): retired native fixes (gcd-cdr, sound-fix) never load and existing worlds load cleanly"
print "    { \"$UUID\", \"27498443\" }," > "$OUT/gen/test_builds.inc"
$CC -O2 -Wall -DDSL_TEST -I"$OUT/gen" -I"$L/src" -dynamiclib -framework CoreFoundation -framework CoreGraphics -lobjc -install_name @rpath/dsload.dylib -o "$FW/dsload.dylib" \
  "$L"/src/{dsl_main,dsl_engine,dsl_il2cpp,dsl_json,dsl_util,dsl_world,dsl_saves,dsl_cloud,dsl_soft,dsl_ui,dsl_reg,dsl_rows,dsl_view,dsl_update,dsl_whatsnew,dsl_sig,dsl_sig_mc,dsl_hostmods,dsl_fastboot,dsl_settings,dsl_moddata,dsl_events,dsl_crash,dsl_bugrep,dsl_bugrep_fmt,dsl_scrub,dsl_scrub_names}.c "$L"/start/mac/dsl_start_mac.c "$L"/start/mac/dsl_update_mac.c "$L"/start/mac/dsl_soft_mac.c "$L"/start/mac/dsl_quiet_mac.c "$L"/start/mac/dsl_bie_mac.c "$L"/start/mac/dsl_notch_mac.m -fobjc-arc -framework AppKit -Wl,-U,_dsl_win_init -Wl,-U,_dsl_win_open -Wl,-U,_dsl_win_close -Wl,-U,_dsl_win_is_open -Wl,-U,_dsl_win_frame -Wl,-U,_dsl_win_open_world -Wl,-U,_dsl_win_open_newgame -Wl,-U,_dsl_win_relang && codesign -f -s - "$FW/dsload.dylib" 2>/dev/null
OM4="$OUT/mods_u4"; mkdir -p "$OM4"
print -r -- '{"enabled":["gcd-cdr","sound-fix"],"order":["gcd-cdr","sound-fix"]}' > "$OM4/profile.json"
print -r -- '{"world":null,"modset":"vanilla","rule":"mods","worlds":{"11111111-1111-1111-1111-111111111111":"gcd-cdr","22222222-2222-2222-2222-222222222222":"gcd-cdr+sound-fix"}}' > "$OUT/session_u4.json"
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSL_MODS_DIR="$OM4" DSL_PROFILE="$OM4/profile.json" DSML_SESSION="$OUT/session_u4.json" DSML_MODSET=vanilla)
check "Update 4 worlds saved with gcd-cdr / sound-fix load cleanly when those mods are no longer bundled" '[[ "$r" == *"WORLD save1_state=0 save2_state=0 cancels=0"* ]] && log | grep -q "world check: save1 (world 11111111-1111-1111-1111-111111111111) uses this mod set: allowed" && log | grep -q "world check: save2 (world 22222222-2222-2222-2222-222222222222) uses this mod set: allowed"'
mkdir -p "$OM4/gcd-cdr"
print -r -- '{"id":"gcd-cdr","version":"0.1.9","kind":"code","api":2,"category":"fix","scope":"gameplay","game_builds":["27498443"]}' > "$OM4/gcd-cdr/mod.json"
$CC -O0 -DMODE=3 -I"$L/sdk" -dynamiclib -o "$OM4/gcd-cdr/gcd-cdr.dylib" mods_src/testmod.c && codesign -f -s - "$OM4/gcd-cdr/gcd-cdr.dylib" 2>/dev/null
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib" DSL_MODS_DIR="$OM4" DSL_PROFILE="$OM4/profile.json" DSML_SESSION="$OUT/session_u4.json" DSML_MODSET=vanilla)
check "manually dropped gcd-cdr on Update 4 is refused as fixed natively and worlds still load" '[[ "$r" == *"WORLD save1_state=0 save2_state=0 cancels=0"* ]] && log | grep -q "gcd-cdr: fixed natively in game build 27498443: not loaded" && ! log | grep -q "gcd-cdr 0.1.9: loaded"'

print "== T5 unknown build: loader inactive"
print "" > "$OUT/gen/test_builds.inc"
$CC -O2 -I"$OUT/gen" -I"$L/src" -dynamiclib -framework CoreFoundation -framework CoreGraphics -lobjc -o "$FW/dsload.dylib" "$L"/src/{dsl_main,dsl_engine,dsl_il2cpp,dsl_json,dsl_util,dsl_world,dsl_saves,dsl_cloud,dsl_soft,dsl_ui,dsl_reg,dsl_rows,dsl_view,dsl_update,dsl_whatsnew,dsl_sig,dsl_sig_mc,dsl_hostmods,dsl_fastboot,dsl_settings,dsl_moddata,dsl_events,dsl_crash,dsl_bugrep,dsl_bugrep_fmt,dsl_scrub,dsl_scrub_names}.c "$L"/start/mac/dsl_start_mac.c "$L"/start/mac/dsl_update_mac.c "$L"/start/mac/dsl_soft_mac.c "$L"/start/mac/dsl_quiet_mac.c "$L"/start/mac/dsl_bie_mac.c "$L"/start/mac/dsl_notch_mac.m -fobjc-arc -framework AppKit -Wl,-U,_dsl_win_init -Wl,-U,_dsl_win_open -Wl,-U,_dsl_win_close -Wl,-U,_dsl_win_is_open -Wl,-U,_dsl_win_frame -Wl,-U,_dsl_win_open_world -Wl,-U,_dsl_win_open_newgame -Wl,-U,_dsl_win_relang && codesign -f -s - "$FW/dsload.dylib" 2>/dev/null
r=$(run DYLD_INSERT_LIBRARIES="$FW/dsload.dylib")
check "nothing hooked, game runs, says why" '[[ "$r" == *"orig_safe=2"* && "$r" == *"dsload: The game was updated"* ]] && log | grep -q "unknown GameAssembly build" && ! log | grep -q hooked && grep -q "\"active\":false,\"reason\":\"unknown_build\"" "$LOGD/dsload_status.json"'

print "== T7 BepInEx.cfg: console off, disk log and player settings kept (src/dsl_bie_cfg.h)"
$CC -O2 -Wall -I"$L/src" bie/cfg_console_test.c -o "$OUT/cfg_console_test" && "$OUT/cfg_console_test" bie/BepInEx.be788.cfg > "$OUT/cfg_console.txt"; rc=$?
check "BepInEx.cfg console setting" '(( rc == 0 )) && grep -q PASS "$OUT/cfg_console.txt"'
(( rc == 0 )) || cat "$OUT/cfg_console.txt"

print "== T9 Steam Cloud backup of the modded saves (cloud/run.sh: fake cloud folder; mod worlds never synced)"
zsh cloud/run.sh > "$OUT/cloud.txt" 2>&1; rc=$?
check "cloud backup host test" '(( rc == 0 )) && grep -q "^== [0-9]* ok, 0 failed" "$OUT/cloud.txt"'
(( rc == 0 )) || grep -v "^ok " "$OUT/cloud.txt"

print "== T10 test launches never fail on the priority call (lead task 12: SubprocessError(preexec_fn) hit ~38 gate checks)"
bare=$(grep -rln --include='*.py' "preexec_fn=lambda: os.nice" "$L/test" 2>/dev/null)
check "no bare os.nice preexec_fn in loader/test (use _soft_nice)" '[[ -z "$bare" ]]'
[[ -z "$bare" ]] || print -l $bare

print "== T12 native modules never write managed Obj refs into heap objects/arrays without il2cpp_gc_wbarrier_set_field"
raww=$(python3 -c '
import glob, re, sys
root = sys.argv[1]
bad = []
pat = re.compile(r"\bAT\s*\(\s*([^,]+),\s*[^,]+,\s*(?:Obj|void\s*\*)\s*\)\s*=(?!=)\s*(.+)")
for p in sorted(glob.glob(root + "/**/*.c", recursive=True)):
    for n, ln in enumerate(open(p, encoding="utf-8", errors="ignore"), 1):
        m = pat.search(ln)
        if not m: continue
        target, rhs = m.group(1).strip(), m.group(2).strip()
        if rhs.startswith(("NULL", "0;")): continue
        if target == "p" and p.endswith("locked_slots.c"): continue  # stack-local IA struct passed by value to List.Add
        bad.append(f"{p}:{n}: {ln.strip()}")
print("\n".join(bad))
' "$L/modules")
check "no raw AT(..., Obj) = heap writes in loader/modules (use il2cpp_gc_wbarrier_set_field)" '[[ -z "$raww" ]]'
[[ -z "$raww" ]] || print -r -- "$raww"

print "== $pass passed, $fails failed (output $OUT)"
exit $fails
