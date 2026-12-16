"""Checks a snapshot test trace, from `th14_control.py trace --snap-at A --snap-len N --snap-repeats R`.

    python tools/pc/check_snapshot.py BASE.trace TEST.trace

The test trace holds the first pass up to frame A + N, then each replay of frames A to A + N,
then the run carrying on. Checks that:

1. every replay matches the first pass exactly, in every field, rng_a included;
2. the run as finally played (first pass up to A, then the last replay onward) matches BASE,
   a trace made without snapshots, in every field but rng_a, as compare_traces.py does.
"""

import sys

from compare_traces import FIELDS, load


def split_passes(rows):
    passes, current = [], []
    for row in rows:
        if current and row["frame"] < current[-1]["frame"]:
            passes.append(current)
            current = []
        current.append(row)
    passes.append(current)
    return passes


def differences(expected, actual, fields):
    """First difference per field, and how many rows differ, by trace frame."""
    by_frame = {row["frame"]: row for row in expected}
    first, count = {}, 0
    for row in actual:
        other = by_frame.get(row["frame"])
        if other is None:
            continue
        differ = False
        for field in fields:
            if row[field] != other[field]:
                differ = True
                first.setdefault(field, (row["frame"], other[field], row[field]))
        count += differ
    return first, count


def report(name, first, count, compared):
    if not first:
        print(f"  {name}: IDENTICAL across {compared} frames")
        return True
    print(f"  {name}: {count} of {compared} frames differ")
    for field, (frame, want, got) in sorted(first.items(), key=lambda item: item[1][0]):
        print(f"    {field}: first at frame {frame}: {want} vs {got}")
    return False


def main():
    base = load(sys.argv[1])
    passes = split_passes(load(sys.argv[2]))
    if len(passes) < 2:
        print("no replays found in the test trace")
        sys.exit(1)
    first_pass, replays = passes[0], passes[1:]
    start = replays[0][0]["frame"]
    length = first_pass[-1]["frame"] + 1 - start
    print(f"snapshot at frame {start}, {length} frames per pass, {len(replays)} replays")

    ok = True
    for number, replay in enumerate(replays, 1):
        # The last replay carries on past the end of the window, so compare only the window.
        window = [row for row in replay if row["frame"] < start + length]
        first, count = differences(first_pass, window, FIELDS)
        ok &= report(f"replay {number} vs first pass", first, count, len(window))

    played = [row for row in first_pass if row["frame"] < start] + replays[-1]
    compared = [field for field in FIELDS if field != "rng_a"]
    first, count = differences(base, played, compared)
    ok &= report("run as played vs base trace", first, count, min(len(played), len(base)))
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
