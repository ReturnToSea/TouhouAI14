"""Scores a training checkpoint against baselines, on starting points training never sees.

    .venv\\Scripts\\python tools/train/evaluate.py --name NAME --run RUN [--checkpoint latest]
        [--episodes 100] [--seeds 1001,1002,1003] [--sections 1,2,3,4]
        [--policies greedy,sample,random,still,dodge]

Start it as a desktop.ps1 job. For each seed it launches one copy per section. Each copy restarts
the stage and sets the game's random numbers from the seed on its first frame, then plays the
setup pass (the untrained random network, invincible). So a seed always gives the same snapshots,
whatever the launch or checkpoint (--no-fixed-starts turns this off). Then it plays every policy
in turn on the same copy. Before each policy the hook restarts the
sequence of episode starts from the seed, so every policy faces the same snapshots and bullet
seeds. Section 1 starts at the stage start with no warm-up. The checkpoint's weights go in their
own shared block, so training can carry on.

Policies: greedy (the network's most likely action), sample (the network as in training),
random, still (shooting, no movement), dodge (the action whose look-ahead stays clear longest).

Writes runs/NAME/results.json (every episode's numbers by seed, section and policy, the
snapshots' game frames and power, the copies' jobs, and the summary) and runs/NAME/results.md
(the summary table), and status.json as it goes. Each copy writes every death to
runs/<copy job>/hook.log.deaths (--no-death-log turns this off), for tools/train/deaths.py.
"""

import argparse
import json
import sys
import threading
import time
from pathlib import Path

import numpy as np
import torch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from net import PolicyValue  # noqa: E402
from rollout import Weights  # noqa: E402
import run_random  # noqa: E402
from run_random import REPO, Run, alive, launch, stop  # noqa: E402
from th14_control import Hook, MODE_AI, SPEEDS, request_restart, start_game  # noqa: E402

OBS_LEGACY = 0x10  # native/observe.h
LEGACY_INPUTS = 589
POLICIES = {"sample": 0, "greedy": 1, "random": 2, "still": 3, "dodge": 4}
SECTION_NAMES = {1: "opening enemies", 2: "midboss", 3: "second stretch", 4: "boss"}


def read_rows(path):
    if not path.exists():
        return []
    lines = path.read_text(errors="replace").split("\n")
    header = lines[0].split(",")
    rows = []
    for line in lines[1:-1]:  # the last line may be partly written
        fields = line.split(",")
        if len(fields) == len(header):
            rows.append(dict(zip(header, fields)))
    return rows


def episode_numbers(row, section):
    end, clear = int(row["end"]), float(row["clear"])
    return {
        "episode": int(row["episode"]),  # the copy's episode number, as in its death log
        "frames": int(row["frames"]),
        "return": float(row["return"]),
        "damage": float(row["damage"]),
        "death": int(end == 1),
        # Sections 1 to 3 are cleared by reaching their end alive; the boss by beating it.
        "cleared": int(clear > 0) if section == 4 else int(end != 1),
    }


