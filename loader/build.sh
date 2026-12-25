#!/bin/zsh
# Build the loader and the modules. Output:
#   build/dsload.dylib                    the loader (injected first with DYLD_INSERT_LIBRARIES)
#   build/mods/multiplayer/               multiplayer module (pinned ds_multiplayer commit, mp_pin.txt; minus rig_main.c + rig_hook.c)
#   build/mods/gcd-cdr/                   GCD-uses-cooldown-reduction module
#   build/mods/floor-logger/              the owner's API 1 example plugin, binary copied unchanged from ~/DungeonSettlersMods/mods
# Nothing outside this folder is written. Never overwrites a mapped dylib (mv of a new file).
set -e; set -o pipefail; cd "${0:A:h}"; L="$PWD"
mkdir -p build/mods
CF=(-O2 -Wall -Wno-unused-function -mmacosx-version-min=12.0 -ffile-prefix-map=$HOME=/src -DDSL_RELEASE=\"$(head -1 ../RELEASE)\")   # release number players see
MAC_ONLY_ON=0; [[ -n ${MAC_ONLY:-} && ${MAC_ONLY:-0} != 0 ]] && MAC_ONLY_ON=1
ARM64_ONLY=0; (( MAC_ONLY_ON )) && ARM64_ONLY=1
[[ -n ${DSL_ARM64_ONLY:-} && ${DSL_ARM64_ONLY:-0} != 0 ]] && ARM64_ONLY=1
ARCH_FLAGS=(-arch arm64 -arch x86_64); (( ARM64_ONLY )) && ARCH_FLAGS=(-arch arm64)
put() { codesign -f -s - "$1.tmp" 2>/dev/null; mv -f "$1.tmp" "$1"; }

# The slow steps (loader, multiplayer, custom-modes, Hell deltas, address check) run again only when something changed: build/obj/<name>.key
# holds the sha256 of what goes in (this script, the compiler, the flags, the content of every input file; never file times) and
# of what came out (a swapped or damaged output is made again). keep writes it last, so a failed step leaves no key.
# To build everything again: move build/obj away.
mkdir -p build/obj; TOOLS="$L|$(clang --version)|$(xcrun --show-sdk-version)|$(shasum -a 256 < build.sh)"
key() { local t=$1; shift; KEY=$({ print -r -- "$TOOLS|$t"; shasum -a 256 -- "$@"; } | shasum -a 256); }          # <flags> <input files>
outsum() { shasum -a 256 -- "$@" 2>/dev/null </dev/null | shasum -a 256; }
same() { local k=build/obj/$1.key; shift; [[ -f $k && "$(<$k)" == "$KEY $(outsum "$@")" ]]; }                    # <name> <output files>
keep() { local k=build/obj/$1.key; shift; print -r -- "$KEY $(outsum "$@")" > $k.tmp; mv -f $k.tmp $k; }
compile() { local o=$1 s=(${(f)"$(cat)"}); shift; mkdir -p $o/${^s:h}; print -rl -- $s | xargs -P ${JOBS:-4} -I{} nice -n 19 clang "$@" -c {} -o $o/{}.o; }   # <object folder> <flags>, sources on stdin

# the kit entry of this release from CHANGELOG.md, built into the loader (the What's new window, src/dsl_whatsnew.c)
mkdir -p build/gen && python3 ../tools/changelog/changelog.py cheader --file ../CHANGELOG.md --version "$(head -1 ../RELEASE)" --out build/gen/dsl_whatsnew_data.h
UISRC=(ui/*.c(N))                                   # Mods window (lane L2), when present
WEAKU=(); for w in dsl_win_init dsl_win_open dsl_win_close dsl_win_is_open dsl_win_frame dsl_win_open_world dsl_win_open_newgame dsl_win_relang; do WEAKU+=(-Wl,-U,_$w); done   # weak, defined by loader/ui
LSRC=(src/dsl_main.c src/dsl_engine.c src/dsl_il2cpp.c src/dsl_json.c src/dsl_util.c src/dsl_world.c src/dsl_saves.c src/dsl_cloud.c src/dsl_soft.c src/dsl_ui.c src/dsl_reg.c src/dsl_rows.c src/dsl_view.c src/dsl_update.c src/dsl_whatsnew.c src/dsl_sig.c src/dsl_sig_mc.c src/dsl_hostmods.c src/dsl_fastboot.c src/dsl_settings.c src/dsl_moddata.c src/dsl_events.c src/dsl_crash.c src/dsl_bugrep.c src/dsl_bugrep_fmt.c src/dsl_scrub.c src/dsl_scrub_names.c $UISRC start/mac/dsl_start_mac.c start/mac/dsl_update_mac.c start/mac/dsl_soft_mac.c start/mac/dsl_quiet_mac.c start/mac/dsl_bie_mac.c start/mac/dsl_notch_mac.m)
LF=($ARCH_FLAGS $CF ${=EXTRA_CFLAGS} -Isrc -Ibuild/gen -fobjc-arc)
key "$LF" src/**/*(.) ui/*(.N) start/mac/*(.) sdk/*(.) build/gen/dsl_whatsnew_data.h
if same loader build/dsload.dylib; then echo "reused build/dsload.dylib"
else
  print -rl -- $LSRC | compile build/obj/loader $LF
  nice -n 19 clang $LF -dynamiclib -framework AppKit -framework CoreFoundation -framework CoreGraphics -lobjc $WEAKU -install_name @rpath/dsload.dylib -o build/dsload.dylib.tmp build/obj/loader/${^LSRC}.o
  put build/dsload.dylib; keep loader build/dsload.dylib; echo "built build/dsload.dylib"
fi
[[ -n "$LOADER_ONLY" ]] && exit 0

# multiplayer: built from ONE pinned ds_multiplayer commit (mp_pin.txt, or MP_PIN=<commit/tag>), never a hand copy.
# The tree is exported read-only with `git archive` into build/pin/<sha>/; the source list is read from that tree's own
# src/build.sh (its dsrig.dylib list minus rig_main.c + rig_hook.c, which modules/multiplayer/mp_module.c replaces).
# det_ranges.tsv is game-derived (not in git): MP_DET_RANGES, else ~/ds_multiplayer/build/det_ranges.tsv.
MP_REPO=${MP_REPO:-$HOME/ds_multiplayer}; MP_PIN=${MP_PIN:-$(head -1 mp_pin.txt)}
SHA=$(git -C $MP_REPO rev-parse --verify "$MP_PIN^{commit}") || { echo "mp pin $MP_PIN not found in $MP_REPO" >&2; exit 1; }
V=build/pin/$SHA; M=build/mods/multiplayer; mkdir -p $M build/pin
if [[ ! -f $V/src/build.sh ]]; then
  ex=(src win/math); for d in custom sdk rva tools/rv_gate.py win/port; do git -C $MP_REPO cat-file -e $SHA:$d 2>/dev/null && ex+=($d); done   # Custom Modes (M4 split), address tables + their gate when the tree has them
  mkdir -p $V.tmp; git -C $MP_REPO archive $SHA $ex | tar -x -C $V.tmp; mv $V.tmp $V
fi
if [[ ! -f $V/win/math/build/libdsmath_arm64.a ]]; then        # arm64 part of win/math/build_math.sh
  (cd $V/win/math && mkdir -p build/obj_arm64 && for f in musl/*.c; do nice -n 19 clang -arch arm64 -mmacosx-version-min=12.0 -O2 -std=gnu11 \
     -D_USE_MATH_DEFINES -ffp-contract=off -fno-fast-math -U__FP_FAST_FMA -U__FP_FAST_FMAF -Ishim -Imusl -include dsm_rename.h -w -c $f -o build/obj_arm64/${f:t:r}.o; done \
   && ar rcs build/libdsmath_arm64.a build/obj_arm64/*.o)
fi
mpsrc=(${(f)"$(python3 - $V/src/build.sh <<'PY'
import re, sys
t = open(sys.argv[1]).read(); t = t[t.index('clang'):t.index('codesign')].replace('\\\n', ' ')
for w in t.split():
    if w.endswith('.c') and w not in ('rig_main.c', 'rig_hook.c') and not w.startswith('-'):
        print(w)
PY
)"})
(( ${#mpsrc} > 10 )) || { echo "cannot read the source list of $V/src/build.sh" >&2; exit 1; }
srcs=(); for f in $mpsrc; do srcs+=($V/src/$f); done
srcs=(modules/multiplayer/mp_module.c $srcs)
MF=(-arch arm64 $CF -D_DARWIN_C_SOURCE -Isdk -I$V/src -I$V/win/math -DDSMATH_DEFAULT_ON=1)
key "$MF" $V/**/*(.) sdk/*(.) modules/multiplayer/*.[ch]
if ! same multiplayer $M/multiplayer.dylib; then
  print -rl -- $srcs | compile build/obj/multiplayer $MF
  nice -n 19 clang $MF -dynamiclib -framework AppKit -framework CoreGraphics -framework CoreFoundation -install_name @rpath/multiplayer.dylib \
    -o $M/multiplayer.dylib.tmp build/obj/multiplayer/${^srcs}.o $V/win/math/build/libdsmath_arm64.a -lz
  put $M/multiplayer.dylib; keep multiplayer $M/multiplayer.dylib
fi
if [[ -n ${MP_BUILDS:-} ]]; then
  MBUILDS=(${=MP_BUILDS//,/ })
else
  MBUILDS=($(python3 -c 'import json,sys; print(" ".join(json.load(open(sys.argv[1])).get("game_builds") or ["25846389"]))' modules/multiplayer/mod.json))
fi
DR=${MP_DET_RANGES:-$MP_REPO/build/det_ranges.tsv}
cp $DR $M/det_ranges.tsv.tmp; mv -f $M/det_ranges.tsv.tmp $M/det_ranges.tsv
DR_DIR=${DR:h}
for b in $MBUILDS; do
  if [[ -f $DR_DIR/det_ranges_${b}.tsv ]]; then
    cp $DR_DIR/det_ranges_${b}.tsv $M/det_ranges_${b}.tsv.tmp
    mv -f $M/det_ranges_${b}.tsv.tmp $M/det_ranges_${b}.tsv
  fi
done
cp modules/multiplayer/mod.json $M/mod.json
if [[ -d $V/rva ]]; then       # address tables of other game versions (src/rig_rv.c)
  mkdir -p $M/rva
  if (( MAC_ONLY_ON )); then rvas=($V/rva/*_mac*.tsv(N)); else rvas=($V/rva/*.tsv(N)); fi
  (( ${#rvas} )) && cp $rvas $M/rva/
fi
print -r -- "$SHA" > $M/PINNED_COMMIT
zsh modules/copy_lang.sh $MP_REPO $SHA $M                          # its translations (repo lang/*.json) when the pin has them
# the hub / PvP map files next to the module, as modules/build_mods.sh puts them in what ships (ds_multiplayer maps/README.md:
# not in git): without them every hub test on this build fails on "no map" (bringcards_pair through HM_BUILD, 2026-10-25)
MAPS=${MP_MAPS:-$MP_REPO/maps}
for b in $MBUILDS; do
  for k in hub base; do
    if [[ -f $MAPS/${k}_$b.json ]]; then
      cp $MAPS/${k}_$b.json $M/${k}_$b.json.tmp
      mv -f $M/${k}_$b.json.tmp $M/${k}_$b.json
    else
      echo "multiplayer: map file $MAPS/${k}_$b.json missing: hub tests on build $b fail on \"no map\"" >&2
    fi
  done
done
echo "built $M from ds_multiplayer $SHA (${#mpsrc} files)"
# custom-modes: its own repo (github.com/AmfiLogos/ds_custommodes), ONE pinned commit (cm_pin.txt, or CM_PIN=<commit/tag>),
# exported read-only into build/cmpin/<sha>/; headers from the multiplayer pin above (MP_SRC). CM_REPO = a local clone.
CM_REPO=${CM_REPO:-$HOME/ds_custommodes}; CM_PIN=${CM_PIN:-$(head -1 cm_pin.txt)}
CSHA=$(git -C $CM_REPO rev-parse --verify "$CM_PIN^{commit}") || { echo "cm pin $CM_PIN not found in $CM_REPO" >&2; exit 1; }
CV=build/cmpin/$CSHA
if [[ ! -f $CV/build_module.sh ]]; then mkdir -p $CV.tmp; git -C $CM_REPO archive $CSHA | tar -x -C $CV.tmp; mv $CV.tmp $CV; fi
# every game address of multiplayer + Custom Modes' mp part through rv() (the pin's tools/rv_gate.py, when it has one)
cmtree=($CV/**/*(.)); cmtree=(${cmtree:#$CV/build/*})                  # without its own objects
key "" $V/**/*(.) $cmtree modules/multiplayer/*.[ch]
if [[ -f $V/tools/rv_gate.py ]] && ! same rv_gate; then
  python3 $V/tools/rv_gate.py --cm $CV modules/multiplayer/mp_module.c > /dev/null || { python3 $V/tools/rv_gate.py --cm $CV modules/multiplayer/mp_module.c >&2; exit 1; }
  keep rv_gate
fi
# every hook of the loader + official mods is in docs/hooks.json (the list for other mod makers, attached to each release)
python3 ../tools/hooks/hooklist.py check --mp $V --cm $CV || { echo "hook list gate: run python3 tools/hooks/hooklist.py gen and commit docs/hooks.json + docs/hooks.tsv" >&2; exit 1; }
C=build/mods/custom-modes; mkdir -p $C
key "" $cmtree ${DS_WIKI_SITE:-$HOME/dungeonsettlersdb/site}/assets/img/tour/sg-dps-map.png(N) $V/src/**/*(.) sdk/*(.)   # + the picture it copies
if ! same custom-modes $C/**/*(.N); then
  OUT=$PWD/$C SDK=$PWD/sdk MP_SRC=$PWD/$V/src zsh $CV/build_module.sh
  zsh modules/copy_lang.sh $CV - $C                                 # its translations (repo lang/*.json) when the pin has them
  keep custom-modes $C/**/*(.N)
fi
echo "built build/mods/custom-modes from ds_custommodes $CSHA"

# gcd-cdr
G=build/mods/gcd-cdr; mkdir -p $G/rva
nice -n 19 clang -arch arm64 $CF -Isdk -dynamiclib -install_name @rpath/gcd-cdr.dylib -o $G/gcd-cdr.dylib.tmp modules/gcd-cdr/gcd_cdr.c
put $G/gcd-cdr.dylib
cp modules/gcd-cdr/mod.json $G/
if (( MAC_ONLY_ON )); then cp modules/gcd-cdr/rva/*_mac*.tsv $G/rva/; else cp modules/gcd-cdr/rva/*.tsv $G/rva/; fi
echo "built $G"

# zetu-suite (ZET-U Mod Suite): one source, every hook by il2cpp name (no per-build table)
Z=build/mods/zetu-suite; mkdir -p $Z
nice -n 19 clang -arch arm64 $CF -Isdk -dynamiclib -install_name @rpath/zetu-suite.dylib -o $Z/zetu-suite.dylib.tmp modules/zetu-suite/zetu.c
put $Z/zetu-suite.dylib
cp modules/zetu-suite/mod.json $Z/
echo "built $Z"

# sound-fix (Sound settings fix): one source, every hook by il2cpp name (no per-build table)
S=build/mods/sound-fix; mkdir -p $S
nice -n 19 clang -arch arm64 $CF -Isdk -dynamiclib -install_name @rpath/sound-fix.dylib -o $S/sound-fix.dylib.tmp modules/sound-fix/sound_fix.c
put $S/sound-fix.dylib
cp modules/sound-fix/mod.json $S/
echo "built $S"

# live-hp (Live building HP): one source, every hook by il2cpp name (no per-build table)
LH=build/mods/live-hp; mkdir -p $LH
nice -n 19 clang -arch arm64 $CF -Isdk -dynamiclib -install_name @rpath/live-hp.dylib -o $LH/live-hp.dylib.tmp modules/live-hp/live_hp.c
put $LH/live-hp.dylib
cp modules/live-hp/mod.json $LH/
echo "built $LH"

# multi-bar (Multi-unit view): one source, every hook by il2cpp name (no per-build table)
B=build/mods/multi-bar; mkdir -p $B
nice -n 19 clang -arch arm64 $CF -Isdk -dynamiclib -install_name @rpath/multi-bar.dylib -o $B/multi-bar.dylib.tmp modules/multi-bar/multi_bar.c
put $B/multi-bar.dylib
cp modules/multi-bar/mod.json $B/
echo "built $B"

# weapon-slot (Weapon skill slot): one source, every hook by il2cpp name (no per-build table)
W=build/mods/weapon-slot; mkdir -p $W
nice -n 19 clang -arch arm64 $CF -Isdk -dynamiclib -install_name @rpath/weapon-slot.dylib -o $W/weapon-slot.dylib.tmp modules/weapon-slot/weapon_slot.c
put $W/weapon-slot.dylib
cp modules/weapon-slot/mod.json $W/
echo "built $W"

# locked-slots (Locked Slots): one source, every hook by il2cpp name (no per-build table)
LS=build/mods/locked-slots; mkdir -p $LS
nice -n 19 clang -arch arm64 $CF -Isdk -dynamiclib -install_name @rpath/locked-slots.dylib -o $LS/locked-slots.dylib.tmp modules/locked-slots/locked_slots.c
put $LS/locked-slots.dylib
cp modules/locked-slots/mod.json $LS/
echo "built $LS"

# recruit-passives (Recruit Passives & Icons): one source, every hook by il2cpp name (no per-build table)
RP=build/mods/recruit-passives; mkdir -p $RP
nice -n 19 clang -arch arm64 $CF -Isdk -dynamiclib -install_name @rpath/recruit-passives.dylib -o $RP/recruit-passives.dylib.tmp modules/recruit-passives/recruit_passives.c
put $RP/recruit-passives.dylib
cp modules/recruit-passives/mod.json $RP/
echo "built $RP"

# mana-weapons (Mana Weapons): one source, every hook by il2cpp name (no per-build table)
MW=build/mods/mana-weapons; mkdir -p $MW
nice -n 19 clang -arch arm64 $CF -Isdk -dynamiclib -install_name @rpath/mana-weapons.dylib -o $MW/mana-weapons.dylib.tmp modules/mana-weapons/mana_weapons.c
put $MW/mana-weapons.dylib
cp modules/mana-weapons/mod.json $MW/
echo "built $MW"

# combat-bugfixes (Combat bug fixes): one source, every hook by il2cpp name (no per-build table)
CB=build/mods/combat-bugfixes; mkdir -p $CB
nice -n 19 clang -arch arm64 $CF -Isdk -dynamiclib -install_name @rpath/combat-bugfixes.dylib -o $CB/combat-bugfixes.dylib.tmp modules/combat-bugfixes/combat_bugfixes.c
put $CB/combat-bugfixes.dylib
cp modules/combat-bugfixes/mod.json $CB/
echo "built $CB"

# true-ironman (True Ironman): one source, every hook by il2cpp name (no per-build table)
TI=build/mods/true-ironman; mkdir -p $TI
nice -n 19 clang -arch arm64 $CF -Isdk -dynamiclib -install_name @rpath/true-ironman.dylib -o $TI/true-ironman.dylib.tmp modules/true-ironman/true_ironman.c
put $TI/true-ironman.dylib
cp modules/true-ironman/mod.json $TI/
echo "built $TI"

# hell-difficulty: code half + table half (hell_data.c rebuilds the Hell table bundle from the player's stock one and the
# delta rva/<build>_mac_tables.dsdelta; without the delta the module turns Hell off). The delta is made from the stock
# Mac table bundle (game file, read only; HELL_STOCK_MAC / HELL_STOCK_MAC_<build> / HELL_STOCK_DIR) by
# modules/hell-difficulty/tools/hell_delta.py, as build_mods.sh does.
E=build/mods/hell-difficulty; mkdir -p $E/rva
nice -n 19 clang -arch arm64 $CF -Isdk -dynamiclib -install_name @rpath/hell-difficulty.dylib -o $E/hell-difficulty.dylib.tmp modules/hell-difficulty/hell.c
put $E/hell-difficulty.dylib
cp modules/hell-difficulty/mod.json $E/
if (( MAC_ONLY_ON )); then cp modules/hell-difficulty/rva/*_mac*.tsv $E/rva/; else cp modules/hell-difficulty/rva/*.tsv $E/rva/; fi
if [[ -n ${HELL_BUILDS:-} ]]; then
  HBUILDS=(${=HELL_BUILDS//,/ })
else
  HBUILDS=($(python3 -c 'import json,sys; print(" ".join(json.load(open(sys.argv[1])).get("game_builds") or ["25846389"]))' modules/hell-difficulty/mod.json))
fi
hell_stock_mac() {   # build
  local b=$1 p="" v="HELL_STOCK_MAC_${1}" root cands
  p=${(P)v}
  if [[ -z $p && ( $b == 25846389 || ${#HBUILDS} -eq 1 ) ]]; then p=${HELL_STOCK_MAC:-}; fi
  if [[ -z $p ]]; then
    root=${HELL_STOCK_DIR:-$HOME/DungeonSettlers_HellDifficulty}
    if [[ $b == 25846389 ]]; then
      p="$root/b25846389/stock/table_assets_all_ee685f7db1494c1e6bf42e948951b8dc.bundle"
    else
      cands=("$root/b${b}/stock/mac"/table_assets_all_*.bundle(N))
      (( ! ${#cands} )) && cands=("$root/b${b}/stock"/table_assets_all_*.bundle(N))
      (( ${#cands} )) && p=$cands[1]
    fi
  fi
  print -r -- "$p"
}
for b in $HBUILDS; do
  HM=$(hell_stock_mac $b); HD=$E/rva/${b}_mac_tables.dsdelta
  if [[ -n $HM && -f $HM ]] && key "" "$HM" modules/hell-difficulty/tools/*.py modules/hell-difficulty/lang/*.json && same hell-$b $HD; then
    touch $HD; echo "reused $HD"; continue                               # touch: modules/build_mods.sh compares times
  fi
  if [[ -n $HM && -f $HM ]] && nice -n 19 /usr/local/bin/python3 modules/hell-difficulty/tools/hell_delta.py "$HM" $HD | tail -1; then keep hell-$b $HD
  else echo "WARNING: no Hell table delta for build $b (stock Mac table bundle ${HM:-<none>} missing): Hell stays off on build $b" >&2; fi
done
echo "built $E"

# floor-logger (API 1, unchanged binary)
F=build/mods/floor-logger; mkdir -p $F
cp ~/DungeonSettlersMods/mods/floor-logger/floor-logger.dylib $F/floor-logger.dylib.tmp; mv -f $F/floor-logger.dylib.tmp $F/floor-logger.dylib
cp ~/DungeonSettlersMods/mods/floor-logger/mod.json $F/
echo "copied $F"

# mod tags gate (owner 2026-11-02, PLAN_v013 item 33): every kit mod.json gives a tag the loader reads (scope, category,
# vanilla_plus); a typo ("Client", "true") would show the wrong tags and the wrong world kind without a word
python3 test/modtags_test.py --static modules build/mods >/dev/null || { python3 test/modtags_test.py --static modules build/mods; echo "mod tag gate: fix the mod.json above" >&2; exit 1; }
