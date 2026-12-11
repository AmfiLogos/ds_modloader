#!/bin/zsh
# make_instance.sh K..Z|NAME - build an isolated copy of Dungeon Settlers for the test rig.
# Copy = APFS clone of DS_STOCK_APP (default: Steam's installed app); stock GameAssembly (DS_BUILD, default 25846389)
# + Steam gate patch (DS_STEAM_GATE_RVA, default 0xD25730 for 25846389; auto-read from rva/<DS_BUILD>_mac.tsv if
# present; "none" to skip); own bundle id (prefs separate); LSBackgroundOnly + LSUIElement. Source app is only READ.
# Env:
#   DS_BUILD           game build id (default: 25846389)
#   DS_STOCK_APP       source .app bundle (default: Steam's DungeonSettlers.app, or e.g.
#                      ~/DungeonSettlers_Backup_2026-05-13/app_stock_25846389/DungeonSettlers.app)
#   DS_STEAM_GATE_RVA  arm64 RVA of StoreRuntimeHandler.SteamRuntime.get_IsEnabled (or "none" to skip patch)
#   DS_STOCK_AA_DIR    optional verified stock resource fallback dir (default: ~/ds_weaponslot/b<DS_BUILD>/assets/work/stock_aa)
set -e
X=$1; [[ $X == [K-Z] || $X == [A-Z][A-Z]* ]] || { echo "usage: $0 K..Z | a name of 2+ capitals (FSC)" >&2; exit 1; }   # A..J: the multiplayer rig's
HERE="${0:A:h}"; REPO="${HERE:h:h}"
DS_BUILD="${DS_BUILD:-25846389}"
REAL="${DS_STOCK_APP:-$HOME/Library/Application Support/Steam/steamapps/common/Dungeon Settlers/DungeonSettlers.app}"
[[ -d $REAL ]] || { echo "source app not found: $REAL" >&2; exit 1; }
I="$REPO/loader/test_env/instances/$X"; APP=$I/DungeonSettlers.app; FW=$APP/Contents/Frameworks
mkdir -p $I
if [[ -d $APP ]]; then
  prev_b=$(cat "$I/.build" 2>/dev/null || echo 25846389)
  prev_src=$(cat "$I/.stock_app" 2>/dev/null || true)
  if [[ $prev_b != $DS_BUILD || ( -n $prev_src && $prev_src != $REAL ) ]]; then
    mv "$APP" "$I/old_app-${prev_b}-$(date +%Y%m%d-%H%M%S)"
  fi
fi
if [[ ! -d $APP ]]; then cp -c -R "$REAL" "$APP"; fi
# stock GameAssembly (new inode via mv, never write over a mapped file): prefer .stock_<build>, else live GameAssembly
STOCK_GA="$REAL/Contents/Frameworks/GameAssembly.dylib.stock_${DS_BUILD}"
[[ -f $STOCK_GA ]] || STOCK_GA="$REAL/Contents/Frameworks/GameAssembly.dylib"
[[ -f $STOCK_GA ]] || { echo "stock GameAssembly not found in $REAL/Contents/Frameworks" >&2; exit 1; }
codesign -v "$STOCK_GA"   # Steam-signed stock file, read only
cp -c "$STOCK_GA" "$FW/GameAssembly.dylib.rig_tmp"
GATE_RVA="${DS_STEAM_GATE_RVA:-}"
if [[ -z $GATE_RVA ]]; then
  if [[ $DS_BUILD == 25846389 ]]; then
    GATE_RVA=0xD25730
  else
    GATE_RVA=$(python3 - "$DS_BUILD" "$REPO/loader/modules/multiplayer/rva/${DS_BUILD}_mac.tsv" "$HOME/ds_multiplayer/rva/${DS_BUILD}_mac.tsv" <<'PY'
import os, sys
for p in sys.argv[2:]:
    if not os.path.isfile(p): continue
    for line in open(p, encoding='utf-8', errors='replace'):
        parts = line.split()
        if len(parts) >= 2 and parts[0].lower() in ('0xd25730', 'steam_gate', 'storeruntimehandler.steamruntime.get_isenabled'):
            print(parts[1]); sys.exit(0)
PY
    )
    [[ -n $GATE_RVA ]] || { echo "DS_BUILD=$DS_BUILD: set DS_STEAM_GATE_RVA=0x<rva> (or DS_STEAM_GATE_RVA=none to skip)" >&2; exit 1; }
  fi
fi
if [[ ${GATE_RVA:l} != none && $GATE_RVA != 0 ]]; then
  python3 - "$FW/GameAssembly.dylib.rig_tmp" "$GATE_RVA" <<'PY'
import struct, sys
p, rva_s = sys.argv[1], sys.argv[2]
va = int(rva_s, 0)
b = bytearray(open(p, 'rb').read())
magic = struct.unpack('>I', b[0:4])[0]
if magic == 0xCAFEBABE:
    n = struct.unpack('>I', b[4:8])[0]
    base = None
    for i in range(n):
        ct, cs, off, size, al = struct.unpack('>iiIII', b[8+20*i:28+20*i])
        if ct == 0x0100000C: base = off; break
    assert base is not None, 'no arm64 slice in fat Mach-O'
