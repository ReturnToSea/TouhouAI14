"""Sorts the deaths of an evaluation by what caused them, from the copies' death logs.

    .venv\\Scripts\\python tools/train/deaths.py --eval NAME [--policies greedy,sample]

NAME is the evaluation's run folder (runs/NAME, with results.json from tools/train/evaluate.py).
Reads every copy's hook.log.deaths (native/shared.h, DeathHeader) and keeps the deaths of the
episodes the evaluation scored. Writes runs/NAME/deaths.json (every death with its numbers and
type) and runs/NAME/deaths.md (counts by section, policy and type, with examples).

Each death gets one type, from the look-ahead inputs of the decisions before it. The look-ahead
gives, for each of the 18 actions, the first of the next 30 frames at which holding that action
would touch a bullet or laser (1 = nothing within 30 frames). It assumes bullets keep their
velocity and lasers stay put, and ignores enemy bodies.

- doomed: died within 30 frames of the start, or no action was clear at any decision since the start.
- enemy contact: no bullet or laser touching the hitbox, and an enemy touching it by the game's
  test, within 2 pixels (death logs from 2026-12-18 on: version 2). Older logs: an enemy's centre
  within 16 pixels.
- missed by look-ahead: at the last decision, the action taken was predicted to stay clear for
  longer than the player actually lived. Something the look-ahead doesn't model hit it.
- wrong choice: at the last decision with any clear action, the action taken wasn't clear, and no
  action was clear after it.
- boxed in: at the last decision with any clear action, the action taken was clear too, but no
  action was clear after it: a trap beyond the 30-frame horizon.
- no clear action in 3 s: none of the logged decisions (3 s) had a clear action, in a longer episode.

"Clear" only means clear for the next 30 frames (half a second), so doomed and boxed in are the
least certain types. The object nearest the player's hitbox at the death is recorded as the likely
killer, with whether the network could see it (bullets: among the ones it's given).
"""

import argparse
import collections
import json
import struct
from pathlib import Path

import numpy as np

import sys
sys.path.insert(0, str(Path(__file__).resolve().parent))
import sections as S  # noqa: E402

REPO = Path(__file__).resolve().parent.parent.parent
POLICY_NAMES = {0: "sample", 1: "greedy", 2: "random", 3: "still", 4: "dodge", 5: "replay"}
SECTION_NAMES = {1: "opening enemies", 2: "midboss", 3: "second stretch", 4: "boss"}
NEAR_NAMES = {1: "bullet", 2: "laser", 3: "enemy", 4: "boss"}
TYPES = ["doomed", "enemy contact", "missed by look-ahead", "wrong choice", "boxed in", "no clear action in 3 s"]
HORIZON = 30
# Enemy bodies kill on contact, but their hitbox size isn't mapped. At the deaths seen so far the
# enemy's centre was 3-12 pixels from the player's, with no bullet touching.
CONTACT = 16.0

DEATH_MAGIC = 0x48544454
HEADER = struct.Struct("<II3lI2l2l2l4l3f2lI6l4l")
HEADER_FIELDS = ["magic", "version", "episode", "section", "slot", "seed", "policy", "warmup", "start_frame",
                 "death_frame", "episode_frames", "decisions", "inputs", "steps", "nearby", "actions", "player_x",
                 "player_y", "player_radius", "player_state", "lives", "weights_update", "lookahead", "bullets",
                 "bullet_count", "lasers", "enemies", "boss", "r0", "r1", "r2", "r3"]
STEP = struct.Struct("<3l2f")
NEAR = struct.Struct("<l7flIl")
NEAR3 = struct.Struct("<l7flIl2l")  # version 3: bullet state and timer
NEAR_FIELDS = ["type", "x", "y", "vx", "vy", "size_a", "size_b", "gap", "rank", "flags", "id"]


def read_deaths(path):
    data = path.read_bytes()
    deaths, at = [], 0
    while at + HEADER.size <= len(data):
        h = dict(zip(HEADER_FIELDS, HEADER.unpack_from(data, at)))
        if h["magic"] != DEATH_MAGIC:
            raise ValueError(f"{path}: bad record at byte {at}")
        at += HEADER.size
        steps = []
        for _ in range(h["steps"]):
            game_frame, episode_frame, action, x, y = STEP.unpack_from(data, at)
            at += STEP.size
            inputs = np.frombuffer(data, dtype="<f4", count=h["inputs"], offset=at)
            at += 4 * h["inputs"]
            steps.append({"game_frame": game_frame, "episode_frame": episode_frame, "action": action,
                          "player_x": x, "player_y": y,
                          "lookahead": inputs[h["lookahead"]:h["lookahead"] + 18].copy(),
                          "bullets": inputs[h["bullets"]:h["bullets"] + 6 * h["bullet_count"]].reshape(-1, 6).copy()})
        near = []
        for _ in range(h["nearby"]):
            layout, fields = (NEAR3, NEAR_FIELDS + ["state", "timer"]) if h["version"] >= 3 else (NEAR, NEAR_FIELDS)
            near.append(dict(zip(fields, layout.unpack_from(data, at))))
            at += layout.size
        actions = list(data[at:at + h["actions"]])
        at += h["actions"]
        # The hook notices a death on the frame after the hit, and may have decided on that frame
        # too, with the player already hit: such a decision says nothing about the death.
        before = [s for s in steps if s["game_frame"] < h["death_frame"]]
        for s in before:
            s["to_hit"] = h["death_frame"] - s["game_frame"]  # the update that hit is this many after it
        h.update(steps=before, near=near, actions=actions, after_hit=len(steps) - len(before))
        deaths.append(h)
    return deaths


