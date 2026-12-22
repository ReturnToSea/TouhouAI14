"""Plays full runs of a saved network at normal speed in one game window, to watch or to record.

    .venv\\Scripts\\python tools/train/view.py --name NAME --checkpoint PATH.pt [--sound]
        [--record] [--no-death] [--seed N] [--runs N] [--build build-v16]

Start it as a desktop.ps1 job. It plays what an evaluation plays (whole-game runs from Stage 1, the
network's top choice, playing on after a death), without a training run. Each run gets a new random
seed unless --seed gives the first one, so it shows what the network usually does.

- --sound leaves the game's sound on (build-v16 or later: earlier builds need it off).
- --record (turns --sound on) writes each run to runs/NAME/run-<n>-seed<seed>.mp4, 60 frames a second:
  every picture the game draws and its own sound, nothing else on the PC. The sound is turned up to
  a normal level. Needs an NVIDIA graphics card and the imageio-ffmpeg package. --quality is the
  encoder's constant quality, lower is better.
- --no-death records until one run has no death, and deletes the recordings of the others.

Results go to runs/NAME/runs.json. It stops after --runs runs (0: no limit) or when runs/NAME/stop
exists, and closes its game.
"""

import argparse
import ctypes
import json
import mmap
import random
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

import numpy as np
import torch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import run_random  # noqa: E402
from evaluate import POLICIES, evaluation_weights, obs_flags, read_rows  # noqa: E402
from net import PolicyValue  # noqa: E402
from run_random import REPO, Run, alive, launch, stop  # noqa: E402
from th14_control import MODE_AI, SPEEDS, request_restart  # noqa: E402


VIDEO = struct.Struct("<5L")  # native/video.h: magic, width, height, frames, on
VIDEO_MAGIC, VIDEO_HEADER, RING = 0x56343154, 4096, 12
WIDTH, HEIGHT, RATE = 1280, 960, 60
AUDIO_RATE = 48000


