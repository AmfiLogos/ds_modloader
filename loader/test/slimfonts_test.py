#!/usr/bin/env python3
"""Slim fonts (loader/src/dsl_slimfonts.h): the game starts without the big letter pictures of the other scripts, and a letter
that needs one still shows. The real breaks it catches: a Korean, Japanese or Chinese name (or the middle dot of the combat
log) drawn as nothing, a language change without its letters, and the memory saving gone.

One hidden test copy (default Y; DSL_TEST_COPY; LRIG_SIZE 1280x720), hidden window, one rig lease, no multiplayer module.
Never the owner's game, saves, prefs or screen. slimfonts-probe (test/slimfonts_probe.c, test only) shows names in every
script in both fonts, changes the language and opens the wiki's public base world.
Runs with pictures (start, title, names, the game in Japanese, names, back in English, names):
  own      DSL_FB_FONTS=0: the game's own fonts bundle (also gets it on fast boot's list, needed by the next runs)
  slim     DSL_FB_FONTS=1: the slim one; the names must be the same picture, pixel for pixel
  blocked  DSL_FB_FONTS=1, the slim file cannot be written: the game's own bundle, the same pictures
Then N rounds (default 1) of own<i> / slim<i> without pictures: start, title, memory, world, memory (>= 900 MB less).
  slimfonts_test.py [out] [--runs N]     RESULT line + <out>/summary.json; exit 1 on any FAIL
"""
import json, os, re, shutil, subprocess, sys, time
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
os.environ.setdefault('LRIG_SIZE', '1280x720')
import lrig as r
X = os.environ.get('DSL_TEST_COPY', 'Y'); I = r.idir(X)
LB = os.path.dirname(HERE); H = os.path.expanduser('~')
HOME_DATA = os.path.join(I, f'home/Library/Application Support/com.CanOpener.Dungeon-Settlers.mp{X}')   # persistentDataPath without MP
OWNER_GAME = 'steamapps/common/Dungeon Settlers/DungeonSettlers.app/Contents/MacOS/|DSModLauncher/games/[^ ]*/MacOS/Dungeon Settlers|Dungeon Settlers Modded.app/Contents/MacOS/'
DYL = os.path.expanduser(os.environ.get('SLIMFONTS_TEST_DYLIB') or os.path.join(LB, 'build', 'dsload.dylib'))
SLIM = os.path.join(I, 'slimfonts.bundle')
BUILD = open(os.path.join(I, '.build')).read().strip()
MAP = os.path.join(H, 'ds_multiplayer', 'maps', f'base_{BUILD}.json'); SAVE = 'Template__AutoSave_491bc26098aa4cd1b63f82da78369aaf_0'
checks = []


def log(*a): print(time.strftime('%H:%M:%S'), *a, flush=True)
def check(name, ok, detail=''):
    checks.append({'name': name, 'ok': bool(ok), 'detail': str(detail)[:400]}); log('PASS' if ok else 'FAIL', name, '' if ok else detail)


def dlog():
    try: return open(os.path.join(I, 'dsload.log'), errors='replace').read()
    except OSError: return ''


def aside(p, out):
    if os.path.lexists(p): os.replace(p, os.path.join(out, 'aside_' + os.path.basename(p) + '_%d' % time.time_ns()))


def wait(pred, what, limit):
    t0 = time.time()
    while time.time() - t0 < limit:
        v = pred()
        if v: return v
        if not r.alive(r.read_pid(X)): raise RuntimeError(f'the copy ended while waiting for {what}')
        time.sleep(0.2)
    raise RuntimeError(f'timeout waiting for {what}')


def request(line):
    mark = len(dlog()); p = os.path.join(I, 'slimfonts_probe_req.txt')
    open(p + '.tmp', 'w').write(line + '\n'); os.replace(p + '.tmp', p)
    wait(lambda: f'slimfonts-probe: {line} done' in dlog()[mark:], line, 30); time.sleep(1.5)      # drawn


def shot(ui, name):
    for f in ('result.json', f'{name}.png'):
        if os.path.exists(os.path.join(ui, f)): os.unlink(os.path.join(ui, f))
    json.dump({'op': 'shot', 'seq': name, 'name': name}, open(os.path.join(ui, 'cmd.tmp'), 'w')); os.replace(os.path.join(ui, 'cmd.tmp'), os.path.join(ui, 'cmd.json'))
    p = os.path.join(ui, f'{name}.png'); wait(lambda: os.path.exists(os.path.join(ui, 'result.json')) and os.path.exists(p) and os.path.getsize(p), name, 30); time.sleep(0.5)
    return p


def footprint():
    """MB of memory macOS counts for the copy (graphics memory included)"""
    t = subprocess.run(['footprint', str(r.read_pid(X))], capture_output=True, text=True).stdout
    m = re.search(r'Footprint: ([\d.]+) (KB|MB|GB)', t)
    return round(float(m[1]) * {'KB': 1 / 1024, 'MB': 1, 'GB': 1024}[m[2]]) if m else None


