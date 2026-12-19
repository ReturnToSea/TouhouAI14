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
        hook.set("audit", 1)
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
    report(args)


def attack_label(a):
    who = {0: "stage", 1: "midboss", 2: "boss"}[a["boss"]]
    if a["boss"]:
        who += f" phase {a['phase']}" + (" spell" if a["spell"] else " non-spell")
    return f"stage {a['stage']} {who}"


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
    sequences = {}
    for c in status["copies"]:
        out(f"  {c.get('job')}: seed {c.get('seed')}, {c.get('state')}, {c.get('frames', 0)} frames, "
            f"{c.get('end', c.get('error', ''))}")
        path = REPO / "runs" / str(c.get("job")) / "hook.log.audit"
        if not path.exists():
            continue
        data = json.loads(path.read_text())
        out(f"    untracked bullets {data['untracked']}, group overflow {data['group_overflow']}")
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
                                        "excluded": 0, "paths": {}, "radius": set(), "box": set(),
                                        "timer_resets": 0, "nonfinite": 0,
                                        "move": [[0, 0.0, 0.0, 0] for _ in data["horizons"]]})
            m["copies"] += 1
            m["frames"] += a["frames"]
            m["timer_resets"] += a["timer_resets"]
            m["nonfinite"] += a["nonfinite"]
            for k, (n, total, mx, over) in enumerate(a["move"]):
                mv = m["move"][k]
                mv[0] += n
                mv[1] += total
                mv[2] = max(mv[2], mx)
                mv[3] += over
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
            for k in range(4):
                for j in range(4):
                    m["hits"][k][j] += a["hits"][k][j]
            m["radius"].add(tuple(a["player_radius"]))
            m["box"].add((tuple(a["box_w"]), tuple(a["box_h"])))
        for g in data["groups"]:
            attack, mask, horizon, n, total, mx, over_half, over_two, w = g
            key = keys[attack]
            if key is None:
                continue
            p = merged[key]["paths"].setdefault((mask, horizon), [0, 0.0, 0.0, 0, 0])
            p[0] += n
            p[1] += total
            p[2] = max(p[2], mx)
            p[3] += over_half
            p[4] += over_two
            if horizon == 30 and w[0] > 0.5:
                worst.append((w[0], key[0], hex(mask), w))
        for e in data["hit_examples"]:
            if keys[e["attack"]] is None:
                continue
            e["label"] = keys[e["attack"]][0]
            hit_examples.append(e)

    if len(sequences) > 1:
        first_job, first = next(iter(sequences.items()))
        for job, seq in sequences.items():
            if seq != first:
                out(f"  NOTE: {job} saw a different list of attacks from {first_job} (attacks over 2 frames); "
                    f"merged results after the first difference may mix attacks")
    horizons = data["horizons"] if sequences else []
    out("\n== Problems ==")
    problems = 0
    for key, m in merged.items():
        for (mask, horizon), p in sorted(m["paths"].items()):
            if p[2] > 0.5 and horizon in (1, 30):
                problems += 1
                out(f"  path: {m['label']} (#{key[1]}), effects {hex(mask)}"
                    f"{' (unmodelled ' + hex(mask & ~MODELLED) + ')' if mask & ~MODELLED else ''}, {horizon} frames "
                    f"ahead: {p[3]} of {p[0]} off by more than 0.5 px, mean {p[1] / max(p[0], 1):.2f}, max {p[2]:.2f}")
        for k in range(4):
            tests, both, game_only, ours_only = m["hits"][k]
            if game_only or ours_only:
                problems += 1
                out(f"  hits: {m['label']} (#{key[1]}), {KIND_NAMES[k]} bullets: {tests} tests, both hit {both}, "
                    f"only the game {game_only}, only the look-ahead {ours_only}")
        for k, (n, total, mx, over) in enumerate(m["move"]):
            if over:
                problems += 1
                out(f"  player movement: {m['label']} (#{key[1]}), {horizons[k]} frames ahead: {over} of {n} "
                    f"off by more than 0.5 px, mean {total / max(n, 1):.2f}, max {mx:.2f}")
        if m["nonfinite"]:
            problems += 1
            out(f"  non-finite path errors: {m['label']} (#{key[1]}): {m['nonfinite']}")
        if m["grown"]:
            problems += 1
            out(f"  player hitbox grown: {m['label']} (#{key[1]}) for {m['grown']} frames, factor up to {m['grow_max']:.3f}")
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
            out(f"  lasers: {m['laser_frames']} laser frames, types {dict(m['laser_types'])}")
        hits = [f"{KIND_NAMES[k]} {m['hits'][k][0]} tests ({m['hits'][k][1]} hits)" for k in range(4) if m["hits"][k][0]]
        if hits:
            out(f"  hit tests: {'; '.join(hits)}; {m['excluded']} skipped (dialogue or player not in play)")
        out(f"  player radius {sorted(m['radius'])}, box (width, height) {sorted(m['box'])}")
        moves = [f"{horizons[k]} ahead n {n} max {mx:.2f}" for k, (n, _, mx, _) in enumerate(m["move"]) if n]
        if moves:
            out(f"  player movement: {'; '.join(moves)}")
        if m["timer_resets"]:
            out(f"  bullets whose timer went back in place: {m['timer_resets']}")
        for (mask, horizon), p in sorted(m["paths"].items()):
            if horizon in (1, 8, 30):
                out(f"  path {hex(mask):>12s} {horizon:2d} ahead: n {p[0]:8d}, mean {p[1] / max(p[0], 1):7.3f}, "
                    f"max {p[2]:7.2f}, over 0.5 px {p[3]}")

    out("\n== Worst 30-frame predictions (error, attack, effects, [error, frame, timer, state, effects, vx, vy, speed, angle]) ==")
    for w in sorted(worst, reverse=True)[:30]:
        out(f"  {w[0]:.2f} {w[1]} {w[2]} {w[3]}")
    out(f"\n== Hit disagreements ({len(hit_examples)} recorded, up to 200 per copy) ==")
    for e in hit_examples[:60]:
        out(f"  {e['label']} frame {e['frame']}: {KIND_NAMES[e['kind']]} flags {hex(e['flags'])} w {e['w']:g} h {e['h']:g} "
            f"scale {e['scale']:g}, effects {hex(e['effects'])}, game {e['game']} ours {e['ours']}, offset ({e['dx']:.2f}, {e['dy']:.2f}), "
            f"radius {e['radius']:.2f}, player radius {e['player_radius']:.2f}, player box {e['box']}, "
            f"grown {e['grown']} ({e['grow_factor']:.3f})")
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
    p = sub.add_parser("report")
    p.add_argument("--name", required=True)
    args = parser.parse_args()
    run(args) if args.command == "run" else report(args)


if __name__ == "__main__":
    main()
