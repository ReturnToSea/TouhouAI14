"""Summarizes a heap measurement, recorded by `th14_control.py trace --heap`.

    python tools/pc/heap_report.py runs/th14_re/functions.csv runs/JOB/hook.log [TOP]

Reads hook.log.heap (one HeapRow per recorded frame, see native/shared.h) and
hook.log.heapcallers (allocations totalled by stage, size and return addresses).
"""

import bisect
import collections
import csv
import struct
import sys

ROW = struct.Struct("<IiIIIIIIIIII")
FIELDS = (
    "game_frame stage allocs frees alloc_bytes free_bytes live_bytes peak_bytes "
    "textures file_opens file_reads threads"
).split()
GAME_START, GAME_END = 0x401000, 0x4B1000
ALLOCATOR = 0x4854AF  # the game's operator new, a wrapper around malloc


def load_functions(path):
    rows = []
    with open(path, encoding="utf-8", newline="") as file:
        for row in csv.DictReader(file):
            rows.append((int(row["addr"], 16), row["name"]))
    rows.sort()
    return [address for address, _ in rows], rows


def mb(value):
    return f"{value / (1024 * 1024):.1f} MB"


def main():
    addresses, functions = load_functions(sys.argv[1])
    base = sys.argv[2]
    top = int(sys.argv[3]) if len(sys.argv) > 3 else 15

    def function_at(address):
        index = bisect.bisect_right(addresses, address) - 1
        return functions[index] if index >= 0 else (0, "unknown")

    def game_caller(callers):
        """The first return address in the game's own code, past the C runtime and operator new."""
        for address in callers:
            if not GAME_START <= address < GAME_END:
                continue
            start, name = function_at(address)
            if start == ALLOCATOR or not name.startswith("FUN_"):
                continue
            return start
        return None

    with open(base + ".heap", "rb") as file:
        rows = [dict(zip(FIELDS, values)) for values in ROW.iter_unpack(file.read())]
    print(f"frames recorded: {len(rows)}")
    if not rows:
        return
    print(f"peak heap since launch: {mb(max(r['peak_bytes'] for r in rows))}")

    print("\nby stage:")
    print("  stage  frames  live min..max         allocs  frees   allocs/frame  max in a frame")
    by_stage = collections.defaultdict(list)
    for row in rows:
        by_stage[row["stage"]].append(row)
    for stage, group in sorted(by_stage.items()):
        live = [r["live_bytes"] for r in group]
        allocs = sum(r["allocs"] for r in group)
        frees = sum(r["frees"] for r in group)
        print(
            f"  {stage:5}  {len(group):6}  {mb(min(live)):>8} .. {mb(max(live)):>8}  "
            f"{allocs:7} {frees:7}  {allocs / len(group):12.2f}  {max(r['allocs'] for r in group):14}"
        )

    print("\noutside activity (frames where any happened, merged into runs):")
    runs = []
    for row in rows:
        counts = tuple(row[k] for k in ("textures", "file_opens", "file_reads", "threads"))
        if not any(counts):
            continue
        if runs and runs[-1]["stage"] == row["stage"] and row["game_frame"] - runs[-1]["last"] <= 60:
            run = runs[-1]
        else:
            run = {"stage": row["stage"], "first": row["game_frame"], "totals": [0, 0, 0, 0]}
            runs.append(run)
        run["last"] = row["game_frame"]
        run["totals"] = [a + b for a, b in zip(run["totals"], counts)]
    if not runs:
        print("  none")
    for run in runs:
        textures, opens, reads, threads = run["totals"]
        print(
            f"  stage {run['stage']}, game frames {run['first']}..{run['last']}: textures {textures}, "
            f"file opens {opens}, reads {reads}, threads {threads}"
        )

    entries = []
    with open(base + ".heapcallers", encoding="ascii") as file:
        for line in file:
            parts = line.split()
            stage, size, count = int(parts[0]), int(parts[1]), int(parts[2])
            callers = [int(p, 16) for p in parts[3:]]
            entries.append((stage, size, count, game_caller(callers)))

    totals = collections.Counter()
    for stage, size, count, caller in entries:
        totals[(stage, caller, size)] += count
    print(f"\nallocations during play, by game function and size (top {top} per stage):")
    for stage in sorted({key[0] for key in totals}):
        print(f"  stage {stage}:")
        ranked = sorted(((c, k) for k, c in totals.items() if k[0] == stage), reverse=True)
        for count, (_, caller, size) in ranked[:top]:
            where = f"FUN_{caller:08x}" if caller else "not found"
            print(f"    {count:8}  {where}  size {size:#x}")


if __name__ == "__main__":
    main()
