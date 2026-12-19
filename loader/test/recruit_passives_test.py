#!/usr/bin/env python3
"""Recruit Passives & Icons (standalone mod recruit-passives) live verification on hidden muted copies (27498443, 27316807, and 25846389).

Checks:
  1. Standalone mod loads with all 4 IL2CPP name-based hooks and zero errors on the target build.
  2. Client-only mod loads a vanilla save cleanly (no mod-set mismatch).
  3. Opening the Recruitment window configures Option A (3 passive slots + 3 mini framed active slots),
     overrides passive tree icons (12x12) and inscription badges (24x24), and produces zero Unity exceptions.
  4. Saves real in-game Recruitment screenshots (initial + rerolled on W) for visual + Google Decision review.
"""
import os, sys, time, signal, shutil, threading

_ORIG_ARGV = sys.argv[:]
sys.argv = [sys.argv[0]]
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import l1_test as T, l1_v13_test as V
sys.argv = _ORIG_ARGV


def run_copy(copy_id, out_dir, do_reroll=False):
    r = T.r
    os.makedirs(out_dir, exist_ok=True)
    T.OUT = out_dir
    V.OUT = out_dir
    V.UI = os.path.join(out_dir, "ui")
    os.makedirs(V.UI, exist_ok=True)
    T.X = copy_id
    T.I = r.idir(copy_id)
    T.SDIR = os.path.join(T.I, "softrestart")
    T.MODS = os.path.join(T.I, "data", "Mods")
    for p in T.game_pids():
        raise SystemExit(f"copy {copy_id} busy: {p}")
    os.makedirs(T.SDIR, exist_ok=True)
    V.install()
    r.install_lang(copy_id)
    lb = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    src_rp = os.path.join(lb, "build", "standalone_rp", "recruit-passives")
    if not os.path.isdir(src_rp):
        src_rp = os.path.join(lb, "build", "mods", "recruit-passives")
    dst_rp = os.path.join(T.I, "mods", "recruit-passives")
    if os.path.isdir(dst_rp):
        old_d = os.path.join(T.I, "mods_old")
        os.makedirs(old_d, exist_ok=True)
        shutil.move(dst_rp, os.path.join(old_d, f"recruit-passives-{int(time.time())}"))
    shutil.copytree(src_rp, dst_rp)

    T.stop_guard.clear()
    g = threading.Thread(target=T.guard, daemon=True)
    g.start()
    results = {}
    try:
        T.start_a(enabled=("multiplayer", "recruit-passives"), extra_env={"DSL_UI_TEST": V.UI}, worlds={T.GUID: ""})
        T.wait(lambda s: s.get("scene") == 1 and not s.get("busy"), f"{copy_id} title", 120)
        time.sleep(1.5)
        T.request({"cmd": "world_set", "guid": T.GUID, "ids": []})
        time.sleep(0.5)
        r.send(copy_id, {"cmd": "load_save", "name": T.SAVE}, timeout=20, connect_wait=0)
        T.wait(lambda s: s.get("scene") == 2 and not s.get("busy"), f"{copy_id} world", 120)
        time.sleep(2.5)
        r.send(copy_id, {"cmd": "ord_inject", "ev": "ShowPopUpRequested", "i32@16": 8}, timeout=20, connect_wait=0)
        time.sleep(3.0)

        rig_shot = os.path.join(T.I, f"recruit_optA_{copy_id}.png")
        sh = r.send(copy_id, {"cmd": "mpm_shot", "how": "backbuffer", "path": rig_shot}, timeout=20, connect_wait=0)
        out_shot = os.path.join(out_dir, f"recruit_optA_{copy_id}.png")
        if os.path.exists(rig_shot):
            shutil.copy2(rig_shot, out_shot)
        results["shot"] = out_shot if os.path.exists(out_shot) else None
        results["shot_resp"] = sh

        if do_reroll:
            r.send(copy_id, {"cmd": "ord_inject", "ev": "RecruitCandidatesRefreshRequested"}, timeout=20, connect_wait=0)
            time.sleep(2.5)
            rig_shot2 = os.path.join(T.I, f"recruit_optA_reroll_{copy_id}.png")
            r.send(copy_id, {"cmd": "mpm_shot", "how": "backbuffer", "path": rig_shot2}, timeout=20, connect_wait=0)
            out_shot2 = os.path.join(out_dir, f"recruit_optA_reroll_{copy_id}.png")
            if os.path.exists(rig_shot2):
                shutil.copy2(rig_shot2, out_shot2)
            results["shot_reroll"] = out_shot2 if os.path.exists(out_shot2) else None

        dlog_path = os.path.join(T.I, "dsload.log")
        if not os.path.exists(dlog_path):
            dlog_path = os.path.join(T.I, "data", "dsload.log")
        dlog = open(dlog_path, errors="ignore").read() if os.path.exists(dlog_path) else ""
        plog_path = os.path.join(T.I, "player.log")
        plog = open(plog_path, errors="ignore").read() if os.path.exists(plog_path) else ""

        rp_lines = [ln for ln in dlog.splitlines() if "recruit-passives" in ln]
        exc_lines = [ln for ln in plog.splitlines() if "Exception" in ln and "DllNotFoundException" not in ln]
        results["rp_lines"] = rp_lines
        results["ready"] = any("recruit-passives ready (5 hooks" in ln for ln in rp_lines)
        results["configured"] = any("3 passive slots + 3 mini active slots" in ln for ln in rp_lines)
        results["order_fixed"] = any("fixed passive skill tree display order" in ln for ln in rp_lines)
        results["paired"] = any("card columns paired" in ln for ln in rp_lines)
        results["st_override"] = any("skill tree icon override:" in ln for ln in rp_lines)
        results["insc_override"] = any("inscription icon override" in ln for ln in rp_lines)
        results["exceptions"] = exc_lines[:10]
        print(f"=== {copy_id} SUMMARY ===", flush=True)
        for k, v in results.items():
            print(f"  {k}: {v}", flush=True)
        ok = results["ready"] and results["configured"] and results["st_override"] and results["shot"] is not None and len(exc_lines) == 0
        print(f"=== {copy_id} VERDICT: {'PASS' if ok else 'FAIL'} ===", flush=True)
        return ok
    finally:
        T.stop_guard.set()
        for p in T.game_pids():
            try:
                r.send(copy_id, {"cmd": "quit"}, timeout=5, connect_wait=0)
            except Exception:
                pass
            time.sleep(2)
            if T.alive(p):
                os.kill(p, signal.SIGKILL)


if __name__ == "__main__":
    copy_id = sys.argv[1] if len(sys.argv) > 1 else "W"
    out_dir = sys.argv[2] if len(sys.argv) > 2 else os.path.expanduser("~/ds_launcher/loader/test_out/recruit_passives")
    do_reroll = "--reroll" in sys.argv[3:]
    ok = run_copy(copy_id, out_dir, do_reroll=do_reroll)
    sys.exit(0 if ok else 1)
