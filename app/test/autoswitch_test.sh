#!/bin/zsh
# app/test/autoswitch_test.sh - host test for auto-switch in app/stub/ds_modded.c (game_copy).
# Verifies:
#   - Stay pinned on copy.json when Steam has an unsupported build (not in DSL_BUILDS)
#   - Stay pinned when Steam is mid-update (StateFlags != 4 or TargetBuildID != buildid)
#   - Stay pinned when any enabled mod in active.json does not support Steam's build (or lacks its mac-arm64 table)
#   - Stay pinned when a game of this install is currently running (run.lock held)
#   - Switch via dsml-helper prepare and update copy.json when Steam has a supported build and all enabled mods
#     support it (including via secondary Steam library in libraryfolders.vdf), keeping games/25846389/ intact.
# Host only: no real game, no real Steam, fake HOME, fake dsml-helper.
set -u
HERE="${0:A:h}"; REPO="${HERE:h:h}"; L="$REPO/loader"
T="$REPO/test_env/autoswitch-$(date +%Y%m%d-%H%M%S)-$$"; mkdir -p "$T/gen"
CC=(nice -n 19 clang -arch arm64 -O1 -Wall -mmacosx-version-min=11.0)
fails=0; pass=0
check() { if eval "$2"; then print "PASS $1"; pass=$((pass+1)); else print "FAIL $1"; fails=$((fails+1)); fi }

# Compile stub with a second supported test build ("99999999") in DSL_BUILDS
print -r -- '    { "00000000-0000-0000-0000-000000009999", "99999999" },' > "$T/gen/test_builds.inc"
APP="$T/app/Dungeon Settlers Modded.app"; AM="$APP/Contents/Resources/dsml/mods"
mkdir -p "$APP/Contents/MacOS" "$AM"
$CC -DDSL_TEST -framework CoreFoundation -I"$T/gen" -I"$L/src" -o "$APP/Contents/MacOS/DS Modded" "$REPO/app/stub/ds_modded.c" || exit 2
print kit-autoswitch-test > "$APP/Contents/Resources/dsml/VERSION"

