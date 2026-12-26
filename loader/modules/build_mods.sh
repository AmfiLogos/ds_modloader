#!/bin/zsh
# Every mod we make, for mac-arm64 AND win-x64 (owner, v12 item 11: "every mod we make must work on Windows too").
# Output: build/mods_all/mac/<id>/ (the Mac app's mods) and build/mods_all/win/<id>/ (the Windows kit: MODS=build/mods_all/win/*).
# Both copies of a module get the SAME mod.json, listing the files (sha256) of BOTH platforms: the loader's mod-set line
# hashes every platform's listed files, so a Mac player and a Windows player with the same mod give the same line.
#
#   build_mods.sh                 build all (Mac part through ../build.sh; Windows with ~/tools/llvm-mingw)
#   MAC_ONLY=1 build_mods.sh      build Mac-arm64 only (skips llvm-mingw and all Windows builds/strips/checks)
#   build_mods.sh --check [dir]   check a built set (default build/mods_all): every module lists mac-arm64 + win-x64
#                                 (or mac-arm64 only when MAC_ONLY=1), entry files exist, listed sha256s match,
#                                 clean name-scan, both copies have the same mod.json, and no module is OLDER than its
#                                 source here (loader/modules/<id>/mod.json "version"): a release that copies an old
#                                 published package over the build (the v0.1.30 weapon-slot hold) must say so with env
#                                 HOLD_MODS="<id> ..." (printed as HELD). Exit 1 = bad.
# Env: MP_PIN (default ../mp_pin.txt) = the ds_multiplayer commit for multiplayer (and the headers Custom Modes uses);
#      CM_PIN (default ../cm_pin.txt) = the ds_custommodes commit for custom-modes on both platforms, CM_REPO its clone;
#      MP_WIN_TREE = a ds_multiplayer checkout to build the Windows multiplayer from instead of the pin
#      (development); SKIP_MAC=1 = reuse ../build/mods (no ../build.sh run); MAC_ONLY=1 = Mac-only build/check.
#      Multi-build: HELL_BUILDS / MP_BUILDS (space/comma list; default = each module's mod.json "game_builds").
#      Game files for the Hell delta: HELL_STOCK_WIN / HELL_STOCK_MAC or per-build HELL_STOCK_WIN_<build> /
#      HELL_STOCK_MAC_<build> / HELL_STOCK_DIR (stock table bundles; read only).
set -e; set -o pipefail; cd "${0:A:h}"; MD=$PWD; L=${MD:h}
OUT=$L/build/mods_all
MAC_ONLY_ON=0; [[ -n ${MAC_ONLY:-} && ${MAC_ONLY:-0} != 0 ]] && MAC_ONLY_ON=1
SIDES=(mac win); (( MAC_ONLY_ON )) && SIDES=(mac)

