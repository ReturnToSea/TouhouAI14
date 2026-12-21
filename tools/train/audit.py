"""Look-ahead audit: plays the main game (stages 1 to 6) with the player invincible and checks, on
every frame, the look-ahead against the game (native/audit.c, docs/notes/audit.md).

Each copy wanders at random and shoots only in a midboss's non-spell attacks, so every other attack
times out and plays in full. The hook writes runs/<copy job>/hook.log.audit; this script then
writes a combined report to runs/<name>/report.txt.

    python tools/train/audit.py run --name audit-1 --copies 3 [--last-stage 6] [--build build-audit]
    python tools/train/audit.py report --name audit-1
"""
import argparse
import collections
import json
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_random  # noqa: E402
from run_random import REPO  # noqa: E402

sys.path.insert(0, str(REPO / "tools" / "pc"))
from th14_control import MODE_AI, SPEEDS  # noqa: E402

KIND_NAMES = ["circle", "circle, scaled", "box", "box, scaled"]
MODELLED = 0x1 | 0x8  # effects the look-ahead models (native/observe.c bullet_path)
STALL_SECONDS = 60
# Speed mode (native/audit.c): the same wandering, no checks; times frames and training's decisions.
SPEED_MODES = {"ai": 3, "nolook": 4, "noai": 5}


def write_status(folder, status, lock):
    try:
        with lock:
            text = json.dumps(status, indent=1)
        tmp = folder / "status.json.tmp"
        tmp.write_text(text)
        tmp.replace(folder / "status.json")
    except OSError as e:  # a reader holding the file: try again next time
        print(f"status not written: {e!r}", flush=True)


def run_copy(name, index, seed, args, status, lock, pids):
    job = f"{name}-copy{index}"
    info = {"job": job, "pid": None}
    entry = status["copies"][index]

    def note(**fields):
        with lock:
            entry.update(fields)

    note(job=job, seed=seed, state="starting")
    try:
        info["pid"] = run_random.launch(job)
        pids[index] = info["pid"]
        hook = run_random.start_copy_game(info)  # Lunatic Reimu A, invincible; may relaunch
        job = info["job"]  # "-again" when it was relaunched
        pids[index] = info["pid"]
        note(job=job)
        if hook.get("version") < 25:
            raise RuntimeError("this hook build has no audit (shared block version 25)")
        hook.set("input", 0)
        hook.set("mode", MODE_AI)
        hook.set("audit_seed", seed)
        hook.set("audit", SPEED_MODES[args.speed] if args.speed else 2 if args.record else 1)
        hook.set("speed", SPEEDS["no-draw"])
        note(state="auditing")
        deadline = time.monotonic() + args.minutes * 60
        last_frames, last_change = -1, time.monotonic()
        end = None
        while end is None:
            frames, stage = hook.get("audit_frames"), hook.get("stage")
            note(frames=frames, stage=stage, stage_frame=hook.get("stage_frame"))
            if frames != last_frames:
                last_frames, last_change = frames, time.monotonic()
            if stage > args.last_stage:
                end = f"reached stage {stage}"
            elif time.monotonic() - last_change > STALL_SECONDS:
                end = f"no new frames for {STALL_SECONDS} s, in stage {stage}"
            elif time.monotonic() > deadline:
                end = f"time limit, in stage {stage}"
            elif not run_random.alive(info["pid"]):
                end = "game exited"
            else:
                time.sleep(1)
        note(end=end)
        # The hook writes the final report when `audit` is cleared, and counts every write.
        reports = hook.get("audit_reports")
        hook.set("audit", 0)
        written = False
        for _ in range(100):
            if hook.get("audit_reports") > reports:
                written = True
                break
            time.sleep(0.1)
        note(state="done" if written else "no final report (an earlier one may exist)")
    except Exception as e:  # noqa: BLE001 - recorded in the status file
        note(state="failed", error=repr(e))
    finally:
        if info["pid"]:
            run_random.stop(job, info["pid"])
            pids[index] = None


