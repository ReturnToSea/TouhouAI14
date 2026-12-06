"""Summarizes a hook profile, using the function list from the Ghidra dump.

    python3 tools/pc/profile_report.py game/th14_re/functions.csv FILE.profile [TOP]
"""

import bisect
import collections
import csv
import struct
import sys

SAMPLE = struct.Struct("<II")
GAME_START, GAME_END = 0x401000, 0x4B1000


def load_functions(path):
    rows = []
    with open(path, encoding="utf-8", newline="") as file:
        for row in csv.DictReader(file):
            rows.append((int(row["addr"], 16), row["name"]))
    rows.sort()
    return [address for address, _ in rows], rows


def main():
    addresses, rows = load_functions(sys.argv[1])
    top = int(sys.argv[3]) if len(sys.argv) > 3 else 25

    def function_at(address):
        index = bisect.bisect_right(addresses, address) - 1
        return f"{rows[index][0]:08x}" if index >= 0 else "unknown"

    with open(sys.argv[2], "rb") as file:
        samples = list(SAMPLE.iter_unpack(file.read()))
    total = len(samples)
    print(f"samples: {total}")

    inside_game = sum(1 for leaf, _ in samples if GAME_START <= leaf < GAME_END)
    print(f"in the game's own code: {100 * inside_game / total:.1f}%")
    print(f"in libraries (graphics, Windows, C runtime): {100 * (total - inside_game) / total:.1f}%")

    by_leaf = collections.Counter(
        function_at(leaf) for leaf, _ in samples if GAME_START <= leaf < GAME_END
    )
    print(f"\ntop functions, by time in their own code:")
    for name, count in by_leaf.most_common(top):
        print(f"  {name}  {100 * count / total:5.1f}%")

    by_caller = collections.Counter(
        function_at(caller) if caller else "not found"
        for leaf, caller in samples
        if not GAME_START <= leaf < GAME_END
    )
    print(f"\ngame functions calling into libraries, by time spent there:")
    for name, count in by_caller.most_common(top):
        print(f"  {name}  {100 * count / total:5.1f}%")


if __name__ == "__main__":
    main()
