"""Runs the setup pass, then restores each of its 16 snapshots and checks where each lands.

    python tools/pc/check_setup.py --pid PID --section N

The setup pass plays Stage 1 with invincibility on and the AI deciding (random weights), up to
section N (1 to 4), and saves 4 snapshots there. After a restore, the game's frame counter should
be one past the frame the slot was saved at, and a boss should be present exactly in sections 2
and 4.
"""

import argparse
import json
import random
import statistics
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from th14_control import Hook, MODE_AI, SNAP_RESTORE, SPEEDS, start_game  # noqa: E402

BOSS_IN_SECTION = [0, 1, 0, 1]


def restore(hook, slot):
    hook.set("snap_op", SNAP_RESTORE)
    hook.set("snap_slot", slot)
    wanted = hook.get("snap_request") + 1
    hook.set("snap_request", wanted)
    deadline = time.monotonic() + 10
    while hook.get("snap_done") != wanted:
        if time.monotonic() > deadline:
            raise TimeoutError(f"restore of slot {slot} not done")
        time.sleep(0.001)
    return (hook.get("snap_ok"), hook.get("snap_micros"), hook.get("snap_full"), hook.get("snap_pages"),
            hook.get("snap_mismatch"))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--section", type=int, required=True, choices=(1, 2, 3, 4))
    args = parser.parse_args()
    hook = Hook(args.pid)
    start_game(hook)
    lives = hook.get("lives")
    hook.set("ai_playthrough", 1)
    hook.set("ai_setup", args.section)
    hook.set("ai_hidden", 128)
    hook.set("mode", MODE_AI)
    hook.set("speed", SPEEDS["no-draw"])
    slots = list(range((args.section - 1) * 4, args.section * 4))
    started = time.monotonic()
    while not hook.get("setup_done"):
        if time.monotonic() - started > 300:
            sys.exit(f"setup stuck at {hook.get('setup_taken')} snapshots")
        time.sleep(0.05)
    hook.set("speed", SPEEDS["normal"])
    setup = {"seconds": round(time.monotonic() - started, 1), "invincible_after": hook.get("invincible"),
             "lives_kept": hook.get("setup_lives") == lives,
             "frames": {i: hook.get(f"setup_frame_{i}") for i in slots},
             "power": [hook.get(f"setup_power_{i}") for i in slots]}
    print(json.dumps({"setup": setup}), flush=True)
    ok = setup["invincible_after"] == 0 and setup["lives_kept"]
    hook.set("snap_verify", 1)
    rng = random.Random(args.section)
    order = slots + [rng.choice(slots) for _ in range(40)]
    times = {"same": [], "switch": [], "full": []}
    previous = None
    for slot in order:
        restored, micros, full, pages, mismatch = restore(hook, slot)
        kind = "full" if full else ("same" if slot == previous else "switch")
        times[kind].append(micros)
        previous = slot
        hook.wait_frames(1)
        frame, boss = hook.get("stage_frame"), hook.get("boss_present")
        expect_boss = BOSS_IN_SECTION[slot // 4]
        good = bool(restored) and mismatch == 0 and frame - setup["frames"][slot] in (1, 2) \
            and boss == expect_boss and hook.get("player_state") == 1
        ok = ok and good
        print(json.dumps({"slot": slot, "ok": good, "kind": kind, "pages": pages, "mismatch": mismatch, "us": micros,
                          "frame": frame, "saved_at": setup["frames"][slot], "boss": boss,
                          "player_state": hook.get("player_state")}), flush=True)
        hook.wait_frames(60)  # play on, so the next restore has pages to put back
    summary = {k: {"count": len(v), "median_us": statistics.median(v) if v else None} for k, v in times.items()}
    print(json.dumps({"all_ok": ok, "restores": summary}), flush=True)


if __name__ == "__main__":
    main()