elif magic == 0xCFFAEDFE:
    base = 0
else:
    raise SystemExit(f'unexpected Mach-O magic {magic:#x}')
# StoreRuntimeHandler.SteamRuntime.get_IsEnabled: mov w0,#1 -> mov w0,#0
assert b[base+va:base+va+8].hex() in ('20008052c0035fd6', '00008052c0035fd6'), b[base+va:base+va+8].hex()
b[base+va:base+va+4] = bytes.fromhex('00008052')
open(p, 'wb').write(b); print(f'steam gate patched at slice base {base:#x} + {va:#x}')
PY
else
  echo "steam gate patch skipped (DS_STEAM_GATE_RVA=$GATE_RVA)"
fi
codesign -f -s - "$FW/GameAssembly.dylib.rig_tmp" 2>/dev/null
mv -f "$FW/GameAssembly.dylib.rig_tmp" "$FW/GameAssembly.dylib"
if [[ ${GATE_RVA:l} != none && $GATE_RVA != 0 ]]; then
  python3 - "$FW/GameAssembly.dylib" "$GATE_RVA" <<'PY'
import struct, sys
va = int(sys.argv[2], 0)
b = open(sys.argv[1], 'rb').read()
magic = struct.unpack('>I', b[0:4])[0]
if magic == 0xCAFEBABE:
    n = struct.unpack('>I', b[4:8])[0]
    base = next(struct.unpack('>iiIII', b[8+20*i:28+20*i])[2] for i in range(n) if struct.unpack('>iiIII', b[8+20*i:28+20*i])[0] == 0x0100000C)
else:
    base = 0
print('verify after sign:', b[base+va:base+va+8].hex())
PY
fi
# The live install (or backup of it) may carry the weapon-slot mod's asset changes (catalog.bin + uiprefab bundle). With
# the STOCK GameAssembly they break campaign loading (QuickSlotUI.Init KeyNotFoundException '4'), so put the stock assets
# back, but only after checking them against Steam's own seal (source app's CodeResources).
python3 - "$APP" "$REAL" "$DS_BUILD" <<'PY'
import plistlib, hashlib, os, shutil, sys
app, real_app, build = sys.argv[1], sys.argv[2], sys.argv[3]
real = os.path.join(real_app, 'Contents/_CodeSignature/CodeResources')
seal = plistlib.load(open(real, 'rb'))['files2']
stock = os.environ.get('DS_STOCK_AA_DIR') or os.path.expanduser(f'~/ds_weaponslot/b{build}/assets/work/stock_aa')
sha = lambda p: hashlib.sha256(open(p, 'rb').read()).digest()
for rel, v in seal.items():
    if not isinstance(v, dict) or 'hash2' not in v: continue
    p = os.path.join(app, 'Contents', rel)
    if os.path.exists(p) and sha(p) == v['hash2']: continue
    cand = os.path.join(stock, os.path.basename(rel))
    if not os.path.exists(cand) or sha(cand) != v['hash2']:
        sys.exit(f'no verified stock copy for {rel}')
    shutil.copyfile(cand, p + '.rigtmp'); os.replace(p + '.rigtmp', p)
    print('restored stock', rel)
print('all sealed resources match Steam')
PY
# Only GameAssembly + UnityPlayer are needed in Frameworks (the owner's backups/mod dylibs are moved aside;
# they are not signed and block codesign). steam_appid.txt in MacOS also blocks codesign.
mkdir -p $I/fw_unused
for f in $FW/*(N); do b=${f:t}; [[ $b == GameAssembly.dylib || $b == UnityPlayer.dylib ]] || mv "$f" $I/fw_unused/; done
[[ -f "$APP/Contents/MacOS/steam_appid.txt" ]] && mv "$APP/Contents/MacOS/steam_appid.txt" $I/steam_appid.txt.moved
PL=$APP/Contents/Info.plist
plutil -replace CFBundleIdentifier -string "com.CanOpener.Dungeon-Settlers.mp$X" $PL
plutil -replace CFBundleName -string "DS rig $X" $PL
plutil -replace LSBackgroundOnly -bool YES $PL
plutil -replace LSUIElement -bool YES $PL
# Info.plist changed -> re-seal ad-hoc (no hardened runtime: DYLD_INSERT_LIBRARIES allowed, no library validation)
codesign -f -s - "$APP/Contents/MacOS/Dungeon Settlers" 2>&1 | tail -1
mkdir -p $I/home $I/data/Saves
print -r -- "$DS_BUILD" > "$I/.build"
print -r -- "$REAL" > "$I/.stock_app"
# never a copy that can take focus or show in the Dock (lead 2026-10-15): check after signing
[[ $(plutil -extract LSBackgroundOnly raw $PL) == true && $(plutil -extract LSUIElement raw $PL) == true ]] || { echo "copy $X lacks the hidden-app flags" >&2; exit 1; }
echo "instance $X ready (build $DS_BUILD from $REAL): $APP"
