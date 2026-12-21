"""Talks to the hook DLL in a running game, through shared memory. See docs/notes/hook.md.

Has to run in the same session as the game, so start it with the desktop helper.

    python th14_control.py --pid PID ping
    python th14_control.py --pid PID run "wait 240; tap z; wait 60; hold up 30; normal"
    python th14_control.py --pid PID speedtest --speed no-draw --seconds 30 --out FILE
    python th14_control.py --pid PID restarts --speed no-draw --count 100 --out FILE
    python th14_control.py --pid PID trace --speed no-draw --frames 7200 [--heap]
        [--snap-at 3000 --snap-len 2000 --snap-repeats 4]
    python th14_control.py --pid PID profile --speed no-draw --seconds 20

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
SHARED_VERSION = 26
# Versions 24 and 25 only add fields at the end (ai_full_stage; the audit fields), and the block is
# far smaller than a page, so an older hook (such as a run started before it) still opens; just
# don't use the newer fields there.
SUPPORTED_VERSIONS = (23, 24, 25, 26)
SNAP_TAKE = 1  # shared.h SNAP_*
SNAP_RESTORE = 2
FIELDS = [
    "magic",
    "version",
    "frame",
    "game_frames",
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
    "power",
    "score",
    "bombs",
    "game_mode",
    "restart",
    "restart_done",
    "restart_ready",
    "trace_frames",
    "trace_seed_a",
    "trace_seed_b",
    "trace_count",
    "trace_done",
    "profile_ms",
    "profile_samples",
    "profile_done",
    "skip",
    "anm_every",
    "ai_hidden",
    "ai_grid",
    "ai_decisions",
    "heap_stats",
    "region_top",
    "region_touched",
    "snap_op",
    "snap_slot",
    "snap_request",
    "snap_done",
    "snap_ok",
    "snap_pages",
    "snap_micros",
    "snap_full",
    "snap_test_at",
    "snap_test_len",
    "snap_test_repeats",
    "snap_test_alternate",
    "ai_bullets",
    "ai_flags",
    "ai_section",
    "ai_dump_frame",
    "ai_dump_done",
    "ai_playthrough",
    "ai_decide_every",
    "ai_episodes",
    "ai_last_end",
    "ai_last_return",
    "stage_frame",
    "boss_present",
    "ai_setup",
    "setup_taken",
    "setup_done",
] + [f"setup_frame_{i}" for i in range(16)] + [f"setup_power_{i}" for i in range(16)] + [
    "setup_lives",
    "snap_verify",
    "snap_mismatch",
    "snap_test_reseed",
    "ai_seed",
    "ai_train",
    "train_frames",
    "train_redone",
    "ai_sync",
    "weights_update",
    "sync_wait_ms",
    "pause_blocked",
    "device_resets",
    "test_device_reset",
    "ai_policy",
    "ai_restart",
    "ai_restart_done",
    "ai_eval",
    "ai_weights_tag",
    "ai_fixed_start",
    "ai_death_log",
    "ai_replay",
    "ai_replay_done",
    "ai_replay_slot",
    "ai_replay_seed",
    "ai_replay_frames",
    "ai_replay_end",
    "ai_hold_frame",
    "ai_hold_done",
    "ai_full_stage",
    "audit",
    "audit_seed",
    "audit_frames",
    "audit_reports",
    "train_restarts",
]
SIGNED_FIELDS = {
    "difficulty",
    "character",
    "shot",
    "stage",
    "lives",
    "player_state",
    "bullets",
    "power",
    "score",
    "bombs",
    "game_mode",
    "ai_last_return",
    "stage_frame",
    *[f"setup_frame_{i}" for i in range(16)],
    *[f"setup_power_{i}" for i in range(16)],
    "setup_lives",
}
FIELD_FORMAT = "<I"
BLOCK_SIZE = len(FIELDS) * struct.calcsize(FIELD_FORMAT)

MODE_NORMAL = 0
MODE_AI = 1

SPEEDS = {"normal": 0, "draw": 1, "no-draw": 2}
SKIPS = {
    "sound": 0x1,
    "setup": 0x2,
    "anm": 0x4,
    "gui": 0x8,
    "popups": 0x10,
    "stage": 0x20,
    "effects": 0x40,
    "screen": 0x80,
}

# From the title screen to Lunatic Reimu A. Rank select starts on Normal.
MENU_READY_FRAME = 300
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
kernel32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
kernel32.OpenProcess.restype = wt.HANDLE


class ProcessMemoryCounters(ctypes.Structure):
    _fields_ = [
        ("cb", wt.DWORD),
        ("PageFaultCount", wt.DWORD),
        ("PeakWorkingSetSize", ctypes.c_size_t),
        ("WorkingSetSize", ctypes.c_size_t),
        ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
        ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
        ("PagefileUsage", ctypes.c_size_t),
        ("PeakPagefileUsage", ctypes.c_size_t),
    ]


kernel32.K32GetProcessMemoryInfo.argtypes = [
    wt.HANDLE,
    ctypes.POINTER(ProcessMemoryCounters),
    wt.DWORD,
]
kernel32.K32GetProcessMemoryInfo.restype = wt.BOOL


def memory_mb(pid):
    """The game's private memory, for spotting a leak across restarts."""
    handle = kernel32.OpenProcess(0x1000, False, pid)
    if not handle:
        return None
    counters = ProcessMemoryCounters()
    counters.cb = ctypes.sizeof(counters)
    ok = kernel32.K32GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.cb)
    kernel32.CloseHandle(handle)
    return round(counters.PagefileUsage / (1024 * 1024), 1) if ok else None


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
        if magic != SHARED_MAGIC or version not in SUPPORTED_VERSIONS:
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


