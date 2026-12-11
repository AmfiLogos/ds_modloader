#!/usr/bin/env python3
"""Global settings 'Unlock Devastation' switch test on a hidden Mac test copy (default W; DSL_TEST_COPY).
Never touches the owner's game, saves, or screen. Uses this worktree's build/ (loader + mods) and loader/lang.

Verifies:
 1. Default OFF (strictly vanilla): OutGame.json has IsDownfallUnlocked=false and no Very Hard clear saves.
    - Mods window -> Global settings shows 'unlock-devastation' OFF alongside 'crash-reports' and 'size-key-*'
      (screenshot captured, zero UI-RULE / layout overlap warnings).
    - New Game -> Settings keeps Devastation LOCKED (unlocked=0, max_level=3, '+' disabled at Very Hard,
      asking for level 4 clamps to 3).
 2. Flip ON in Settings (no restart):
    - 'unlock-devastation' saves to newgame.json, unlocks live New Game immediately (unlocked=1, max_level=4,
      '+' enabled at Very Hard, combat=4/management=4 selectable with Ironman forced).
    - OutGame.json stays IsDownfallUnlocked=false (vanilla profile untouched).
 3. Flip back OFF while New Game is at Devastation (no restart):
    - Live New Game immediately clamps combat/management back to 3 (Very Hard) and re-locks '+' buttons.
    - OutGame.json stays IsDownfallUnlocked=false.

Breaks caught: Devastation unlocked by default on fresh profiles, toggle failing to unlock or re-lock
without restart, OutGame.json being mutated to true, or Global settings widgets colliding with Crash reports.
"""
import glob, json, os, shutil, signal, sys, threading, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import l1_test as T
import l1_v13_test as V
r = T.r

LANGTYPE = os.environ.get('LANGTYPE')
LANGCODE = {'1': 'ko', '2': 'fr', '3': 'de', '4': 'ru', '5': 'zh-Hans', '6': 'zh-Hant', '7': 'ja', '8': 'es', '9': 'pt-BR'}.get(LANGTYPE or '', 'en')
X = os.environ.get('DSL_TEST_COPY', 'W')
OUT = os.path.expanduser(sys.argv[1] if len(sys.argv) > 1 else f'~/ds_launcher/loader/test_env/l1_out/devastation_unlock_{X}_{LANGCODE}')
os.makedirs(OUT, exist_ok=True)
T.OUT = OUT
V.OUT = OUT
V.UI = os.path.join(OUT, 'ui')
os.makedirs(V.UI, exist_ok=True)
T.X = X
T.I = r.idir(X)
T.SDIR = os.path.join(T.I, 'softrestart')
T.MODS = os.path.join(T.I, 'data', 'Mods')
check, log = T.check, T.log

_prep_orig = r.prepare_data


def _prep_locked(x):
    _prep_orig(x)
    data = os.path.join(r.idir(x), 'data')
    og = os.path.join(data, 'OutGame.json')
    d = {}
    if os.path.exists(og):
        try:
            d = json.load(open(og, encoding='utf-8-sig'))
        except Exception:
            d = {}
    d.setdefault('DifficultyUnlockSaveData', {})['IsDownfallUnlocked'] = False
    with open(og, 'w', encoding='utf-8') as f:
        json.dump(d, f, indent=2)
        f.write('\n')
    if LANGTYPE:
        us = os.path.join(data, 'UserSetting.json')
        s = json.load(open(us, encoding='utf-8-sig'))
        s['GeneralSettingData']['SaveCurrentLanguageType'] = int(LANGTYPE)
        json.dump(s, open(us, 'w', encoding='utf-8'), indent=1)


r.prepare_data = _prep_locked


def ng(op, **kw):
    p = os.path.join(T.SDIR, 'newgame_state.json')
    t0 = os.path.getmtime(p) if os.path.exists(p) else 0
    T.request(dict(kw, cmd='newgame', op=op))
    t1 = time.time()
    while time.time() - t1 < 10:
        if os.path.exists(p) and os.path.getmtime(p) != t0:
            try:
                return json.load(open(p, encoding='utf-8', errors='replace'))
            except Exception:
                pass
        time.sleep(0.1)
    raise RuntimeError('no newgame state after ' + op)


