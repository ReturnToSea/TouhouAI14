"""Runs 12 game copies with the random policy and synchronous rollouts, as training will, without learning.

    .venv\\Scripts\\python tools/train/run_random.py --name NAME [--copies 12] [--minutes 20]

Start it as a desktop.ps1 job so it outlives the terminal. It launches the copies (3 per section
for 12), runs each one's setup pass, publishes weights, and then, each round, waits for every
copy's step buffer to fill, checks every step, and publishes the next weights update (slightly
changed random weights, standing in for learning). Writes to runs/NAME/:

- status.json: the current phase and round, rewritten as it goes;
- rounds.jsonl: one line per round, with timings and anything wrong;
- copies.json: each copy's job, process id and section.

Stops every copy it started when it ends, and if a copy dies or stalls, records which and stops.
"""

import argparse
import ctypes
import copy
import json
import os
import re
import subprocess
import sys
import threading
import time
from pathlib import Path

import numpy as np
import torch

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "pc"))
from net import PolicyValue  # noqa: E402
from rollout import END_NONE, Steps, Weights, weights_tag  # noqa: E402
from th14_control import Hook, MODE_AI, SPEEDS, start_game  # noqa: E402

DESKTOP = REPO / "tools" / "pc" / "desktop.ps1"
GAME = Path.home() / "Desktop" / "Touhou Ai" / "Touhou 14 - Double-Dealing Character" / "th14.exe"


# The network width copies start with: train.py sets it from its settings, so copies never start
# a network the published weights don't fit.
HIDDEN = 128

def desktop(*args):
    return subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(DESKTOP), *args],
                          capture_output=True, text=True).stdout


# Which build to launch: native/build, or native/$TH14_BUILD (a build made while copies run).
BUILD = REPO / "native" / os.environ.get("TH14_BUILD", "build")


# Launcher options for sound: off everywhere, except view.py --sound.
SOUND = "mute nosound"


def launch(job):
    if (REPO / "runs" / job).exists():
        # desktop.ps1 refuses an existing job, and the old stdout.log would give a stale pid.
        raise RuntimeError(f"job folder already exists: {job}")
    desktop("-Action", "start", "-Job", job, "-Exe", str(BUILD / "launch.exe"), "-Cwd", str(REPO),
            "-ArgLine", f'"{GAME}" "{BUILD / "th14hook.dll"}" "{REPO / "runs" / job / "hook.log"}" '
            f"{SOUND}")
    log = REPO / "runs" / job / "stdout.log"
    for _ in range(100):
        time.sleep(0.2)
        if log.exists():
            match = re.search(r"pid (\d+)", log.read_text(errors="replace"))
            if match:
                pid = int(match.group(1))
                # Held until stop(): while a handle is open Windows can't give the id to another
                # process, so alive() and stop() always mean this game. (launch.exe holds the game
                # until it exits, so the id is still this game's when it's opened here.)
                handle = _kernel32.OpenProcess(0x00100000 | 0x0001 | 0x1000, False, pid)
                if handle:
                    _handles[pid] = handle
                    _stopped.discard(pid)
                return pid
    raise RuntimeError(f"no game pid for {job}")


_kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
_kernel32.OpenProcess.restype = ctypes.c_void_p
_kernel32.OpenProcess.argtypes = (ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32)
_kernel32.WaitForSingleObject.argtypes = (ctypes.c_void_p, ctypes.c_uint32)
_kernel32.TerminateProcess.argtypes = (ctypes.c_void_p, ctypes.c_uint32)
_kernel32.CloseHandle.argtypes = (ctypes.c_void_p,)
_handles = {}  # pid -> process handle, for games launched here and not yet stopped
_stopped = set()  # pids of games launched and stopped here: by now the id may be another process's


def alive(pid):
    if pid in _handles:
        return _kernel32.WaitForSingleObject(_handles[pid], 0) == 0x102  # WAIT_TIMEOUT: still running
    if pid in _stopped:
        return False
    out = subprocess.run(["tasklist", "/FI", f"PID eq {pid}", "/NH"], capture_output=True, text=True).stdout
    return "th14.exe" in out


def stop(job, pid):
    try:
        desktop("-Action", "stop", "-Job", job)
    finally:
        handle = _handles.pop(pid, None)
        if handle:
            if _kernel32.WaitForSingleObject(handle, 0) == 0x102:
                _kernel32.TerminateProcess(handle, 1)
                _kernel32.WaitForSingleObject(handle, 5000)
            _kernel32.CloseHandle(handle)
            _stopped.add(pid)
        elif pid not in _stopped and alive(pid):
            # A game this process didn't launch (e.g. a run picked up after a restart): by id only.
            subprocess.run(["taskkill", "/PID", str(pid), "/F"], capture_output=True)