def speedtest(hook, speed, seconds, keys, out_path, start_at, skip, ai_hidden, ai_grid, ai_flags=0, ai_every=0):
    """Starts a Lunatic Reimu A game, then measures frames per second, once per second.

    The player is invincible, so that the measurement doesn't end at game over. Numbers
    from this say how fast the game can run, and nothing about how it plays.
    """
    start_game(hook, skip)

    hook.set("input", parse_keys(keys))
    # The AI starts once the menus are done, so that it doesn't press keys in them.
    hook.set("ai_grid", ai_grid)
    hook.set("ai_flags", ai_flags)
    hook.set("ai_decide_every", ai_every)
    hook.set("ai_hidden", ai_hidden)
    # Lets several copies speed up at the same moment.
    wait = start_at - time.time() if start_at else 0
    print(f"waiting {wait:.1f} s for the shared start", flush=True)
    if wait > 0:
        time.sleep(wait)
    hook.set("speed", SPEEDS[speed])
    with open(out_path, "w", encoding="utf-8") as out:
        last_frame, last_time = hook.get("frame"), time.perf_counter()
        last_real = hook.get("game_frames")
        first_time = last_time
        while time.perf_counter() - first_time < seconds:
            time.sleep(1)
            frame, now = hook.get("frame"), time.perf_counter()
            real = hook.get("game_frames")
            row = {
                "t": round(now - first_time, 2),
                "wall": round(time.time(), 2),
                "frame": frame,
                "fps": round((frame - last_frame) / (now - last_time), 1),
                "real_frames": real,
                "real_fps": round((real - last_real) / (now - last_time), 1),
                "decisions": hook.get("ai_decisions"),
                "stage": hook.get("stage"),
                "bullets": hook.get("bullets"),
                "lives": hook.get("lives"),
                "player_state": hook.get("player_state"),
            }
            out.write(json.dumps(row) + "\n")
            out.flush()
            print(row, flush=True)
            last_frame, last_time, last_real = frame, now, real
    hook.set("speed", SPEEDS["normal"])
    print("done", flush=True)


def parse_skips(text):
    value = 0
    for name in filter(None, text.split("+")):
        value |= SKIPS[name]
    return value


