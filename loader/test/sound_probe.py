#!/usr/bin/env python3
"""Helpers of silent_test.py: sound-probe (test/sound_probe.c, test only) on one hidden test copy (DSL_TEST_COPY).
probe() writes one request line (state | open | slider g v | mute g 0/1 | uisfx) and returns the answer lines from the copy's
dsload.log; state() reads the game's mixer, the stored settings and the Options window's mixer; slider_case() moves a slider
the player's way (SubUI_Slider.SetValue) and checks that the game's mixer follows.
The rest of this file tested the sound-fix mod. The game fixed that bug itself in build 27316807 and the loader refuses the mod."""
import os, re, shutil, sys, time
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import lrig as r
X = os.environ.get('DSL_TEST_COPY', 'U'); I = r.idir(X)
LB = os.path.dirname(HERE)
H = os.path.expanduser('~')
DS_BUILD = os.environ.get('DS_BUILD') or (open(os.path.join(I, '.build')).read().strip() if os.path.exists(os.path.join(I, '.build')) else '25846389')
GROUPS = ['Master', 'BGM', 'Ambience_BGM', 'SFX', 'UI_SFX']
checks = []


def log(*a): print(time.strftime('%H:%M:%S'), *a, flush=True)
def check(name, ok, detail=''):
    checks.append({'name': name, 'ok': bool(ok), 'detail': str(detail)[:400]}); log('PASS' if ok else 'FAIL', name, '' if ok else detail)
def dlog():
    try: return open(os.path.join(I, 'dsload.log'), errors='replace').read()
    except OSError: return ''
def aside(p, out):
    """never delete: a file / folder of the copy goes to <out>/aside/"""
    if os.path.lexists(p):
        d = os.path.join(out, 'aside'); os.makedirs(d, exist_ok=True)
        shutil.move(p, os.path.join(d, os.path.basename(p) + '.%d' % (time.time() * 1000 % 100000)))


def probe(line, end, limit=20):
    """one request; the dsload.log lines 'sound-probe: ...' it wrote, up to the line that contains `end`"""
    mark = len(dlog())
    p = os.path.join(I, 'sound_probe_req.txt'); open(p + '.tmp', 'w').write(line + '\n'); os.replace(p + '.tmp', p)
    t0 = time.time()
    while time.time() - t0 < limit:
        L = [l.split('sound-probe: ', 1)[1] for l in dlog()[mark:].splitlines() if 'sound-probe: ' in l]
        if any(end in l for l in L): return L
        time.sleep(0.3)
    return [l.split('sound-probe: ', 1)[1] for l in dlog()[mark:].splitlines() if 'sound-probe: ' in l]


def vols(line):
    return {k: float(v) for k, v in re.findall(r'(\w+)=(-?[\d.]+)', line)}


def state():
    """{'game': {group: dB}, 'stored': {group: dB}, 'window': {...} or None, 'same': bool or None}"""
    L = probe('state', 'state done')
    S = {'game': {}, 'stored': {}, 'window': None, 'same': None, 'raw': L}
    for l in L:
        if l.startswith('state: game mixer'): S['game'] = vols(l.split(':', 2)[2])
        elif l.startswith('state: stored:'): S['stored'] = vols(l.split('stored:', 1)[1])
        elif l.startswith('state: window mixer IS'): S['same'] = True
        elif l.startswith('state: window mixer is NOT'): S['same'] = False
        elif l.startswith('state: window mixer'): S['window'] = vols(l.split(':', 2)[2])
    log('state game', S['game'], 'stored', S['stored'], 'window', S['window'], 'same', S['same'])
    return S


def near(a, b): return a is not None and b is not None and abs(a - b) < 0.05


def down():
    try:
        if r.alive(r.read_pid(X)): r.stop(X)
    except Exception as e: log('stop:', e)


def open_window():
    log('open', probe('open', 'open:'))
    t0 = time.time()
    while time.time() - t0 < 30:
        S = state()
        if S['window'] is not None: return S
        time.sleep(1)
    return S


def slider_case(tag, g, v, S0):
    """move group g's slider to v; the game's mixer must follow the stored value at once"""
    log('slider', probe(f'slider {g} {v}', 'slider'))
    name = GROUPS[g]; t0 = time.time()
    while True:                                        # the stored value changes when the game's event queue runs (next frames)
        S = state()
        if not near(S['stored'].get(name), S0['stored'].get(name)) or time.time() - t0 > 10: break
        time.sleep(0.5)
    st, gm = S['stored'].get(name), S['game'].get(name)
    check(f'{tag}: {name} slider {v}: the game stored it (stored {st} dB, was {S0["stored"].get(name)} dB)',
          st is not None and st > -80 and not near(st, S0['stored'].get(name)), S['raw'])
    check(f'{tag}: {name} slider {v}: the mixer the sounds play through follows at once (game {gm} dB = stored {st} dB)', near(gm, st), S['raw'])
    return S