def build_probe(md):
    pd = os.path.join(md, 'slimfonts-probe'); os.makedirs(pd)
    subprocess.run(['clang', '-arch', 'arm64', '-O2', '-Wall', '-I', os.path.join(LB, 'sdk'), '-dynamiclib', '-install_name', '@rpath/slimfonts-probe.dylib',
                    '-o', os.path.join(pd, 'slimfonts-probe.dylib'), os.path.join(HERE, 'slimfonts_probe.c')], check=True)
    subprocess.run(['codesign', '-f', '-s', '-', os.path.join(pd, 'slimfonts-probe.dylib')], capture_output=True)
    json.dump({'id': 'slimfonts-probe', 'name': 'slim fonts probe (test)', 'version': '0.0.1', 'kind': 'code', 'api': 3, 'scope': 'client',
               'game_builds': ['*'], 'platforms': {'mac-arm64': {'entry': 'slimfonts-probe.dylib'}}}, open(os.path.join(pd, 'mod.json'), 'w'), indent=1)


def secs(line): h, m, s = line.split()[0].split(':'); return int(h) * 3600 + int(m) * 60 + float(s)


def run(tag, env, out, pictures=True, lang=0):
    rd = os.path.join(out, tag); ui = os.path.join(rd, 'ui'); os.makedirs(ui)
    if subprocess.run(['pgrep', '-f', OWNER_GAME], capture_output=True).returncode == 0:
        raise SystemExit("the owner's game runs: no test copy starts now")
    for p in ('dsload.log', 'player.log', 'slimfonts_probe_req.txt', 'softrestart'): aside(os.path.join(I, p), rd)
    r.prepare_data(X); os.makedirs(os.path.join(HOME_DATA, 'Saves'), exist_ok=True)
    for f in ('UserSetting.json', 'OutGame.json'):
        if os.path.exists(os.path.join(I, 'data', f)): shutil.copy2(os.path.join(I, 'data', f), os.path.join(HOME_DATA, f))
    for us in (os.path.join(I, 'data', 'UserSetting.json'), os.path.join(HOME_DATA, 'UserSetting.json')):
        s = json.load(open(us)); s['GeneralSettingData']['SaveCurrentLanguageType'] = lang; json.dump(s, open(us, 'w'), indent=1)
    for sd in (os.path.join(HOME_DATA, 'Saves'), os.path.join(I, 'data', 'Saves')):
        os.makedirs(sd, exist_ok=True); shutil.copy2(MAP, os.path.join(sd, SAVE + '.json'))
    os.environ.update(env, DSL_UI_TEST=ui)
    res = {'tag': tag}
    r.start(X, window=True)
    try:
        wait(lambda: 'slimfonts-probe: title' in dlog(), 'title', 300); time.sleep(8)
        res['title_mb'] = footprint()
        if pictures:
            request('text'); shot(ui, 'en')
            request('lang 7'); request('text'); shot(ui, 'ja')
            request('lang 0'); request('text'); shot(ui, 'en2')
            res['end_mb'] = footprint()
        else:
            request('load ' + SAVE); wait(lambda: 'slimfonts-probe: world' in dlog(), 'world', 300); time.sleep(12)
            res['world_mb'] = footprint(); shot(ui, 'world')
    finally:
        if r.alive(r.read_pid(X)):
            try: request('quit')
            except Exception: pass
            t1 = time.time()
            while r.alive(r.read_pid(X)) and time.time() - t1 < 20: time.sleep(0.5)
        try: r.stop(X)
        except Exception as e: log('stop:', e)
        for f in ('dsload.log', 'player.log'):
            if os.path.exists(os.path.join(I, f)): shutil.copy2(os.path.join(I, f), rd)
    L = dlog(); b = [l for l in L.splitlines() if '.bundle: CRC check skipped' in l]; k = next((i for i, l in enumerate(b) if '/fonts_shared_' in l), -1)
    if 0 <= k < len(b) - 1: res['font_step_s'] = round(secs(b[k + 1]) - secs(b[k]), 3)              # until the game opens its next bundle
    m = re.search(r'soft \+([\d.]+)s: A: boot done', L); res['boot_s'] = float(m[1]) if m else None
    res['log'] = [l for l in L.splitlines() if 'fastboot: fonts' in l]; res['filled'] = L.count('loaded, a text needs it'); res['ui'] = ui
    log(tag, {k: v for k, v in res.items() if k not in ('log', 'ui')}); return res