def start_game(hook, skip="", invincible=True):
    """Goes from the title screen into Lunatic Reimu A, with the player invincible unless told not to."""
    hook.set("invincible", 1 if invincible else 0)
    hook.set("skip", parse_skips(skip))
    # The title menu ignores keys for a while after launch. Starting the script at frame ~32 made the
    # first Z miss, so the Down presses moved the title cursor to Extra Start. Every run that worked
    # started at frame 165 or later.
    # A copy can freeze at startup, before its first frames (seen twice, under heavy load), so this
    # wait has a limit: callers can stop the copy and launch another.
    deadline = time.monotonic() + 120
    while hook.get("frame") < MENU_READY_FRAME:
        if time.monotonic() > deadline:
            raise TimeoutError(f"the game never reached the title menu (frame {hook.get('frame')})")
        time.sleep(0.05)
    run_script(hook, START_LUNATIC_REIMU_A)
    started = {f: hook.get(f) for f in ("difficulty", "character", "shot", "stage", "player_state")}
    print(f"started: {started}", flush=True)
    if (started["difficulty"], started["character"], started["shot"]) != (3, 0, 0):
        raise RuntimeError(f"Not Lunatic Reimu A: {started}")


def request_restart(hook):
    hook.set("restart", hook.get("restart") + 1)


def wait_for_restart(hook, timeout=60):
    """Waits until the hook reports that the new player can move."""
    wanted = hook.get("restart")
    deadline = time.perf_counter() + timeout
    while time.perf_counter() < deadline:
        if hook.get("restart_ready") == wanted:
            return True
        time.sleep(0.0005)
    return False


def restarts(hook, pid, speed, count, keys, out_path):
    """Measures how long restarts take, and whether the game state resets and memory grows."""
    start_game(hook)
    hook.set("input", parse_keys(keys))
    hook.set("speed", SPEEDS[speed])
    with open(out_path, "w", encoding="utf-8") as out:
        for number in range(count):
            # Plays briefly first, so each restart has a live game to tear down.
            before_frame = hook.get("frame")
            time.sleep(0.3)
            played = hook.get("frame") - before_frame
            frame, sent = hook.get("frame"), time.perf_counter()
            request_restart(hook)
            ok = wait_for_restart(hook)
            row = {
                "n": number,
                "ok": ok,
                "ms": round((time.perf_counter() - sent) * 1000, 1),
                "frames": hook.get("frame") - frame,
                "played_frames": played,
                "stage": hook.get("stage"),
                "lives": hook.get("lives"),
                "bombs": hook.get("bombs"),
                "power": hook.get("power"),
                "score": hook.get("score"),
                "memory_mb": memory_mb(pid),
            }
            out.write(json.dumps(row) + "\n")
            out.flush()
            if number % 10 == 0 or not ok:
                print(row, flush=True)
            if not ok:
                raise TimeoutError(f"Restart {number} didn't finish")
    hook.set("speed", SPEEDS["normal"])
    print("done", flush=True)


def trace(hook, speed, frames, seed_a, seed_b, skip, anm_every, timeout, heap=False, snap=(0, 0, 0),
          snap_alternate=True, snap_reseed=0):
    """Records a fixed run after a restart, for comparing against other runs.

    With heap, also records heap use and outside activity per frame, next to the trace.
    With snap = (at, length, repeats), saves a snapshot at trace frame `at`, and after `length`
    frames restores it and replays, `repeats` times. The trace file then holds every pass, and
    `frames` still counts trace frames, so the run reaches the same point as one without.
    """
    hook.set("heap_stats", 1 if heap else 0)
    snap_at, snap_len, snap_repeats = snap
    hook.set("snap_test_at", snap_at)
    hook.set("snap_test_len", snap_len)
    hook.set("snap_test_repeats", snap_repeats)
    hook.set("snap_test_alternate", 1 if snap_alternate else 0)
    hook.set("snap_test_reseed", snap_reseed)
    frames += snap_len * snap_repeats
    hook.set("anm_every", anm_every)
    start_game(hook, skip)
    hook.set("speed", SPEEDS[speed])
    hook.set("trace_seed_a", seed_a)
    hook.set("trace_seed_b", seed_b)
    hook.set("trace_frames", frames)
    started = time.perf_counter()
    request_restart(hook)
    # Normal speed takes frames / 60 seconds, plus time for loading.
    deadline = started + (timeout or frames / 30 + 120)
    while not hook.get("trace_done"):
        if time.perf_counter() > deadline:
            raise TimeoutError(f"Trace stuck at {hook.get('trace_count')} of {frames}")
        time.sleep(0.05)
    hook.set("speed", SPEEDS["normal"])
    print(f"trace done: {frames} frames in {time.perf_counter() - started:.1f} s", flush=True)


