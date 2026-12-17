"""Runs the setup pass and then the episode loop for one section, and checks the episodes it played.

    python tools/pc/check_train.py --pid PID --log LOG --section N [--seconds 180]

The AI decides with random weights. Checks, from <log>.episodes: every episode starts at its
snapshot's frame, seeds and warm-ups vary as they should, ends are the right kinds for the section,
death penalties come only with deaths; and reports restore times, speed and memory over the run.
"""

import argparse
import csv
import ctypes
import json
import math
import statistics
import sys
import time
from collections import Counter
from ctypes import wintypes
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from th14_control import Hook, MODE_AI, SPEEDS, start_game  # noqa: E402

END_KINDS = {1: "death", 2: "cut-off", 3: "boss done"}
ALLOWED = {1: {1, 2}, 2: {1, 2}, 3: {1, 2}, 4: {1, 3}}


class Counters(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD), ("peak_ws", ctypes.c_size_t),
                ("ws", ctypes.c_size_t), ("a", ctypes.c_size_t), ("b", ctypes.c_size_t), ("c", ctypes.c_size_t),
                ("d", ctypes.c_size_t), ("pagefile", ctypes.c_size_t), ("peak_pagefile", ctypes.c_size_t)]


def private_mb(pid):
    handle = ctypes.windll.kernel32.OpenProcess(0x1000 | 0x0010, False, pid)
    c = Counters()
    c.cb = ctypes.sizeof(c)
    ctypes.windll.psapi.GetProcessMemoryInfo(handle, ctypes.byref(c), c.cb)
    ctypes.windll.kernel32.CloseHandle(handle)
    return round(c.pagefile / 2**20, 1)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--log", required=True)
    parser.add_argument("--section", type=int, required=True, choices=(1, 2, 3, 4))
    parser.add_argument("--seconds", type=float, default=180)
    args = parser.parse_args()
    hook = Hook(args.pid)
    start_game(hook)
    hook.set("ai_playthrough", 1)
    hook.set("ai_setup", args.section)
    hook.set("ai_hidden", 128)
    hook.set("mode", MODE_AI)
    hook.set("speed", SPEEDS["no-draw"])
    while not hook.get("setup_done"):
        time.sleep(0.05)
    frames = [hook.get(f"setup_frame_{i}") for i in range(16)]
    hook.set("ai_train", 1)
    memory = [private_mb(args.pid)]
    started, start_frames = time.monotonic(), hook.get("train_frames")
    while time.monotonic() - started < args.seconds:
        time.sleep(10)
        memory.append(private_mb(args.pid))
    elapsed = time.monotonic() - started
    played = hook.get("train_frames") - start_frames
    hook.set("speed", SPEEDS["normal"])
    hook.set("ai_train", 0)
    time.sleep(1)

    # The hook writes in buffered chunks, so the last row can be cut short: keep complete rows only.
    rows = [r for r in csv.DictReader(open(args.log + ".episodes", newline="")) if None not in r.values()]
    problems = Counter()
    for r in rows:
        slot, end = int(r["slot"]), int(r["end"])
        # The episode starts on the frame after the restore, once any warm-up is over.
        if int(r["start_frame"]) - frames[slot] - int(r["warmup"]) not in (0, 1):
            problems["start frame"] += 1
        if slot // 4 != args.section - 1:
            problems["slot outside section"] += 1
        if end not in ALLOWED[args.section]:
            problems[f"unexpected end {end}"] += 1
        if (float(r["death"]) != 0) != (end == 1):
            problems["death penalty without death"] += 1
        if not 0 <= int(r["warmup"]) <= (60 if args.section == 1 else 0):
            problems["warm-up out of range"] += 1
        if not math.isfinite(float(r["return"])):
            problems["return not finite"] += 1
    restores = [int(r["restore_us"]) for r in rows]
    report = {
        "section": args.section, "episodes": len(rows), "problems": dict(problems),
        "ends": dict(Counter(END_KINDS[int(r["end"])] for r in rows)),
        "frames_per_episode_median": statistics.median(int(r["frames"]) for r in rows),
        "return_median": round(statistics.median(float(r["return"]) for r in rows), 2),
        "slots_used": dict(Counter(int(r["slot"]) for r in rows)),
        "distinct_seeds": len({r["seed"] for r in rows}),
        "restore_us_median": statistics.median(restores), "restore_us_max": max(restores),
        "full_restores": sum(int(r["restore_full"]) for r in rows),
        "missed_deaths": sum(int(r["missed"]) for r in rows),
        "warmups_redone": hook.get("train_redone"),
        "lives_start": dict(Counter(r["lives_start"] for r in rows)),
        "state_start": dict(Counter(r["state_start"] for r in rows)),
        "episode_frames_per_s": round(played / elapsed),
        "private_mb": memory,
    }
    print(json.dumps(report), flush=True)


if __name__ == "__main__":
    main()