def play_copy(copy_info, args, tag, results, errors):
    section, seed = copy_info["section"], copy_info["seed"]
    try:
        hook = Hook(copy_info["pid"])
        copy_info["hook"] = hook
        try:
            start_game(hook)
        except TimeoutError:
            # Frozen at startup: one new copy in its place (the job name gets a suffix).
            stop(copy_info["job"], copy_info["pid"])
            copy_info["job"] += "-again"
            copy_info["pid"] = launch(copy_info["job"])
            print(f"{copy_info['job']}: relaunched after a startup freeze", flush=True)
            hook = Hook(copy_info["pid"])
            copy_info["hook"] = hook
            start_game(hook)
        hook.set("ai_weights_tag", tag)
        hook.set("ai_seed", seed)
        hook.set("ai_eval", 1)
        hook.set("ai_fixed_start", 0 if args.no_fixed_starts else 1)
        hook.set("ai_death_log", 0 if args.no_death_log else 1)
        hook.set("ai_policy", POLICIES["sample"])
        hook.set("ai_sync", 0)
        hook.set("ai_flags", args.ai_flags)  # before the AI starts: it fixes the input layout
        hook.set("ai_hidden", args.hidden)
        hook.set("mode", MODE_AI)
        hook.set("ai_train", 1)
        hook.set("ai_playthrough", 1)
        hook.set("ai_setup", section)
        hook.set("speed", SPEEDS["no-draw"])
        if not args.no_fixed_starts:
            # The hook holds still until this restart, then seeds the game from ai_seed on its
            # first frame and starts the setup pass there.
            request_restart(hook)
        deadline = time.monotonic() + 300
        while not hook.get("setup_done"):
            if time.monotonic() > deadline or not alive(copy_info["pid"]):
                raise TimeoutError("setup pass didn't finish")
            time.sleep(0.1)
        # The checkpoint must have loaded: a network with a different input count is refused by
        # the hook, which would then play its random starting weights.
        deadline = time.monotonic() + 30
        while hook.get("weights_update") != 1:
            if time.monotonic() > deadline:
                raise RuntimeError("the checkpoint's weights didn't load (wrong input count for this hook build?)")
            time.sleep(0.05)
        # Where the snapshots were saved, to check that two evaluations faced the same starts.
        slots = range((section - 1) * 4, section * 4)
        copy_info["starts"] = {"frames": [hook.get(f"setup_frame_{i}") for i in slots],
                               "power": [hook.get(f"setup_power_{i}") for i in slots]}
        path = REPO / "runs" / copy_info["job"] / "hook.log.episodes"
        for name in args.policies.split(","):
            policy = POLICIES[name]
            seen = len(read_rows(path))
            hook.set("ai_policy", policy)
            request = hook.get("ai_restart") + 1
            hook.set("ai_restart", request)
            deadline = time.monotonic() + 30
            while hook.get("ai_restart_done") != request:
                if time.monotonic() > deadline:
                    raise TimeoutError(f"restart for {name} not taken up")
                time.sleep(0.01)
            started = time.monotonic()
            while True:
                rows = [r for r in read_rows(path)[seen:] if int(r["policy"]) == policy]
                if len(rows) >= args.episodes:
                    break
                if not alive(copy_info["pid"]):
                    raise RuntimeError(f"copy exited during {name}")
                if time.monotonic() - started > args.policy_minutes * 60:
                    raise TimeoutError(f"{name}: only {len(rows)} episodes in {args.policy_minutes} minutes")
                time.sleep(0.5)
            results.append({"seed": seed, "section": section, "policy": name, "starts": copy_info["starts"],
                            "episodes": [episode_numbers(r, section) for r in rows[:args.episodes]],
                            "seconds": round(time.monotonic() - started, 1)})
        # The copy keeps playing until the slowest copy is done; its deaths aren't scored.
        hook.set("ai_death_log", 0)
    except Exception as e:  # noqa: BLE001 - recorded
        errors.append(f"seed {seed} section {section}: {e!r}")


def summarize(results, policies):
    summary = {}
    for section in sorted({r["section"] for r in results}):
        for name in policies:
            per_seed = [r for r in results if r["section"] == section and r["policy"] == name]
            if not per_seed:
                continue
            row = {}
            for key in ("cleared", "frames", "damage", "death", "return"):
                means = [float(np.mean([e[key] for e in r["episodes"]])) for r in per_seed]
                row[key] = round(float(np.mean(means)), 3)
                row[key + "_seed_min"] = round(min(means), 3)
                row[key + "_seed_max"] = round(max(means), 3)
            row["seeds"] = len(per_seed)
            row["episodes"] = sum(len(r["episodes"]) for r in per_seed)
            summary[f"{section}/{name}"] = row
    return summary


