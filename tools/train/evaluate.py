"""Scores a training checkpoint against baselines, on starting points training never sees.

    .venv\\Scripts\\python tools/train/evaluate.py --name NAME --run RUN [--checkpoint latest]
        [--episodes 100] [--seeds 1001,1002,1003] [--sections 1,2,3,4 | all | 1-8]
        [--policies greedy,sample,random,still,dodge] [--full-runs N [--whole-game]] [--parallel 8]

Start it as a desktop.ps1 job. It plays one copy per seed and section (sections numbered 1 to 27
in play order, tools/train/sections.py), --parallel at a time. Each copy restarts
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
import struct
import sys
import threading
import time
from pathlib import Path

import numpy as np
import torch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from net import PolicyValue  # noqa: E402
from rollout import Steps, evaluation_weights  # noqa: E402
import run_random  # noqa: E402
from run_random import REPO, Run, alive, launch, stop  # noqa: E402
from th14_control import MODE_AI, SPEEDS, request_restart  # noqa: E402
import sections as S  # noqa: E402

OBS_LEGACY = 0x10  # native/observe.h
LEGACY_INPUTS = 589
OBS_NO_DANGER = 0x20  # native/observe.h
NO_DANGER_INPUTS = 623  # 2026-12-18 to 2026-12-20: before the danger flags (run 6 and earlier)
OBS_OLD_SECTION = 0x40  # native/observe.h
OLD_SECTION_INPUTS = 677  # 2026-12-20: danger flags, the 5 Stage 1 section inputs
OBS_NO_EXTRA = 0x80  # native/observe.h
NO_EXTRA_INPUTS = 693  # 2026-12-21: before the lasers by real shape and when enemies can hurt
OBS_NO_HITBOX = 0x100  # native/observe.h
NO_HITBOX_INPUTS = 949  # 2026-12-21: before the player's hitbox size
POLICIES = {"sample": 0, "greedy": 1, "random": 2, "still": 3, "dodge": 4}


def obs_flags(inputs):
    """The hook's input settings that rebuild a network's inputs exactly, from its input count."""
    if inputs == LEGACY_INPUTS:
        return OBS_LEGACY
    if inputs == NO_DANGER_INPUTS:
        return OBS_NO_DANGER
    if inputs == OLD_SECTION_INPUTS:
        return OBS_OLD_SECTION
    if inputs == NO_EXTRA_INPUTS:
        return OBS_NO_EXTRA
    if inputs == NO_HITBOX_INPUTS:
        return OBS_NO_HITBOX
    return 0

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
        # A section is cleared by reaching its end alive; a boss fight's last part by beating the boss.
        "cleared": int(clear > 0) if S.final_part(section) else int(end != 1),
    }


def full_numbers(row):
    keys = ("episode", "frames", "end", "limit", "deaths", "deaths_1", "deaths_2", "deaths_3", "deaths_4",
            "first_death_section", "first_death_frame", "boss_frame", "boss_power", "boss_lives", "boss_frames",
            "boss_beaten", "phase_timeouts")
    out = {k: int(row[k]) for k in keys}
    out["return"] = float(row["return"])
    if row.get("deaths_by_section"):  # hook builds from 2026-12-21: whole-game runs
        out["end_section"] = int(row["end_section"])
        out["deaths_by_section"] = [int(v) for v in row["deaths_by_section"].split(";")]
    return out


def save_steps(pid, path, done, errors):
    """Writes every decision of one copy to `path` (records as in rollout.Steps.dtype, inputs included)
    until `done` is set. The hook starts its buffer over when full, so this has to keep up."""
    try:
        steps = Steps(pid)
        steps.set_wanted(steps.capacity)
        wraps = lambda: struct.unpack_from("<I", steps.memory, 40)[0]  # noqa: E731 - StepsHeader.wraps
        last, turn = steps.header()["count"], wraps()
        with open(path, "wb") as out:
            while True:
                ending = done.is_set()
                now = wraps()
                if now - turn > 1:
                    raise RuntimeError("fell behind: decisions were lost")
                if now != turn:
                    out.write(steps.records[last:steps.capacity].tobytes())
                    last, turn = 0, now
                count = steps.header()["count"]
                if count > last:
                    out.write(steps.records[last:count].tobytes())
                    last = count
                if ending:
                    return
                time.sleep(0.02)
    except Exception as e:  # noqa: BLE001 - recorded
        errors.append(f"saving decisions of {path.name}: {e!r}")


def play_copy(copy_info, args, tag, results, errors):
    section, seed = copy_info["section"], copy_info["seed"]
    full = copy_info.get("full", False)
    try:
        hook = run_random.start_copy_game(copy_info)
        hook.set("ai_weights_tag", tag)
        hook.set("ai_seed", seed)
        # 2: full Stage 1 runs from the stage start (native/hook.c, train_frame), on a section 1 copy.
        hook.set("ai_eval", 2 if full else 1)
        # Whole-game runs (ai_full_stage 2): on through every stage; each run starts with the game's
        # own restart (native/hook.c, build-v8 on).
        hook.set("ai_full_stage", 2 if full and args.whole_game else 0)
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
        base = ((section - 1) if section <= 4 else (section - 1) % 4) * 4  # native/hook.c slot_base
        slots = range(base, base + 4)
        copy_info["starts"] = {"frames": [hook.get(f"setup_frame_{i}") for i in slots],
                               "power": [hook.get(f"setup_power_{i}") for i in slots]}
        path = REPO / "runs" / copy_info["job"] / ("hook.log.fullruns" if full else "hook.log.episodes")
        wanted = args.full_runs if full else args.episodes
        for name in args.policies.split(","):
            policy = POLICIES[name]
            hook.set("ai_policy", policy)
            request = hook.get("ai_restart") + 1
            hook.set("ai_restart", request)
            deadline = time.monotonic() + 30
            while hook.get("ai_restart_done") != request:
                if time.monotonic() > deadline:
                    raise TimeoutError(f"restart for {name} not taken up")
                time.sleep(0.01)
            # Counted after the restart: rows written before it can carry this policy too (the loop
            # starts playing at setup with ai_policy already set), and they started from other
            # starts. An episode takes far longer than this read, so none of the new ones is missed.
            seen = len(read_rows(path))
            started = time.monotonic()
            if args.save_steps:
                saving_done = threading.Event()
                saving = threading.Thread(target=save_steps, args=(
                    copy_info["pid"], REPO / "runs" / args.name / f"steps-{copy_info['job']}-{name}.bin", saving_done, errors), daemon=True)
                saving.start()
            while True:
                rows = [r for r in read_rows(path)[seen:] if int(r["policy"]) == policy]
                if len(rows) >= wanted:
                    break
                if not alive(copy_info["pid"]):
                    raise RuntimeError(f"copy exited during {name}")
                if time.monotonic() - started > args.policy_minutes * (4 if full and args.whole_game else 1) * 60:
                    raise TimeoutError(f"{name}: only {len(rows)} episodes in {args.policy_minutes} minutes")
                time.sleep(0.5)
            if args.save_steps:
                saving_done.set()
                saving.join()
            if full:
                results.append({"seed": seed, "section": section, "full": True, "policy": name,
                                "starts": copy_info["starts"],
                                "episodes": [full_numbers(r) for r in rows[:wanted]],
                                "seconds": round(time.monotonic() - started, 1)})
            else:
                results.append({"seed": seed, "section": section, "policy": name, "starts": copy_info["starts"],
                                "episodes": [episode_numbers(r, section) for r in rows[:wanted]],
                                "seconds": round(time.monotonic() - started, 1)})
        # The copy keeps playing until the slowest copy is done; its deaths aren't scored.
        hook.set("ai_death_log", 0)
    except Exception as e:  # noqa: BLE001 - recorded
        errors.append(f"seed {seed} section {section}{' full runs' if full else ''}: {e!r}")


def summarize_whole(results, policies):
    """Whole-game runs: no-death share, deaths per run, by stage, first deaths, the game beaten."""
    summary = {}
    for name in policies:
        per_seed = [r for r in results if r.get("full") and r["policy"] == name]
        runs = [e for r in per_seed for e in r["episodes"] if "deaths_by_section" in e]
        if not runs:
            continue
        no_death = [float(np.mean([e["deaths"] == 0 for e in r["episodes"]])) for r in per_seed]
        by_stage = [[sum(d for k, d in enumerate(e["deaths_by_section"], 1) if S.stage(k) == st) for e in runs]
                    for st in range(1, 7)]
        summary[name] = {
            "seeds": len(per_seed), "runs": len(runs),
            "no_death": round(float(np.mean([e["deaths"] == 0 for e in runs])), 3),
            "no_death_seed_min": round(min(no_death), 3), "no_death_seed_max": round(max(no_death), 3),
            "deaths_per_run": round(float(np.mean([e["deaths"] for e in runs])), 3),
            "deaths_per_run_by_stage": [round(float(np.mean(v)), 3) for v in by_stage],
            "no_death_by_stage": [round(float(np.mean([d == 0 for d in v])), 3) for v in by_stage],
            "deaths_per_run_by_section": {S.name(k): round(float(np.mean([e["deaths_by_section"][k - 1] for e in runs])), 3)
                                          for k in S.SECTIONS},
            "first_death_by_stage": [sum(e["first_death_section"] > 0 and S.stage(e["first_death_section"]) == st
                                         for e in runs) for st in range(1, 7)],
            "game_beaten": round(float(np.mean([e["end"] == 3 and e["end_section"] == 27 and e["boss_beaten"] == 1
                                                for e in runs])), 3),
            "hit_limit": sum(e["limit"] for e in runs),
            "frames_median": float(np.median([e["frames"] for e in runs])),
        }
    return summary


def whole_table(summary):
    if not summary:
        return ""
    lines = ["", "## Whole-game runs", "",
             "From the Stage 1 start to Stage 6's last boss, playing on after deaths (lives are put back). "
             "No-death share with the lowest and highest seed in brackets.", "",
             "| Policy | Runs | No death | Deaths per run | Deaths per run by stage (1-6) | No death by stage (1-6) "
             "| First deaths by stage | Game beaten | Hit limit | Frames (median) |",
             "|---|---|---|---|---|---|---|---|---|---|"]
    for name, s in summary.items():
        lines.append(f"| {name} | {s['runs']} | {s['no_death']:.0%} ({s['no_death_seed_min']:.0%}-"
                     f"{s['no_death_seed_max']:.0%}) | {s['deaths_per_run']:.2f} | "
                     f"{', '.join(f'{v:.2f}' for v in s['deaths_per_run_by_stage'])} | "
                     f"{', '.join(f'{v:.0%}' for v in s['no_death_by_stage'])} | "
                     f"{', '.join(str(v) for v in s['first_death_by_stage'])} | {s['game_beaten']:.0%} | "
                     f"{s['hit_limit']} | {s['frames_median']:.0f} |")
    for name, s in summary.items():
        worst = sorted(s["deaths_per_run_by_section"].items(), key=lambda kv: -kv[1])[:8]
        lines += ["", f"Deaths per run, worst sections ({name}): " +
                  "; ".join(f"{k} {v:.2f}" for k, v in worst if v > 0)]
    return "\n".join(lines) + "\n"


def summarize_full(results, policies):
    """Full Stage 1 runs: the share with no death, deaths per run by section, and the boss."""
    summary = {}
    for name in policies:
        per_seed = [r for r in results if r.get("full") and r["policy"] == name]
        if not per_seed:
            continue
        runs = [e for r in per_seed for e in r["episodes"]]
        no_death = [float(np.mean([e["deaths"] == 0 for e in r["episodes"]])) for r in per_seed]
        reached = [e for e in runs if e["boss_frame"] >= 0]
        summary[name] = {
            "seeds": len(per_seed), "runs": len(runs),
            "no_death": round(float(np.mean([e["deaths"] == 0 for e in runs])), 3),
            "no_death_seed_min": round(min(no_death), 3), "no_death_seed_max": round(max(no_death), 3),
            "deaths_per_run": round(float(np.mean([e["deaths"] for e in runs])), 3),
            "deaths_per_run_by_section": [round(float(np.mean([e[f"deaths_{i}"] for e in runs])), 3)
                                          for i in range(1, 5)],
            "first_death_by_section": [sum(e["first_death_section"] == i for e in runs) for i in range(1, 5)],
            "boss_beaten": round(float(np.mean([e["boss_beaten"] for e in runs])), 3),
            "hit_limit": sum(e["limit"] for e in runs),
            "boss_power_median": float(np.median([e["boss_power"] for e in reached])) if reached else None,
            "boss_frames_median": float(np.median([e["boss_frames"] for e in reached])) if reached else None,
            "phase_timeouts_per_run": round(float(np.mean([e["phase_timeouts"] for e in runs])), 3),
            "frames_median": float(np.median([e["frames"] for e in runs])),
        }
    return summary


def full_table(summary):
    if not summary:
        return ""
    lines = ["", "## Full Stage 1 runs", "",
             "From the stage start to the boss beaten, playing on after deaths (lives are put back). "
             "No-death rate with the lowest and highest seed in brackets.", "",
             "| Policy | Runs | No death | Deaths per run | By section (1, midboss, 3, boss) | First deaths by section "
             "| Boss beaten | Power at boss (median) | Boss frames (median) | Phase timeouts per run | Hit limit |",
             "|---|---|---|---|---|---|---|---|---|---|---|"]
    for name, s in summary.items():
        lines.append(f"| {name} | {s['runs']} | {s['no_death']:.0%} ({s['no_death_seed_min']:.0%}-"
                     f"{s['no_death_seed_max']:.0%}) | {s['deaths_per_run']:.2f} | "
                     f"{', '.join(f'{v:.2f}' for v in s['deaths_per_run_by_section'])} | "
                     f"{', '.join(str(v) for v in s['first_death_by_section'])} | {s['boss_beaten']:.0%} | "
                     f"{s['boss_power_median']} | {s['boss_frames_median']} | {s['phase_timeouts_per_run']:.2f} | "
                     f"{s['hit_limit']} |")
    return "\n".join(lines) + "\n"


def summarize(results, policies):
    summary = {}
    results = [r for r in results if not r.get("full")]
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
             "Clear rate: reached the section's end alive; a boss fight's last part: beat the boss. Means over seeds, "
             "with the lowest and highest seed in brackets.", ""]
    for section in sorted({int(k.split("/")[0]) for k in summary}):
        lines += [f"## Section {section}: {S.name(section)}", "",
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
    parser.add_argument("--full-runs", type=int, default=0,
                        help="also play this many full Stage 1 runs per seed, in one more copy per seed")
    parser.add_argument("--whole-game", action="store_true",
                        help="the full runs go on through the whole game (hook builds from build-v8)")
    parser.add_argument("--save-steps", action="store_true",
                        help="save every decision with its inputs to runs/NAME/steps-*.bin (about 150 MB a whole-game run)")
    parser.add_argument("--parallel", type=int, default=8, help="copies playing at once")
    args = parser.parse_args()
    run_random.BUILD = REPO / "native" / args.build
    run = Run(args.name)
    policies = args.policies.split(",")
    checkpoint_path = REPO / "runs" / args.run / "checkpoints" / f"{args.checkpoint}.pt"
    saved = torch.load(checkpoint_path, map_location="cpu")
    inputs = saved["model"]["actor.0.weight"].shape[1]
    hidden = saved["settings"]["hidden"]
    model = PolicyValue(inputs, hidden)
    # Older networks: 589 inputs before 2026-12-18 (OBS_LEGACY), 623 before the danger flags of
    # 2026-12-20 (OBS_NO_DANGER). The hook rebuilds those exactly.
    args.ai_flags = obs_flags(inputs)
    args.hidden = hidden
    # Which fixed starts: 2 = the setup pass plays seeded random moves kept in the bottom 40% (2026-12-18).
    args.starts_version = 2
    model.load_state_dict(saved["model"])
    weights, tag = evaluation_weights(model)
    weights.publish(model, 1)
    results, errors, launched = [], [], []
    try:
        run.set(phase="running", checkpoint=str(checkpoint_path), checkpoint_update=saved["update"], tag=tag,
                error=None)
        jobs = []
        for seed in [int(x) for x in args.seeds.split(",")]:
            for section in S.parse(args.sections):  # --sections none: full runs only
                jobs.append({"section": section, "seed": seed})
            if args.full_runs:
                jobs.append({"section": 1, "seed": seed, "full": True})
        queue = list(jobs)
        lock = threading.Lock()

        def worker():
            while True:
                with lock:
                    if not queue:
                        return
                    c = queue.pop(0)
                    c["job"] = f"{args.name}-{time.strftime('%m%d-%H%M%S')}-s{c['seed']}-" + \
                               ("full" if c.get("full") else str(c["section"]))
                try:
                    c["pid"] = launch(c["job"])
                except Exception:  # noqa: BLE001 - once in 84 under load (2026-12-21): try once more
                    time.sleep(5)
                    c["job"] += "-again"
                    try:
                        c["pid"] = launch(c["job"])
                    except Exception as e:  # noqa: BLE001 - recorded
                        errors.append(f"seed {c['seed']} section {c['section']}: launch failed: {e!r}")
                        continue
                with lock:
                    launched.append(c)
                play_copy(c, args, tag, results, errors)
                stop(c["job"], c["pid"])
                with lock:
                    run.set(copies_done=sum(1 for x in launched if not alive(x["pid"])), copies=len(jobs),
                            results_so_far=len(results), errors=errors)

        # Full runs take longest, so they start first.
        queue.sort(key=lambda c: not c.get("full"))
        threads = [threading.Thread(target=worker) for _ in range(max(1, args.parallel))]
        for t in threads:
            t.start()
            time.sleep(1)
        for t in threads:
            t.join()
        summary = summarize(results, policies)
        full_summary = summarize_whole(results, policies) if args.whole_game else summarize_full(results, policies)
        title = f"Evaluation of {args.run}, checkpoint {args.checkpoint} (update {saved['update']})" + \
            (", with the old inputs" if args.ai_flags & OBS_LEGACY else "")
        (run.dir / "results.json").write_text(json.dumps({"checkpoint": str(checkpoint_path),
                                                          "update": saved["update"], "args": vars(args),
                                                          "errors": errors, "summary": summary,
                                                          "full_summary": full_summary,
                                                          "copies": [{"job": c["job"], "seed": c["seed"],
                                                                      "section": c["section"],
                                                                      "full": c.get("full", False)}
                                                                     for c in launched],
                                                          "results": results}, indent=1))
        (run.dir / "results.md").write_text(table(summary, policies, title) +
                                            (whole_table(full_summary) if args.whole_game else full_table(full_summary)))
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