class Run:
    def __init__(self, name):
        self.dir = REPO / "runs" / name
        self.dir.mkdir(parents=True, exist_ok=True)
        self.status = {"phase": "starting", "round": 0, "started": time.strftime("%Y-%m-%dT%H:%M:%S")}

    def set(self, **values):
        self.status.update(values, updated=time.strftime("%Y-%m-%dT%H:%M:%S"))
        (self.dir / "status.json").write_text(json.dumps(self.status, indent=1))

    def round(self, row):
        with open(self.dir / "rounds.jsonl", "a") as f:
            f.write(json.dumps(row) + "\n")


def start_copy_game(copy_info):
    """Connects to a launched copy and takes it to Stage 1, relaunching it up to 3 times if it
    fails at startup. Copies sometimes crash or freeze while the game sets up its graphics (always by game
    frame 194, with crashes inside the graphics driver, nvd3dum.dll): a freeze shows as a
    TimeoutError, a copy that already exited as an OSError (no hook block). The new copy's job
    gets the suffix "-again" (then "-again2", "-again3"). Returns the hook, also kept in copy_info["hook"]."""
    # Up to 3 relaunches: on 2026-12-19, 9 overnight evaluations lost a copy whose one relaunch
    # also slipped in the menus or never started ("no game pid").
    attempts = 4
    for attempt in range(attempts):
        try:
            if attempt:
                copy_info["job"] = copy_info["job"].split("-again")[0] + "-again" + ("" if attempt == 1 else str(attempt))
                copy_info["pid"] = None  # until launched: the old id may belong to another game by now
                copy_info["pid"] = launch(copy_info["job"])
            hook = Hook(copy_info["pid"])
            copy_info["hook"] = hook
            start_game(hook)
            return hook
        except (TimeoutError, OSError, RuntimeError) as e:
            # Also a menu slip: the game started at another difficulty or character (seen 5 times
            # on 2026-12-18, probably a key press lost while many copies were running), and a
            # relaunch whose game never started.
            if isinstance(e, RuntimeError) and "Not Lunatic Reimu A" not in str(e) and "no game pid" not in str(e):
                raise
            if attempt == attempts - 1:
                raise
            if copy_info.get("pid"):
                stop(copy_info["job"], copy_info["pid"])
            else:
                try:
                    desktop("-Action", "stop", "-Job", copy_info["job"])  # a launch with no game: its job only
                except Exception:  # noqa: BLE001 - nothing left to stop
                    pass
            print(f"{copy_info['job']}: startup failure ({e!r}), relaunching", flush=True)


def setup_copy(copy_info, weights_ready, errors):
    """Menus, then the setup pass with the episode loop already switched on, so the copy goes
    straight from its setup into episodes. (Switching the loop on afterwards left a gap where the
    random AI played on without invincibility and reached the Game Over menu.)"""
    try:
        hook = start_copy_game(copy_info)
        hook.set("ai_weights_tag", copy_info.get("weights_tag", 0))  # read when the episode loop starts
        hook.set("ai_hidden", HIDDEN)  # starts the AI, which makes the step buffer
        hook.set("mode", MODE_AI)
        copy_info["hook"] = hook
        if not weights_ready.wait(120):
            raise TimeoutError("weights never published")
        hook.set("ai_sync", 1)
        # Full-stage copies (train.py --full-copies): section 1 setup, then whole-stage episodes.
        if copy_info.get("full") and hook.get("version") < 24:
            raise RuntimeError("this hook build has no full-stage episodes (shared block version 24)")
        hook.set("ai_full_stage", int(copy_info.get("full") or 0))  # 1 Stage 1, 2 the whole game
        hook.set("ai_train", 1)
        hook.set("ai_playthrough", 1)
        hook.set("ai_setup", copy_info["section"])
        hook.set("speed", SPEEDS["no-draw"])
        deadline = time.monotonic() + 300  # a play-through to Stage 6 takes about a minute
        while not hook.get("setup_done"):
            if time.monotonic() > deadline:
                raise TimeoutError("setup pass didn't finish")
            time.sleep(0.05)
    except Exception as e:  # noqa: BLE001 - recorded and reported
        errors.append(f"{copy_info['job']}: {e!r}")


