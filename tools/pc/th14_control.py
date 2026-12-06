"""Talks to the hook DLL in a running game, through shared memory. See docs/notes/hook.md.

Has to run in the same session as the game, so start it with the desktop helper.

    python th14_control.py --pid PID ping
    python th14_control.py --pid PID run "wait 240; tap z; wait 60; hold up 30; normal"
    python th14_control.py --pid PID speedtest --speed no-draw --seconds 30 --out FILE

Script commands, separated by semicolons:

    wait N         wait N game frames
    tap KEYS       press for 3 frames, then release for 3
    hold KEYS N    hold for N frames, then release
    ai             give the hook control of input, with nothing pressed
    normal         give the keyboard back

KEYS are names joined with +, like up+shift. `run` starts in AI mode, and goes back to
normal only if the script says so.
"""

import argparse
import ctypes
import ctypes.wintypes as wt
import json
import mmap
import struct
import time

SHARED_MAGIC = 0x31344854
SHARED_VERSION = 2
FIELDS = [
    "magic",
    "version",
    "frame",
    "mode",
    "input",
    "ping",
    "pong",
    "speed",
    "invincible",
    "difficulty",
    "character",
    "shot",
    "stage",
    "lives",
    "player_state",
    "bullets",
]
SIGNED_FIELDS = {"difficulty", "character", "shot", "stage", "lives", "player_state", "bullets"}
FIELD_FORMAT = "<I"
BLOCK_SIZE = len(FIELDS) * struct.calcsize(FIELD_FORMAT)

MODE_NORMAL = 0
MODE_AI = 1

SPEEDS = {"normal": 0, "draw": 1, "no-draw": 2}

# From the title screen to Lunatic Reimu A. Rank select starts on Normal.
START_LUNATIC_REIMU_A = (
    "wait 240; tap z; wait 90; tap down; wait 20; tap down; wait 30; tap z; wait 120;"
    "tap z; wait 90; tap z; wait 240"
)

KEYS = {
    "z": 0x1,
    "x": 0x2,
    "shift": 0x8,
    "up": 0x10,
    "down": 0x20,
    "left": 0x40,
    "right": 0x80,
    "esc": 0x100,
    "enter": 0x80000,
}

FILE_MAP_ALL_ACCESS = 0xF001F
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
kernel32.OpenFileMappingW.argtypes = [wt.DWORD, wt.BOOL, wt.LPCWSTR]
kernel32.OpenFileMappingW.restype = wt.HANDLE
kernel32.CloseHandle.argtypes = [wt.HANDLE]


class Hook:
    def __init__(self, pid):
        name = f"Local\\TouhouAI14_{pid}"
        # Opened first, because mmap would otherwise quietly create a new, empty block.
        handle = kernel32.OpenFileMappingW(FILE_MAP_ALL_ACCESS, False, name)
        if not handle:
            raise OSError(f"No hook block {name}: error {ctypes.get_last_error()}")
        kernel32.CloseHandle(handle)
        self.memory = mmap.mmap(-1, BLOCK_SIZE, tagname=name, access=mmap.ACCESS_WRITE)
        magic, version = self.get("magic"), self.get("version")
        if magic != SHARED_MAGIC or version != SHARED_VERSION:
            raise RuntimeError(f"Unexpected hook block: magic {magic:#x}, version {version}")

    def get(self, field):
        offset = FIELDS.index(field) * struct.calcsize(FIELD_FORMAT)
        value = struct.unpack_from(FIELD_FORMAT, self.memory, offset)[0]
        if field in SIGNED_FIELDS and value >= 0x80000000:
            value -= 0x100000000
        return value

    def set(self, field, value):
        offset = FIELDS.index(field) * struct.calcsize(FIELD_FORMAT)
        struct.pack_into(FIELD_FORMAT, self.memory, offset, value)

    def wait_frames(self, count):
        target = self.get("frame") + count
        deadline = time.monotonic() + count / 10 + 30
        while self.get("frame") < target:
            if time.monotonic() > deadline:
                raise TimeoutError(f"Frame counter stuck at {self.get('frame')}")
            time.sleep(0.001)


def parse_keys(text):
    value = 0
    for name in text.split("+"):
        value |= KEYS[name.strip().lower()]
    return value