def classify(d):
    steps, frames = d["steps"], d["episode_frames"]
    ahead = np.array([s["lookahead"] for s in steps]) if steps else np.ones((0, 18))
    clear = ahead.max(axis=1) >= 1.0 if len(steps) else np.zeros(0, bool)
    from_start = bool(steps) and steps[0]["episode_frame"] == 0
    if frames <= HORIZON or (from_start and not clear.any()):
        return "doomed"
    touching = any(n["type"] in (1, 2) and n["gap"] < 0 for n in d["near"])
    if d["version"] >= 2:
        # Gaps by the game's own test, enemies with their real contact radius. Positions are read
        # a frame after the hit, so an enemy may have moved a little since.
        contact = any(n["type"] in (3, 4) and n["gap"] < 2.0 for n in d["near"])
    else:
        contact = any(n["type"] in (3, 4) and n["gap"] < CONTACT for n in d["near"])
    if not touching and contact:
        return "enemy contact"
    last = steps[-1]
    predicted = ahead[-1][last["action"]] * HORIZON  # first hit frame for the action taken (30 = none seen)
    if predicted > last["to_hit"] + 1:
        return "missed by look-ahead"
    if not clear.any():
        return "no clear action in 3 s"
    k = int(np.nonzero(clear)[0][-1])
    return "boxed in" if ahead[k][steps[k]["action"]] >= 1.0 else "wrong choice"


def killer(d):
    if not d["near"]:
        return {"kind": "unknown"}
    n = d["near"][0]
    kind = NEAR_NAMES.get(n["type"], "?")
    out = {"kind": kind, "gap": round(n["gap"], 2), "x": round(n["x"], 1), "y": round(n["y"], 1)}
    if kind == "bullet":
        out["seen_by_network"] = n["rank"] < d["bullet_count"]
        out["rank"] = n["rank"]
        out["round"] = bool(n["flags"] & 0x10)
        out["speed"] = round(float(np.hypot(n["vx"], n["vy"])), 2)
        out["size"] = [round(n["size_a"], 1), round(n["size_b"], 1)]
    elif kind == "laser":
        out["length"] = round(n["size_a"], 1)
        out["width"] = round(n["size_b"], 1)
    return out


POS_SCALE = 1 / 200
SPEED = {False: 4.5, True: 2.0}  # pixels per frame, unfocused and focused (native/observe.c)
DIRECTIONS = [(0, 0), (0, -1), (0, 1), (-1, 0), (1, 0), (-0.70710678, -0.70710678), (0.70710678, -0.70710678),
              (-0.70710678, 0.70710678), (0.70710678, 0.70710678)]


def trace_killer(d):
    """For a bullet killer: finds it in the last decision's inputs and checks the look-ahead's two
    assumptions against what happened: the bullet flew straight at its speed, and the player moved
    as the action says. Positions in pixels."""
    if not d["steps"] or not d["near"] or d["near"][0]["type"] != 1:
        return None
    n, last = d["near"][0], d["steps"][-1]
    left = last["to_hit"]  # positions at the death are this many updates after the decision
    killer_x, killer_y = d["player_x"] + n["x"], d["player_y"] + n["y"]
    best = None
    for row in last["bullets"]:
        if row[5] < 0.5:
            continue
        bx, by = last["player_x"] + row[0] / POS_SCALE, last["player_y"] + row[1] / POS_SCALE
        vx, vy = row[2] / 0.125, row[3] / 0.125
        error = float(np.hypot(bx + vx * left - killer_x, by + vy * left - killer_y))
        if best is None or error < best[0]:
            best = (error, vx, vy)
    a = last["action"]
    speed = SPEED[a >= 9]
    dx, dy = DIRECTIONS[a % 9]
    expected_x, expected_y = last["player_x"] + dx * speed * left, last["player_y"] + dy * speed * left
    out = {"frames": left,
           "player_error": round(float(np.hypot(d["player_x"] - expected_x, d["player_y"] - expected_y)), 2),
           "player_moved": [round(d["player_x"] - last["player_x"], 2), round(d["player_y"] - last["player_y"], 2)]}
    if best is not None:
        out["bullet_error"] = round(best[0], 2)  # nearest input bullet, flown straight, to where the killer was
        out["velocity_change"] = round(float(np.hypot(n["vx"] - best[1], n["vy"] - best[2])), 2)
    return out


