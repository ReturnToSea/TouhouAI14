"""Plays deaths from an evaluation again in a drawing game copy, and screenshots their last moments.

    .venv\\Scripts\\python tools/train/replay.py --eval NAME [--per-type 2] [--policies greedy,sample]
        [--frames 90] [--every 6] [--build build]

Start it as a desktop.ps1 job, after tools/train/deaths.py has written runs/NAME/deaths.json. The
evaluation must have used fixed starts (the default since 2026-12-18): then a copy given the same
seed and section saves the same snapshots, and replaying a death's recorded actions from its slot
and gameplay seed plays out the same death.

Picks up to --per-type deaths of each type (from the policies given), launches one drawing copy
per seed and section needed, and for each death holds the game every --every frames over its
last --frames frames for a screenshot. Writes, in runs/NAME/replays/:

- <section>-<policy>-<type>-e<episode>/f<frame>.png: the screenshots;
- <same name>.png: them side by side, labelled with the frames left before the death;
- replays.json: each replay, and whether it reproduced the death (same length, ended in a death).
"""

import argparse
import json
import shutil
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import run_random  # noqa: E402
from run_random import REPO, Run, alive, desktop, launch, stop  # noqa: E402
from th14_control import Hook, MODE_AI, SPEEDS, request_restart, start_game  # noqa: E402

POLICY_STILL = 3


def set_up(copy_info):
    """The same setup as an evaluation copy with fixed starts (tools/train/evaluate.py)."""
    hook = Hook(copy_info["pid"])
    copy_info["hook"] = hook
    try:
        start_game(hook)
    except TimeoutError:
        # Frozen at startup (seen at game frame 194): one new copy in its place.
        stop(copy_info["job"], copy_info["pid"])
        copy_info["job"] += "-again"
        copy_info["pid"] = launch(copy_info["job"])
        print(f"{copy_info['job']}: relaunched after a startup freeze", flush=True)
        hook = Hook(copy_info["pid"])
        copy_info["hook"] = hook
        start_game(hook)
    hook.set("ai_seed", copy_info["seed"])
    hook.set("ai_eval", 1)
    hook.set("ai_fixed_start", 1)
    hook.set("ai_policy", POLICY_STILL)  # between replays
    hook.set("ai_sync", 0)
    hook.set("ai_flags", copy_info.get("ai_flags", 0))
    hook.set("ai_death_log", 1 if copy_info.get("log_deaths") else 0)
    hook.set("ai_hidden", 128)
    hook.set("mode", MODE_AI)
    hook.set("ai_train", 1)
    hook.set("ai_playthrough", 1)
    hook.set("ai_setup", copy_info["section"])
    hook.set("speed", SPEEDS["no-draw"])
    request_restart(hook)
    deadline = time.monotonic() + 300
    while not hook.get("setup_done"):
        if time.monotonic() > deadline or not alive(copy_info["pid"]):
            raise TimeoutError("setup pass didn't finish")
        time.sleep(0.1)
    slots = range((copy_info["section"] - 1) * 4, copy_info["section"] * 4)
    copy_info["starts"] = {"frames": [hook.get(f"setup_frame_{i}") for i in slots],
                           "power": [hook.get(f"setup_power_{i}") for i in slots]}
    hook.set("speed", SPEEDS["draw"])


def screenshot(job, target):
    out = desktop("-Action", "screenshot", "-Job", job)
    line = [s for s in out.strip().splitlines() if s.startswith("shot=")]
    if not line:
        raise RuntimeError(f"screenshot failed: {out.strip()[-300:]}")
    shutil.copyfile(REPO / "runs" / line[0][5:], target)


def replay(copy_info, death, frames, every, folder):
    hook, job = copy_info["hook"], copy_info["job"]
    actions = death["actions_list"]
    (REPO / "runs" / job / "hook.log.replay").write_bytes(bytes(actions))
    length = death["episode_frames"]
    holds = list(range(max(0, length - frames), length, every))
    if not holds or holds[-1] != length - 1:
        holds.append(length - 1)
    hook.set("ai_replay_slot", death["slot"])
    hook.set("ai_replay_seed", death["gameplay_seed"])
    hook.set("ai_hold_frame", holds[0])
    request = hook.get("ai_replay") + 1
    hook.set("ai_replay", request)
    shots = []
    for i, frame in enumerate(holds):
        deadline = time.monotonic() + 120
        while hook.get("ai_hold_done") != frame:
            if hook.get("ai_replay_done") == request:
                raise RuntimeError(f"the replay ended after {hook.get('ai_replay_frames')} frames, "
                                   f"before frame {frame}")
            if time.monotonic() > deadline or not alive(copy_info["pid"]):
                raise TimeoutError(f"never reached frame {frame}")
            time.sleep(0.01)
        target = folder / f"f{frame:05d}.png"
        screenshot(job, target)
        shots.append((frame, target))
        hook.set("ai_hold_frame", holds[i + 1] if i + 1 < len(holds) else 0)
    deadline = time.monotonic() + 60
    while hook.get("ai_replay_done") != request:
        if time.monotonic() > deadline:
            raise TimeoutError("the replay didn't end")
        time.sleep(0.01)
    played, end = hook.get("ai_replay_frames"), hook.get("ai_replay_end")
    return shots, {"reproduced": played == length and end == 1, "replay_frames": played, "replay_end": end}


