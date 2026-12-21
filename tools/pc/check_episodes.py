"""Plays Stage 1 straight through in the hook's episode test mode, then summarises the rewards log.

    python tools/pc/check_episodes.py --pid PID [--speed no-draw] [--mortal] [--every 2]

The AI decides (random weights). The hook starts section 1's episode at the start of the stage and
each next section's episode itself, and writes every frame's reward to <log>.rewards. --mortal
leaves the player able to die, to test deaths; a death starts a new episode in the same section.
Ends when the stage changes, at game over, or after --max-frames game frames. --whole-game plays on
through every stage (sections of all six, native/episode.c SECTIONS) until the Stage 6 boss is done.
"""

import argparse
import csv
import json
import sys
import time
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from th14_control import Hook, MODE_AI, SPEEDS, start_game  # noqa: E402

END_NAMES = {1: "death", 2: "cut-off", 3: "boss done"}
PARTS = ("damage", "survival", "death", "power", "phase", "clear")


def summarise(path):
    episodes = defaultdict(lambda: {"frames": 0, "decisions": 0, **{p: 0.0 for p in PARTS}, "total": 0.0,
                                    "raw_damage": 0, "masked_damage": 0, "events": []})
    holds_ok = True
    last_action = {}
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            e = episodes[int(row["episode"])]
            if e["frames"] == 0:
                e["section"] = int(row["section"])
                e["first_frame"] = int(row["game_frame"])
            e["frames"] += 1
            e["decisions"] += int(row["decision"])
            # Between decisions the action must stay the same.
            ep = int(row["episode"])
            if not int(row["decision"]) and ep in last_action and last_action[ep] != row["action"]:
                holds_ok = False
            last_action[ep] = row["action"]
            for p in PARTS:
                e[p] += float(row[p])
            e["total"] += float(row["total"])
            e["raw_damage"] += int(row["raw_damage"])
            ev = int(row["events"])
            if ev & 0x10:
                e["masked_damage"] += int(row["raw_damage"])
            for bit, name in ((1, "phase beaten"), (2, "phase timeout"), (4, "boss arrived"), (8, "boss left")):
                if ev & bit:
                    e["events"].append(f"{name}@{row['game_frame']}" + (f" +{float(row['phase']):.2f}" if bit < 4 else ""))
            if int(row["end"]):
                e["end"] = END_NAMES[int(row["end"])]
                e["last_frame"] = int(row["game_frame"])
    for n, e in sorted(episodes.items()):
        e = {k: (round(v, 3) if isinstance(v, float) else v) for k, v in e.items()}
        print(json.dumps({"episode": n, **e}))
    print(json.dumps({"held_between_decisions": holds_ok}))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--log", required=True, help="the hook's log path, for <log>.rewards")
    parser.add_argument("--speed", default="no-draw", choices=SPEEDS)
    parser.add_argument("--mortal", action="store_true")
    parser.add_argument("--every", type=int, default=0)
    parser.add_argument("--max-frames", type=int, default=20000)
    parser.add_argument("--whole-game", action="store_true")
    args = parser.parse_args()
    hook = Hook(args.pid)
    start_game(hook, invincible=not args.mortal)
    stage = hook.get("stage")
    hook.set("ai_playthrough", 1)
    hook.set("ai_decide_every", args.every)
    hook.set("ai_hidden", 128)
    hook.set("mode", MODE_AI)
    hook.set("speed", SPEEDS[args.speed])
    deadline = time.monotonic() + 1800
    while time.monotonic() < deadline:
        time.sleep(0.5)
        if args.whole_game:
            if (hook.get("ai_last_end") == 3 and hook.get("ai_section") == 26) or hook.get("lives") < 0:
                break
        elif hook.get("ai_last_end") == 3 or hook.get("stage") != stage or hook.get("lives") < 0:
            break
        if hook.get("frame") > args.max_frames * 3:  # hook frames include menus and loading
            break
    hook.set("speed", SPEEDS["normal"])
    print(json.dumps({"episodes": hook.get("ai_episodes"), "last_end": hook.get("ai_last_end"),
                      "last_return": hook.get("ai_last_return") / 1000}), flush=True)
    time.sleep(1)
    summarise(args.log + ".rewards")


if __name__ == "__main__":
    main()