def run(args):
    run_random.BUILD = REPO / "native" / args.build
    folder = REPO / "runs" / args.name
    folder.mkdir(parents=True, exist_ok=False)
    status = {"name": args.name, "build": args.build, "last_stage": args.last_stage, "started": time.ctime(),
              "copies": [{} for _ in range(args.copies)]}
    lock = threading.Lock()
    pids = [None] * args.copies
    threads = []
    try:
        for i in range(args.copies):
            t = threading.Thread(target=run_copy, args=(args.name, i, args.seed + i, args, status, lock, pids))
            t.start()
            threads.append(t)
            time.sleep(5)  # menus one at a time
        while any(t.is_alive() for t in threads):
            write_status(folder, status, lock)
            time.sleep(5)
    finally:
        # However this ends (an error, Ctrl+C), leave no game running.
        for i, pid in enumerate(pids):
            if pid:
                run_random.stop(status["copies"][i].get("job", ""), pid)
    status["finished"] = time.ctime()
    write_status(folder, status, lock)
    speed_report(args) if args.speed else report(args)


def speed_report(args):
    """Per stage: each copy's real frames per second, and the decision's time (inputs + network)."""
    folder = REPO / "runs" / args.name
    status = json.loads((folder / "status.json").read_text())
    rows = collections.defaultdict(list)
    mode = None
    for c in status["copies"]:
        path = REPO / "runs" / c.get("job", "") / "hook.log.audit"
        if not c.get("job") or not path.exists():
            continue
        data = json.loads(path.read_text())
        mode = data.get("speed_mode")
        for st in data.get("stages", []):
            rows[st["stage"]].append(st)
    names = {1: "inputs with look-ahead", 2: "inputs without look-ahead", 3: "no decisions"}
    lines = [f"Speed: {args.name}, {names.get(mode, mode)}, {len(status['copies'])} copies at once",
             "stage | frames (all copies) | real frames/s per copy (median) | total real frames/s | "
             "decision mean us | decision max us | of which, mean us: bullets with paths, other bullet inputs, "
             "lasers read, enemy paths, look-ahead tests (with laser copy), rest; network and step"]
    for stage in sorted(rows):
        rs = rows[stage]
        frames = sum(r["frames"] for r in rs)
        per_copy = sorted(r["frames"] / r["wall"] for r in rs if r["wall"] > 0)
        med = per_copy[len(per_copy) // 2] if per_copy else 0.0
        decisions = sum(r["decisions"] for r in rs)
        mean_us = sum(r["ai_us"] for r in rs) / decisions if decisions else 0.0
        max_us = max(r["ai_max"] for r in rs)
        parts = [sum(r.get("parts", [0] * 6)[k] for r in rs) / decisions if decisions else 0.0 for k in range(6)]
        rest = mean_us - sum(parts)
        lines.append(f"{stage} | {frames} | {med:,.0f} | {sum(per_copy):,.0f} | {mean_us:,.1f} | {max_us:,.0f} | "
                     + ", ".join(f"{v:,.1f}" for v in parts) + f"; {rest:,.1f}")
    text = "\n".join(lines) + "\n"
    (folder / "speed.txt").write_text(text)
    print(text)


def attack_label(a):
    who = {0: "stage", 1: "midboss", 2: "boss"}[a["boss"]]
    if a["boss"]:
        who += f" phase {a['phase']}" + (" spell" if a["spell"] else " non-spell")
    return f"stage {a['stage']} {who}"


GONE_NAMES = [f"state {k}" for k in range(8)] + ["other state", "can't hit"]


def add_lists(total, part):
    """Per-frame-ahead lists of [checks, over tolerance, sum, max]."""
    for t, (n, over, sm, mx) in enumerate(part):
        row = total[t]
        row[0] += n
        row[1] += over
        row[2] += sm
        row[3] = max(row[3], mx)


def add(total, part):
    for k, v in enumerate(part):
        total[k] += v


def report(args):
    folder = REPO / "runs" / args.name
    status = json.loads((folder / "status.json").read_text())
    lines = []
    out = lines.append
    out(f"Look-ahead audit {args.name}: build {status['build']}, started {status['started']}")
    # Merge copies: attacks are matched by label and how many times that label came before, which
    # holds when the copies saw the same attacks in the same order (checked: differences are listed).
    merged = collections.OrderedDict()
    worst = []
    hit_examples = []
    gone_examples = []
    timing_examples = []
    laser_examples = []
    contact_examples = []
    sequences = {}
    tol = 0.01
    totals = collections.Counter()
    for c in status["copies"]:
        out(f"  {c.get('job')}: seed {c.get('seed')}, {c.get('state')}, {c.get('frames', 0)} frames, "
            f"{c.get('end', c.get('error', ''))}")
        path = REPO / "runs" / str(c.get("job")) / "hook.log.audit"
        if not path.exists():
            continue
        data = json.loads(path.read_text())
        if data.get("version") != 2:
            out("    report from an older audit build: skipped")
            continue
        tol = data["tolerance"]
        for k in ("untracked", "group_overflow", "path_overflows", "path_skips"):
            totals[k] += data[k]
        out(f"    untracked bullets {data['untracked']}, group overflow {data['group_overflow']}, "
            f"path pool full {data['path_overflows']}")
        seen = collections.Counter()
        keys = []
        # Stages past the last one asked for are only the few frames before the copy was stopped.
        sequences[c["job"]] = [attack_label(a) for a in data["attacks"]
                               if a["frames"] > 2 and a["stage"] <= status["last_stage"]]
        for a in data["attacks"]:
            label = attack_label(a)
            if a["stage"] > status["last_stage"]:
                keys.append(None)
                continue
            seen[label] += 1
            key = (label, seen[label])
            keys.append(key)
            m = merged.setdefault(key, {"label": label, "copies": 0, "frames": 0, "bullets": 0,
                                        "effects": collections.Counter(), "shapes": collections.Counter(),
                                        "laser_frames": 0, "laser_types": collections.Counter(),
                                        "grown": 0, "grow_max": 0.0, "hits": [[0] * 4 for _ in range(4)],
                                        "excluded": 0, "borderline": 0, "groups": {}, "radius_player": set(),
                                        "box": set(), "timer_resets": 0, "nonfinite": 0,
                                        "paths": [[0, 0, 0.0, 0.0] for _ in range(30)],
                                        "move": [[0, 0, 0.0, 0.0] for _ in range(30)],
                                        "radius": [0, 0, 0.0, 0], "timing": [0, 0, 0], "tested": [0, 0], "test_place": [0, 0, 0.0], "hit_kept": 0, "player_radius_pred": [0, 0, 0.0], "laser_pred": [0] * 8 + [0.0],
                                        "enemy_pred": [0] * 6 + [0.0] * 3 + [0] * 6, "contact": [0] * 17,
                                        "gone": [0] * 7, "cleared": [0, 0], "gone_kinds": [0] * 10, "skips": [0, 0],
                                        "steps": set(), "factor": [9e9, -9e9, 0], "push": 0})
            m["copies"] += 1
            m["frames"] += a["frames"]
            m["timer_resets"] += a["timer_resets"]
            m["nonfinite"] += a["nonfinite"]
            add_lists(m["paths"], a["paths"])
            add_lists(m["move"], a["move"])
            n, over, mx, box = a["radius"]
            m["radius"] = [m["radius"][0] + n, m["radius"][1] + over, max(m["radius"][2], mx), m["radius"][3] + box]
            add(m["timing"], a["timing"])
            add(m["tested"], a["tested"])
            m["hit_kept"] += a.get("hit_kept", 0)
            lp = a.get("laser_pred", [0] * 8 + [0.0])
            for k in range(8):
                m["laser_pred"][k] += lp[k]
            m["laser_pred"][8] = max(m["laser_pred"][8], lp[8] or 0.0)
            for k, v in enumerate(a.get("contact", [])):
                m["contact"][k] += v
            ep = a.get("enemy_pred")
            if ep:
                for k in list(range(6)) + list(range(9, 15)):
                    m["enemy_pred"][k] += ep[k]
                for k in range(6, 9):
                    m["enemy_pred"][k] = max(m["enemy_pred"][k], ep[k] or 0.0)
            pp = a.get("player_radius_pred", [0, 0, 0.0])
            m["player_radius_pred"][0] += pp[0]
            m["player_radius_pred"][1] += pp[1]
            m["player_radius_pred"][2] = max(m["player_radius_pred"][2], pp[2] or 0.0)
            tp = a.get("test_place", [0, 0, 0.0])
            m["test_place"][0] += tp[0]
            m["test_place"][1] += tp[1]
            m["test_place"][2] = max(m["test_place"][2], tp[2] or 0.0)
            gone = a["gone"]
            m["gone"][6] = max(m["gone"][6], gone[6])
            add(m["gone"], gone[:6] + [0])
            add(m["gone_kinds"], a["gone_kinds"])
            add(m["cleared"], a.get("cleared", [0, 0]))
            add(m["skips"], a["skips"])
            m["steps"].add(tuple(tuple(x) for x in a["steps"]))
            lo, hi, n = a["speed_factor"]
            m["factor"] = [min(m["factor"][0], lo), max(m["factor"][1], hi), m["factor"][2] + n]
            m["push"] += a["push_frames"]
            m["bullets"] += a["bullets"]
            m["effects"].update(a["effects"])
            for flags, w, h, scale, n in a["shapes"]:
                m["shapes"][(KIND_NAMES[(0 if flags & 0x10 else 2) + (1 if flags & 0x40 else 0)], w, h, scale)] += n
            m["laser_frames"] += a["laser_frames"]
            for vt, n in a["laser_types"]:
                m["laser_types"][hex(vt)] += n
            m["grown"] += a["grown_frames"]
            m["grow_max"] = max(m["grow_max"], a["grow_factor_max"])
            m["excluded"] += a["excluded"]
            m["borderline"] += a["borderline"]
            for k in range(4):
                for j in range(4):
                    m["hits"][k][j] += a["hits"][k][j]
            m["radius_player"].add(tuple(a["player_radius"]))
            m["box"].add((tuple(a["box_w"]), tuple(a["box_h"])))
        for g in data["groups"]:
            attack, mask, horizon, n, total, mx, over_tol, over_half, over_two, w = g
            key = keys[attack]
            if key is None:
                continue
            p = merged[key]["groups"].setdefault((mask, horizon), [0, 0.0, 0.0, 0, 0])
            p[0] += n
            p[1] += total
            p[2] = max(p[2], mx)
            p[3] += over_tol
            p[4] += over_two
            if horizon == 30 and w[0] > tol:
                worst.append((w[0], key[0], hex(mask), w))
        for name, examples in (("hit_examples", hit_examples), ("gone_examples", gone_examples),
                               ("timing_examples", timing_examples), ("laser_examples", laser_examples),
                               ("contact_examples", contact_examples)):
            for e in data.get(name, []):
                if keys[e["attack"]] is None:
                    continue
                e["label"] = keys[e["attack"]][0]
                examples.append(e)

    if len(sequences) > 1:
        first_job, first = next(iter(sequences.items()))
        for job, seq in sequences.items():
            if seq != first:
                out(f"  NOTE: {job} saw a different list of attacks from {first_job} (attacks over 2 frames); "
                    f"merged results after the first difference may mix attacks")
    out(f"\nTolerance: {tol:g} px. Path pool full {totals['path_overflows']} times; untracked bullets "
        f"{totals['untracked']}; effect groups that didn't fit {totals['group_overflow']}.")

    out("\n== Problems ==")
    problems = 0

    def problem(text):
        nonlocal problems
        problems += 1
        out("  " + text)

    for key, m in merged.items():
        name = f"{m['label']} (#{key[1]})"
        bad = [(t + 1, row) for t, row in enumerate(m["paths"]) if row[1]]
        if bad:
            worst_t, worst_row = max(bad, key=lambda tr: tr[1][3])
            problem(f"path: {name}: off by more than {tol:g} px from {bad[0][0]} frames ahead; "
                    f"at {worst_t} ahead {worst_row[1]} of {worst_row[0]}, max {worst_row[3]:.3f}")
            for (mask, horizon), p in sorted(m["groups"].items()):
                if p[3] and horizon in (1, 30):
                    out(f"      effects {hex(mask)}"
                        f"{' (unmodelled ' + hex(mask & ~MODELLED) + ')' if mask & ~MODELLED else ''}, {horizon} ahead: "
                        f"{p[3]} of {p[0]} over, mean {p[1] / max(p[0], 1):.3f}, max {p[2]:.3f}")
        n, over, mx, box = m["radius"]
        if over:
            problem(f"hitbox radius: {name}: {over} of {n} checks off by more than {tol:g}, max {mx:.3f}")
        if box:
            problem(f"hitbox radius: {name}: {box} checks of box bullets, which have no rule here")
        n, more, less = m["timing"]
        if more or less:
            problem(f"test timing: {name}: of {n} checks, the game tested more often than predicted in {more}, "
                    f"less often in {less}")
        checks, rects, over, count_wrong, gone_wrong, alive_wrong, cancelled, frozen, mx = m["laser_pred"]
        if over or count_wrong or gone_wrong or alive_wrong:
            problem(f"lasers: {name}: of {checks} predictions ({rects} rectangles), {over} rectangles off by more than "
                    f"{tol:g} (max {mx:.3f}), {count_wrong} with a different number of rectangles, {gone_wrong} gone "
                    f"when predicted there, {alive_wrong} there when predicted gone ({cancelled} cancelled by the "
                    f"game, left out; {frozen} of a laser the copy held still)")
        ep = m["enemy_pred"]
        if any(ep[3:6]) or ep[11] or ep[12] or ep[13]:
            hs = ", ".join(f"{h} frames: {ep[3 + i]} of {ep[i]} off (max {ep[6 + i]:.2f})" for i, h in enumerate((1, 8, 30)))
            problem(f"enemy bodies: {name}: {hs}; {ep[11]} radius changed; {ep[12]} enemy frames with a rotated box "
                    f"(look-ahead: circle), {ep[13]} with their own contact test ({ep[9]} gone, {ep[10]} lost contact, "
                    f"{ep[14]} across a hit or attack change, left out)")
        ct = m["contact"]
        if any(ct[5 * i + k] for i in range(3) for k in (1, 2)) or ct[16] < ct[15]:
            problem(f"enemy contact: {name}: " + ", ".join(
                f"{h} frames: of {ct[5 * i]}, {ct[5 * i + 1]} touchable when predicted not, {ct[5 * i + 2]} the other way"
                for i, h in enumerate((1, 8, 30))) + f"; {ct[16]} of {ct[15]} times one became touchable were known "
                f"from up to 30 frames before")
        n, over, mx = m["player_radius_pred"]
        if over:
            problem(f"player radius: {name}: of {n} predictions, {over} off by more than {tol:g}, max {mx:.3f}")
        n, over, mx = m["test_place"]
        if over:
            problem(f"test place: {name}: of {n} tests, {over} were more than {tol:g} px from where predicted, "
                    f"max {mx:.3f}")
        gone, hit, checks, unpredicted, alive_checks, alive_unpredicted, most = m["gone"]
        if unpredicted:
            kinds = {GONE_NAMES[k]: v for k, v in enumerate(m["gone_kinds"]) if v}
            problem(f"removal: {name}: {gone} bullets gone ({hit} after a hit, {m['cleared'][0]} cleared by the "
                    f"game and left out; became {kinds}; up to {most} in one frame); {unpredicted} of {checks} "
                    f"earlier predictions said still there")
        if alive_unpredicted:
            problem(f"removal: {name}: {alive_unpredicted} of {alive_checks} checks found a bullet predicted gone")
        for k in range(4):
            tests, both, game_only, ours_only = m["hits"][k]
            if game_only or ours_only:
                problem(f"hits: {name}, {KIND_NAMES[k]} bullets: {tests} tests, both hit {both}, only the game "
                        f"{game_only}, only the look-ahead {ours_only} ({m['borderline']} within {tol:g} px of touching, "
                        f"all shapes)")
        bad = [(t + 1, row) for t, row in enumerate(m["move"]) if row[1]]
        if bad:
            worst_t, worst_row = max(bad, key=lambda tr: tr[1][3])
            problem(f"player movement: {name}: off by more than {tol:g} px from {bad[0][0]} frames ahead; "
                    f"at {worst_t} ahead {worst_row[1]} of {worst_row[0]}, max {worst_row[3]:.3f}")
        if m["nonfinite"]:
            problem(f"non-finite path errors: {name}: {m['nonfinite']}")
    for k, text in (("path_overflows", "path pool full"), ("group_overflow", "effect groups that didn't fit"),
                    ("untracked", "untracked bullets")):
        if totals[k]:
            problem(f"{text}: {totals[k]}")
    if not problems:
        out("  none")

    out("\n== Attacks ==")
    for key, m in merged.items():
        out(f"\n{m['label']} (#{key[1]}): {m['copies']} copies, {m['frames']} frames, {m['bullets']} bullets")
        if m["effects"]:
            out(f"  effects (bullet frames): {dict(m['effects'].most_common())}")
        for (kind, w, h, scale), n in m["shapes"].most_common():
            out(f"  shape {kind}: width {w:g}, height {h:g}, scale {scale:g}: {n} bullet frames")
        if m["laser_frames"]:
            lp = m["laser_pred"]
            out(f"  lasers: {m['laser_frames']} laser frames, types {dict(m['laser_types'])}; predictions {lp[0]}, "
                f"rectangles {lp[1]}, max off {lp[8]:.3f}, cancelled {lp[6]}, held still {lp[7]}")
        hits = [f"{KIND_NAMES[k]} {m['hits'][k][0]} tests ({m['hits'][k][1]} hits)" for k in range(4) if m["hits"][k][0]]
        if hits:
            out(f"  hit tests: {'; '.join(hits)}; {m['excluded']} skipped (dialogue or player not in play)")
        out(f"  player radius {sorted(m['radius_player'])}, box (width, height) {sorted(m['box'])}; hitbox grown "
            f"{m['grown']} frames, factor up to {m['grow_max']:.3f}; radius predictions {m['player_radius_pred'][0]}, "
            f"max off {m['player_radius_pred'][2]:.3f}")
        out(f"  player steps (straight, diagonal, focused straight, focused diagonal; min-max) {sorted(m['steps'])}; "
            f"speed factor {m['factor'][0]:g}-{m['factor'][1]:g} ({m['factor'][2]} frames not 1), push frames {m['push']}")
        p30, p1 = m["paths"][29], m["paths"][0]
        out(f"  paths: 1 ahead n {p1[0]} max {p1[3]:.3f}; 30 ahead n {p30[0]} max {p30[3]:.3f}; "
            f"checks left out: {m['skips'][0]} predicted in an earlier attack, {m['skips'][1]} action changed")
        out(f"  hitbox radius checks {m['radius'][0]} (max off {m['radius'][2]:.3f}); test timing checks {m['timing'][0]}; "
            f"tested after the move {m['tested'][0]}, before {m['tested'][1]}; hits by bullets that stay "
            f"{m['hit_kept']} (predictions across them left out)")
        gone = m["gone"]
        kinds = {GONE_NAMES[k]: v for k, v in enumerate(m["gone_kinds"]) if v}
        out(f"  bullets gone {gone[0]} ({gone[1]} after a hit; became {kinds}; up to {gone[6]} in one frame)")
        mv = [(t + 1, row) for t, row in enumerate(m["move"]) if row[0]]
        if mv:
            out(f"  player movement: 1 ahead n {m['move'][0][0]} max {m['move'][0][3]:.3f}; "
                f"30 ahead n {m['move'][29][0]} max {m['move'][29][3]:.3f}")
        if m["timer_resets"]:
            out(f"  frames on which a bullet's timer went back: {m['timer_resets']}")
        for (mask, horizon), p in sorted(m["groups"].items()):
            if horizon in (1, 8, 30):
                out(f"  path {hex(mask):>12s} {horizon:2d} ahead: n {p[0]:8d}, mean {p[1] / max(p[0], 1):7.3f}, "
                    f"max {p[2]:7.2f}, over {tol:g} px {p[3]}")

    out(f"\n== Worst 30-frame predictions (error, attack, effects, [error, frame, timer, state, effects, vx, vy, "
        f"speed, angle]) ==")
    for w in sorted(worst, reverse=True)[:30]:
        out(f"  {w[0]:.3f} {w[1]} {w[2]} {w[3]}")
    out(f"\n== Hit disagreements ({len(hit_examples)} recorded, up to 200 per copy) ==")
    for e in hit_examples[:60]:
        out(f"  {e['label']} frame {e['frame']}: {KIND_NAMES[e['kind']]} flags {hex(e['flags'])} w {e['w']:g} h {e['h']:g} "
            f"scale {e['scale']:g}, effects {hex(e['effects'])}, game {e['game']} ours {e['ours']}, offset ({e['dx']:.2f}, {e['dy']:.2f}), "
            f"radius {e['radius']:.2f}, player radius {e['player_radius']:.2f}, player box {e['box']}, "
            f"grown {e['grown']} ({e['grow_factor']:.3f})")
    out(f"\n== Bullets gone that the look-ahead had still there 1 frame earlier (not hits or clears; {len(gone_examples)} recorded, up to 200 per copy) ==")
    for e in gone_examples[:60]:
        out(f"  {e['label']} frame {e['frame']}: became {GONE_NAMES[e['kind']]} (state {e['state']}, flags {hex(e['flags'])}), "
            f"effects {hex(e['effects'])}, timer {e['timer']}, at ({e['x']:.1f}, {e['y']:.1f})")
    out(f"\n== Test timing disagreements ({len(timing_examples)} recorded, up to 200 per copy and 6 per attack) ==")
    for e in timing_examples[:60]:
        out(f"  {e['label']} frame {e['frame']}, predicted {e['back']} frames before: {e['predicted']} tests predicted, "
            f"{e['actual']} by the game; when predicted state {e['state']} timer {e['timer']}; now effects "
            f"{hex(e['effects'])} flags {hex(e['flags'])} at ({e['x']:.1f}, {e['y']:.1f}); player state "
            f"{e['player_state']}, dialogue {e['dialogue']}; the game's tests from {e.get('sites', '?')} "
            f"(1 spawning, 2 flying, 4 other), state then {e.get('test_state', '?')}, age now {e.get('age', '?')}")
    total = [sum(m["contact"][k] for m in merged.values()) for k in range(17)]
    out("\n== Whether enemies can be touched ==")
    for i, h in enumerate((1, 8, 30)):
        n, missed, false, old_missed, old_false = total[5 * i:5 * i + 5]
        out(f"  {h} frames ahead: {n} checks; touchable when predicted not: {missed} (taken to stay as now: {old_missed}); "
            f"predicted touchable when not: {false} (as now: {old_false})")
    out(f"  became touchable {total[15]} times, {total[16]} with every earlier prediction (up to 30 frames) right; "
        f"{len(contact_examples)} others recorded")
    for e in contact_examples[:40]:
        out(f"  {e['label']} frame {e['frame']}: not predicted {e['h']} frames before, flags now {hex(e['flags'])}, "
            f"countdown {e['left']}")
    out(f"\n== Laser predictions 1 frame ahead that were wrong ({len(laser_examples)} recorded) ==")
    out("  fields: effects, manager flags, state, grace, nodes, x, y, angle, length, width, max length, speed, "
        "travel, cut, time; rectangle: x, y, length, angle, width")
    kinds = {0: "rectangle off", 1: "number of rectangles", 2: "gone when predicted there"}
    for e in laser_examples[:60]:
        out(f"  {e['label']} frame {e['frame']}: {kinds.get(e['kind'])} (err {e['err']:.3f}), type {hex(e['vtable'])}")
        out(f"    before {[round(v, 3) if isinstance(v, float) else v for v in e['before']]}")
        if e["kind"] != 2:
            out(f"    now    {[round(v, 3) if isinstance(v, float) else v for v in e['now']]}")
            out(f"    rectangles predicted {e['pred_n']} {[round(v, 3) for v in e['pred_r']]}, game {e['now_n']} "
                f"{[round(v, 3) for v in e['now_r']]}")
    text = "\n".join(lines) + "\n"
    (folder / "report.txt").write_text(text)
    print(text)


def main():
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest="command", required=True)
    r = sub.add_parser("run")
    r.add_argument("--name", required=True)
    r.add_argument("--copies", type=int, default=3)
    r.add_argument("--seed", type=int, default=1, help="the first copy's wandering seed; the others count up")
    r.add_argument("--last-stage", type=int, default=6)
    r.add_argument("--minutes", type=float, default=60, help="time limit per copy")
    r.add_argument("--build", default="build-audit")
    r.add_argument("--record", action="store_true",
                   help="also record whole bullets and their next 30 frames (<copy job>/hook.log.record)")
    r.add_argument("--speed", choices=sorted(SPEED_MODES),
                   help="no checks: time frames and decisions per stage (ai: with look-ahead, nolook, noai)")
    p = sub.add_parser("report")
    p.add_argument("--name", required=True)
    p = sub.add_parser("speed")
    p.add_argument("--name", required=True)
    args = parser.parse_args()
    {"run": run, "report": report, "speed": speed_report}[args.command](args)


if __name__ == "__main__":
    main()
