"""Checks what the network sees against the game's memory, over whole games.

    .venv\\Scripts\\python tools/train/check_game_inputs.py --name inputs-1 --run whole-run1 --build build-v12

Plays whole games with a trained network. Every --every frames it holds the game on a decision and reads
the memory itself (separately from native/observe.c), rebuilds each group of inputs, and compares. It
then holds the next frame too, to compare the speeds given with how far things really moved. Writes
report.txt and data.json to runs/NAME/. The look-ahead itself is checked by the audit (audit.py).
"""

import argparse
import collections
import json
import math
import struct
import sys
import threading
import time
from pathlib import Path

import numpy as np
import torch

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent / "pc")]
import evaluate as E  # noqa: E402
import run_random  # noqa: E402
import sections as S  # noqa: E402
from evaluate import REPO, Run, alive, evaluation_weights, launch, obs_flags, stop  # noqa: E402
from read_state import Game  # noqa: E402
from net import PolicyValue  # noqa: E402
from th14_control import Hook  # noqa: E402

HEADER = struct.Struct("<IIiIII3f10i")
CURVED = 0x4BE2FC
KIND = ("opening", "midboss", "second stretch", "boss")


def f32(d, o):
    return struct.unpack_from("<f", d, o)[0]


def i32(d, o):
    return struct.unpack_from("<i", d, o)[0]


def u32(d, o):
    return struct.unpack_from("<I", d, o)[0]


def linked(game, node, next_at=4, limit=5000):
    while node and limit:
        yield node
        node = game.pointer(node + next_at)
        limit -= 1