# Fake dsml-helper: logs invocations and creates ROOT/games/<build>/play-modded/DungeonSettlers.app
cat > "$APP/Contents/MacOS/dsml-helper" <<'SH'
#!/bin/zsh
set -e
[[ $1 == prepare ]] || { print "ERROR unexpected subcommand $1"; exit 2; }
shift; ROOT=""
while (( $# >= 2 )); do
  [[ $1 == --root ]] && ROOT=$2
  shift 2
done
[[ -n $ROOT ]] || { print "ERROR missing --root"; exit 2; }
print -r -- "CALLED prepare $ROOT" >> "$ROOT/helper_calls.log"
B="${FAKE_STEAM_BUILD:?}"
P="$ROOT/games/$B/play-modded/DungeonSettlers.app"
mkdir -p "$P/Contents/MacOS"
: > "$P/Contents/MacOS/Dungeon Settlers"
print -r -- "BUILD $B"
print -r -- "PLAY $P"
SH
chmod +x "$APP/Contents/MacOS/dsml-helper"

write_acf() {  # write_acf <steam_lib> <buildid> <stateflags> [targetbuildid]
  local lib=$1 bid=$2 fl=$3 tgt=${4:-$2}
  mkdir -p "$lib/steamapps/common/Dungeon Settlers/DungeonSettlers.app/Contents/MacOS"
  cat > "$lib/steamapps/appmanifest_2798330.acf" <<ACF
"AppState"
{
	"appid"		"2798330"
	"name"		"Dungeon Settlers"
	"StateFlags"		"$fl"
	"installdir"		"Dungeon Settlers"
	"buildid"		"$bid"
	"TargetBuildID"		"$tgt"
	"InstalledDepots"
	{
		"2798332"
		{
			"buildid"		"11111111"
		}
	}
}
ACF
}

# Seed a fake root pinned to 25846389 with mods installed in loader/mods
setup_case() {  # setup_case <name> <active_json>
  local c=$1 act=$2
  CDIR="$T/$c"; FH="$CDIR/home"; R="$CDIR/root"; SLOG="$FH/Library/Logs/DungeonSettlersModded.log"
  OLD_APP="$R/games/25846389/play-modded/DungeonSettlers.app"
  mkdir -p "$FH/Library/Logs" "$OLD_APP/Contents/MacOS" "$R/profiles/modded/data/Mods" "$R/loader/mods"
  : > "$OLD_APP/Contents/MacOS/Dungeon Settlers"
  print -r -- "keep-25846389" > "$R/games/25846389/sentinel.txt"
  print -r -- kit-autoswitch-test > "$R/loader/VERSION"
  print -r -- "{\"build\": \"25846389\", \"app\": \"$OLD_APP\", \"ident\": \"1\"}" > "$R/profiles/modded/copy.json"
  print -r -- "$act" > "$R/profiles/modded/data/Mods/active.json"
  # mod-dual: supports 25846389 and 99999999
  mkdir -p "$R/loader/mods/mod-dual"
  print -r -- '{"id":"mod-dual","version":"1.0.0","kind":"code","game_builds":["25846389","99999999"]}' > "$R/loader/mods/mod-dual/mod.json"
  # mod-old: only supports 25846389
  mkdir -p "$R/loader/mods/mod-old"
  print -r -- '{"id":"mod-old","version":"1.0.0","kind":"code","game_builds":["25846389"]}' > "$R/loader/mods/mod-old/mod.json"
  # mod-tbl-ok: supports both + has mac-arm64 table file for both
  mkdir -p "$R/loader/mods/mod-tbl-ok/rva"
  : > "$R/loader/mods/mod-tbl-ok/rva/25846389_mac.tsv"
  : > "$R/loader/mods/mod-tbl-ok/rva/99999999_mac.tsv"
  print -r -- '{"id":"mod-tbl-ok","version":"1.0.0","kind":"code","game_builds":["25846389","99999999"],"tables":{"25846389":{"mac-arm64":"rva/25846389_mac.tsv"},"99999999":{"mac-arm64":"rva/99999999_mac.tsv"}}}' > "$R/loader/mods/mod-tbl-ok/mod.json"
  # mod-tbl-miss: lists 99999999 in game_builds but lacks mac-arm64 table for 99999999
  mkdir -p "$R/loader/mods/mod-tbl-miss/rva"
  : > "$R/loader/mods/mod-tbl-miss/rva/25846389_mac.tsv"
  print -r -- '{"id":"mod-tbl-miss","version":"1.0.0","kind":"code","game_builds":["25846389","99999999"],"tables":{"25846389":{"mac-arm64":"rva/25846389_mac.tsv"}}}' > "$R/loader/mods/mod-tbl-miss/mod.json"
  # mod-bie: build-agnostic bepinex mod (no game_builds)
  mkdir -p "$R/loader/mods/mod-bie"
  print -r -- '{"id":"mod-bie","version":"1.0.0","kind":"bepinex"}' > "$R/loader/mods/mod-bie/mod.json"
}

run_stub() {  # run_stub <fake_steam_build>
  env -i HOME="$FH" PATH=/usr/bin:/bin DSMODDED_DRY_RUN=1 DSMODDED_ROOT="$R" DSMP_NO_DIALOG=1 DSMODDED_NO_STEAM=1 \
    FAKE_STEAM_BUILD="$1" "$APP/Contents/MacOS/DS Modded" > "$CDIR/stub.out" 2>&1
}
cj_build() { /usr/bin/python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["build"])' "$R/profiles/modded/copy.json"; }

print "== 1. Unsupported Steam build (not in DSL_BUILDS): stay pinned"
setup_case unsupported '{"enabled":["mod-dual"],"order":["mod-dual"]}'
write_acf "$FH/Library/Application Support/Steam" 88888888 4
run_stub 88888888
check "unsupported build stays pinned on 25846389, helper not called" \
  '[[ $(cj_build) == 25846389 && ! -e "$R/helper_calls.log" ]] && grep -qxF "ENV DSML_BUILD=25846389" "$CDIR/stub.out" && grep -q "Steam has build 88888888 (not supported by this kit): staying pinned on 25846389" "$SLOG"'

print "== 2. Supported Steam build while Steam is updating (StateFlags != 4 or TargetBuildID != buildid): stay pinned"
setup_case updating_flags '{"enabled":["mod-dual"],"order":["mod-dual"]}'
write_acf "$FH/Library/Application Support/Steam" 99999999 1026
run_stub 99999999
check "StateFlags=1026 stays pinned on 25846389" \
  '[[ $(cj_build) == 25846389 && ! -e "$R/helper_calls.log" ]] && grep -q "not ready (StateFlags=1026" "$SLOG"'

setup_case updating_target '{"enabled":["mod-dual"],"order":["mod-dual"]}'
write_acf "$FH/Library/Application Support/Steam" 99999999 4 77777777
run_stub 99999999
check "TargetBuildID!=buildid stays pinned on 25846389" \
  '[[ $(cj_build) == 25846389 && ! -e "$R/helper_calls.log" ]] && grep -q "not ready (StateFlags=4, buildid=99999999, TargetBuildID=77777777)" "$SLOG"'

print "== 3. Supported Steam build, but an enabled mod lacks support: stay pinned"
setup_case mod_blocker '{"enabled":["mod-dual","mod-old"],"order":["mod-dual","mod-old"]}'
write_acf "$FH/Library/Application Support/Steam" 99999999 4
run_stub 99999999
check "unsupported enabled mod stays pinned on 25846389 and names blocker" \
  '[[ $(cj_build) == 25846389 && ! -e "$R/helper_calls.log" ]] && grep -q "enabled mod mod-old does not support it: staying pinned on 25846389" "$SLOG"'

print "== 4. Supported Steam build, enabled mod lacks mac-arm64 table: stay pinned"
setup_case table_blocker '{"enabled":["mod-dual","mod-tbl-miss"],"order":["mod-dual","mod-tbl-miss"]}'
write_acf "$FH/Library/Application Support/Steam" 99999999 4
run_stub 99999999
check "missing mac-arm64 table stays pinned on 25846389" \
  '[[ $(cj_build) == 25846389 && ! -e "$R/helper_calls.log" ]] && grep -q "enabled mod mod-tbl-miss does not support it: staying pinned on 25846389" "$SLOG"'

print "== 5. Supported Steam build, all enabled mods support it (disabled mod-old ignored): auto-switch and keep old copy"
setup_case switch_ok '{"enabled":["mod-dual","mod-tbl-ok","mod-bie"],"order":["mod-dual","mod-tbl-ok","mod-bie"]}'
write_acf "$FH/Library/Application Support/Steam" 99999999 4
run_stub 99999999
check "switches copy.json and DSML_BUILD to 99999999 via dsml-helper prepare" \
  '[[ $(cj_build) == 99999999 && $(wc -l < "$R/helper_calls.log") -eq 1 ]] && grep -qxF "ENV DSML_BUILD=99999999" "$CDIR/stub.out" && grep -q "Steam updated 25846389 -> 99999999" "$SLOG"'
check "old games/25846389/ folder stays intact" \
  '[[ -f "$R/games/25846389/sentinel.txt" && -f "$OLD_APP/Contents/MacOS/Dungeon Settlers" ]]'
run_stub 99999999
check "second run on 99999999 stays pinned without calling dsml-helper again" \
  '[[ $(cj_build) == 99999999 && $(wc -l < "$R/helper_calls.log") -eq 1 ]]'

print "== 6. Running game (run.lock held): stay pinned even on supported Steam build"
setup_case running_lock '{"enabled":["mod-dual"],"order":["mod-dual"]}'
write_acf "$FH/Library/Application Support/Steam" 99999999 4
mkdir -p "$R/update"
/usr/bin/python3 -c '
import fcntl, os, subprocess, sys
fd = os.open(sys.argv[1], os.O_RDWR | os.O_CREAT, 0o644)
fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
env = {"HOME": sys.argv[2], "PATH": "/usr/bin:/bin", "DSMODDED_DRY_RUN": "1", "DSMODDED_ROOT": sys.argv[3],
       "DSMP_NO_DIALOG": "1", "DSMODDED_NO_STEAM": "1", "FAKE_STEAM_BUILD": "99999999"}
r = subprocess.run([sys.argv[4]], env=env, capture_output=True, text=True)
open(sys.argv[5], "w").write(r.stdout + r.stderr)
os.close(fd)
sys.exit(r.returncode)
' "$R/update/run.lock" "$FH" "$R" "$APP/Contents/MacOS/DS Modded" "$CDIR/stub.out"
check "running game stays pinned on 25846389" \
  '[[ $(cj_build) == 25846389 && ! -e "$R/helper_calls.log" ]] && grep -qxF "ENV DSML_BUILD=25846389" "$CDIR/stub.out"'

print "== 7. Secondary Steam library via libraryfolders.vdf: auto-switch works"
setup_case second_lib '{"enabled":["mod-dual"],"order":["mod-dual"]}'
LIB2="$CDIR/steam_lib2"
write_acf "$LIB2" 99999999 4
mkdir -p "$FH/Library/Application Support/Steam/steamapps"
cat > "$FH/Library/Application Support/Steam/steamapps/libraryfolders.vdf" <<VDF
"libraryfolders"
{
	"0"
	{
		"path"		"$FH/Library/Application Support/Steam"
	}
	"1"
	{
		"path"		"$LIB2"
		"apps"
		{
			"2798330"		"1"
		}
	}
}
VDF
run_stub 99999999
check "secondary library detected, switches to 99999999, keeps games/25846389/" \
  '[[ $(cj_build) == 99999999 && $(wc -l < "$R/helper_calls.log") -eq 1 && -f "$R/games/25846389/sentinel.txt" ]] && grep -qxF "ENV DSML_BUILD=99999999" "$CDIR/stub.out"'

print "== $pass passed, $fails failed (files in $T)"
exit $(( fails > 0 ))
