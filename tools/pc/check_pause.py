"""Checks that the pause menu and the continue screen work with no sound device.

    python tools/pc/check_pause.py --pid PID

Plays without invincibility, holding Z. Taps Esc to pause (the game's frame counter should stop),
taps it again to resume (it should move again), then stands still until game over, and checks the
copy keeps running on the continue screen.
"""

import argparse
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from th14_control import Hook, KEYS, MODE_AI, SPEEDS, start_game  # noqa: E402


def tap(hook, key, hold=6):
    hook.set("input", KEYS[key])
    hook.wait_frames(hold)
    hook.set("input", 0)
    hook.wait_frames(hold)


def counter_moves(hook, frames=60):
    before = hook.get("stage_frame")
    hook.wait_frames(frames)
    return hook.get("stage_frame") != before


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pid", type=int, required=True)
    args = parser.parse_args()
    hook = Hook(args.pid)
    start_game(hook, invincible=False)
    hook.set("mode", MODE_AI)
    hook.set("input", KEYS["z"])
    hook.wait_frames(300)
    result = {"moving_before": counter_moves(hook)}
    tap(hook, "esc")
    result["paused"] = not counter_moves(hook, 120)
    tap(hook, "esc")
    hook.wait_frames(30)
    result["resumed"] = counter_moves(hook, 120)
    hook.set("input", KEYS["z"])
    hook.set("speed", SPEEDS["no-draw"])
    deadline = time.monotonic() + 120
    while hook.get("lives") >= 0 and time.monotonic() < deadline:
        time.sleep(0.05)
    hook.set("speed", SPEEDS["normal"])
    result["game_over"] = hook.get("lives") < 0
    frame = hook.get("frame")
    time.sleep(5)
    result["running_after_game_over"] = hook.get("frame") > frame + 200
    result["ok"] = all(result.values())
    print(json.dumps(result), flush=True)


if __name__ == "__main__":
    main()