def scored_episodes(results):
    """(job, policy name) -> the episode numbers the evaluation scored, or None for older results."""
    by_copy = {(c["seed"], c["section"], c.get("full", False)): c["job"] for c in results.get("copies", [])}
    scored = {}
    for r in results["results"]:
        job = by_copy.get((r["seed"], r["section"], r.get("full", False)))
        numbers = [e.get("episode") for e in r["episodes"]]
        scored[(job, r["policy"])] = None if None in numbers else set(numbers)
    return scored


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--eval", required=True, help="the evaluation's run folder name")
    parser.add_argument("--policies", default="", help="only these policies (default: all)")
    args = parser.parse_args()
    folder = REPO / "runs" / args.eval
    results = json.loads((folder / "results.json").read_text())
    if "copies" not in results:
        raise SystemExit("results.json has no copies list: evaluate it again with the current evaluate.py")
    scored = scored_episodes(results)
    wanted = set(args.policies.split(",")) if args.policies else None
    rows = []
    for copy in results["copies"]:
        path = REPO / "runs" / copy["job"] / "hook.log.deaths"
        if not path.exists():
            continue
        for d in read_deaths(path):
            policy = POLICY_NAMES.get(d["policy"], str(d["policy"]))
            if wanted and policy not in wanted:
                continue
            keep = scored.get((copy["job"], policy))
            if keep is None and (copy["job"], policy) not in scored:
                continue  # a policy this evaluation didn't score
            if keep is not None and d["episode"] not in keep:
                continue  # played after the scored episodes, while other copies finished
            steps = d["steps"]
            last = steps[-1] if steps else None
            rows.append({
                # A full Stage 1 run's deaths go under the section they happened in (the record's,
                # counted from 0), marked as a full run.
                "job": copy["job"], "seed": copy["seed"], "full": copy.get("full", False),
                "section": d["section"] + 1 if copy.get("full") else copy["section"],
                "policy": (policy + " (full runs)") if copy.get("full") else policy,
                "episode": d["episode"], "slot": d["slot"], "gameplay_seed": d["seed"],
                "episode_frames": d["episode_frames"], "death_frame": d["death_frame"],
                "type": classify(d), "killer": killer(d), "trace": trace_killer(d),
                "overlapping": bool(d["near"]) and d["near"][0]["gap"] < 0,
                "last_lookahead": [round(float(v), 3) for v in last["lookahead"]] if last else None,
                "last_action": last["action"] if last else None,
                "last_decision_to_hit": last["to_hit"] if last else None,
                "actions": len(d["actions"]),
            })
    (folder / "deaths.json").write_text(json.dumps(rows, indent=1))

    lines = [f"# Deaths in {args.eval}", "",
             f"{len(rows)} deaths in the scored episodes. Types are explained in tools/train/deaths.py; "
             "\"clear\" means clear for the next 30 frames only.", ""]
    for section in sorted({r["section"] for r in rows}):
        lines += [f"## Section {section}: {S.name(section) if section in S.SECTIONS else ''}", "",
                  "| Policy | Deaths | " + " | ".join(TYPES) + " |", "|---|---|" + "---|" * len(TYPES)]
        for policy in sorted({r["policy"] for r in rows if r["section"] == section}):
            mine = [r for r in rows if r["section"] == section and r["policy"] == policy]
            counts = collections.Counter(r["type"] for r in mine)
            lines.append(f"| {policy} | {len(mine)} | " + " | ".join(str(counts.get(t, 0)) for t in TYPES) + " |")
        lines.append("")
        mine = [r for r in rows if r["section"] == section]
        kinds = collections.Counter((r["type"], r["killer"]["kind"]) for r in mine)
        lines.append("Nearest object at the death, by type: " + "; ".join(
            f"{t}: " + ", ".join(f"{k} {n}" for (tt, k), n in sorted(kinds.items()) if tt == t)
            for t in TYPES if any(tt == t for tt, _ in kinds)))
        unseen = [r for r in mine if r["killer"]["kind"] == "bullet" and not r["killer"]["seen_by_network"]]
        odd = [r for r in mine if r["killer"]["kind"] == "bullet" and not r["killer"]["round"]]
        lines += ["", f"Nearest bullet not among the ones the network is given: {len(unseen)}. "
                      f"Nearest bullet not round (its size is approximated): {len(odd)}.", ""]
    (folder / "deaths.md").write_text("\n".join(lines))
    print(f"{len(rows)} deaths written to {folder / 'deaths.md'}")


if __name__ == "__main__":
    main()