def snapshot(game):
    """Everything on the field, from the held game's memory."""
    p = game.read(game.pointer(0x4DB67C), 0x700)
    base = game.pointer(0x4DB67C)
    s = {"frame": game.value(game.pointer(0x4DB558) + 0x14, "<i"), "stage": game.value(0x4F58A4, "<i"),
         "x": f32(p, 0x5E0), "y": f32(p, 0x5E4), "state": i32(p, 0x684), "power": game.value(0x4F5858, "<i"),
         "invincible": game.value(base + 0x182C4, "<i")}
    shot = game.value(u32(p, 0x688) + 4, "<f")
    grown = game.value(base + 0x182D4, "<I") & 0x10
    s["usual_radius"] = shot
    s["radius"] = shot * (game.value(base + 0x18308, "<f") * 3.6 if grown else 1.0)
    s["bullets"] = {}
    for node in linked(game, game.pointer(game.pointer(0x4DB530) + 0x80)):
        b = game.pointer(node)
        d = game.read(b + 0xB00, 0x120) if b else None
        if not d:
            continue
        state, flags = struct.unpack_from("<h", d, 0x10E)[0], game.value(b + 0x20, "<I")
        if state in (1, 2) and flags & 2:
            w, h = f32(d, 0xE0), f32(d, 0xE4)
            r = w if flags & 0x10 else max(w, h) / 2
            if flags & 0x40:
                r *= game.value(b + 0x13BC, "<f")
            s["bullets"][b] = (f32(d, 0xC0), f32(d, 0xC4), r, state, game.value(b + 0x13C4, "<i"), f32(d, 0xCC),
                               f32(d, 0xD0))
    s["enemies"], s["boss"] = {}, None
    manager = game.pointer(0x4DB544)
    boss = game.pointer(manager + 0x5C)
    for node in linked(game, game.pointer(manager + 0xD0)):
        e = game.pointer(node)
        a, c = (game.read(e + 0x1230, 0xE0), game.read(e + 0x5160, 0x180)) if e else (None, None)
        if not a or not c:
            continue
        flags = u32(c, 0xE4)
        x, y = f32(a, 4), f32(a, 8)
        row = {"x": x, "y": y, "hp": i32(c, 4), "max": i32(c, 8), "flags": flags,
               "solid": not flags & 0x4000022 and i32(c, 0x94) < 1, "radius": f32(a, 0xD8) / 2}
        if e == boss:
            ends = [(i32(c, 0xFC + 16 * k), i32(c, 0x100 + 16 * k)) for k in range(8)]
            row.update(timer=game.value(e + 0x14B0, "<i"), spell=i32(c, 0x1C) & 1, invulnerable=i32(c, 0x80) > 0,
                       end=next((v for v in ends if v[0] >= 0), None), ptr=e)
            s["boss"] = row
        elif not flags & 0x20 and not (x == 0 and y == 0):
            s["enemies"][e] = row
    s["lasers"] = {}
    for l in linked(game, game.pointer(game.pointer(0x4DB664) + 0x18), 8):
        d = game.read(l, 0x80)
        if not d:
            continue
        row = {"type": u32(d, 0), "speed": f32(d, 0x78), "x": f32(d, 0x54), "y": f32(d, 0x58), "angle": f32(d, 0x6C), "length": f32(d, 0x70),
               "width": f32(d, 0x74)}
        if row["type"] == CURVED:
            n = game.value(l + 0x5E0, "<i")
            nodes = game.read(game.pointer(l + 0x14AC), 0x20 * n) if 0 < n < 2000 else None
            row["nodes"] = [struct.unpack_from("<2f", nodes, 0x20 * i) for i in range(n)] if nodes else []
        s["lasers"][l] = row
    s["items"] = []
    block = game.read(game.pointer(0x4DB660) + 0x14, 4696 * 0xC18)
    if block:
        states = np.frombuffer(block, "<i4").reshape(4696, -1)[:, 0xBF0 // 4]
        pos = np.frombuffer(block, "<f4").reshape(4696, -1)[:, [0xBAC // 4, 0xBB0 // 4]]
        s["items"] = [tuple(map(float, q)) for q in pos[states != 0]]
    return s


class Tally:
    """Counts of checks and failures by name, with the first examples of each failure."""

    def __init__(self):
        self.n, self.bad, self.worst, self.examples = (collections.Counter(), collections.Counter(),
                                                       collections.defaultdict(float), collections.defaultdict(list))
        self.lock = threading.Lock()

    def check(self, name, ok, err=0.0, where=None):
        with self.lock:
            self.n[name] += 1
            if not ok:
                self.bad[name] += 1
                self.worst[name] = max(self.worst[name], abs(err))
                if len(self.examples[name]) < 6:
                    self.examples[name].append(where)

    def near(self, name, got, want, where, tol=0.02):
        err = got - want
        self.check(name, abs(err) <= tol, err, (*where, round(got, 3), round(want, 3)))

    def count(self, name, value=1):
        with self.lock:
            self.n["count: " + name] += value


def on_segment(px, py, row):
    """Distance from a point to a laser's straight line."""
    dx, dy = math.cos(row["angle"]) * row["length"], math.sin(row["angle"]) * row["length"]
    n = dx * dx + dy * dy
    t = min(1, max(0, ((px - row["x"]) * dx + (py - row["y"]) * dy) / n)) if n > 1e-6 else 0
    return math.hypot(row["x"] + dx * t - px, row["y"] + dy * t - py)


def nearest(q, px, py):
    """The nearest point of a laser's real shape: distance, x, y, direction, length ahead and behind, speed."""
    if q["type"] == CURVED:
        pts, best, before = q["nodes"], None, 0.0
        for (ax, ay), (bx, by) in zip(pts, pts[1:]):
            n = math.hypot(ax - bx, ay - by)
            if n < 1e-3 or n > 1000:
                continue
            ux, uy = (ax - bx) / n, (ay - by) / n
            back = min(n, max(0.0, (ax - px) * ux + (ay - py) * uy))
            x, y = ax - ux * back, ay - uy * back
            d = math.hypot(x - px, y - py)
            if best is None or d < best[0]:
                best = [d, x, y, ux, uy, before + back, 0.0, n]
            before += n
        if best:
            best[6] = before - best[5]
        return best
    ux, uy = math.cos(q["angle"]), math.sin(q["angle"])
    t = min(max(q["length"], 0.0), max(0.0, (px - q["x"]) * ux + (py - q["y"]) * uy))
    x, y = q["x"] + ux * t, q["y"] + uy * t
    return [math.hypot(x - px, y - py), x, y, ux, uy, q["length"] - t, t, q["speed"]]


def compare_extra(v, at, s, T, state, follow, where):
    """The inputs added on 2026-12-21: 24 lasers by real shape, then when each enemy given can hurt."""
    px, py = s["x"], s["y"]
    want = [(near[0] - q["width"] / 2, near, q) for q in s["lasers"].values() for near in [nearest(q, px, py)] if near]
    want.sort(key=lambda w: w[0])
    rows = [v[at + 10 * i:at + 10 * i + 10] for i in range(24) if v[at + 10 * i + 9]]
    T.check("new lasers: as many as there are, up to 24", len(rows) == min(24, len(want)), 0, (*where, len(rows), len(want)))
    if want:
        T.count("decisions with lasers left out of the 24", len(want) > 24)
        if len(want) > 24:
            T.check("new lasers: none left out within 100 px", want[24][0] > 100, want[24][0], (*where, round(want[24][0])))
    for r, (key, n, q) in zip(rows, want):
        T.near("new lasers: distance, in order", math.hypot(r[0], r[1]) * 200 - r[6] * 16, key, where, 0.05)
        # The point itself, among lasers at the same distance.
        same = [w for w in want if abs(w[0] - key) < 0.05]
        err = min(math.hypot(w[1][1] - px - r[0] * 200, w[1][2] - py - r[1] * 200) + abs(w[1][3] - r[2]) * 10 +
                  abs(w[1][4] - r[3]) * 10 + abs(min(800, max(0, w[1][5])) - r[4] * 400) * 0.1 +
                  abs(min(800, max(0, w[1][6])) - r[5] * 400) * 0.1 + abs(w[1][7] - r[8] * 8) + abs(w[2]["width"] - r[6] * 32)
                  for w in same)
        T.check("new lasers: place, direction, lengths, width, speed (" +
                ("curved" if q["type"] == CURVED else "straight") + ")", err < 0.2, err, (*where, round(err, 2)))
    follow["contact"] = [(k, float(v[at + 240 + i])) for i, (k, q, *_) in enumerate(follow["enemies"][:16]) if "ptr" not in q]


def compare(h, v, s, T, state):
    """One held decision: the inputs v (header h) against the memory s. Returns what to check a frame on."""
    P, SEC, B, SUM, LA, LAS, EN, BOSS, IT, _ = h[9:19]
    count = h[4]
    where = (s["stage"], s["frame"])
    px, py = s["x"], s["y"]
    T.near("player: position", v[P] * 192, px, where)
    T.near("player: position", v[P + 1] * 224 + 224, py, where)
    T.near("player: invincible time", v[P + 3], min(1, max(0, s["invincible"] / 120)), where)
    T.near("player: power", v[P + 4], min(1, max(0, (s["power"] - 100) / 300)), where)
    T.check("player: in normal play", (v[P + 5] == 1) == (s["state"] == 1), 0, where)
    sec = v[SEC:SEC + 21]
    stage, kind = [i + 1 for i in range(6) if sec[i]], [i for i in range(4) if sec[6 + i]]
    phase = [i for i in range(10) if sec[10 + i]]
    T.check("section: stage", stage == [s["stage"]], 0, (*where, stage))
    T.check("section: one kind", len(kind) == 1, 0, (*where, kind))
    kind = kind[0] if kind else -1
    T.check("section: phase given only in boss fights", len(phase) == (kind in (1, 3)), 0, (*where, kind, phase))
    T.check("section: midboss or boss section has a boss", (kind in (1, 3)) == bool(s["boss"]), 0,
            (*where, kind, bool(s["boss"])))
    key = (s["stage"], kind)
    if state.get("key") == key and state["frame"] < s["frame"]:
        T.near("section: time in it", (sec[20] - state["time"]) * 3000, s["frame"] - state["frame"], where, 1.0) \
            if sec[20] < 3 else None
        if phase and state["phase"]:
            T.check("section: phase never goes back", phase[0] >= state["phase"][0], 0, (*where, phase, state["phase"]))
    state.update(key=key, frame=s["frame"], time=sec[20], phase=phase)
    if s["boss"] and phase:
        end = s["boss"]["end"]
        state["phases"][(s["stage"], KIND[kind], phase[0], end and end[0], s["boss"]["spell"])] += 1

    # Bullets: every row is a real bullet with its place and size; the ones left out.
    follow = {"bullets": [], "enemies": []}
    rows = [v[B + 6 * i:B + 6 * i + 6] for i in range(count) if v[B + 6 * i + 5]]
    T.check("bullets: as many as there are, up to 64", len(rows) == min(count, len(s["bullets"])), 0,
            (*where, len(rows), len(s["bullets"])))
    left = dict(s["bullets"])
    for r in rows:
        x, y = px + r[0] * 200, py + r[1] * 200
        k = min(left, key=lambda k: (left[k][0] - x) ** 2 + (left[k][1] - y) ** 2, default=None)
        if k is None:
            T.check("bullets: position", False, 0, where)
            continue
        q = left.pop(k)
        err = math.hypot(q[0] - x, q[1] - y)
        T.check("bullets: position", err < 0.02, err, (*where, round(err, 3)))
        T.near("bullets: size", r[4] * 16, q[2], where)
        follow["bullets"].append((k, q, r[2] * 8, r[3] * 8))
    T.count("decisions")
    if left:
        T.count("decisions with bullets left out")
        near = min(math.hypot(q[0] - px, q[1] - py) for q in left.values())
        T.check("bullets: none left out within 100 px", near > 100, near, (*where, round(near)))
        # Of those, any that would pass close by in the next half second, flying straight.
        close = min(math.hypot(q[0] + q[5] * t - px, q[1] + q[6] * t - py) for q in left.values() for t in range(0, 31, 2))
        T.check("bullets: none left out that passes within 30 px in 30 frames", close > 30, close, (*where, round(close)))
    sums = [0] * 24
    for q in s["bullets"].values():
        dx, dy = q[0] - px, q[1] - py
        d = math.hypot(dx, dy)
        sums[(int(math.floor((math.atan2(dy, dx) + math.pi) * 8 / (2 * math.pi) + 0.5)) & 7) * 3 +
             (0 if d < 48 else 1 if d < 128 else 2)] += 1
    off = sum(abs(v[SUM + i] - n / (n + 4)) > 1e-3 for i, n in enumerate(sums))
    T.check("bullets: counts by direction and distance", off <= 2, off, (*where, off))  # 2: one on a boundary

    # Lasers.
    rows = [v[LAS + 7 * i:LAS + 7 * i + 7] for i in range(8) if v[LAS + 7 * i + 6]]
    n = len(s["lasers"])
    T.check("lasers: as many as there are, up to 8", len(rows) == min(8, n), 0, (*where, len(rows), n))
    if n:
        T.count("decisions with lasers")
        state["lasers_max"] = max(state["lasers_max"], n)

        def gap(q):  # to the laser's real shape
            if q.get("nodes"):
                return min(math.hypot(a - px, b - py) for a, b in q["nodes"])
            return on_segment(px, py, q)
        left = dict(s["lasers"])
        for r in rows:
            x, y = px + r[0] * 200, py + r[1] * 200
            k = min(left, key=lambda k: abs(left[k]["x"] - x) + abs(left[k]["y"] - y) +
                    abs(math.cos(left[k]["angle"]) - r[2]) + abs(left[k]["length"] / 400 - r[4]), default=None)
            q = left.pop(k)
            curved = "curved lasers" if q["type"] == CURVED else "lasers"
            T.near(f"{curved}: start", x, q["x"], where)
            T.near(f"{curved}: start", y, q["y"], where)
            if q["length"] > 0.01:
                T.near(f"{curved}: angle", r[2], math.cos(q["angle"]), where)
                T.near(f"{curved}: angle", r[3], math.sin(q["angle"]), where)
            T.near(f"{curved}: length", r[4] * 400, q["length"], where, 0.05)
            T.near(f"{curved}: width", r[5] * 16 * 2, q["width"], where)
            if q.get("nodes"):
                # How far the real laser gets from the straight line the network is given.
                away = max(on_segment(a, b, q) for a, b in q["nodes"])
                T.check("curved lasers: real shape within 10 px of the line given", away <= 10, away,
                        (*where, round(away)))
                T.near("curved lasers: distance to the player", on_segment(px, py, q), gap(q), where, 10)
        if left:
            T.count("decisions with lasers left out")
            near = min(gap(q) for q in left.values())
            T.check("lasers: none left out within 100 px", near > 100, near, (*where, round(near), n))

    # Enemies.
    rows = [v[EN + 6 * i:EN + 6 * i + 6] for i in range(16) if v[EN + 6 * i + 3]]
    n = len(s["enemies"])
    T.check("enemies: as many as there are, up to 16", len(rows) == min(16, n), 0, (*where, len(rows), n))
    state["enemies_max"] = max(state["enemies_max"], n)
    left = dict(s["enemies"])
    for r in rows:
        x, y = px + r[0] * 200, py + r[1] * 200
        k = min(left, key=lambda k: abs(left[k]["x"] - x) + abs(left[k]["y"] - y) +
                abs(left[k]["hp"] / max(left[k]["max"], 1) - r[2]), default=None)
        q = left.pop(k)
        T.near("enemies: position", x, q["x"], where)
        T.near("enemies: position", y, q["y"], where)
        T.near("enemies: health", r[2], min(1, max(0, q["hp"] / q["max"])) if q["max"] > 0 else 0, where)
        T.count("enemies given")
        T.count("enemies given that can't be touched (the inputs don't say)", not q["solid"])
        follow["enemies"].append((k, q, r[4] * 8, r[5] * 8))
    if left:
        T.count("decisions with enemies left out")
        near = min(math.hypot(q["x"] - px, q["y"] - py) for q in left.values())
        T.check("enemies: none left out within 100 px", near > 100, near, (*where, round(near), n))
        solid = min((math.hypot(q["x"] - px, q["y"] - py) for q in left.values() if q["solid"]), default=999)
        T.check("enemies: no solid one left out within 100 px", solid > 100, solid, (*where, round(solid), n))

    # The boss.
    b, r = s["boss"], v[BOSS:BOSS + 10]
    T.check("boss: given when there is one", (r[0] == 1) == bool(b), 0, where)
    if b and r[0]:
        T.near("boss: position", px + r[1] * 200, b["x"], where)
        T.near("boss: position", py + r[2] * 200, b["y"], where)
        T.check("boss: spell card", (r[5] == 1) == bool(b["spell"]), 0, where)
        T.check("boss: invulnerable", (r[6] == 1) == b["invulnerable"], 0, where)
        T.check("boss: phase active", (r[7] == 1) == bool(b["end"]), 0, where)
        if b["end"]:
            hp, limit = b["end"]
            T.near("boss: time left", r[4], min(1, max(0, (limit - b["timer"]) / limit)) if limit > 0 else 0, where)
            # The HP the phase started at isn't in memory; what the input implies must not change in a phase.
            if 0.02 < r[3] < 1:
                start = (b["hp"] - hp) / r[3] + hp
                same = state.get("start")
                if same and same[0] == (b["ptr"], hp):
                    T.check("boss: health left, same scale all phase", abs(start - same[1]) < 0.01 * same[1] + 2,
                            start - same[1], (*where, round(start), round(same[1])))
                state["start"] = ((b["ptr"], hp), start)
        follow["enemies"].append((b["ptr"], b, r[8] * 8, r[9] * 8))

    # Items (the hook reads them again every 8 decisions).
    rows = [v[IT + 3 * i:IT + 3 * i + 3] for i in range(8) if v[IT + 3 * i + 2]]
    if s["items"] and rows:
        T.count("decisions with items")
        for r in rows:
            x, y = px + r[0] * 200, py + r[1] * 200
            err = min(math.hypot(a - x, b - y) for a, b in s["items"])
            T.check("items: within 10 px of a real one", err <= 10, err, (*where, round(err)))
    T.check("all: every value a sane number", bool(np.isfinite(v).all() and np.abs(v).max() <= 12), float(np.abs(v).max()),
            (*where, int(np.abs(v).argmax()), round(float(np.abs(v).max()), 1)))
    danger = v[LA + (IT + 24 - LA):][:54]
    want = [1.0 if round(v[LA + a] * 30) <= f and v[LA + a] < 1 else 0.0 for a in range(18) for f in (2, 4, 8)]
    T.check("danger flags match the look-ahead", list(danger) == want, 0, where)
    if h[3] >= 949:
        compare_extra(v, IT + 24 + 54, s, T, state, follow, where)
    if h[3] >= 950:
        grown = s["radius"] - s["usual_radius"]
        name = "hitbox size" + (" (grown)" if grown else "")
        T.near(name, v[949] * 20, grown, where, 0.01)
        if grown:
            state["radius_max"] = max(state.get("radius_max", 0), s["radius"])
    return follow


def moved(follow, s0, s1, T):
    """The speeds given against where things are a frame later."""
    where = (s0["stage"], s0["frame"])
    for k, q, vx, vy in follow["bullets"]:
        n = s1["bullets"].get(k)
        if n and n[4] == q[4] + 1:
            dx, dy = n[0] - q[0], n[1] - q[1]
            if abs(dx) <= 32 and abs(dy) <= 32:
                err = math.hypot(dx - vx, dy - vy)
                T.check("bullets: speed", err < 0.02, err, (*where, round(err, 3), n[3]))
    for k, value in follow.get("contact", []):
        if k in s1["enemies"]:
            T.check("new enemies: whether it can hurt next frame", (value == 1) == s1["enemies"][k]["solid"], 0,
                    (*where, round(value, 2), s1["enemies"][k]["solid"]))
            T.count("enemies about to become touchable, given ahead", 0 < value < 1)
    for k, q, vx, vy in follow["enemies"]:
        n = s1["boss"] if s1["boss"] and s1["boss"]["ptr"] == k else s1["enemies"].get(k)
        if n:
            err = math.hypot(n["x"] - q["x"] - vx, n["y"] - q["y"] - vy)
            who = "boss" if "ptr" in q else "enemies"
            for tol in (0.05, 0.5):
                T.check(f"{who}: speed within {tol} px a frame", err < tol, err,
                        (*where, round(err, 2), round(float(vx), 2), round(float(vy), 2), round(n["x"] - q["x"], 2),
                         round(n["y"] - q["y"], 2)))


def watch(c, every, games, T, state, errors):
    """Holds the copy at frames through whole games, and compares."""
    try:
        folder = REPO / "runs" / c["job"]
        while "pid" not in c:
            time.sleep(0.2)
        hook = Hook(c["pid"])
        game = Game(c["pid"])
        while not hook.get("setup_done") or hook.get("weights_update") != 1:
            time.sleep(0.2)
        time.sleep(1)
        done, last_stage, last_frame, target = 0, 0, 0, 40

        def hold(at):
            """Waits for the game to stop at frame `at` or later (a new stage counts from 0 again)."""
            hook.set("ai_dump_frame", at)
            deadline = time.monotonic() + 60
            while hook.get("ai_dump_done") != at:
                if not alive(c["pid"]):
                    raise RuntimeError("the copy exited")
                now = game.value(game.pointer(0x4DB558) + 0x14, "<i")
                if time.monotonic() > deadline or (now is not None and now < last_frame - 5):
                    return False  # a new stage, or a new game
                time.sleep(0.0005)
            return True

        while done < games:
            if not hold(target):
                last_frame, target = 0, 40 + target % 7
                continue
            s0 = snapshot(game)
            last_frame = s0["frame"]
            path = folder / f"hook.log.inputs-{s0['frame']}"
            data = path.read_bytes()
            path.unlink()
            h = HEADER.unpack_from(data)
            if h[2] == s0["frame"]:  # a decision was made on this very frame
                v = np.frombuffer(data, "<f4", h[3], HEADER.size)
                follow = compare(h, v, s0, T, state)
                if hold(s0["frame"] + 1):
                    s1 = snapshot(game)
                    (folder / f"hook.log.inputs-{s1['frame']}").unlink(missing_ok=True)
                    if s1["frame"] == s0["frame"] + 1 and s1["stage"] == s0["stage"]:
                        moved(follow, s0, s1, T)
                target = s0["frame"] + every
            else:
                target = s0["frame"] + 1
            if s0["stage"] < last_stage:
                done += 1
            last_stage = s0["stage"]
        hook.set("ai_dump_frame", 0)
    except Exception as e:  # noqa: BLE001
        if not c.get("closing"):
            errors.append(repr(e))


def report(T, states, errors):
    out = [f"decisions compared: {T.n['count: decisions']}", f"errors: {errors}", "", "Wrong:"]
    names = sorted(k for k in T.n if not k.startswith("count: "))
    out += [f"  {k}: {T.bad[k]} of {T.n[k]} ({100 * T.bad[k] / T.n[k]:.2f}%), worst {T.worst[k]:.4g}; "
            f"(stage, frame, ...) {T.examples[k]}" for k in names if T.bad[k]]
    out += ["", "Right every time:"] + [f"  {k}: {T.n[k]}" for k in names if not T.bad[k]]
    out += ["", "Counts:"] + [f"  {k[7:]}: {v}" for k, v in sorted(T.n.items()) if k.startswith("count: ")]
    out += [f"  most lasers at once {max(s['lasers_max'] for s in states)}, "
            f"most enemies {max(s['enemies_max'] for s in states)}",
            f"  largest hitbox radius seen {max(s.get('radius_max', 0) for s in states):.2f} px (0: never grown)", "",
            "Boss phases: (stage, fight, phase given, HP it ends at, spell card): times seen"]
    phases = sum((s["phases"] for s in states), collections.Counter())
    out += [f"  {k}: {n}" for k, n in sorted(phases.items(), key=str)]
    return "\n".join(out) + "\n"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--name", required=True)
    parser.add_argument("--run", required=True)
    parser.add_argument("--checkpoint", default="latest")
    parser.add_argument("--build", required=True)
    parser.add_argument("--copies", type=int, default=2)
    parser.add_argument("--games", type=int, default=1, help="whole games per copy")
    parser.add_argument("--every", type=int, default=61, help="frames between checks")
    args = parser.parse_args()
    run_random.BUILD = REPO / "native" / args.build
    run = Run(args.name)
    saved = torch.load(REPO / "runs" / args.run / "checkpoints" / f"{args.checkpoint}.pt", map_location="cpu")
    model = PolicyValue(saved["model"]["actor.0.weight"].shape[1], saved["settings"]["hidden"])
    model.load_state_dict(saved["model"])
    weights, tag = evaluation_weights(model)
    weights.publish(model, 1)
    play = argparse.Namespace(whole_game=True, no_fixed_starts=False, no_death_log=True, policies="greedy",
                              ai_flags=obs_flags(saved["model"]["actor.0.weight"].shape[1]),
                              hidden=saved["settings"]["hidden"], full_runs=args.games + 1, episodes=0,
                              policy_minutes=30)
    T, states, copies, errors, threads = Tally(), [], [], [], []
    try:
        run.set(phase="running", error=None)
        for n in range(args.copies):
            c = {"job": f"{args.name}-{time.strftime('%m%d-%H%M%S')}-c{n + 1}", "seed": 2001 + n, "section": 1,
                 "full": True}
            c["pid"] = launch(c["job"])
            copies.append(c)
            state = {"phases": collections.Counter(), "lasers_max": 0, "enemies_max": 0}
            states.append(state)
            threading.Thread(target=E.play_copy, args=(c, play, tag, [], []), daemon=True).start()
            threads.append(threading.Thread(target=watch, args=(c, args.every, args.games, T, state, errors)))
            threads[-1].start()
        while any(t.is_alive() for t in threads):
            time.sleep(5)
            run.set(decisions=T.n["count: decisions"], at=[s.get("key") for s in states], errors=errors)
            (run.dir / "report.txt").write_text(report(T, states, errors))
        run.set(phase="done" if not errors else "done with errors", errors=errors)
    except Exception as e:  # noqa: BLE001
        run.set(phase="failed", error=repr(e))
        raise
    finally:
        for c in copies:
            c["closing"] = True
            stop(c["job"], c["pid"])
        run.set(th14_left=sum(alive(c["pid"]) for c in copies))


if __name__ == "__main__":
    main()
