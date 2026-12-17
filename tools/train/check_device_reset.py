"""Checks that a Direct3D device reset no longer pauses a copy playing in the episode loop.

    .venv\\Scripts\\python tools/train/check_device_reset.py --name NAME [--section 2]

Start it as a desktop.ps1 job. One copy runs the episode loop (random weights, restores every
episode). At each speed (no drawing, drawing uncapped, normal), the hook makes the device report
"lost, needs reset" once, so the game runs its own reset path. Passes when, at every speed, the
reset happened, its pause was blocked, game frames kept advancing, episodes kept ending, and the
copy stayed alive: drawing after restoring snapshots saved before the reset is the crash risk.
Writes runs/NAME/result.json.
"""

import argparse
import json
import sys
import threading
import time
from pathlib import Path

import torch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from net import PolicyValue  # noqa: E402
from rollout import Steps, Weights, weights_tag  # noqa: E402
from run_random import Run, alive, launch, setup_copy, stop  # noqa: E402
from th14_control import SPEEDS  # noqa: E402


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--name", required=True)
    parser.add_argument("--section", type=int, default=2)
    parser.add_argument("--seconds", type=float, default=20)
    parser.add_argument("--speeds", default="no-draw,draw,normal")
    args = parser.parse_args()
    run = Run(args.name)
    job = f"{args.name}-{time.strftime('%m%d-%H%M%S')}"
    copy_info = {"job": job, "section": args.section, "weights_tag": weights_tag(args.name)}
    result = {"job": job, "speeds": {}}
    try:
        copy_info["pid"] = launch(job)
        ready = threading.Event()
        errors = []
        thread = threading.Thread(target=setup_copy, args=(copy_info, ready, errors))
        thread.start()
        deadline = time.monotonic() + 120
        while True:
            try:
                steps = Steps(copy_info["pid"])
                break
            except OSError:
                if time.monotonic() > deadline:
                    raise
                time.sleep(0.2)
        torch.manual_seed(0)
        model = PolicyValue(steps.inputs, 128)
        weights = Weights(model, weights_tag(args.name))
        weights.publish(model, 1)
        ready.set()
        thread.join()
        if errors:
            raise RuntimeError("; ".join(errors))
        hook = copy_info["hook"]
        hook.set("ai_sync", 0)  # no trainer here: let the buffer wrap
        speeds = args.speeds.split(",")
        for speed in speeds:
            hook.set("speed", SPEEDS[speed])
            time.sleep(3)
            before = {f: hook.get(f) for f in ("device_resets", "pause_blocked", "game_frames", "ai_episodes")}
            hook.set("test_device_reset", 1)
            time.sleep(args.seconds)
            after = {f: hook.get(f) for f in ("device_resets", "pause_blocked", "game_frames", "ai_episodes",
                                              "game_mode", "player_state")}
            row = {
                "resets": after["device_resets"] - before["device_resets"],
                "pauses_blocked": after["pause_blocked"] - before["pause_blocked"],
                "game_frames": after["game_frames"] - before["game_frames"],
                "episodes": after["ai_episodes"] - before["ai_episodes"],
                "alive": alive(copy_info["pid"]),
                "game_mode": after["game_mode"],
            }
            row["ok"] = (row["resets"] == 1 and row["pauses_blocked"] >= 1 and row["game_frames"] > 0
                         and row["episodes"] > 0 and row["alive"])
            result["speeds"][speed] = row
            run.set(**result)
            if not row["alive"]:
                break
        result["ok"] = all(r["ok"] for r in result["speeds"].values()) and len(result["speeds"]) == len(speeds)
    except Exception as e:  # noqa: BLE001 - recorded
        result["error"] = repr(e)
        result["ok"] = False
    finally:
        if "pid" in copy_info:
            stop(job, copy_info["pid"])
        (run.dir / "result.json").write_text(json.dumps(result, indent=1))
        run.set(phase="done", **result)


if __name__ == "__main__":
    main()
