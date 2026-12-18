"""How decided a checkpoint's greedy play is, in danger and out of it.

    .venv\\Scripts\\python tools/train/decisiveness.py --name NAME --run RUN --checkpoint CK [--steps 30000]

One copy per section, set up like an evaluation copy with fixed starts (seed --seed), plays greedy
episodes while this script reads the decisions from the copy's step buffer (the hook writes every
decision there, inputs included, and starts over when it's full). The network is run again in
PyTorch on those inputs for its full action probabilities (the C network matches PyTorch within
2e-5). Each decision is "in danger" when some move's look-ahead is below fully safe (1.0, 30 frames),
and "tight" when fewer than 6 of the 18 moves are fully safe.

Reports per section and danger level: decisions, mean entropy (nats; 2.89 is all 18 equal), mean
top probability, mean gap between the top two, and how often the top move is itself fully safe.
Writes runs/NAME/decisiveness.json and .md.
"""

import argparse
import json
import sys
import threading
import time
from pathlib import Path

import numpy as np
import torch

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "pc"))
import evaluate  # noqa: E402
import run_random  # noqa: E402
from net import PolicyValue  # noqa: E402
from rollout import Steps, Weights  # noqa: E402
from run_random import REPO, Run, alive, launch, stop  # noqa: E402
from th14_control import Hook, MODE_AI, SPEEDS, request_restart, start_game  # noqa: E402

LOOKAHEAD = 6 + 5 + 64 * 6 + 24  # native/observe.c observe_layout, 64 bullets (either input layout)


def collect(copy_info, args, tag, steps_wanted, out, errors):
    try:
        hook = Hook(copy_info["pid"])
        start_game(hook)
        hook.set("ai_weights_tag", tag)
        hook.set("ai_seed", args.seed)
        hook.set("ai_eval", 1)
        hook.set("ai_fixed_start", 1)
        hook.set("ai_death_log", 0)
        hook.set("ai_policy", evaluate.POLICIES["sample"])
        hook.set("ai_sync", 0)
        hook.set("ai_flags", args.ai_flags)
        hook.set("ai_hidden", args.hidden)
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
        if hook.get("weights_update") != 1:
            time.sleep(2)
            if hook.get("weights_update") != 1:
                raise RuntimeError("the checkpoint's weights didn't load")
        steps = Steps(copy_info["pid"])
        hook.set("ai_policy", evaluate.POLICIES["greedy"])
        request = hook.get("ai_restart") + 1
        hook.set("ai_restart", request)
        while hook.get("ai_restart_done") != request:
            time.sleep(0.01)
        # Skip whatever was written before greedy play started.
        last = steps.header()["count"]
        got = []
        total = 0
        started = time.monotonic()
        while total < steps_wanted:
            if time.monotonic() - started > 1200 or not alive(copy_info["pid"]):
                raise TimeoutError(f"only {total} decisions")
            count = steps.header()["count"]
            if count < last:  # the hook started the buffer over: the rest of the old pass first
                part = steps.records[last:steps.capacity].copy()
                last = 0
            else:
                part = steps.records[last:count].copy()
                last = count
            if len(part):
                got.append(part["inputs"])
                total += len(part)
            time.sleep(0.05)
        out[copy_info["section"]] = np.concatenate(got)[:steps_wanted]
    except Exception as e:  # noqa: BLE001
        errors.append(f"section {copy_info['section']}: {e!r}")


def stats(probs, ahead):
    entropy = -(probs * np.log(np.clip(probs, 1e-12, 1))).sum(1)
    top2 = np.sort(probs, 1)[:, -2:]
    top = probs.argmax(1)
    return {"decisions": int(len(probs)), "entropy": round(float(entropy.mean()), 3),
            "top_probability": round(float(top2[:, 1].mean()), 3),
            "top_gap": round(float((top2[:, 1] - top2[:, 0]).mean()), 3),
            "top_move_safe": round(float((ahead[np.arange(len(top)), top] >= 0.999).mean()), 3)}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--name", required=True)
    parser.add_argument("--run", required=True)
    parser.add_argument("--checkpoint", default="latest")
    parser.add_argument("--seed", type=int, default=1001)
    parser.add_argument("--sections", default="1,2,3,4")
    parser.add_argument("--steps", type=int, default=30000, help="decisions per section")
    parser.add_argument("--build", default="build")
    args = parser.parse_args()
    run_random.BUILD = REPO / "native" / args.build
    run = Run(args.name)
    saved = torch.load(REPO / "runs" / args.run / "checkpoints" / f"{args.checkpoint}.pt", map_location="cpu")
    inputs = saved["model"]["actor.0.weight"].shape[1]
    args.hidden = saved["settings"]["hidden"]
    args.ai_flags = evaluate.OBS_LEGACY if inputs == evaluate.LEGACY_INPUTS else 0
    model = PolicyValue(inputs, args.hidden)
    model.load_state_dict(saved["model"])
    model.eval()
    tag = int(time.time()) % 1000000 + 1
    weights = Weights(model, tag)
    weights.publish(model, 1)
    copies, out, errors = [], {}, []
    try:
        run.set(phase="running", checkpoint=args.checkpoint, update=saved["update"])
        for section in [int(s) for s in args.sections.split(",")]:
            job = f"{args.name}-{time.strftime('%m%d-%H%M%S')}-{section}"
            copies.append({"job": job, "section": section, "pid": launch(job)})
            time.sleep(1)
        threads = [threading.Thread(target=collect, args=(c, args, tag, args.steps, out, errors)) for c in copies]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        result = {"run": args.run, "checkpoint": args.checkpoint, "update": saved["update"], "seed": args.seed,
                  "errors": errors, "sections": {}}
        lines = [f"# Decisiveness of {args.run}, {args.checkpoint} (update {saved['update']}), greedy, seed {args.seed}",
                 "", "| Section | Moment | Decisions | Entropy | Top probability | Top-two gap | Top move fully safe |",
                 "|---|---|---|---|---|---|---|"]
        for section, x in sorted(out.items()):
            with torch.no_grad():
                logits = model.actor(torch.from_numpy(x))
                probs = torch.softmax(logits, 1).numpy()
            ahead = x[:, LOOKAHEAD:LOOKAHEAD + 18]
            safe_moves = (ahead >= 0.999).sum(1)
            groups = {"all safe": safe_moves == 18, "some move blocked": safe_moves < 18,
                      "tight (under 6 safe)": safe_moves < 6}
            result["sections"][section] = {}
            for label, mask in groups.items():
                if mask.sum() == 0:
                    continue
                s = stats(probs[mask], ahead[mask])
                result["sections"][section][label] = s
                lines.append(f"| {section} | {label} | {s['decisions']} | {s['entropy']} | {s['top_probability']} | "
                             f"{s['top_gap']} | {s['top_move_safe']} |")
        (run.dir / "decisiveness.json").write_text(json.dumps(result, indent=1))
        (run.dir / "decisiveness.md").write_text("\n".join(lines) + "\n")
        print("\n".join(lines))
        run.set(phase="done" if not errors else "done with errors", errors=errors)
    except Exception as e:  # noqa: BLE001
        run.set(phase="failed", error=repr(e))
        raise
    finally:
        for c in copies:
            stop(c["job"], c["pid"])


if __name__ == "__main__":
    main()