def wait_state(pred, what, limit=40):
    t0 = time.time()
    s = {}
    while time.time() - t0 < limit:
        s = ng('state')
        if pred(s):
            return s
        time.sleep(0.4)
    raise RuntimeError(f'timeout waiting for {what}: {s}')


def open_mods():
    V.ui('open')
    t0 = time.time()
    while time.time() - t0 < 15:
        st = V.ui('state')
        if st.get('open') == 1:
            time.sleep(0.5)
            return V.ui('state')
        time.sleep(0.2)
    raise RuntimeError('Mods window did not open')


def close_mods():
    V.ui('close')
    time.sleep(0.6)


def ctrl(st, name):
    return next((c for c in st.get('controls', []) if c.get('name') == name), None)


def outgame_unlocked():
    og = os.path.join(T.I, 'data', 'OutGame.json')
    d = json.load(open(og, encoding='utf-8-sig'))
    return bool((d.get('DifficultyUnlockSaveData') or {}).get('IsDownfallUnlocked', False))


def run_test():
    # Pre-seed crash consent="no" so Send crash reports + Privacy render in the right column without a first-run popup
    cdir = os.path.join(T.I, 'crash')
    os.makedirs(cdir, exist_ok=True)
    with open(os.path.join(cdir, 'consent.json'), 'w') as f:
        json.dump({'consent': 'no', 'install': 'test000000000000'}, f)

    a = T.start_a(enabled=('multiplayer',), extra_env={'DSL_UI_TEST': V.UI, 'DSL_CRASHREP': '1'})
    T.wait(lambda s: s.get('scene') == 1 and not s.get('busy'), 'A title')
    time.sleep(2.5)

    check('fresh profile: OutGame.json starts locked (IsDownfallUnlocked=false)', not outgame_unlocked())
    check('fresh profile: newgame.json absent', not os.path.exists(os.path.join(T.MODS, 'newgame.json')))

    # 1. Mods window Global settings: Unlock Devastation exists, OFF by default, alongside crash reports
    st = open_mods()
    ud = ctrl(st, 'unlock-devastation')
    cr = ctrl(st, 'crash-reports')
    sk = ctrl(st, 'size-key-minus')
    check('Mods Global settings: unlock-devastation exists and defaults OFF', ud is not None and ud.get('on') == 0, ud)
    check('Mods Global settings: crash-reports and size-key-minus also present', cr is not None and sk is not None, (cr, sk))
    V.ui('shot', name='1_mods_global_off')
    time.sleep(0.4)
    close_mods()

    # 2. New Game with toggle OFF: strictly vanilla (Devastation locked)
    ng('open')
    wait_state(lambda s: s['open'] and s['view_type'] == 0, 'New Game scenario screen')
    time.sleep(0.8)
    ng('next')
    s = wait_state(lambda s: s['settings_shown'] and s['view_type'] == 2, 'New Game settings screen')
    check('default OFF: Devastation is locked (unlocked=0, unlock_devastation=0, max_level=3)',
          s['unlocked'] == 0 and s['unlock_devastation'] == 0 and s['max_level'] == 3, s)
    ng('set', combat=3, management=3)
    time.sleep(0.5)
    s = ng('state')
    check('default OFF: at Very Hard (3), both "+" buttons are locked',
          (s['combat'], s['management'], s['inc_combat'], s['inc_management']) == (3, 3, 0, 0), s)
    ng('set', combat=4, management=4)
    time.sleep(0.5)
    s = ng('state')
    check('default OFF: requesting level 4 clamps to Very Hard (3)',
          (s['combat'], s['management']) == (3, 3), s)
    V.ui('shot', name='2_newgame_locked')

    # 3. Flip Unlock Devastation ON in Settings (no restart) -> unlocks live New Game immediately
    open_mods()
    res = V.ui('click', target='unlock-devastation')
    time.sleep(0.4)
    st2 = V.ui('state')
    ud2 = ctrl(st2, 'unlock-devastation')
    check('toggle ON: click succeeds and switch reads ON', res.get('ok') == 1 and ud2 is not None and ud2.get('on') == 1, (res, ud2))
    V.ui('shot', name='3_mods_global_on')
    close_mods()

    ngj = json.load(open(os.path.join(T.MODS, 'newgame.json'), encoding='utf-8'))
    check('toggle ON: saved unlock_devastation=true in newgame.json', ngj.get('unlock_devastation') is True, ngj)

    time.sleep(0.5)
    s = ng('state')
    check('toggle ON: live New Game unlocked immediately with no restart (unlocked=1, max_level=4, "+" open)',
          s['unlocked'] == 1 and s['unlock_devastation'] == 1 and s['max_level'] == 4 and s['inc_combat'] == 1 and s['inc_management'] == 1, s)
    ng('set', combat=4, management=4)
    time.sleep(0.5)
    s = ng('state')
    check('toggle ON: Devastation (4) selectable on combat and management with Ironman forced',
          (s['combat'], s['management'], s['iron']) == (4, 4, 1), s)
    V.ui('shot', name='4_newgame_unlocked')
    check('toggle ON: OutGame.json still untouched (IsDownfallUnlocked=false)', not outgame_unlocked())

    # 4. Flip Unlock Devastation back OFF while at Devastation -> clamps back to 3 and re-locks live
    open_mods()
    res3 = V.ui('click', target='unlock-devastation')
    time.sleep(0.4)
    st3 = V.ui('state')
    ud3 = ctrl(st3, 'unlock-devastation')
    check('toggle OFF again: click succeeds and switch reads OFF', res3.get('ok') == 1 and ud3 is not None and ud3.get('on') == 0, (res3, ud3))
    close_mods()

    time.sleep(0.5)
    s = ng('state')
    check('toggle OFF again: live New Game clamps 4->3 and re-locks "+" buttons immediately',
          (s['unlocked'], s['unlock_devastation'], s['max_level'], s['combat'], s['management'], s['inc_combat'], s['inc_management']) == (0, 0, 3, 3, 3, 0, 0), s)
    check('toggle OFF again: OutGame.json still untouched (IsDownfallUnlocked=false)', not outgame_unlocked())
    check('same single process throughout (no restart)', T.alive(a) and 'A: handoff written' not in T.dlog(), (a, T.game_pids()))
    ui_warns = [l for l in T.dlog().splitlines() if 'UI-RULE' in l]
    check('zero UI-RULE layout warnings in dsload.log', not ui_warns, ui_warns[:5])


