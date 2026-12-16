"""Summarizes runs of tools/pc/measure_play.py.

    python tools/pc/measure_report.py runs/NAME/play.jsonl [more ...]

Reports, per run: player speed per move; how the damage counters (enemy manager +0x24, +0x28)
compare with the boss's own damage total and HP drop in each phase (whether they count before
the spell-card 1/7 reduction, while the boss is invulnerable, and on threshold frames); damage
and damage rate per section and per phase; and power at each section boundary.
"""

import json
import math
import statistics
import sys

TIMEOUT_FLAG = 0x1000000


def speeds(rows):
    out = []
    for r in rows:
        pos = [p for p in r["positions"] if p[0] is not None]
        steps = [math.dist(a, b) for a, b in zip(pos[3:], pos[4:])]  # skip the first frames' lag
        out.append((r["speed_test"], r["focused"], statistics.median(steps) if steps else None))
    return out


def phases(frames):
    """Splits boss frames into phases: a new phase starts when the phase timer goes back down."""
    result, current, last_timer, last_boss = [], [], None, None
    for r in frames:
        if not r.get("boss"):
            if current:
                result.append(current)
            current, last_timer, last_boss = [], None, None
            continue
        if current and (r["boss"] != last_boss or (last_timer is not None and r["timer"] < last_timer)):
            result.append(current)
            current = []
        current.append(r)
        last_timer, last_boss = r["timer"], r["boss"]
    if current:
        result.append(current)
    return result


def report(path):
    rows = [json.loads(line) for line in open(path, encoding="utf-8")]
    speed_rows = [r for r in rows if "speed_test" in r]
    frames = [r for r in rows if "game_frame" in r and r["game_frame"] is not None]
    print(f"\n=== {path}: {len(frames)} frames, game frames {frames[0]['game_frame']} to {frames[-1]['game_frame']}")

    print("\nPlayer speed (units per frame, median):")
    for name, focused, v in speeds(speed_rows):
        print(f"  {name:11} {'focused' if focused else 'unfocused':9} {v:.3f}" if v else f"  {name} no data")

    for r in frames:
        r["dmg"] = (r.get("d24") or 0) + (r.get("d28") or 0)

    # Sections, from the boss pointer: before the first boss, first boss, between, second boss.
    sections, current, state = [], [], None
    for r in frames:
        s = bool(r.get("boss"))
        if state is not None and s != state:
            sections.append((state, current))
            current = []
        current.append(r)
        state = s
    sections.append((state, current))
    print("\nSections (split by the boss pointer):")
    for boss, part in sections:
        dmg = sum(r["dmg"] for r in part)
        n = len(part)
        print(f"  {'boss   ' if boss else 'no boss'} frames {part[0]['game_frame']:6}-{part[-1]['game_frame']:6} ({n:5}): "
              f"counter damage {dmg:7}, {dmg / max(n, 1):5.2f}/frame, power {part[0].get('power')} -> {part[-1].get('power')}")

    print("\nBoss phases: counters vs the boss's own damage total (+0x5178) and HP drop:")
    print(f"  {'start':>6} {'frames':>6} {'kind':6} {'ended':8} {'counter':>8} {'total':>8} {'hp drop':>8} "
          f"{'cnt/hp':>6} {'invuln fr':>9} {'cnt invuln':>10} {'hp/frame':>8}")
    for ph in phases(frames):
        if len(ph) < 5:
            continue
        spell = ph[-1].get("spell_mode", 0) & 1
        nxt_flags = ph[-1].get("flags") or 0
        counter = sum(r["dmg"] for r in ph[1:])
        total = (ph[-1]["total"] or 0) - (ph[0]["total"] or 0)
        hp_drop = (ph[0]["hp"] or 0) - (ph[-1]["hp"] or 0)
        invuln = [r for r in ph[1:] if (r.get("invuln") or 0) > 0]
        cnt_inv = sum(r["dmg"] for r in invuln)
        ended = "timeout" if nxt_flags & TIMEOUT_FLAG else "hp/other"
        no_phase = not any(t[0] >= 0 for t in (ph[-1].get("thresholds") or []))
        kind = "entry" if no_phase else ("spell" if spell else "nonsp")
        ratio = counter / hp_drop if hp_drop else float("nan")
        print(f"  {ph[0]['game_frame']:6} {len(ph):6} {kind:6} {ended:8} {counter:8} {total:8} {hp_drop:8} "
              f"{ratio:6.2f} {len(invuln):9} {cnt_inv:10} {hp_drop / len(ph):8.2f}")

    # Frames where HP jumped to a phase threshold: what the counter showed that frame.
    print("\nThreshold frames (HP dropped by more than 300 in one frame):")
    shown = 0
    for a, b in zip(frames, frames[1:]):
        if a.get("boss") and b.get("boss") == a["boss"] and (a["hp"] or 0) - (b["hp"] or 0) > 300:
            print(f"  frame {b['game_frame']}: hp {a['hp']} -> {b['hp']}, counter {b['dmg']}, "
                  f"total +{(b['total'] or 0) - (a['total'] or 0)}, flags {b['flags']:#x}")
            shown += 1
            if shown >= 10:
                break

    mismatch = sum(1 for a, b in zip(frames, frames[1:])
                   if a.get("boss") and b.get("boss") == a["boss"] and b["dmg"] != (b["total"] or 0) - (a["total"] or 0))
    boss_frames = sum(1 for a, b in zip(frames, frames[1:]) if a.get("boss") and b.get("boss") == a["boss"])
    print(f"\nBoss frames where counter != boss total change: {mismatch} of {boss_frames} "
          f"(other enemies' damage, or reads during an update, make some expected)")


if __name__ == "__main__":
    for p in sys.argv[1:]:
        report(p)