check() {
  local rc=0
  MAC_ONLY=${MAC_ONLY:-} python3 - "$1" "$MD" <<'PY' || rc=$?
import hashlib, json, os, sys
root = sys.argv[1]; bad = []
mac_only = os.environ.get("MAC_ONLY", "") not in ("", "0")
held = set(os.environ.get("HOLD_MODS", "").replace(",", " ").split())
vt = lambda v: tuple(int(x) if x.isdigit() else 0 for x in str(v).split("."))
mac, win = os.path.join(root, "mac"), os.path.join(root, "win")
sides = (("mac", mac),) if mac_only else (("mac", mac), ("win", win))
req_keys = ("mac-arm64",) if mac_only else ("mac-arm64", "win-x64")
ids = sorted(set().union(*(os.listdir(d) for _, d in sides if os.path.isdir(d))))
if not ids: bad.append(f"no modules under {root}")
for i in ids:
    mj = {}
    for side, d in sides:
        p = os.path.join(d, i, "mod.json")
        if not os.path.exists(p): bad.append(f"{i}: no {side} copy"); continue
        mj[side] = open(p, "rb").read()
        m = json.loads(mj[side]); pl = m.get("platforms", {})
        if m.get("kind") == "bepinex":           # BepInEx plugin: platforms.any.files = the same DLLs on both systems
            fs = (pl.get("any") or {}).get("files") or {}
            if not fs: bad.append(f"{i}: bepinex mod.json lists no platforms.any files")
            for f, h in fs.items():
                fp = os.path.join(d, i, f)
                if not os.path.exists(fp): bad.append(f"{i}: {side} file {f} missing")
                elif hashlib.sha256(open(fp, "rb").read()).hexdigest() != h: bad.append(f"{i}: {side} file {f} sha256 differs from mod.json")
            continue
        key = "mac-arm64" if side == "mac" else "win-x64"
        for k in req_keys:
            if k not in pl: bad.append(f"{i}: mod.json lacks {k}")
        e = pl.get(key, {})
        if not e.get("entry") or not os.path.exists(os.path.join(d, i, e["entry"])): bad.append(f"{i}: {side} entry {e.get('entry')} missing")
        files = e.get("files") or {}
        if e.get("entry") and e["entry"] not in files: bad.append(f"{i}: {key} files do not list the entry")
        for f, h in files.items():
            fp = os.path.join(d, i, f)
            if not os.path.exists(fp): bad.append(f"{i}: {side} file {f} missing")
            elif hashlib.sha256(open(fp, "rb").read()).hexdigest() != h: bad.append(f"{i}: {side} file {f} sha256 differs from mod.json")
        for b, t in (m.get("tables") or {}).items():
            if t.get(key) and not os.path.exists(os.path.join(d, i, t[key])): bad.append(f"{i}: {side} table {t[key]} missing")
    if len(mj) == 2 and mj["mac"] != mj["win"]: bad.append(f"{i}: mac and win mod.json differ")
    src = os.path.join(sys.argv[2], i, "mod.json")
    if mj and os.path.exists(src):                # an old package copied over the build ships an old mod by mistake
        bv, sv = json.loads(next(iter(mj.values()))).get("version"), json.load(open(src, encoding="utf-8")).get("version")
        if vt(bv) < vt(sv):
            if i in held: print(f"HELD: {i} {bv} ships instead of the source {sv} (HOLD_MODS)")
            else: bad.append(f"{i}: built {bv} is older than the source {sv} (an old package over the build? HOLD_MODS={i} if on purpose)")
for b in bad: print("CHECK FAIL:", b)
mode = "mac-only" if mac_only else "mac+win"
print(f"check {root} ({mode}): {len(ids)} modules ({', '.join(ids)}): {'OK' if not bad else str(len(bad)) + ' problem(s)'}")
sys.exit(1 if bad else 0)
PY
  local scan_dirs=()
  for s in $SIDES; do [[ -d "$1/$s" ]] && scan_dirs+=("$1/$s"); done
  if (( ${#scan_dirs} )); then
    python3 $MD/scan_names.py "$USER" "${scan_dirs[@]}" || { echo "CHECK FAIL: personal identifier inside ${scan_dirs[*]}" >&2; rc=1; }
  fi
  return $rc
}
if [[ $1 == --check ]]; then check ${2:-$OUT}; exit $?; fi

TC=~/tools/llvm-mingw/bin/x86_64-w64-mingw32-clang
if (( ! MAC_ONLY_ON )); then
  [[ -x $TC ]] || { echo "llvm-mingw not found: $TC" >&2; exit 1; }
fi
PM=(-ffile-prefix-map=$HOME=/src)                               # no build path (user name) in what ships (gate G12)
CFM=($PM -arch arm64 -O2 -Wall -Wno-unused-function -mmacosx-version-min=12.0 -I$L/sdk)
CFW=($PM -O2 -Wall -Wno-unused-function -D__USE_MINGW_ANSI_STDIO=1 -I$L/sdk)
prune_old() {   # dir tag: keep newest 2 items in dir, move older ones to ~/ToDelete_<date>/<tag>.noindex/
  local dir=$1 tag=${2:-ds_launcher_old}
  local dst="$HOME/ToDelete_$(date +%Y-%m-%d)/${tag}.noindex"
  [[ -d $dir ]] || return 0
  local items=($dir/*(Nom))
  if (( ${#items} > 2 )); then
    mkdir -p "$dst"
    local f bn
    for f in "${(@)items[3,-1]}"; do
      bn=${f:t}; [[ -e "$dst/$bn" ]] && bn="${bn}-$$"
      mv "$f" "$dst/$bn"
    done
  fi
}
mkdir -p $OUT/old; for s in mac win; do [[ -d $OUT/$s ]] && mv $OUT/$s $OUT/old/$s-$(date +%Y%m%d-%H%M%S); done
prune_old "$OUT/old" mods_all_old
for s in $SIDES; do mkdir -p $OUT/$s; done

# ---- Mac: ../build.sh = loader + multiplayer + custom-modes + Mac simple modules + Mac Hell delta
if [[ -z $SKIP_MAC ]]; then MAC_ONLY=${MAC_ONLY:-} MP_PIN=${MP_PIN:-} HELL_BUILDS=${HELL_BUILDS:-} MP_BUILDS=${MP_BUILDS:-} zsh $L/build.sh; fi
for i in multiplayer custom-modes; do [[ -d $L/build/mods/$i ]] && cp -R $L/build/mods/$i $OUT/mac/; done
[[ -d $OUT/mac/multiplayer ]] || { echo "no Mac multiplayer module in $L/build/mods" >&2; exit 1; }

# ---- simple modules (one C file each, same source for both platforms; reuse Mac dylib just built by ../build.sh)
simple() {   # id src
  local id=$1 src=$2 s built=$L/build/mods/$id/$id.dylib
  for s in $SIDES; do mkdir -p $OUT/$s/$id; done
  local stale=0 f
  [[ -f $built ]] || stale=1
  if (( ! stale )); then
    for f in $MD/$id/*.{c,h}(N) $L/sdk/dsl_sdk.h; do
      [[ $f -nt $built ]] && { stale=1; break; }
    done
  fi
  if (( ! stale )); then
    cp $built $OUT/mac/$id/$id.dylib.tmp && mv -f $OUT/mac/$id/$id.dylib.tmp $OUT/mac/$id/$id.dylib
  else
    nice -n 19 clang $CFM -dynamiclib -install_name @rpath/$id.dylib -o $OUT/mac/$id/$id.dylib.tmp $MD/$id/$src
    codesign -f -s - $OUT/mac/$id/$id.dylib.tmp 2>/dev/null; mv -f $OUT/mac/$id/$id.dylib.tmp $OUT/mac/$id/$id.dylib
  fi
  if (( ! MAC_ONLY_ON )); then
    nice -n 19 $TC $CFW -shared -Wl,--no-insert-timestamp -Wl,-s -o $OUT/win/$id/$id.dll.tmp $MD/$id/$src -Wl,--export-all-symbols -static -static-libgcc
    mv -f $OUT/win/$id/$id.dll.tmp $OUT/win/$id/$id.dll
  fi
  if [[ -d $MD/$id/rva ]]; then                                  # none for an all-by-name module (zetu-suite)
    mkdir -p $OUT/mac/$id/rva; cp $MD/$id/rva/*_mac*.tsv $OUT/mac/$id/rva/
    if (( ! MAC_ONLY_ON )); then mkdir -p $OUT/win/$id/rva; cp $MD/$id/rva/*_win*.tsv $OUT/win/$id/rva/; fi
  fi
  for s in $SIDES; do cp $MD/$id/mod.json $OUT/$s/$id/; done
  if (( MAC_ONLY_ON )); then echo "built $id (mac-arm64)"; else echo "built $id (mac-arm64 + win-x64)"; fi
}
simple gcd-cdr gcd_cdr.c
simple hell-difficulty hell.c
simple zetu-suite zetu.c
simple sound-fix sound_fix.c
simple live-hp live_hp.c
simple multi-bar multi_bar.c
simple weapon-slot weapon_slot.c
simple locked-slots locked_slots.c
simple recruit-passives recruit_passives.c
simple mana-weapons mana_weapons.c
simple combat-bugfixes combat_bugfixes.c
simple true-ironman true_ironman.c
# Hell table half: deltas from the stock table bundles (game files, read only; only the delta ships)
# owner 2026-10-20: the CrossOver DSMP bottle is gone; its stock Windows bundle was copied next to the Mac one
if [[ -n ${HELL_BUILDS:-} ]]; then
  HBUILDS=(${=HELL_BUILDS//,/ })
else
  HBUILDS=($(python3 -c 'import json,sys; print(" ".join(json.load(open(sys.argv[1])).get("game_builds") or ["25846389"]))' $MD/hell-difficulty/mod.json))
fi
hell_stock_bundle() {   # os (mac|win) build
  local os=$1 b=$2 osup=${1:u} p="" v v0 root cands
  v="HELL_STOCK_${osup}_${b}"; p=${(P)v}
  if [[ -z $p && ( $b == 25846389 || ${#HBUILDS} -eq 1 ) ]]; then
    v0="HELL_STOCK_${osup}"; p=${(P)v0}
  fi
  if [[ -z $p ]]; then
    root=${HELL_STOCK_DIR:-$HOME/DungeonSettlers_HellDifficulty}
    if [[ $b == 25846389 ]]; then
      if [[ $os == mac ]]; then p="$root/b25846389/stock/table_assets_all_ee685f7db1494c1e6bf42e948951b8dc.bundle"
      else p="$root/b25846389/stock/table_assets_all_ea6555cd907771d454adb127292fd425.bundle"; fi
    else
      cands=("$root/b${b}/stock/${os}"/table_assets_all_*.bundle(N))
      if (( ! ${#cands} )) && [[ $os == mac ]]; then cands=("$root/b${b}/stock"/table_assets_all_*.bundle(N)); fi
      (( ${#cands} )) && p=$cands[1]
    fi
  fi
  print -r -- "$p"
}
T=$L/build/hell_delta; mkdir -p $T
H_OS=(win mac); (( MAC_ONLY_ON )) && H_OS=(mac)
hell_has_plat() {   # os (mac|win) build
  local pk="mac-arm64"; [[ $1 == win ]] && pk="win-x64"
  python3 -c 'import json,sys; t=(json.load(open(sys.argv[1])).get("tables") or {}).get(sys.argv[2]) or {}; sys.exit(0 if sys.argv[3] in t else 1)' $MD/hell-difficulty/mod.json "$2" "$pk"
}
for b in $HBUILDS; do
  for os in $H_OS; do
    if ! hell_has_plat $os $b; then echo "Hell: skipping $os build $b (not in hell-difficulty/mod.json tables)"; continue; fi
    f=$(hell_stock_bundle $os $b)
    [[ -n $f && -f $f ]] || { echo "Hell: stock table bundle for $os build $b not found (set HELL_STOCK_${os:u}_${b}): ${f:-<none>}" >&2; exit 1; }
    built_d=$L/build/mods/hell-difficulty/rva/${b}_mac_tables.dsdelta
    fresh=1; for i in $f $MD/hell-difficulty/tools/*.py $MD/hell-difficulty/lang/*.json; do if [[ $i -nt $built_d ]]; then fresh=0; fi; done   # everything the delta is made from
    if [[ $os == mac && -f $built_d ]] && (( fresh )); then
      cp $built_d $T/${b}_${os}_tables.dsdelta
      cp $built_d $OUT/$os/hell-difficulty/rva/${b}_${os}_tables.dsdelta
      echo "reused $built_d"
    else
      nice -n 19 /usr/local/bin/python3 $MD/hell-difficulty/tools/hell_delta.py "$f" $T/${b}_${os}_tables.dsdelta | tail -1
      cp $T/${b}_${os}_tables.dsdelta $OUT/$os/hell-difficulty/rva/
    fi
  done
done

# ---- pins + Windows multiplayer + custom-modes (ds_multiplayer win/build_win.sh, module target)
MP_REPO=${MP_REPO:-$HOME/ds_multiplayer}; PIN=${MP_PIN:-$(head -1 $L/mp_pin.txt)}
SHA=$(git -C $MP_REPO rev-parse --verify "$PIN^{commit}") || { echo "mp pin $PIN not found" >&2; exit 1; }
CM_REPO=${CM_REPO:-$HOME/ds_custommodes}; CM_PIN=${CM_PIN:-$(head -1 $L/cm_pin.txt)}
CSHA=$(git -C $CM_REPO rev-parse --verify "$CM_PIN^{commit}") || { echo "cm pin $CM_PIN not found in $CM_REPO" >&2; exit 1; }
if (( ! MAC_ONLY_ON )); then
  if [[ -n $MP_WIN_TREE ]]; then WT=${MP_WIN_TREE:A}
  else
    WT=$L/build/pinwin/$SHA
    if [[ ! -f $WT/win/build_win.sh ]]; then
      mkdir -p $WT.tmp; git -C $MP_REPO archive $SHA | tar -x -C $WT.tmp; mv $WT.tmp $WT
    fi
    [[ -e $WT/win/25846389 ]] || ln -s $MP_REPO/win/25846389 $WT/win/25846389    # game files + dump: local only, never in git
    [[ -e $WT/win/27498443 || ! -d $MP_REPO/win/27498443 ]] || ln -s $MP_REPO/win/27498443 $WT/win/27498443
    [[ -e $WT/win/27594528 || ! -d $MP_REPO/win/27594528 ]] || ln -s $MP_REPO/win/27594528 $WT/win/27594528
  fi
  # Custom Modes from its own pin (cm_pin.txt), not the multiplayer tree's custom/: the ds_custommodes tree replaces
  # $WT/custom (same folder as before: the Windows DLLs keep quickjs' __FILE__ paths, so the bytes do not change)
  if [[ -z $MP_WIN_TREE && $(cat $WT/CM_PINNED 2>/dev/null) != $CSHA ]]; then
    mkdir -p $L/build/old; [[ -d $WT/custom ]] && mv $WT/custom $L/build/old/custom-$(date +%Y%m%d-%H%M%S)
    prune_old "$L/build/old" loader_build_old
    mkdir -p $WT/custom.tmp; git -C $CM_REPO archive $CSHA | tar -x -C $WT/custom.tmp; mv $WT/custom.tmp $WT/custom
    print -r -- $CSHA > $WT/CM_PINNED
  fi
  # the loader SDK goes inside the tree build_win.sh maps to /mp: with $L/sdk its folder path was in the debug info and so
  # in the DLL's build id (8 bytes differed between build folders, v0.1.24/25); now the same bytes from any folder
  mkdir -p $WT/win/build/dsl_sdk; cp -p $L/sdk/*.h $WT/win/build/dsl_sdk/
  DSMP_TARGET=module DSL_SDK=$WT/win/build/dsl_sdk DSL_MODJSON=$MD/multiplayer/mod.json CM_MODJSON=${CM_MODJSON:-} nice -n 19 zsh $WT/win/build_win.sh | grep -v "^ABI \|^warning" | tail -6
  cp -R $WT/win/build/mods/multiplayer $OUT/win/
  [[ -d $WT/win/build/mods/custom-modes ]] && cp -R $WT/win/build/mods/custom-modes $OUT/win/
  [[ -d $OUT/mac/custom-modes/art ]] && cp -R $OUT/mac/custom-modes/art $OUT/win/custom-modes/   # card pictures (DPS check): same files on Windows
fi
# translations of the pinned trees (repo lang/*.json; a subfolder, so not in mod.json "files" nor the mod-set hash)
for s in $SIDES; do
  if (( ! MAC_ONLY_ON )) && [[ -n $MP_WIN_TREE ]]; then zsh $MD/copy_lang.sh $WT - $OUT/$s/multiplayer; else zsh $MD/copy_lang.sh $MP_REPO $SHA $OUT/$s/multiplayer; fi
  if [[ -d $OUT/$s/custom-modes ]]; then zsh $MD/copy_lang.sh $CM_REPO $CSHA $OUT/$s/custom-modes; fi
done

# ---- map files of the Foreign Expedition hub and the PvP v1 world (ds_multiplayer maps/README.md: game saves, so not in
# git): hub_<build>.json + base_<build>.json for every game build of the module, top level next to the module in both
# copies (listed with sha256 in mod.json files below). scan_saves.py lets exactly these names through. A missing map = no build.
MAPS=${MP_MAPS:-${MP_REPO:-$HOME/ds_multiplayer}/maps}
if [[ -n ${MP_BUILDS:-} ]]; then
  MBUILDS=(${=MP_BUILDS//,/ })
else
  MBUILDS=($(python3 -c 'import json,sys; print(" ".join(json.load(open(sys.argv[1])).get("game_builds") or ["25846389"]))' $MD/multiplayer/mod.json))
fi
for b in $MBUILDS; do
  for k in hub base; do
    [[ -f $MAPS/${k}_$b.json ]] || { echo "multiplayer: map file $MAPS/${k}_$b.json missing (ds_multiplayer maps/README.md)" >&2; exit 1; }
    for s in $SIDES; do cp $MAPS/${k}_$b.json $OUT/$s/multiplayer/; done
  done
done
echo "multiplayer: map files from $MAPS (builds: ${MBUILDS[*]})"

# ---- what ships carries no debug info (build paths) and no user name: strip, then scan every file (fails the build)
if (( ! MAC_ONLY_ON )); then
  for f in $OUT/win/**/*.dll(N); do ~/tools/llvm-mingw/bin/llvm-strip --strip-debug $f; done
fi
for f in $OUT/mac/**/*.dylib(N); do strip -S $f 2>/dev/null; codesign -f -s - $f 2>/dev/null; done
# ---- dsmp-bridge (BepInEx library for C# mods, one AnyCPU DLL for both): after the strip (a .NET DLL is not stripped)
MAC_ONLY=${MAC_ONLY:-} zsh $MD/build_bridge.sh $OUT
SCAN_DIRS=(); for s in $SIDES; do SCAN_DIRS+=($OUT/$s); done
python3 $MD/scan_names.py "$USER" "${SCAN_DIRS[@]}" > $OUT/name_scan.txt || { cat $OUT/name_scan.txt; echo "build_mods: the user name is inside the built mods" >&2; exit 1; }
tail -1 $OUT/name_scan.txt

# ---- one mod.json per module, built platforms' files listed (and identical in both copies when mac+win)
MAC_ONLY=${MAC_ONLY:-} python3 - $OUT <<'PY'
import hashlib, json, os, sys
out = sys.argv[1]
mac_only = os.environ.get("MAC_ONLY", "") not in ("", "0")
sides = ("mac",) if mac_only else ("mac", "win")
plat_defs = (("mac", "mac-arm64", ".dylib"),) if mac_only else (("mac", "mac-arm64", ".dylib"), ("win", "win-x64", ".dll"))
def sha(p): return hashlib.sha256(open(p, "rb").read()).hexdigest()
ids = sorted(set().union(*(os.listdir(f"{out}/{s}") for s in sides if os.path.isdir(f"{out}/{s}"))))
for i in ids:
    srcs = [f"{out}/{s}/{i}/mod.json" for s in sides if os.path.exists(f"{out}/{s}/{i}/mod.json")]
    m = json.load(open(srcs[0], encoding="utf-8")); pl = m.setdefault("platforms", {})
    if m.get("kind") == "bepinex": print(f"{i}: any {len(pl.get('any', {}).get('files', {}))} file(s) (bepinex)"); continue   # build_bridge.sh wrote it
    if mac_only:
        pl.pop("win-x64", None)
        for t in (m.get("tables") or {}).values():
            if isinstance(t, dict): t.pop("win-x64", None)
    for s in srcs[1:]:                                   # the Windows build may add its own win-x64 part (entry)
        for k, v in json.load(open(s)).get("platforms", {}).items(): pl.setdefault(k, {}).update({x: y for x, y in v.items() if x != "files"})
    for side, key, ext in plat_defs:
        d = f"{out}/{side}/{i}"
        if not os.path.isdir(d): continue
        e = pl.setdefault(key, {}); e.setdefault("entry", i + ext)
        files = {}
        for r, _, fs in os.walk(d):
            for f in sorted(fs):
                rel = os.path.relpath(os.path.join(r, f), d)
                if rel == "mod.json" or rel.startswith(".") or "/" in rel or rel == "PINNED_COMMIT": continue   # top-level files (the loader checks those)
                files[rel] = sha(os.path.join(r, f))
        e["files"] = files
    t = json.dumps(m, indent=1, ensure_ascii=False) + "\n"
    for s in sides:
        if os.path.isdir(f"{out}/{s}/{i}"): open(f"{out}/{s}/{i}/mod.json", "w", encoding="utf-8").write(t)
    print(f"{i}: " + ", ".join(f"{k} {len(v.get('files', {}))} file(s)" for k, v in sorted(pl.items())))
PY
check $OUT
