"""Dumps what the AI sees at chosen game frames, with a screenshot of each, for draw_inputs.py.

    python tools/pc/check_inputs.py --pid PID --job JOB --frames 1500,3000,7000 [--edges]

The game copy must be a desktop job (JOB) launched in a drawing mode, so screenshots work. Plays
Stage 1 at normal speed with the player invincible and the AI deciding (random weights). At each
frame the hook writes <log>.inputs-<frame> and holds the game while a screenshot is taken.

--edges first holds each direction for 120 frames and prints where the player stops, to check
the movement limits look-ahead assumes.
"""

import argparse
import json
import re
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from read_state import Game  # noqa: E402
from th14_control import Hook, MODE_AI, start_game  # noqa: E402

HERE = Path(__file__).resolve().parent
KEYS = {"z": 0x1, "up": 0x10, "down": 0x20, "left": 0x40, "right": 0x80}


def screenshot(job):
    out = subprocess.run(
        ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(HERE / "desktop.ps1"),
         "-Action", "screenshot", "-Job", job],
        capture_output=True, text=True,
    ).stdout
    match = re.search(r"shot=(\S+)", out)
    return match.group(1) if match else None


def edges(hook, game):
    player = game.pointer(0x4DB67C)
    for name in ("left", "right", "up", "down"):
        hook.set("input", KEYS["z"] | KEYS[name])
        hook.wait_frames(120)
        x, y = game.value(player + 0x5E0, "<f"), game.value(player + 0x5E4, "<f")
        print(json.dumps({"edge": name, "x": x, "y": y}), flush=True)
    hook.set("input", KEYS["z"])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--job", required=True)
    parser.add_argument("--frames", required=True)
    parser.add_argument("--edges", action="store_true")
    parser.add_argument("--bullets", type=int, default=0)
    parser.add_argument("--flags", type=int, default=0)
    args = parser.parse_args()
    frames = [int(f) for f in args.frames.split(",")]
    hook = Hook(args.pid)
    game = Game(args.pid)
    start_game(hook)
    hook.set("mode", MODE_AI)
    hook.set("speed", 0)
    if args.edges:
        edges(hook, game)
    hook.set("ai_bullets", args.bullets)
    hook.set("ai_flags", args.flags)
    hook.set("ai_hidden", 128)
    for frame in frames:
        hook.set("ai_dump_frame", frame)
        deadline = time.monotonic() + 600
        while hook.get("ai_dump_done") != frame:
            if time.monotonic() > deadline:
                sys.exit(f"no dump at frame {frame}")
            time.sleep(0.05)
        time.sleep(0.5)  # let the held frame finish showing
        shot = screenshot(args.job)
        print(json.dumps({"frame": frame, "shot": shot}), flush=True)
    hook.set("ai_dump_frame", 0)
    print("done", flush=True)


if __name__ == "__main__":
    main()
