"""One extra game copy that plays a training run's current policy at normal speed, to watch.

    .venv\\Scripts\\python tools/train/watch.py --name NAME --run RUN --section 4 [--shot-seconds 20]

Start it as a desktop.ps1 job while train.py is running. The copy isn't part of the run's rounds:
it reads the run's shared weights, and whenever its own step buffer fills (about every 2.3 minutes
at normal speed) it picks up the newest update, so it keeps up with training without slowing it.
It plays with exploration on, as the training copies do. Episodes go to its own episodes file.
Screenshots of its window go to runs/NAME-<time>/shots/ every --shot-seconds (0 for none).
If the copy dies it starts a new one. It runs until runs/NAME/stop exists, then stops its copy.
"""

import argparse
import sys
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from run_random import REPO, Run, alive, desktop, launch, setup_copy, stop  # noqa: E402
from rollout import weights_tag  # noqa: E402
from th14_control import SPEEDS  # noqa: E402


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--name", required=True)
    parser.add_argument("--run", required=True, help="the training run to follow: its weights block")
    parser.add_argument("--section", type=int, required=True, choices=(1, 2, 3, 4))
    parser.add_argument("--shot-seconds", type=float, default=20)
    parser.add_argument("--speed", default="normal", choices=("normal", "draw"))
    args = parser.parse_args()
    run = Run(args.name)
    stop_file = run.dir / "stop"
    if stop_file.exists():
        stop_file.unlink()
    copy_info = {}
    relaunches = 0

    def start_copy():
        job = f"{args.name}-{time.strftime('%m%d-%H%M%S')}"
        copy_info.clear()
        copy_info.update(job=job, section=args.section, weights_tag=weights_tag(args.run))
        run.set(phase="launching", job=job, section=args.section, error=None, relaunches=relaunches)
        copy_info["pid"] = launch(job)
        errors = []
        ready = threading.Event()
        ready.set()  # the training run has already published its weights
        setup_copy(copy_info, ready, errors)
        if errors:
            raise RuntimeError("; ".join(errors))
        copy_info["hook"].set("speed", SPEEDS[args.speed])
        run.set(phase="playing", episodes_file=str(REPO / "runs" / job / "hook.log.episodes"))

    try:
        start_copy()
        last_shot = 0.0
        while not stop_file.exists():
            if not alive(copy_info["pid"]):
                # Drawing after restoring a snapshot saved before a device reset crashes the copy
                # (see docs/log.md). A new copy takes new snapshots.
                relaunches += 1
                stop(copy_info["job"], copy_info["pid"])
                start_copy()
                continue
            if args.shot_seconds and time.monotonic() - last_shot > args.shot_seconds:
                last_shot = time.monotonic()
                out = desktop("-Action", "screenshot", "-Job", copy_info["job"])
                hook = copy_info["hook"]
                run.set(last_shot=out.strip().splitlines()[-1] if out.strip() else "", weights=hook.get("weights_update"),
                        episodes=hook.get("ai_episodes"), game_frames=hook.get("game_frames"))
            time.sleep(0.5)
        run.set(phase="stopped")
    except Exception as e:  # noqa: BLE001 - recorded in status
        run.set(phase="failed", error=repr(e))
        raise
    finally:
        if "hook" in copy_info:
            try:
                copy_info["hook"].set("ai_sync", 0)
            except Exception:  # noqa: BLE001
                pass
        if "pid" in copy_info:
            stop(copy_info["job"], copy_info["pid"])
            run.set(th14_left=int(alive(copy_info["pid"])))

if __name__ == "__main__":
    main()