def table(summary, policies, title):
    lines = [f"# {title}", "",
             "Clear rate: sections 1-3 reached their end alive; section 4 beat the boss. Means over seeds, "
             "with the lowest and highest seed in brackets.", ""]
    for section in sorted({int(k.split("/")[0]) for k in summary}):
        lines += [f"## Section {section}: {SECTION_NAMES[section]}", "",
                  "| Policy | Clear rate | Frames survived | Damage | Deaths per episode | Return |",
                  "|---|---|---|---|---|---|"]
        for name in policies:
            row = summary.get(f"{section}/{name}")
            if not row:
                continue
            cell = lambda k, f: f"{row[k]:{f}} ({row[k + '_seed_min']:{f}}-{row[k + '_seed_max']:{f}})"  # noqa: E731
            lines.append(f"| {name} | {cell('cleared', '.0%')} | {cell('frames', '.0f')} | {cell('damage', '.1f')} "
                         f"| {cell('death', '.2f')} | {cell('return', '.1f')} |")
        lines.append("")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--name", required=True)
    parser.add_argument("--run", required=True, help="the training run, whose checkpoints are used")
    parser.add_argument("--checkpoint", default="latest")
    parser.add_argument("--episodes", type=int, default=100)
    parser.add_argument("--seeds", default="1001,1002,1003")
    parser.add_argument("--sections", default="1,2,3,4")
    parser.add_argument("--policies", default="greedy,sample,random,still,dodge")
    parser.add_argument("--policy-minutes", type=float, default=20)
    parser.add_argument("--build", default="build", help="native/<folder> to launch, e.g. build-next")
    parser.add_argument("--no-fixed-starts", action="store_true",
                        help="save the snapshots wherever the launch happens to be, as before 2026-12-18")
    parser.add_argument("--no-death-log", action="store_true")
    args = parser.parse_args()
    run_random.BUILD = REPO / "native" / args.build
    run = Run(args.name)
    policies = args.policies.split(",")
    checkpoint_path = REPO / "runs" / args.run / "checkpoints" / f"{args.checkpoint}.pt"
    saved = torch.load(checkpoint_path, map_location="cpu")
    inputs = saved["model"]["actor.0.weight"].shape[1]
    hidden = saved["settings"]["hidden"]
    model = PolicyValue(inputs, hidden)
    # Networks from before 2026-12-18 have 589 inputs: the hook rebuilds those exactly (OBS_LEGACY).
    args.ai_flags = OBS_LEGACY if inputs == LEGACY_INPUTS else 0
    args.hidden = hidden
    # Which fixed starts: 2 = the setup pass plays seeded random moves kept in the bottom 40% (2026-12-18).
    args.starts_version = 2
    model.load_state_dict(saved["model"])
    tag = int(time.time()) % 1000000 + 1
    weights = Weights(model, tag)
    weights.publish(model, 1)
    results, errors, launched = [], [], []
    try:
        run.set(phase="running", checkpoint=str(checkpoint_path), checkpoint_update=saved["update"], tag=tag,
                error=None)
        for seed in [int(s) for s in args.seeds.split(",")]:
            copies = []
            for section in [int(s) for s in args.sections.split(",")]:
                job = f"{args.name}-{time.strftime('%m%d-%H%M%S')}-s{seed}-{section}"
                copies.append({"job": job, "section": section, "seed": seed, "pid": launch(job)})
                launched.append(copies[-1])
                time.sleep(1)
            threads = [threading.Thread(target=play_copy, args=(c, args, tag, results, errors)) for c in copies]
            for t in threads:
                t.start()
            for t in threads:
                t.join()
            for c in copies:
                stop(c["job"], c["pid"])
            run.set(seeds_done=seed, results_so_far=len(results), errors=errors)
        summary = summarize(results, policies)
        title = f"Evaluation of {args.run}, checkpoint {args.checkpoint} (update {saved['update']})" + \
            (", with the old inputs" if args.ai_flags & OBS_LEGACY else "")
        (run.dir / "results.json").write_text(json.dumps({"checkpoint": str(checkpoint_path),
                                                          "update": saved["update"], "args": vars(args),
                                                          "errors": errors, "summary": summary,
                                                          "copies": [{k: c[k] for k in ("job", "seed", "section")}
                                                                     for c in launched],
                                                          "results": results}, indent=1))
        (run.dir / "results.md").write_text(table(summary, policies, title))
        run.set(phase="done" if not errors else "done with errors", errors=errors)
    except Exception as e:  # noqa: BLE001
        run.set(phase="failed", error=repr(e))
        raise
    finally:
        for c in launched:
            stop(c["job"], c["pid"])
        run.set(th14_left=sum(alive(c["pid"]) for c in launched))


if __name__ == "__main__":
    main()