def profile(hook, speed, seconds, keys, skip):
    """Samples where the game spends its time, during real play."""
    start_game(hook, skip)
    hook.set("input", parse_keys(keys))
    hook.set("speed", SPEEDS[speed])
    first_frame, first_time = hook.get("frame"), time.perf_counter()
    hook.set("profile_ms", int(seconds * 1000))
    while not hook.get("profile_done"):
        if time.perf_counter() - first_time > seconds + 30:
            raise TimeoutError("Profile didn't finish")
        time.sleep(0.1)
    frames = hook.get("frame") - first_frame
    elapsed = time.perf_counter() - first_time
    hook.set("speed", SPEEDS["normal"])
    print(
        f"profile: {hook.get('profile_samples')} samples, {frames} frames in {elapsed:.1f} s, "
        f"{frames / elapsed:.0f} per second, ended on stage {hook.get('stage')}, "
        f"player state {hook.get('player_state')}, bullets {hook.get('bullets')}",
        flush=True,
    )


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
    speed.add_argument("--skip", default="")
    speed.add_argument("--ai-hidden", type=int, default=0)
    speed.add_argument("--ai-grid", type=int, default=0)
    speed.add_argument("--ai-flags", type=int, default=0, help="OBS_* bits, see native/observe.h")
    speed.add_argument("--ai-every", type=int, default=0, help="game frames per decision, 0 for 2")
    restart = commands.add_parser("restarts")
    restart.add_argument("--speed", choices=sorted(SPEEDS), required=True)
    restart.add_argument("--count", type=int, default=100)
    restart.add_argument("--keys", default="z")
    restart.add_argument("--out", required=True)
    profiled = commands.add_parser("profile")
    profiled.add_argument("--speed", choices=sorted(SPEEDS), required=True)
    profiled.add_argument("--seconds", type=float, default=20)
    profiled.add_argument("--keys", default="z")
    profiled.add_argument("--skip", default="")
    traced = commands.add_parser("trace")
    traced.add_argument("--speed", choices=sorted(SPEEDS), required=True)
    traced.add_argument("--frames", type=int, default=7200)
    traced.add_argument("--seed-a", type=int, default=12345)
    traced.add_argument("--seed-b", type=int, default=54321)
    traced.add_argument("--skip", default="")
    traced.add_argument("--anm-every", type=int, default=0)
    traced.add_argument("--timeout", type=float, default=0)
    traced.add_argument("--heap", action="store_true", help="also measure heap use")
    traced.add_argument("--snap-at", type=int, default=0)
    traced.add_argument("--snap-len", type=int, default=0)
    traced.add_argument("--snap-repeats", type=int, default=0)
    traced.add_argument("--snap-changed-only", action="store_true",
                        help="never force a full restore, as training would")
    traced.add_argument("--snap-reseed", type=lambda v: int(v, 0), default=0,
                        help="set the gameplay random number after each restore: low 16 bits on odd replays, high on even")
    args = parser.parse_args()

    hook = Hook(args.pid)
    if args.command == "ping":
        ping(hook)
    elif args.command == "restarts":
        restarts(hook, args.pid, args.speed, args.count, args.keys, args.out)
    elif args.command == "profile":
        profile(hook, args.speed, args.seconds, args.keys, args.skip)
    elif args.command == "trace":
        trace(
            hook, args.speed, args.frames, args.seed_a, args.seed_b, args.skip, args.anm_every, args.timeout,
            args.heap,
            (args.snap_at, args.snap_len, args.snap_repeats),
            not args.snap_changed_only,
            args.snap_reseed,
        )
    elif args.command == "speedtest":
        speedtest(
            hook,
            args.speed,
            args.seconds,
            args.keys,
            args.out,
            args.start_at,
            args.skip,
            args.ai_hidden,
            args.ai_grid,
            args.ai_flags,
            args.ai_every,
        )
    else:
        run_script(hook, args.script)


if __name__ == "__main__":
    main()