def main():
    for p in T.game_pids():
        raise SystemExit(f'copy {X} already running: {p}')
    os.makedirs(T.SDIR, exist_ok=True)
    sv = os.path.join(T.I, 'data', 'Saves')
    if os.path.isdir(sv):
        old = os.path.join(T.I, 'old', time.strftime('%Y%m%d-%H%M%S') + '_saves')
        os.makedirs(os.path.dirname(old), exist_ok=True)
        shutil.move(sv, old)
    V.install()
    r.install_lang(X)
    threading.Thread(target=T.guard, daemon=True).start()
    try:
        run_test()
    except Exception as e:
        check('run finished', False, repr(e))
    finally:
        check('never frontmost, never a visible window (guard)', not T.violations, T.violations)
        T.stop_guard.set()
        for p in T.game_pids():
            try:
                r.send(X, {'cmd': 'quit'}, timeout=5, connect_wait=0)
            except Exception:
                pass
            time.sleep(2)
            if T.alive(p):
                os.kill(p, signal.SIGKILL)
        for f in ['dsload.log', 'dsload.prev.log', 'player.log']:
            src = os.path.join(T.I, f)
            if os.path.exists(src):
                shutil.copy2(src, os.path.join(OUT, f))
        for f in glob.glob(os.path.join(T.MODS, '*.json')):
            shutil.copy2(f, os.path.join(OUT, os.path.basename(f)))
        json.dump({'checks': T.checks, 'violations': T.violations}, open(os.path.join(OUT, 'summary.json'), 'w'), indent=1, default=str)
        n_ok = sum(c['ok'] for c in T.checks)
        print('RESULT', 'PASS' if T.checks and n_ok == len(T.checks) else 'FAIL', f'{n_ok}/{len(T.checks)}', OUT, flush=True)
    return 0 if T.checks and all(c['ok'] for c in T.checks) else 1


if __name__ == '__main__':
    sys.exit(main())
