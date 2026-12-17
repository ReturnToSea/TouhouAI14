"""Checks that invincibility switches on and off: lives hold while it's on, a death follows once
it's off, and lives hold again once it's back on.

    python tools/pc/check_invincible.py --pid PID

Plays with the AI deciding (random weights), at full speed with no drawing.
"""

import argparse
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from th14_control import Hook, MODE_AI, SPEEDS, start_game  # noqa: E402


def play(hook, frames):
    hook.wait_frames(frames)
    return hook.get("lives")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pid", type=int, required=True)
    args = parser.parse_args()
    hook = Hook(args.pid)
    start_game(hook)
    hook.set("ai_hidden", 128)
    hook.set("mode", MODE_AI)
    hook.set("speed", SPEEDS["no-draw"])
    results = {"start_lives": hook.get("lives")}
    results["lives_after_3000_invincible"] = play(hook, 3000)
    hook.set("invincible", 0)
    lives = hook.get("lives")
    deadline = time.monotonic() + 60
    while hook.get("lives") == lives and time.monotonic() < deadline:
        time.sleep(0.01)
    results["death_after_off"] = hook.get("lives") < lives
    # Let the death finish before switching back on.
    hook.wait_frames(200)
    hook.set("invincible", 1)
    before = hook.get("lives")
    results["lives_before_back_on"] = before
    results["lives_after_3000_back_on"] = play(hook, 3000)
    hook.set("speed", SPEEDS["normal"])
    results["ok"] = (results["lives_after_3000_invincible"] == results["start_lives"] and results["death_after_off"]
                     and results["lives_after_3000_back_on"] == before)
    print(json.dumps(results), flush=True)


if __name__ == "__main__":
    main()
