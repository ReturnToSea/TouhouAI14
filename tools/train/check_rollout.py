"""Checks the step buffer and weights between one game copy and PyTorch, with synchronous rollouts.

    .venv\\Scripts\\python tools/train/check_rollout.py --pid PID --log LOG --section N [--rollouts 5]

Runs the setup pass and the episode loop with ai_sync on. For each rollout: waits for the copy's
buffer to fill, checks every step, recomputes each stored value and action log-probability in
PyTorch from the stored inputs with the weights that collected it, then publishes slightly changed
weights as the next update and checks the copy picks them up and carries on. Afterwards checks the
rewards summed per episode against the hook's episodes file.
"""

import argparse
import copy
import csv
import json
import sys
import time
from pathlib import Path

import numpy as np
import torch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "pc"))
from net import PolicyValue  # noqa: E402
from rollout import END_CUTOFF, END_NONE, Steps, Weights, weights_tag  # noqa: E402
from th14_control import Hook, MODE_AI, SPEEDS, start_game  # noqa: E402


def wait(condition, seconds, what):
    deadline = time.monotonic() + seconds
    while not condition():
        if time.monotonic() > deadline:
            raise TimeoutError(what)
        time.sleep(0.001)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--log", required=True)
    parser.add_argument("--section", type=int, required=True, choices=range(1, 28),
                        help="1 to 27: the whole game's sections in play order (native/episode.c SECTIONS)")
    parser.add_argument("--rollouts", type=int, default=5)
    parser.add_argument("--full-stage", type=int, default=0, choices=(0, 1, 2),
                        help="ai_full_stage: 1 full Stage 1 episodes, 2 whole-game episodes (section 1 only)")
    parser.add_argument("--invincible", action="store_true",
                        help="test only: keep the player invincible in the loop, so episodes reach cut-offs and the boss's end")
    args = parser.parse_args()
    torch.manual_seed(args.section)
    hook = Hook(args.pid)
    start_game(hook)
    hook.set("ai_playthrough", 1)
    hook.set("ai_full_stage", args.full_stage)
    hook.set("ai_setup", args.section)
    hook.set("ai_weights_tag", weights_tag(f"check-rollout-{args.pid}"))
    hook.set("ai_hidden", 128)
    hook.set("mode", MODE_AI)
    hook.set("speed", SPEEDS["no-draw"])
    wait(lambda: hook.get("setup_done"), 300, "setup")
    steps = Steps(args.pid)
    model = PolicyValue(steps.inputs, 128)
    weights = Weights(model, weights_tag(f"check-rollout-{args.pid}"))
    weights.publish(model, 1)
    models = {1: copy.deepcopy(model)}
    if args.invincible:
        hook.set("invincible", 1)  # the setup pass switched it off
    hook.set("ai_sync", 1)
    hook.set("ai_train", 1)

    collected, reports = [], []
    for r in range(args.rollouts):
        update = r + 1
        started = time.monotonic()
        wait(steps.full, 300, f"rollout {r} never filled")
        filled = time.monotonic() - started
        records, header = steps.take()
        problems = []
        if header["count"] != steps.wanted():
            problems.append(f"count {header['count']}")
        if header["update"] != update:
            problems.append(f"collected with update {header['update']}, expected {update}")
        if not (np.isfinite(records["inputs"]).all() and np.isfinite(records["value"]).all()):
            problems.append("values not finite")
        if records["action"].min() < 0 or records["action"].max() > 17:
            problems.append("action out of range")
        biggest_input = float(np.abs(records["inputs"]).max())
        with torch.no_grad():
            logits, values = models[update](torch.from_numpy(records["inputs"]))
            logp = torch.log_softmax(logits, -1).gather(1, torch.from_numpy(records["action"]).long()[:, None])[:, 0]
        value_diff = float(np.abs(values.numpy() - records["value"]).max())
        logp_diff = float(np.abs(logp.numpy() - records["log_probability"]).max())
        collected.append(records)
        # Next weights: slightly changed, so each update really differs.
        with torch.no_grad():
            for p in model.parameters():
                p.add_(torch.randn_like(p) * 0.01)
        models[update + 1] = copy.deepcopy(model)
        published = time.monotonic()
        weights.publish(model, update + 1)
        wait(lambda: not steps.full(), 30, "copy didn't resume")
        resumed = time.monotonic() - published
        reports.append({"rollout": r, "update": header["update"], "filled_s": round(filled, 2),
                        "resume_ms": round(resumed * 1000, 1), "value_diff": value_diff, "logp_diff": logp_diff,
                        "max_abs_input": round(biggest_input, 3), "ends": int((records["end"] != END_NONE).sum()),
                        "problems": problems})
        print(json.dumps(reports[-1]), flush=True)
    hook.set("ai_sync", 0)
    hook.set("speed", SPEEDS["normal"])
    hook.set("ai_train", 0)
    time.sleep(1)

    # Rewards per episode, summed from the steps, against the hook's own episode totals.
    allsteps = np.concatenate(collected)
    episodes = {int(row["episode"]): row for row in csv.DictReader(open(args.log + ".episodes", newline=""))
                if None not in row.values()}
    ended = allsteps[allsteps["end"] != END_NONE]
    worst, checked, end_mismatch = 0.0, 0, 0
    for e in ended["episode"]:
        if e not in episodes:
            continue
        total = float(allsteps["reward"][allsteps["episode"] == e].sum())
        diff = abs(total - float(episodes[e]["return"]))
        if diff >= 0.01:
            print(json.dumps({"reward_mismatch": int(e), "steps_sum": round(total, 4),
                              "hook_return": float(episodes[e]["return"]),
                              "steps": int((allsteps["episode"] == e).sum()),
                              **{k: episodes[e][k] for k in ("frames", "decisions", "end", "damage", "death", "phase", "clear")}}),
                  flush=True)
        worst = max(worst, diff)
        end_mismatch += int(ended["end"][ended["episode"] == e][0]) != int(episodes[e]["end"])
        checked += 1
    if steps.inputs >= 693:
        # The whole-game section inputs (native/observe.c, after the 6 player inputs): stage, kind, phase.
        sec = allsteps["inputs"][:, 6:27]
        seen = {}
        for row in sec:
            key = (int(row[:6].argmax()) + 1 if row[:6].max() > 0 else 0, int(row[6:10].argmax()) if row[6:10].max() > 0 else -1,
                   int(row[10:20].argmax()) if row[10:20].max() > 0 else -1, int(row[:20].sum()))
            seen[str(key)] = seen.get(str(key), 0) + 1
        print(json.dumps({"section_inputs (stage, kind, phase, ones)": seen}), flush=True)
    cutoffs = ended[ended["end"] == END_CUTOFF]
    ok = all(not r["problems"] and r["value_diff"] < 1e-3 and r["logp_diff"] < 1e-3 for r in reports) \
        and worst < 0.01 and end_mismatch == 0 and checked > 0
    ends = {int(k): int(v) for k, v in zip(*np.unique(ended["end"], return_counts=True))}
    print(json.dumps({"end_kinds": ends, "episodes_checked": checked, "reward_sum_worst_diff": worst, "end_kind_mismatches": end_mismatch,
                      "cutoffs": len(cutoffs), "cutoff_values_finite": bool(np.isfinite(cutoffs["end_value"]).all()),
                      "sync_wait_ms_total": hook.get("sync_wait_ms"), "all_ok": ok}), flush=True)


if __name__ == "__main__":
    main()