def check(records, inputs_bound=10.0):
    problems = []
    if len(records) == 0:
        return ["no steps"]
    if not all(np.isfinite(records[k]).all() for k in ("inputs", "value", "reward", "log_probability", "end_value")):
        problems.append("not finite")
    if np.abs(records["inputs"]).max() > inputs_bound:
        where = np.unravel_index(int(np.abs(records["inputs"]).argmax()), records["inputs"].shape)
        problems.append(f"input beyond {inputs_bound}: {float(np.abs(records['inputs']).max()):.2f} "
                        f"(input {int(where[1])}, section {int(records['section'][where[0]]) + 1})")
    if records["action"].min() < 0 or records["action"].max() > 17:
        problems.append("action out of range")
    if (records["log_probability"] > 1e-6).any():
        problems.append("log-probability above 0")
    return problems


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--name", required=True)
    parser.add_argument("--copies", type=int, default=12)
    parser.add_argument("--minutes", type=float, default=20)
    args = parser.parse_args()
    run = Run(args.name)
    copies = []
    try:
        run.set(phase="launching")
        for n in range(args.copies):
            job = f"{args.name}-c{n + 1}"
            copies.append({"job": job, "section": n % 4 + 1, "pid": launch(job)})
            time.sleep(1)
        (run.dir / "copies.json").write_text(json.dumps([{k: c[k] for k in ("job", "pid", "section")} for c in copies],
                                                         indent=1))
        run.set(phase="setup")
        errors = []
        weights_ready = threading.Event()
        for c in copies:
            c["weights_tag"] = weights_tag(args.name)
        threads = [threading.Thread(target=setup_copy, args=(c, weights_ready, errors)) for c in copies]
        for t in threads:
            t.start()
        # The network's input count comes from the first copy's step buffer, once its AI starts.
        deadline = time.monotonic() + 180
        while True:
            try:
                first = Steps(copies[0]["pid"])
                break
            except (RuntimeError, OSError, ValueError):
                if time.monotonic() > deadline or errors:
                    run.set(phase="failed", error="no step buffer from the first copy; " + "; ".join(errors))
                    return
                time.sleep(0.2)
        torch.manual_seed(0)
        model = PolicyValue(first.inputs, 128)
        weights = Weights(model, weights_tag(args.name))
        update = 1
        weights.publish(model, update)
        weights_ready.set()
        for t in threads:
            t.join()
        if errors:
            run.set(phase="failed", error="setup: " + "; ".join(errors))
            return
        for c in copies:
            c["steps"] = Steps(c["pid"])
        run.set(phase="running")
        started = time.monotonic()
        last = started
        totals = {"steps": 0, "episodes": 0, "problems": 0}
        while time.monotonic() - started < args.minutes * 60:
            # Wait for every copy's buffer to fill, noting when each did.
            filled_at = {}
            deadline = time.monotonic() + 120
            while len(filled_at) < len(copies):
                for c in copies:
                    # Full with this round's weights: right after a publish, a copy that hasn't
                    # noticed the new update yet still shows last round's full buffer.
                    if c["job"] not in filled_at and c["steps"].full() and c["steps"].header()["update"] == update:
                        filled_at[c["job"]] = time.monotonic()
                if time.monotonic() > deadline:
                    missing = [c["job"] for c in copies if c["job"] not in filled_at]
                    dead = [c["job"] for c in copies if not alive(c["pid"])]
                    run.set(phase="failed", error=f"round {update}: no full buffer from {missing}; dead: {dead}")
                    return
                time.sleep(0.002)
            all_full = time.monotonic()
            row = {"round": update, "seconds": round(all_full - last, 3),
                   "first_full_s": round(min(filled_at.values()) - last, 3),
                   "last_full_s": round(max(filled_at.values()) - last, 3), "problems": {}, "episodes": {}, "per_section": {}}
            for c in copies:
                records, header = c["steps"].take()
                p = check(records)
                if header["update"] != update:
                    p.append(f"update {header['update']}")
                if p:
                    row["problems"][c["job"]] = p
                ended = int((records["end"] != END_NONE).sum())
                row["episodes"][c["job"]] = ended
                s = row["per_section"].setdefault(str(c["section"]), {"episodes": 0, "reward": 0.0})
                s["episodes"] += ended
                s["reward"] = round(s["reward"] + float(records["reward"].sum()), 2)
                totals["steps"] += len(records)
                totals["episodes"] += ended
            totals["problems"] += len(row["problems"])
            with torch.no_grad():
                for p in model.parameters():
                    p.add_(torch.randn_like(p) * 0.001)
            update += 1
            weights.publish(model, update)
            last = time.monotonic()
            row["publish_ms"] = round((last - all_full) * 1000, 1)
            row["frames_per_s_all_copies"] = round(2 * 4096 * len(copies) / max(row["seconds"], 1e-6))
            run.round(row)
            run.set(round=update - 1, totals=totals, elapsed_min=round((last - started) / 60, 2))
        run.set(phase="done", totals=totals)
    except Exception as e:  # noqa: BLE001 - recorded in status
        run.set(phase="failed", error=repr(e))
        raise
    finally:
        for c in copies:
            if "hook" in c:
                try:
                    c["hook"].set("ai_sync", 0)
                except Exception:  # noqa: BLE001
                    pass
        for c in copies:
            stop(c["job"], c["pid"])
        run.set(stopped_copies=len(copies), th14_left=sum(alive(c["pid"]) for c in copies))


if __name__ == "__main__":
    main()