def same(a, b, name):
    """the names panel of two runs, pixel for pixel (the title moves behind it): (equal, share of lit pixels)"""
    from PIL import Image, ImageChops
    def crop(d):
        return Image.open(os.path.join(d['ui'], name + '.png')).convert('RGB').crop((40, 40, 420, 430))      # the ten lines at 1280x720
    p, q = crop(a), crop(b); lit = sum(p.convert('L').histogram()[128:]) / (p.size[0] * p.size[1])
    return ImageChops.difference(p, q).getbbox() is None, round(lit, 4)


def main():
    a = sys.argv[1:]; runs = int(a[a.index('--runs') + 1]) if '--runs' in a else 1
    out = os.path.abspath(os.path.expanduser(a[0] if a and not a[0].startswith('--') else os.path.join(LB, 'test_env', 'slimfonts_out', time.strftime('run_%Y%m%d_%H%M%S'))))
    os.makedirs(out, exist_ok=True)
    assert os.path.exists(DYL), 'build the loader first (loader/build.sh)'
    if r.alive(r.read_pid(X)): raise SystemExit(f'copy {X} already running')
    lane = 'slimfonts-%d' % os.getpid(); pair = None; t0 = time.time()
    while time.time() - t0 < 1800:
        p = subprocess.run([sys.executable, f'{H}/ds_multiplayer/rig/rig.py', 'lease', lane, '--pid', str(os.getpid())], capture_output=True, text=True)
        if p.returncode == 0 and p.stdout.strip(): pair = p.stdout.strip(); break
        time.sleep(20)
    if not pair: raise SystemExit('no rig lease in 30 min')
    log('lease', pair, 'copy', X, 'loader', DYL, 'out', out)
    md = os.path.join(out, 'mods'); os.makedirs(md); build_probe(md)
    prof = os.path.join(out, 'profile.json'); json.dump({'enabled': ['slimfonts-probe'], 'order': ['slimfonts-probe']}, open(prof, 'w'))
    cr = os.path.join(out, 'crash'); os.makedirs(cr); open(os.path.join(cr, 'answer'), 'w').write('no')
    os.environ.update({'LRIG_DYLIB': DYL, 'DSL_MODS_DIR': md, 'DSL_PROFILE': prof, 'DSML_DATA': os.path.join(I, 'data'), 'DSL_CLOUD': '0',
                       'DSL_NO_ALERT': '1', 'DSL_UPDATE': '0', 'DSL_CRASHREP_TEST': cr})
    for k in ('DSML_SESSION', 'DSL_SOFT_TEST', 'DSRIG_LIVE', 'DSL_FASTBOOT'): os.environ.pop(k, None)
    res = []
    try:
        own = run('own', {'DSL_FB_FONTS': '0'}, out); res.append(own)
        check('own: the game loads its own fonts bundle', not any('slimfonts.bundle' in l for l in own['log']), own['log'])
        s = run('slim', {'DSL_FB_FONTS': '1'}, out); res.append(s)
        good = lambda s: any('slimfonts.bundle' in l for l in s['log']) and not any("game's own file" in l or 'refused' in l or 'cannot read' in l for l in s['log'])
        check('slim: the game runs on the slim file', good(s), s['log'])
        check('slim: letter pictures came back for the names', s['filled'] > 0, s['log'])
        for n, what in (('en', 'names in every script, English'), ('ja', 'the same with the game in Japanese'), ('en2', 'the same back in English')):
            eq, lit = same(own, s, n); check(f'slim: {what}: the same picture as with the own bundle', eq and lit > 0.005, (eq, lit))
        if os.path.exists(SLIM): aside(SLIM, out)
        os.makedirs(SLIM)
        b = run('blocked', {'DSL_FB_FONTS': '1'}, out); res.append(b); os.rmdir(SLIM)
        check('blocked: the slim file cannot be written: the own bundle', any("game's own file" in l for l in b['log']), b['log'])
        eq, lit = same(own, b, 'ja'); check('blocked: the names are the same picture', eq and lit > 0.005, (eq, lit))
        for i in range(runs):
            o, s = run(f'own{i}', {'DSL_FB_FONTS': '0'}, out, False), run(f'slim{i}', {'DSL_FB_FONTS': '1'}, out, False); res += [o, s]
            check(f'slim{i}: at least 900 MB less memory at the title and in a world', good(s) and all(o[k] - s[k] >= 900 for k in ('title_mb', 'world_mb')), (o, s))
    except Exception as e:
        check('runs finished', False, repr(e))
    finally:
        subprocess.run([sys.executable, f'{H}/ds_multiplayer/rig/rig.py', 'release', pair, lane], capture_output=True)
    nf = sum(1 for c in checks if not c['ok'])
    json.dump({'checks': checks, 'runs': res, 'copy': X}, open(os.path.join(out, 'summary.json'), 'w'), indent=1)
    print(f'RESULT slimfonts_test: {len(checks) - nf} PASS, {nf} FAIL ({out})', flush=True)
    sys.exit(1 if nf or not checks else 0)


if __name__ == '__main__':
    main()
