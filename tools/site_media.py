"""Cuts the notes site's clips and pictures from a recorded full run (tools/train/view.py --record).

    .venv\\Scripts\\python tools/site_media.py --video runs/full-video/NAME.mp4 [--only s1]

Clips go to docs/media/NAME.mp4: 720p, looping parts of one run, with sound (the page starts them muted),
and their first frame to NAME.jpg, shown while the clip loads.
Pictures go to docs/media/NAME.jpg: the play area only. Times are seconds into the 2026-12-22 video, read
from when the boss's name is on screen; another video needs its own.

The clips are in git (about 350 MB, 2026-12-22). Git keeps every version, so only commit new ones when they
are final.
"""

import argparse
import subprocess
from pathlib import Path

import imageio_ffmpeg

REPO = Path(__file__).resolve().parent.parent
CLIPS = {  # name: (start, end)
    "s1-opening": (0.0, 40.5), "s1-midboss": (40.5, 59.5), "s1-second": (59.5, 91.5), "s1-boss": (95.0, 139.5),
    "s2-opening": (143.5, 180.0), "s2-midboss": (180.0, 203.0), "s2-second": (203.0, 257.0), "s2-boss": (261.0, 320.5),
    "s3-opening": (325.2, 376.0), "s3-midboss": (376.0, 400.0), "s3-second": (400.0, 464.0), "s3-boss": (467.5, 532.0),
    "s4-opening": (539.0, 621.5), "s4-midboss": (621.5, 642.0), "s4-second": (642.0, 712.0), "s4-boss": (717.5, 787.5),
    "s5-opening": (794.0, 872.5), "s5-midboss": (872.5, 893.0), "s5-second": (893.0, 963.0), "s5-boss": (967.0, 1050.0),
    "s6-opening": (1057.0, 1125.5), "s6-midboss": (1125.5, 1145.0), "s6-boss": (1152.5, 1339.5),
}
PICTURES = {  # each attack, in order: seconds; the pictures are NAME-1.jpg, NAME-2.jpg and so on
    "kind-aimed": (17.55,),
    "s1-midboss": (44.5, 54.7),
    "s1-boss": (100, 112.2, 119.5, 130),
    "s2-midboss": (186.5, 198),
    "s2-boss": (266.5, 274.7, 284.5, 294.5, 312.5),
    "s3-midboss": (380, 393),
    "s3-boss": (471.5, 482, 494, 504, 514, 529),
    "s4-midboss": (627, 638),
    "s4-boss": (726, 741, 747, 754, 766.5, 780),
    "s5-midboss": (878, 886.5),
    "s5-boss": (974, 984, 992, 1005, 1016, 1026, 1041.5),
    "s6-midboss": (1130, 1138.5),
    "s6-boss": (1159, 1174, 1186, 1205, 1216, 1230, 1240, 1262, 1306, 1322),
}
PLAY_AREA = "crop=768:896:64:32"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--video", required=True)
    parser.add_argument("--only", default="", help="only names starting with this")
    parser.add_argument("--pictures", action="store_true", help="only the pictures")
    parser.add_argument("--missing", action="store_true", help="leave clips that exist alone")
    args = parser.parse_args()
    out = REPO / "docs" / "media"
    out.mkdir(parents=True, exist_ok=True)
    ffmpeg = [imageio_ffmpeg.get_ffmpeg_exe(), "-y", "-loglevel", "error"]
    for name, at in [(f"{n}-{i}", t) for n, times in PICTURES.items() for i, t in enumerate(times, 1)]:
        if name.startswith(args.only):
            subprocess.run([*ffmpeg, "-ss", str(at), "-i", args.video, "-frames:v", "1", "-vf",
                            f"{PLAY_AREA},scale=480:-2:flags=lanczos", "-q:v", "3", str(out / f"{name}.jpg")], check=True)
    for name, (start, end) in CLIPS.items():
        if name.startswith(args.only) and not args.pictures and not (args.missing and (out / f"{name}.mp4").exists()):
            path = out / f"{name}.mp4"
            subprocess.run([*ffmpeg, "-ss", str(start), "-t", str(end - start), "-i", args.video, "-vf",
                            "scale=-2:720:flags=lanczos", "-c:v", "libx264", "-preset", "slow", "-crf", "30",
                            "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "96k", "-movflags", "+faststart", str(path)],
                           check=True)
            subprocess.run([*ffmpeg, "-i", str(path), "-frames:v", "1", "-q:v", "4", str(out / f"{name}.jpg")], check=True)
            print(name, f"{end - start:.0f} s, {path.stat().st_size / 1e6:.1f} MB", flush=True)


if __name__ == "__main__":
    main()
