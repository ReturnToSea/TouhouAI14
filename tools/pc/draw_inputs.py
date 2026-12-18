"""Draws an inputs dump (from check_inputs.py) onto the screenshot of the same frame.

    .venv\\Scripts\\python tools/pc/draw_inputs.py DUMP SHOT.png OUT.png

Drawn from the numbers the AI receives, converted back to game positions:
- the player (green cross) and its hitbox;
- the bullets in the list, ringed by rank (red: 1-8, orange: 9-24, yellow: the rest), with a line
  showing where each will be in 10 frames;
- lasers (magenta lines), enemies (blue boxes, with HP), the boss (big purple box, with its numbers),
  items (cyan squares);
- look-ahead: a line from the player in each of the 8 directions, as long as the move stays safe,
  green when safe for all 30 frames, red when soon; unfocused moves solid, focused moves thin;
- the count of every bullet per direction and band, as text.
"""

import math
import struct
import sys

from PIL import Image, ImageDraw

HEADER = struct.Struct("<4I2I3f10i")
MAGIC = 0x53424F54
POS = 200.0  # inputs give positions / 200
GAME_W, GAME_H = 1280, 960  # the game's own window area
DIRS = [(0, 0), (0, -1), (0, 1), (-1, 0), (1, 0), (-0.7071, -0.7071), (0.7071, -0.7071), (-0.7071, 0.7071), (0.7071, 0.7071)]


def main():
    dump, shot, out_path = sys.argv[1:4]
    data = open(dump, "rb").read()
    h = HEADER.unpack_from(data)
    magic, version, frame, total, bullet_count, flags, px, py, pr = h[:9]
    player, section, bullets, summary, lookahead, lasers, enemies, boss, items, grid = h[9:]
    assert magic == MAGIC, "not an inputs dump"
    v = struct.unpack_from(f"<{total}f", data, HEADER.size)

    img = Image.open(shot).convert("RGB")
    # The screenshot includes the window frame: borders left and right, the title bar on top.
    border = (img.width - GAME_W) // 2
    top = img.height - GAME_H - border
    scale = 2.0

    def screen(x, y):
        return (x + 224) * scale + border, (y + 16) * scale + top

    def rel(dx, dy):
        return screen(px + dx * POS, py + dy * POS)

    d = ImageDraw.Draw(img)
    sx, sy = screen(px, py)
    d.line([sx - 12, sy, sx + 12, sy], fill=(0, 255, 0), width=2)
    d.line([sx, sy - 12, sx, sy + 12], fill=(0, 255, 0), width=2)
    d.ellipse([sx - pr * scale, sy - pr * scale, sx + pr * scale, sy + pr * scale], outline=(0, 255, 0))

    shown = 0
    for i in range(bullet_count):
        bx, by, vx, vy, radius, present = v[bullets + i * 6: bullets + i * 6 + 6]
        if not present:
            break
        shown += 1
        cx, cy = rel(bx, by)
        r = max(radius * 16 * scale, 3)
        color = (255, 0, 0) if i < 8 else ((255, 140, 0) if i < 24 else (255, 255, 0))
        d.ellipse([cx - r - 2, cy - r - 2, cx + r + 2, cy + r + 2], outline=color, width=2)
        ex, ey = cx + vx * 8 * 10 * scale, cy + vy * 8 * 10 * scale
        d.line([cx, cy, ex, ey], fill=color, width=1)

    for i in range(8):
        lx, ly, cos_a, sin_a, length, width, present = v[lasers + i * 7: lasers + i * 7 + 7]
        if not present:
            break
        x0, y0 = rel(lx, ly)
        x1, y1 = x0 + cos_a * length * 400 * scale, y0 + sin_a * length * 400 * scale
        d.line([x0, y0, x1, y1], fill=(255, 0, 255), width=max(int(width * 32 * scale / 2), 2))

    # Enemy rows were 4 values (x, y, hp, present) and became 6 (plus velocity) on 2026-12-18.
    per_enemy = (boss - enemies) // 16
    for i in range(16):
        row = v[enemies + i * per_enemy: enemies + (i + 1) * per_enemy]
        ex, ey, hp, present = row[:4]
        if not present:
            break
        cx, cy = rel(ex, ey)
        d.rectangle([cx - 14, cy - 14, cx + 14, cy + 14], outline=(60, 120, 255), width=2)
        d.text((cx + 16, cy - 8), f"{hp:.2f}", fill=(60, 120, 255))
        if per_enemy >= 6:  # velocity, drawn as 10 frames of movement
            d.line([cx, cy, cx + row[4] * 8 * 10 * scale, cy + row[5] * 8 * 10 * scale], fill=(60, 120, 255), width=2)

    b = v[boss: items]
    if b[0]:
        cx, cy = rel(b[1], b[2])
        d.rectangle([cx - 30, cy - 30, cx + 30, cy + 30], outline=(180, 60, 255), width=3)
        d.text((cx + 34, cy - 20), f"hp {b[3]:.2f} time {b[4]:.2f}\nspell {b[5]:.0f} invuln {b[6]:.0f} phase {b[7]:.0f}",
               fill=(220, 160, 255))
        if len(b) >= 10:
            d.line([cx, cy, cx + b[8] * 8 * 10 * scale, cy + b[9] * 8 * 10 * scale], fill=(180, 60, 255), width=3)

    for i in range(8):
        ix, iy, present = v[items + i * 3: items + i * 3 + 3]
        if not present:
            break
        cx, cy = rel(ix, iy)
        d.rectangle([cx - 13, cy - 13, cx + 13, cy + 13], outline=(0, 255, 255), width=3)

    la = v[lookahead: lookahead + 18]
    for a in range(1, 18):
        if a == 9:
            continue
        dx, dy = DIRS[a % 9]
        speed = 2.0 if a >= 9 else 4.5
        safe = la[a] * 30 if la[a] < 1 else 30
        # Where the move would take the player, kept inside the area it can move in.
        ex = min(max(px + dx * speed * safe, -184), 184)
        ey = min(max(py + dy * speed * safe, 32), 432)
        t = la[a]
        color = (int(255 * (1 - t)), int(255 * t), 0)
        d.line([sx, sy, *screen(ex, ey)], fill=color, width=1 if a >= 9 else 4)

    s = v[summary: summary + 24]
    names = ["left", "up-left", "up", "up-right", "right", "down-right", "down", "down-left"]
    lines = [f"frame {frame}  bullets listed {shown}  section {v[section:section + 4].index(1.0) if 1.0 in v[section:section + 4] else '-'}",
             f"stay: fast {la[0]:.2f} focused {la[9]:.2f}",
             "count of every bullet (near / mid / far, 0.5 = 4 bullets):"]
    for k in range(8):
        lines.append(f"  {names[k]:10} {s[k * 3]:.2f} {s[k * 3 + 1]:.2f} {s[k * 3 + 2]:.2f}")
    lines.append(f"player x {v[player]:.2f} y {v[player + 1]:.2f} focus {v[player + 2]:.0f} "
                 f"invincible {v[player + 3]:.2f} power {v[player + 4]:.2f} normal {v[player + 5]:.0f}")
    d.rectangle([border + 900, top + 10, border + 1275, top + 30 + 14 * len(lines)], fill=(0, 0, 0))
    d.multiline_text((border + 905, top + 15), "\n".join(lines), fill=(255, 255, 255), spacing=3)
    img.save(out_path)
    print(f"wrote {out_path}: {shown} bullets listed")


if __name__ == "__main__":
    main()