def run_script(hook, script):
    hook.set("input", 0)
    hook.set("mode", MODE_AI)
    for raw in script.split(";"):
        parts = raw.split()
        if not parts:
            continue
        command = parts[0].lower()
        print(f"frame {hook.get('frame')}: {raw.strip()}", flush=True)
        if command == "wait":
            hook.wait_frames(int(parts[1]))
        elif command == "tap":
            hook.set("input", parse_keys(parts[1]))
            hook.wait_frames(3)
            hook.set("input", 0)
            hook.wait_frames(3)
        elif command == "hold":
            hook.set("input", parse_keys(parts[1]))
            hook.wait_frames(int(parts[2]))
            hook.set("input", 0)
        elif command == "ai":
            hook.set("input", 0)
            hook.set("mode", MODE_AI)
        elif command == "normal":
            hook.set("mode", MODE_NORMAL)
        else:
            raise ValueError(f"Unknown command: {raw}")
    print(f"frame {hook.get('frame')}: done", flush=True)


def ping(hook):
    """Reports the frame rate, plus the round trip through the game's thread."""
    start_frame, start_time = hook.get("frame"), time.perf_counter()
    time.sleep(2)
    frames = hook.get("frame") - start_frame
    seconds = time.perf_counter() - start_time
    print(f"frames {frames} in {seconds:.2f} s: {frames / seconds:.1f} per second", flush=True)

    trips = []
    for value in range(1, 21):
        sent = time.perf_counter()
        hook.set("ping", value)
        while hook.get("pong") != value:
            if time.perf_counter() - sent > 5:
                raise TimeoutError("No reply to ping")
            time.sleep(0.0005)
        trips.append((time.perf_counter() - sent) * 1000)
    print(
        f"pings {len(trips)}, round trip ms: min {min(trips):.1f}, max {max(trips):.1f}",
        flush=True,
    )


def speedtest(hook, speed, seconds, keys, out_path, start_at):
    """Starts a Lunatic Reimu A game, then measures frames per second, once per second.

    The player is invincible, so that the measurement doesn't end at game over. Numbers
    from this say how fast the game can run, and nothing about how it plays.
    """
    hook.set("invincible", 1)
    run_script(hook, START_LUNATIC_REIMU_A)
    started = {f: hook.get(f) for f in ("difficulty", "character", "shot", "stage", "player_state")}
    print(f"started: {started}", flush=True)
    if (started["difficulty"], started["character"], started["shot"]) != (3, 0, 0):
        raise RuntimeError(f"Not Lunatic Reimu A: {started}")

    hook.set("input", parse_keys(keys))
    # Lets several copies speed up at the same moment.
    wait = start_at - time.time() if start_at else 0
    print(f"waiting {wait:.1f} s for the shared start", flush=True)
    if wait > 0:
        time.sleep(wait)
    hook.set("speed", SPEEDS[speed])
    with open(out_path, "w", encoding="utf-8") as out:
        last_frame, last_time = hook.get("frame"), time.perf_counter()
        first_time = last_time
        while time.perf_counter() - first_time < seconds:
            time.sleep(1)
            frame, now = hook.get("frame"), time.perf_counter()
            row = {
                "t": round(now - first_time, 2),
                "wall": round(time.time(), 2),
                "frame": frame,
                "fps": round((frame - last_frame) / (now - last_time), 1),
                "stage": hook.get("stage"),
                "bullets": hook.get("bullets"),
                "lives": hook.get("lives"),
                "player_state": hook.get("player_state"),
            }
            out.write(json.dumps(row) + "\n")
            out.flush()
            print(row, flush=True)
            last_frame, last_time = frame, now
    hook.set("speed", SPEEDS["normal"])
    print("done", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", type=int, required=True)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("ping")
    run = commands.add_parser("run")
    run.add_argument("script")
    speed = commands.add_parser("speedtest")
    speed.add_argument("--speed", choices=sorted(SPEEDS), required=True)
    speed.add_argument("--seconds", type=float, default=30)
    speed.add_argument("--keys", default="z")
    speed.add_argument("--out", required=True)
    speed.add_argument("--start-at", type=float, default=0, help="time.time() to speed up at")
    args = parser.parse_args()

    hook = Hook(args.pid)
    if args.command == "ping":
        ping(hook)
    elif args.command == "speedtest":
        speedtest(hook, args.speed, args.seconds, args.keys, args.out, args.start_at)
    else:
        run_script(hook, args.script)


if __name__ == "__main__":
    main()
