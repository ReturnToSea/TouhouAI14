"""Tests a smarter look-ahead on recorded play, without the game or any training.

Today's look-ahead gives, for each of the 18 moves, how long it can be held before a hit (up to 30
frames). The smarter one (native/reach.c) lets the player change direction at every decision, and gives
for each first move how long the best sequence lasts and how much room is left.

    .venv\\Scripts\\python tools/train/lookahead_test.py agree --play NAME

--play: an evaluation made with evaluate.py --save-steps (runs/NAME/steps-*.bin).
"""

import argparse
import ctypes
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sections as S  # noqa: E402

REPO = Path(__file__).resolve().parent.parent.parent
INPUTS = 950
LOOK = 435  # the 18 look-ahead inputs
DTYPE = np.dtype([("action", "<i4"), ("log_probability", "<f4"), ("value", "<f4"), ("reward", "<f4"), ("end", "<i4"),
                  ("end_value", "<f4"), ("section", "<i4"), ("episode", "<i4"), ("inputs", "<f4", (INPUTS,))])


def search(x, frames=30, lasers=1, only=-1, threads=20):
    """The search on every row of x: held (n, 18), life (n, 18), room (n, 3, 18), room_all (n, 3)."""
    dll = ctypes.CDLL(str(REPO / "native" / "build-reach" / "reach.dll"))
    dll.reach_new.restype = ctypes.c_void_p
    dll.reach_free.argtypes = [ctypes.c_void_p]
    pointer = ctypes.POINTER(ctypes.c_float)
    dll.reach_run.argtypes = [ctypes.c_void_p, pointer, ctypes.c_int, ctypes.c_int, ctypes.c_int] + [pointer] * 4
    x = np.ascontiguousarray(x, "<f4")
    n = len(x)
    held, life = np.zeros((n, 18), "<f4"), np.zeros((n, 18), "<f4")
    room, room_all = np.zeros((n, 3, 18), "<f4"), np.zeros((n, 3), "<f4")
    at = lambda a, i: a[i].ctypes.data_as(pointer)  # noqa: E731

    def part(rows):
        work = dll.reach_new()
        for i in rows:
            dll.reach_run(work, at(x, i), frames, lasers, only, at(held, i), at(life, i), at(room, i), at(room_all, i))
        dll.reach_free(work)

    with ThreadPoolExecutor(threads) as pool:
        list(pool.map(part, np.array_split(np.arange(n), max(1, min(n, threads * 8)))))
    return held, life, room, room_all


def plays(name):
    """Each copy's recorded decisions, as a memory map."""
    return [np.memmap(p, DTYPE, mode="r") for p in sorted((REPO / "runs" / name).glob("steps-*.bin"))]


def agree(args):
    """How often the scene rebuilt from the inputs gives the game's own look-ahead for held moves."""
    rng = np.random.default_rng(0)
    by_section = {}
    for r in plays(args.play):
        section = np.array(r["section"]) + 1
        for s in S.SECTIONS:
            rows = np.nonzero(section == s)[0]
            if len(rows):
                by_section.setdefault(s, []).append(np.array(r["inputs"][np.sort(rng.choice(rows, min(400, len(rows)), False))]))
    print("section | decisions | some move blocked | same frame | clear when the game says blocked | blocked when it says clear")
    for s, parts in sorted(by_section.items()):
        x = np.concatenate(parts)
        x = x[x[:, 3] <= 0]
        game = np.rint(x[:, LOOK:LOOK + 18] * 30)
        game_clear = x[:, LOOK:LOOK + 18] >= 1
        held = search(x)[0]
        busy = ~game_clear.all(1)
        g, c, h = game[busy], game_clear[busy], held[busy]
        same = np.where(c, h > 30, np.abs(h - g) <= 1)
        print(f"{S.name(s):28} {len(x):5} {busy.mean():6.0%} {same.mean():7.1%} "
              f"{(h[~c] > 30).mean():7.1%} {(h[c] <= 30).mean():7.1%}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("what", choices=["agree"])
    parser.add_argument("--play", required=True)
    args = parser.parse_args()
    {"agree": agree}[args.what](args)


if __name__ == "__main__":
    main()
