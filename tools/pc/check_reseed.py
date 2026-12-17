"""Checks reseeding after a restore, from a snapshot test trace made with snap_test_reseed set.

    python tools/pc/check_reseed.py TEST.trace

Odd replays had one gameplay seed and even replays another. Replays with the same seed should be
identical in every field, and replays with different seeds should differ (the bullets, at least).
"""

import sys

from check_snapshot import split_passes
from compare_traces import FIELDS, load

GAMEPLAY = [f for f in FIELDS if f not in ("frame", "rng_a")]


def first_difference(a, b):
    for i, (x, y) in enumerate(zip(a, b)):
        for f in GAMEPLAY:
            if x[f] != y[f]:
                return i, f
    return None


def main():
    passes = split_passes(load(sys.argv[1]))
    # passes[0] is the first pass (up to the end of the window); replays follow, then the run on.
    replays = [p[:len(passes[1])] for p in passes[1:]]
    replays = [r for r in replays if len(r) == len(passes[1])]
    ok = True
    for i in range(2, len(replays)):
        d = first_difference(replays[i % 2], replays[i])
        same = d is None
        print(f"replay {i + 1} vs replay {i % 2 + 1} (same seed): {'IDENTICAL' if same else f'differs at frame {d[0]} in {d[1]}'}")
        ok = ok and same
    d = first_difference(replays[0], replays[1])
    print(f"replay 1 vs replay 2 (different seeds): {'IDENTICAL' if d is None else f'differ from frame {d[0]}, first in {d[1]}'}")
    diverged = sum(1 for a, b in zip(replays[0], replays[1]) if a["bullet_hash"] != b["bullet_hash"])
    print(f"  frames with different bullets: {diverged} of {len(replays[0])}")
    ok = ok and d is not None and diverged > 0
    print("all ok" if ok else "NOT OK")


if __name__ == "__main__":
    main()
