"""Compares hook traces frame by frame, and reports the first difference in each field.

    python3 tools/pc/compare_traces.py BASE.trace OTHER.trace [OTHER.trace ...]

rng_a is left out. It advances during loading, and differs between identical runs, but it
doesn't affect gameplay. rng_b is the gameplay random number.
"""

import struct
import sys

FIELDS = [
    "frame",
    "game_frame",
    "input",
    "rng_a",
    "rng_b",
    "player_x",
    "player_y",
    "player_state",
    "score",
    "power",
    "lives",
    "stage",
    "bullet_count",
    "bullet_hash",
    "enemy_count",
    "enemy_hash",
    "laser_count",
    "laser_hash",
    "item_count",
    "item_hash",
]
ROW = struct.Struct("<5I2f5i8I")


def load(path):
    with open(path, "rb") as file:
        data = file.read()
    return [dict(zip(FIELDS, values)) for values in ROW.iter_unpack(data)]


def compare(base, other):
    length = min(len(base), len(other))
    compared = [field for field in FIELDS if field != "rng_a"]
    print(f"  rows: {len(base)} and {len(other)}")
    first = {}
    for index in range(length):
        for field in compared:
            if field not in first and base[index][field] != other[index][field]:
                first[field] = index
    if not first:
        print(f"  IDENTICAL across all {length} frames")
        return
    for field, index in sorted(first.items(), key=lambda item: item[1]):
        print(f"  {field}: first differs at frame {index}: {base[index][field]} vs {other[index][field]}")
    frames = sum(any(base[i][f] != other[i][f] for f in compared) for i in range(length))
    print(f"  frames with any difference: {frames} of {length}")


def main():
    base = load(sys.argv[1])
    last = base[-1]
    print(
        f"base: {len(base)} frames, ends at stage {last['stage']}, score {last['score']}, "
        f"bullets {last['bullet_count']}, enemies {last['enemy_count']}, "
        f"max bullets {max(row['bullet_count'] for row in base)}"
    )
    for path in sys.argv[2:]:
        print(path)
        compare(base, load(path))


if __name__ == "__main__":
    main()