def contact_sheet(shots, length, target, columns=8):
    from PIL import Image, ImageDraw
    images = [Image.open(p).convert("RGB") for _, p in shots]
    w, h = images[0].size
    scale = 0.5
    tw, th = int(w * scale), int(h * scale)
    rows = (len(images) + columns - 1) // columns
    sheet = Image.new("RGB", (tw * min(columns, len(images)), (th + 18) * rows), "white")
    draw = ImageDraw.Draw(sheet)
    for i, ((frame, _), image) in enumerate(zip(shots, images)):
        x, y = (i % columns) * tw, (i // columns) * (th + 18)
        sheet.paste(image.resize((tw, th)), (x, y + 18))
        draw.text((x + 4, y + 3), f"{length - frame} frames before death (frame {frame})", fill="black")
    sheet.save(target)


def pick(deaths, per_type, policies, types=None):
    chosen, counts = [], {}
    for d in deaths:
        if policies and d["policy"] not in policies:
            continue
        if types and d["type"] not in types:
            continue
        key = (d["section"], d["type"])
        if counts.get(key, 0) < per_type:
            counts[key] = counts.get(key, 0) + 1
            chosen.append(d)
    return chosen


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--eval", required=True)
    parser.add_argument("--per-type", type=int, default=2, help="deaths per section and type")
    parser.add_argument("--policies", default="greedy,sample")
    parser.add_argument("--types", default="", help="only these death types, comma-separated, e.g. 'missed by look-ahead'")
    parser.add_argument("--frames", type=int, default=90, help="how far before the death to start")
    parser.add_argument("--every", type=int, default=6)
    parser.add_argument("--build", default="build")
    parser.add_argument("--legacy-inputs", action="store_true",
                        help="give the replay copy the inputs from before 2026-12-18 (gameplay is the same either way)")
    parser.add_argument("--log-deaths", action="store_true",
                        help="write the replayed deaths to the replay copy's hook.log.deaths, with its own inputs")
    args = parser.parse_args()
    run_random.BUILD = REPO / "native" / args.build
    sys.path.insert(0, str(HERE))
    import deaths as death_log  # noqa: E402

    folder = REPO / "runs" / args.eval
    results = json.loads((folder / "results.json").read_text())
    if results["args"].get("no_fixed_starts", True):
        raise SystemExit("this evaluation didn't use fixed starts, so its deaths can't be replayed")
    rows = json.loads((folder / "deaths.json").read_text())
    chosen = pick(rows, args.per_type, set(args.policies.split(",")) if args.policies else None,
                  set(t.strip() for t in args.types.split(",") if t.strip()) or None)
    # The full action lists are in the copies' death logs.
    logs = {}
    for d in chosen:
        if d["job"] not in logs:
            logs[d["job"]] = {(x["episode"], x["policy"]): x for x in
                              death_log.read_deaths(REPO / "runs" / d["job"] / "hook.log.deaths")}
        record = logs[d["job"]][(d["episode"], {v: k for k, v in death_log.POLICY_NAMES.items()}[d["policy"]])]
        d["actions_list"] = record["actions"]
    starts = {(c["seed"], c["section"]): r["starts"] for r in results["results"]
              for c in results["copies"] if (c["seed"], c["section"]) == (r["seed"], r["section"])}

    out = folder / "replays"
    out.mkdir(exist_ok=True)
    run = Run(f"{args.eval}-replay")
    run.set(phase="running", deaths=len(chosen), done=0, error=None)
    done, launched = [], []
    try:
        for seed, section in sorted({(d["seed"], d["section"]) for d in chosen}):
            job = f"{args.eval}-replay-{time.strftime('%m%d-%H%M%S')}-s{seed}-{section}"
            copy_info = {"job": job, "seed": seed, "section": section, "pid": launch(job),
                         "ai_flags": 0x10 if args.legacy_inputs else 0, "log_deaths": args.log_deaths}
            launched.append(copy_info)
            set_up(copy_info)
            same = copy_info["starts"] == starts.get((seed, section))
            for d in [d for d in chosen if (d["seed"], d["section"]) == (seed, section)]:
                name = f"{section}-{d['policy']}-{d['type'].replace(' ', '-')}-e{d['episode']}"
                (out / name).mkdir(exist_ok=True)
                entry = {"name": name, "death": {k: v for k, v in d.items() if k != "actions_list"},
                         "same_starts": same, "job": job}
                try:
                    shots, outcome = replay(copy_info, d, args.frames, args.every, out / name)
                    contact_sheet(shots, d["episode_frames"], out / f"{name}.png")
                    entry.update(outcome)
                except Exception as e:  # noqa: BLE001 - recorded, and the next death tried
                    entry["error"] = repr(e)
                done.append(entry)
                (out / "replays.json").write_text(json.dumps(done, indent=1))
                run.set(done=len(done))
            stop(copy_info["job"], copy_info["pid"])
        run.set(phase="done", reproduced=sum(1 for e in done if e.get("reproduced")))
    except Exception as e:  # noqa: BLE001
        run.set(phase="failed", error=repr(e))
        raise
    finally:
        for c in launched:
            stop(c["job"], c["pid"])
        run.set(th14_left=sum(alive(c["pid"]) for c in launched))


if __name__ == "__main__":
    main()
