"""Measurements the AI's inputs and rewards need, from a scripted player in Stage 1.

    python tools/pc/measure_play.py --pid PID --policy track|stay --out runs/NAME/play.jsonl

Runs at normal speed with the player invincible (setup only: nothing is trained on this).
First holds each of the 16 moves briefly and records how far the player moves per frame. Then
plays Stage 1 with a scripted player, recording every game frame: the enemy manager's damage
counters (+0x24, +0x28), the boss's HP, phase table, flags, invulnerability and damage total,
power, and the player's position.

Policies: "track" moves under the boss, or the nearest enemy when there's no boss; "stay" holds
one spot. Comparing the two shows how much standing under the target matters (homing shots).
Summarize with tools/pc/measure_report.py.
"""

import argparse
import json
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from read_state import Game  # noqa: E402
from th14_control import Hook, MODE_AI, start_game  # noqa: E402

FRAME_COUNTER = 0x4DB558
PLAYER = 0x4DB67C
ENEMY_MGR = 0x4DB544
POWER = 0x4F5858
KEYS = {"z": 0x1, "shift": 0x8, "up": 0x10, "down": 0x20, "left": 0x40, "right": 0x80}
MOVES = {
    "up": KEYS["up"], "down": KEYS["down"], "left": KEYS["left"], "right": KEYS["right"],
    "up-left": KEYS["up"] | KEYS["left"], "up-right": KEYS["up"] | KEYS["right"],
    "down-left": KEYS["down"] | KEYS["left"], "down-right": KEYS["down"] | KEYS["right"],
}
OPPOSITE = {"up": "down", "down": "up", "left": "right", "right": "left",
            "up-left": "down-right", "down-right": "up-left", "up-right": "down-left", "down-left": "up-right"}
HOME = (0.0, 380.0)


def game_frame(game):
    counter = game.pointer(FRAME_COUNTER)
    return game.value(counter + 0x14, "<i") if counter else None


def player_pos(game):
    player = game.pointer(PLAYER)
    if not player:
        return None, None
    return game.value(player + 0x5E0, "<f"), game.value(player + 0x5E4, "<f")


def nearest_enemy_x(game, px, py):
    manager = game.pointer(ENEMY_MGR)
    node = game.pointer(manager + 0xD0) if manager else 0
    best, count = None, 0
    while node and count < 500:
        enemy = game.pointer(node)
        if enemy:
            x, y = game.value(enemy + 0x1234, "<f"), game.value(enemy + 0x1238, "<f")
            flags = game.value(enemy + 0x5244, "<I") or 0
            # Skip bodiless script runners (seen at 0, 0 with flags 0x10020) and enemies below the player.
            if x is not None and not (x == 0 and y == 0) and not flags & 0x20 and y < py:
                d = abs(x - px)
                if best is None or d < best[0]:
                    best = (d, x)
        count += 1
        node = game.pointer(node + 4)
    return best[1] if best else None


def record(game):
    row = {"game_frame": game_frame(game)}
    manager = game.pointer(ENEMY_MGR)
    if manager:
        row["d24"], row["d28"] = struct.unpack("<2i", game.read(manager + 0x24, 8) or b"\0" * 8)
        boss = game.pointer(manager + 0x5C)
    else:
        boss = 0
    row["boss"] = boss
    if boss:
        e = lambda o, f="<i": game.value(boss + o, f)  # noqa: E731
        raw = game.read(boss + 0x525C, 0x80)
        row.update(
            hp=e(0x5164), max_hp=e(0x5168), pool=e(0x5170), total=e(0x5178), spell_mode=e(0x517C),
            invuln=e(0x51E0), flags=e(0x5244, "<I"), timer=e(0x14B0),
            boss_x=e(0x1234, "<f"), boss_y=e(0x1238, "<f"),
            thresholds=[list(struct.unpack_from("<2i", raw, i * 16)) for i in range(8)] if raw else None,
        )
    player = game.pointer(PLAYER)
    if player:
        row["x"], row["y"] = player_pos(game)
        row["state"] = game.value(player + 0x684, "<i")
        row["invincible_frames"] = game.value(player + 0x182C4, "<i")
    row["power"] = game.value(POWER, "<i")
    return row


def move_toward(px, py, tx, ty, slack=6.0):
    keys = 0
    if tx is not None and abs(tx - px) > slack:
        keys |= KEYS["right"] if tx > px else KEYS["left"]
    if ty is not None and abs(ty - py) > slack:
        keys |= KEYS["down"] if ty > py else KEYS["up"]
    return keys


def measure_speeds(hook, game, out):
    # To the middle of the play area first, so no move runs into an edge.
    hook.set("input", KEYS["z"] | KEYS["up"])
    hook.wait_frames(50)
    for focus in (0, KEYS["shift"]):
        for name, keys in MOVES.items():
            for leg in (name, OPPOSITE[name]):
                positions = []
                hook.set("input", KEYS["z"] | focus | MOVES[leg])
                for _ in range(14):
                    hook.wait_frames(1)
                    positions.append(player_pos(game))
                if leg == name:
                    out.write(json.dumps({"speed_test": name, "focused": bool(focus), "positions": positions}) + "\n")
    hook.set("input", KEYS["z"])


def play_stage(hook, game, policy, out, max_frames):
    start_stage = hook.get("stage")
    tap = 0
    last_frame = None
    while True:
        hook.wait_frames(1)
        row = record(game)
        frame = row.get("game_frame")
        if hook.get("stage") != start_stage or (frame is not None and frame > max_frames):
            break
        if frame == last_frame:
            continue
        last_frame = frame
        out.write(json.dumps(row) + "\n")
        px, py = row.get("x"), row.get("y")
        if px is None:
            continue
        keys = KEYS["z"]
        boss_fighting = row.get("boss") and row.get("thresholds") and any(t[0] >= 0 for t in row["thresholds"])
        if row.get("boss") and not boss_fighting:
            # Boss present with no phase: entry or dialogue. Tap Z to get through it.
            tap += 1
            if tap % 10 == 0:
                keys = 0
        if policy == "track":
            target_x = row.get("boss_x") if row.get("boss") else nearest_enemy_x(game, px, py)
            keys |= move_toward(px, py, target_x, HOME[1])
        else:
            keys |= move_toward(px, py, HOME[0], HOME[1])
        hook.set("input", keys)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--policy", choices=("track", "stay"), required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--max-frames", type=int, default=21000)
    args = parser.parse_args()
    hook = Hook(args.pid)
    game = Game(args.pid)
    start_game(hook)
    hook.set("mode", MODE_AI)
    hook.set("speed", 0)
    with open(args.out, "w", encoding="utf-8") as out:
        measure_speeds(hook, game, out)
        play_stage(hook, game, args.policy, out, args.max_frames)
    print("done", flush=True)


if __name__ == "__main__":
    main()