class Recorder:
    """Every picture the game draws, from the hook (native/video.c), and this game's sound alone
    (native/game_audio.c). start() to finish() makes one .mp4."""

    def __init__(self, pid):
        import imageio_ffmpeg
        self.ffmpeg, self.pid = imageio_ffmpeg.get_ffmpeg_exe(), pid
        self.size = WIDTH * HEIGHT * 4
        self.block = mmap.mmap(-1, VIDEO_HEADER + RING * self.size, tagname=f"Local\\TouhouAI14_video_{pid}")
        VIDEO.pack_into(self.block, 0, VIDEO_MAGIC, WIDTH, HEIGHT, RING, 0)
        self.fields = np.frombuffer(self.block, "<u4", 12)  # 4 on, 5 written, 6 read, 7 dropped, 8 error, 9-11 the game's own size
        self.times = np.frombuffer(self.block, "<i8", RING, offset=48)
        self.frequency = ctypes.c_int64()
        ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(self.frequency))
        self.thread = None

    def start(self, path, quality):
        self.path, self.video, self.sound = path, path.with_suffix(".video.mp4"), path.with_suffix(".pcm")
        self.log = open(path.with_suffix(".log"), "w")
        self.shown, self.failed, self.ending = [], None, False
        self.audio = subprocess.Popen([str(run_random.BUILD / "game_audio.exe"), str(self.pid), str(self.sound)],
                                      stdout=subprocess.PIPE, stderr=self.log, text=True)
        self.encoder = subprocess.Popen(
            [self.ffmpeg, "-y", "-loglevel", "warning", "-f", "rawvideo", "-pix_fmt", "bgr0", "-s", f"{WIDTH}x{HEIGHT}",
             "-r", str(RATE), "-i", "pipe:0", "-vf", "scale=out_color_matrix=bt709:out_range=tv,format=yuv420p",
             "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709",
             "-c:v", "h264_nvenc", "-preset", "p6", "-rc", "vbr", "-cq", str(quality), "-b:v", "0", "-g", "120",
             str(self.video)], stdin=subprocess.PIPE, stdout=self.log, stderr=self.log)
        self.fields[7] = 0
        self.fields[6] = self.fields[5]
        self.thread = threading.Thread(target=self.pump, daemon=True)
        self.thread.start()
        self.fields[4] = 1

    def pump(self):
        """Frames to the encoder, one for one. A pause in the drawing (loading) repeats the last
        picture for as long as it lasted, so the video keeps the game's time."""
        try:
            while True:
                if self.fields[5] == self.fields[6]:
                    if self.ending:
                        return
                    time.sleep(0.002)
                    continue
                slot = int(self.fields[6]) % RING
                when = int(self.times[slot]) / self.frequency.value
                start = VIDEO_HEADER + slot * self.size
                picture = self.block[start:start + self.size]
                late = when - self.shown[-1] if self.shown else 0.0
                repeats = round(late * RATE) - 1 if late > 2.5 / RATE else 0
                for k in range(repeats):
                    self.encoder.stdin.write(last)
                    self.shown.append(self.shown[-1] + 1 / RATE)
                self.encoder.stdin.write(picture)
                last = picture
                self.shown.append(when)
                self.fields[6] = (int(self.fields[6]) + 1) & 0xFFFFFFFF
        except Exception as e:  # noqa: BLE001 - reported by check()
            self.failed = repr(e)

    def check(self):
        if self.failed or self.encoder.poll() is not None or self.audio.poll() is not None:
            raise RuntimeError(f"the recording stopped ({self.failed}), see {self.path.with_suffix('.log').name}")

    def finish(self, keep=True):
        """Stops, then joins picture and sound. Returns what was recorded."""
        self.fields[4] = 0
        time.sleep(0.1)
        self.ending = True
        self.thread.join(60)
        self.encoder.stdin.close()
        self.encoder.wait(120)
        self.audio.terminate()
        first_line = self.audio.stdout.readline().strip()
        self.audio.wait(10)
        shown = np.array(self.shown)
        done = {"frames": len(shown), "dropped": int(self.fields[7]), "error": int(self.fields[8])}
        if len(shown) > 1:
            done["seconds"] = round(float(shown[-1] - shown[0]), 2)
        if keep and len(shown) > 1:
            self.place_sound(shown, int(first_line) / 1e7 if first_line else None)
            peak = self.peak()
            gain = min(40.0, -1.5 - peak) if peak > -80 else 0.0
            done["sound_peak_db"], done["gain_db"] = round(peak, 1), round(gain, 1)
            made = subprocess.run(
                [self.ffmpeg, "-y", "-loglevel", "warning", "-i", str(self.video), "-f", "f32le", "-ar", str(AUDIO_RATE),
                 "-ac", "2", "-i", str(self.placed), "-map", "0:v", "-map", "1:a", "-c:v", "copy", "-af", f"volume={gain:.2f}dB",
                 "-c:a", "aac", "-b:a", "256k", "-movflags", "+faststart", str(self.path)], stdout=self.log, stderr=self.log)
            done["ok"] = made.returncode == 0
            self.placed.unlink(missing_ok=True)
        self.log.close()
        if not keep or done.get("ok"):
            self.video.unlink(missing_ok=True)
            self.sound.unlink(missing_ok=True)
        return done

    def place_sound(self, shown, first):
        """The game doesn't run at exactly 60 frames a second, and the video plays each frame for exactly
        1/60 s. So each frame's 800 samples are taken from the sound at the time it was drawn."""
        self.placed = self.path.with_suffix(".placed.pcm")
        raw = np.memmap(self.sound, "<f4", mode="r")
        raw = raw[:len(raw) // 2 * 2].reshape(-1, 2)
        per_frame = AUDIO_RATE // RATE
        # Smoothed over a second, so the drawing's small unevenness isn't heard as wobble.
        width = min(61, len(shown) // 2 * 2 - 1)
        ideal = np.arange(len(shown)) / RATE
        offset = np.pad(shown - ideal, width // 2, mode="edge")
        when = np.convolve(offset, np.ones(width) / width, "valid") + ideal
        with open(self.placed, "wb") as out:
            for a in range(0, len(shown), 3600):
                n = np.arange(a * per_frame, min(a + 3600, len(shown)) * per_frame)
                at = (np.interp(n / per_frame, np.arange(len(shown)), when) - first) * AUDIO_RATE
                low, high = int(max(0, at[0] - 2)), int(max(1, at[-1] + 3))
                piece = np.asarray(raw[low:high], float)
                if len(piece) < 2:
                    out.write(np.zeros((len(n), 2), "<f4").tobytes())
                    continue
                x = np.arange(low, low + len(piece))
                sides = [np.interp(at, x, piece[:, c], left=0, right=0) for c in (0, 1)]
                out.write(np.stack(sides, 1).astype("<f4").tobytes())

    def peak(self):
        placed = np.memmap(self.placed, "<f4", mode="r")
        top = 1e-6
        for a in range(0, len(placed), 1 << 22):
            top = max(top, float(np.abs(placed[a:a + (1 << 22)]).max()))
        return 20 * np.log10(top)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--name", required=True)
    parser.add_argument("--checkpoint", required=True, help="a saved network, relative to the repo")
    parser.add_argument("--build", default="build-v16")
    parser.add_argument("--sound", action="store_true")
    parser.add_argument("--record", action="store_true")
    parser.add_argument("--no-death", action="store_true", help="record until one run has no death; keep only that")
    parser.add_argument("--quality", type=int, default=19)
    parser.add_argument("--seed", type=int, default=0, help="the first run's seed (0: random)")
    parser.add_argument("--runs", type=int, default=0, help="stop after this many (0: no limit)")
    parser.add_argument("--seconds", type=float, default=0, help="end each run early, for tests")
    args = parser.parse_args()
    run = Run(args.name)
    stop_file = run.dir / "stop"
    stop_file.unlink(missing_ok=True)
    run_random.BUILD = REPO / "native" / args.build
    if args.sound or args.record:
        run_random.SOUND = ""
    saved = torch.load(REPO / args.checkpoint, map_location="cpu")
    inputs, hidden = saved["model"]["actor.0.weight"].shape[1], saved["settings"]["hidden"]
    model = PolicyValue(inputs, hidden)
    model.load_state_dict(saved["model"])
    weights, tag = evaluation_weights(model)
    weights.publish(model, 1)

    results, recorder, recording = [], None, False
    seed = args.seed or random.randrange(1, 1 << 30)
    copy_info = {"job": f"{args.name}-{time.strftime('%m%d-%H%M%S')}", "section": 1, "full": True}
    run.set(phase="launching", job=copy_info["job"], error=None)
    copy_info["pid"] = launch(copy_info["job"])
    try:
        # As evaluate.py's play_copy sets up a whole-game copy.
        hook = run_random.start_copy_game(copy_info)
        for name, value in (("ai_weights_tag", tag), ("ai_seed", seed), ("ai_eval", 2), ("ai_full_stage", 2),
                            ("ai_fixed_start", 1), ("ai_death_log", 1), ("ai_policy", POLICIES["sample"]),
                            ("ai_sync", 0), ("ai_flags", obs_flags(inputs)), ("ai_hidden", hidden),
                            ("mode", MODE_AI), ("ai_train", 1), ("ai_playthrough", 1), ("ai_setup", 1),
                            ("speed", SPEEDS["normal"])):
            hook.set(name, value)
        request_restart(hook)
        deadline = time.monotonic() + 120
        while not hook.get("setup_done") or hook.get("weights_update") != 1:
            if time.monotonic() > deadline or not alive(copy_info["pid"]):
                raise RuntimeError("the setup didn't finish, or the network didn't load")
            time.sleep(0.05)
        hook.set("ai_policy", POLICIES["greedy"])
        rows_file = REPO / "runs" / copy_info["job"] / "hook.log.fullruns"
        while not stop_file.exists() and (not args.runs or len(results) < args.runs):
            path = run.dir / f"run-{len(results) + 1}-seed{seed}.mp4"
            if args.record:
                recorder = recorder or Recorder(copy_info["pid"])
                recorder.start(path, args.quality)
                recording = True
                time.sleep(2)  # recording before the run starts, so its first second isn't lost
                recorder.check()
                early = int(recorder.fields[7])  # frames lost while the encoder started, before the run
            # A new seed and a restart start a new run: the first one of that seed.
            hook.set("ai_seed", seed)
            request = hook.get("ai_restart") + 1
            hook.set("ai_restart", request)
            while hook.get("ai_restart_done") != request:
                if not alive(copy_info["pid"]):
                    raise RuntimeError("the game closed")
                time.sleep(0.005)
            seen, started, first = len(read_rows(rows_file)), time.monotonic(), hook.get("game_frames")
            run.set(phase="playing", seed=seed, run=len(results) + 1, recording=path.name if recording else None)
            row = None
            while row is None and not stop_file.exists():
                if not alive(copy_info["pid"]):
                    raise RuntimeError("the game closed")
                if recording:
                    recorder.check()
                if args.seconds and time.monotonic() - started > args.seconds:
                    break
                done = read_rows(rows_file)[seen:]
                row = done[0] if done else None
                time.sleep(0.05)
            seconds = time.monotonic() - started
            result = {"seed": seed, "frames": int(row["frames"]) if row else None, "seconds": round(seconds, 1),
                      "frames_a_second": round((hook.get("game_frames") - first) / seconds, 2),
                      "deaths": int(row["deaths"]) if row else None,
                      "boss_beaten": int(row["boss_beaten"]) if row else None}
            if recording:
                clean = row is not None and result["deaths"] == 0 and result["boss_beaten"] == 1
                keep = clean or not args.no_death
                recording = False
                result["recording"] = recorder.finish(keep)
                result["recording"]["dropped_before_run"] = early
                result["file"] = path.name if keep else None
                if args.no_death and clean:
                    results.append(result)
                    break
            results.append(result)
            (run.dir / "runs.json").write_text(json.dumps(results, indent=1))
            print(result, flush=True)
            seed = random.randrange(1, 1 << 30)
        (run.dir / "runs.json").write_text(json.dumps(results, indent=1))
        run.set(phase="done")
    except Exception as e:  # noqa: BLE001 - recorded in status
        run.set(phase="failed", error=repr(e))
        raise
    finally:
        if recording:
            recorder.finish(keep=False)
        stop(copy_info["job"], copy_info["pid"])
        run.set(th14_left=int(alive(copy_info["pid"])))


if __name__ == "__main__":
    main()
