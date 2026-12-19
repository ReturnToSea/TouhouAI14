"""A Python copy of the game's bullet update, checked against recorded bullets.

The audit's recorder (`audit.py run --record`, native/audit.c "Recorder") writes whole bullets at
random moments and where each one really was for the next 30 frames. This script runs its own copy
of the game's per-frame bullet update (read from the code: docs/notes/audit.md, "Bullet movement")
on each recorded bullet and compares. A rule counts as right only when every bullet it touches is
predicted within 0.01 px at every frame ahead.

Arithmetic is done in single precision (numpy float32) where the game uses it, so results should
match the game to the last bit or nearly.

    python tools/train/bullet_rules.py check --record runs/<copy job>/hook.log.record [--aim-player now|next]
"""
import argparse
import collections
import math
import struct
import sys
from pathlib import Path

import numpy as np

F = np.float32
PI = F(3.1415927410125732)
TWO_PI = F(6.2831854820251465)
HALF_PI = F(1.5707963705062866)
TOL = 0.01

# Record file (native/audit.c, "Recorder").
STRIDE = 0x13F4
SPRITE = 0x80
HEAD = struct.Struct("<4s3i3fi")
ROW = struct.Struct("<7i10fI2fi")
ROW_FIELDS = ("present", "state", "flags", "effects", "timer", "age", "queue_next",
              "x", "y", "z", "vx", "vy", "vz", "speed", "angle", "scale", "width", "sprite", "sprite_w", "sprite_h",
              "grace")


def read_record(path):
    data = Path(path).read_bytes()
    pos, out = 0, []
    while pos + HEAD.size <= len(data):
        tag, a, b, c, px, py, gs, act = HEAD.unpack_from(data, pos)
        pos += HEAD.size
        if tag == b"SNAP":
            if pos + c * (4 + STRIDE + SPRITE) > len(data):
                break
            snap = {"stage": a, "frame": b, "player": [(px, py)], "speed": [gs], "action": [act], "bullets": [],
                    "rows": []}
            for _ in range(c):
                ptr = struct.unpack_from("<I", data, pos)[0]
                snap["bullets"].append({"ptr": ptr, "raw": data[pos + 4:pos + 4 + STRIDE],
                                        "sprite": data[pos + 4 + STRIDE:pos + 4 + STRIDE + SPRITE]})
                pos += 4 + STRIDE + SPRITE
            out.append(snap)
        elif tag == b"FRAM":
            if pos + c * ROW.size > len(data):
                break
            snap = out[-1]
            snap["player"].append((px, py))
            snap["speed"].append(gs)
            snap["action"].append(act)
            snap["rows"].append([dict(zip(ROW_FIELDS, ROW.unpack_from(data, pos + i * ROW.size))) for i in range(c)])
            pos += c * ROW.size
        else:
            raise ValueError(f"bad tag {tag!r} at byte {pos}")
    return out


class Unmodelled(Exception):
    """The bullet reached something the copy doesn't do (yet)."""


def norm(a):
    """The game's angle wrap (0x407170 and copies): into -pi..pi, at most 33 steps each way."""
    a = F(a)
    n = 0
    while a > PI:
        a = F(a - TWO_PI)
        n += 1
        if n > 33:
            break
    while a < -PI:
        a = F(a + TWO_PI)
        n += 1
        if n > 33:
            break
    return a


def polar(angle, length):
    """0x41bf40: (cos, sin)(angle) x length, in x87 then stored as floats."""
    a, s = float(F(angle)), float(F(length))
    return F(math.cos(a) * s), F(math.sin(a) * s)


class Timer:
    """The game's frame counter (prev, cur, float, rate pointer): steps by 1 at normal game speed."""

    def __init__(self, raw, off):
        self.prev, self.cur = struct.unpack_from("<ii", raw, off)
        self.f = F(struct.unpack_from("<f", raw, off + 8)[0])

    def reset(self, n=0):
        self.cur, self.f, self.prev = n, F(n), n - 1

    def up(self):
        self.prev = self.cur
        self.f = F(self.f + F(1.0))
        self.cur += 1

    def down(self):
        self.prev = self.cur
        self.f = F(self.f - F(1.0))
        self.cur = int(self.f)


class Bullet:
    def __init__(self, raw, sprite):
        self.raw = raw
        i = lambda o: struct.unpack_from("<i", raw, o)[0]
        f = lambda o: F(struct.unpack_from("<f", raw, o)[0])
        self.i, self.f = i, f
        self.x, self.y, self.z = f(0xBC0), f(0xBC4), f(0xBC8)
        self.vx, self.vy, self.vz = f(0xBCC), f(0xBD0), f(0xBD4)
        self.speed, self.angle = f(0xBD8), f(0xBDC)
        self.flags = i(0x20) & 0xFFFFFFFF
        self.effects = i(0xC04) & 0xFFFFFFFF
        self.state = struct.unpack_from("<H", raw, 0xC0E)[0]
        self.timer = i(0x13C4)
        self.hit_keep = i(0x24)
        self.grace = i(0xBFC)
        self.queue_next = i(0xC20)
        self.queue = [raw[0xC28 + 0x2C * k:0xC28 + 0x2C * (k + 1)] for k in range(18)]
        self.scale = f(0x13BC)
        self.scale_start, self.scale_end = f(0x138C), f(0x1390)
        self.scale_timer = Timer(raw, 0x13A0)
        self.scale_limit, self.scale_mode = i(0x13B4), i(0x13B8)
        self.has_sprite = i(0x54) != 0
        self.sprite_w = F(struct.unpack_from("<f", sprite, 0x34)[0])
        self.sprite_h = F(struct.unpack_from("<f", sprite, 0x38)[0])
        # 0x1 burst
        self.burst = Timer(raw, 0xF40)
        # 0x4 acceleration
        self.acc = Timer(raw, 0xF88)
        self.acc_speed, self.acc_limit = f(0xF9C), i(0xFBC)
        self.acc_vec = (f(0xFB0), f(0xFB4), f(0xFB8))
        # 0x200000 second acceleration
        self.acc2 = Timer(raw, 0x1210)
        self.acc2_speed, self.acc2_limit = f(0x1224), i(0x1244)
        self.acc2_vec = (f(0x1238), f(0x123C), f(0x1240))
        # 0x8 turn
        self.turn = Timer(raw, 0xFD0)
        self.turn_speed, self.turn_rate, self.turn_limit = f(0xFE4), f(0xFE8), i(0x1004)
        # 0x10 stop and turn
        self.stop = Timer(raw, 0x1018)
        self.stop_speed, self.stop_offset = f(0x102C), f(0x1030)
        self.stop_wait, self.stop_max, self.stop_count, self.stop_mode = i(0x104C), i(0x1050), i(0x1054), i(0x1058)
        # 0x800000 stored place, angle, speed
        self.stored_speed, self.stored_angle = f(0x12B4), f(0x12B8)
        self.stored_x, self.stored_y = f(0x12BC), f(0x12C0)
        # 0x80000000 wait, 0x4000000 frozen wait
        self.wait = Timer(raw, 0x10A8)
        self.freeze = Timer(raw, 0x12E8)
        # 0x1000 wrap
        self.wrap_count, self.wrap_max, self.wrap_sides = i(0x1124), i(0x1128), i(0x112C)
        # 0x100 kept on screen
        self.keep = Timer(raw, 0x1258)
        self.keep_mode = i(0x128C)
        self.gone = None  # why it was removed, once it is
        self.used = set()  # rules this bullet went through, for the report

    # --- aiming and the queue (0x418140) ---

    def aim(self, player, x=None, y=None):
        """0x44ee00: the angle from (x, y) (default the bullet) to the player."""
        x = self.x if x is None else x
        y = self.y if y is None else y
        dy, dx = F(F(player[1]) - y), F(F(player[0]) - x)
        if dy == 0 and dx == 0:
            return HALF_PI
        return F(math.atan2(float(dy), float(dx)))

    def entry_angle(self, e_angle, e_offset, player):
        """Angle argument of a queue entry: own (<= -990), aimed plus offset (>= 990), else fixed."""
        if e_angle <= F(-990.0):
            return self.angle
        if e_angle >= F(990.0):
            self.used.add("aimed")
            return norm(F(self.aim(player) + e_offset))
        return norm(e_angle)

    def run_queue(self, player):
        while self.queue_next < 18:
            e = self.queue[self.queue_next]
            ef = struct.unpack_from("<4f", e, 0)
            ei = struct.unpack_from("<4i", e, 0x10)
            kind = struct.unpack_from("<I", e, 0x20)[0]
            force = struct.unpack_from("<i", e, 0x24)[0]
            if kind == 0:
                return
            if force == 0 and self.effects & 0xFFFFFEFF:
                return
            if self.effects & kind:
                return
            ef = [F(v) for v in ef]
            self.used.add(f"queue 0x{kind:x}")
            if kind == 0x1:
                self.effects |= 0x1
                self.burst.reset(0)
            elif kind == 0x2:
                self.state = 2
                self.x = F(self.x - F(self.vx * F(4.0)))
                self.y = F(self.y - F(self.vy * F(4.0)))
                self.z = F(self.z - F(self.vz * F(4.0)))
                self.respawned = True
            elif kind == 0x4:
                self.effects |= 0x4
                self.acc_speed = ef[0]
                angle = self.entry_angle(ef[1], ef[2], player)
                self.acc.reset(0)
                self.acc_limit = ei[0]
                vx, vy = polar(angle, self.acc_speed)
                self.acc_vec = (vx, vy, self.acc_vec[2])
            elif kind == 0x8:
                self.effects |= 0x8
                self.turn_speed, self.turn_rate = ef[0], ef[1]
                self.turn.reset(0)
                self.turn_limit = ei[0]
            elif kind == 0x10:
                self.effects |= 0x10
                mode = ei[2]
                if mode == 0:
                    if ef[0] <= F(-990.0):
                        off = self.angle
                    elif ef[0] >= F(990.0):
                        off = norm(self.aim(player))  # 0x4183fb: aimed, no offset added
                        self.used.add("aimed")
                    else:
                        off = norm(ef[0])
                elif mode in (1, 4):
                    off = ef[0]
                elif mode == 2:
                    off = norm(F(self.aim(player, self.stored_x, self.stored_y) + ef[0]))
                elif mode == 3:
                    off = norm(F(self.stored_angle + ef[0]))
                else:
                    raise Unmodelled(f"queue 0x10 mode {mode} (random)")
                self.stop_offset = off
                self.stop_speed = ef[1] if ef[1] > F(-999.0) else self.speed
                self.stop.reset(0)
                self.stop_wait, self.stop_max, self.stop_count, self.stop_mode = ei[0], ei[1], 0, mode
            elif kind in (0x20, 0x100000, 0x800, 0x2000000, 0x8000, 0x80, 0x200):
                if kind == 0x80:
                    self.hit_keep = ei[0]
                if kind == 0x200:
                    self.used.add("type change")  # hitbox and sprite change; position unaffected
                    if not ei[1] & 0x8000:
                        pass
            elif kind == 0x100:
                self.effects |= 0x100
                self.keep.reset(ei[0])
                self.keep_mode = ei[1]
            elif kind == 0x400:
                self.gone = "removed by its queue (0x400)"
                self.queue_next += 1
                return
            elif kind == 0x1000:
                self.effects |= 0x1000
                self.wrap_max, self.wrap_count, self.wrap_sides = ei[0], 0, ei[1]
            elif kind == 0x2000:
                nxt = self.queue[self.queue_next + 1] if self.queue_next + 1 < 18 else bytes(0x2C)
                self.queue_next += 2
                if struct.unpack_from("<i", nxt, 0x18)[0]:
                    self.gone = "split (0x2000)"
                    return
                continue
            elif kind == 0x10000:
                self.queue_next = ei[0]
                continue
            elif kind == 0x200000:
                self.effects |= 0x200000
                self.acc2_speed = F(F(ef[0] - self.speed) / F(ei[0]))
                angle = self.entry_angle(ef[1], ef[2], player)
                self.acc2.reset(0)
                self.acc2_limit = ei[0]
                vx, vy = polar(angle, self.acc2_speed)
                self.acc2_vec = (vx, vy, self.acc2_vec[2])
            elif kind == 0x400000:
                self.effects |= 0x400000
                self.scale_start, self.scale_end = ef[0], ef[1]
                self.scale_limit, self.scale_mode = ei[0], ei[1]
                self.scale_timer.reset(0)
                self.flags |= 0x40
            elif kind == 0x800000:
                self.stored_x, self.stored_y = self.x, self.y
                self.stored_angle, self.stored_speed = self.angle, self.speed
            elif kind == 0x4000000:
                if ei[0] > 0:
                    self.effects |= 0x4000000
                    self.freeze.reset(ei[0])
            elif kind == 0x80000000:
                if ei[0] > 0:
                    self.effects |= 0x80000000
                    self.wait.reset(ei[0])
            else:
                raise Unmodelled(f"queue entry 0x{kind:x}")
            self.queue_next += 1

    # --- the movement effects ---

    def do_burst(self):
        if self.burst.cur > 16:
            self.effects ^= 0x1
            return 1
        s = F(F(F(5.0) - F(F(self.burst.f * F(5.0)) * F(0.0625))) + self.speed)
        self.vx, self.vy = polar(self.angle, s)
        self.burst.up()
        return 0

    def do_accel(self, timer, speed, limit, vec, bit):
        """0x4 (0x419560) and 0x200000 (0x419780). Only 0x4 sets the speed from the new velocity;
        0x200000 keeps speed + its step (measured: the game's speed field goes up exactly by it)."""
        if timer.cur >= limit:
            self.effects &= ~bit
            return 1
        self.speed = F(F(speed) + self.speed)
        self.vx = F(self.vx + vec[0])
        self.vy = F(self.vy + vec[1])
        self.vz = F(self.vz + vec[2])
        eps = F(9.999999747378752e-05)
        if abs(self.vx) > eps or abs(self.vy) > eps:
            self.angle = norm(F(math.atan2(float(self.vy), float(self.vx))))
            if bit == 0x4:
                self.speed = F(math.sqrt(float(F(F(self.vx * self.vx) + F(self.vy * self.vy)))))
        timer.up()
        return 0

    def do_scale(self):
        """0x400000 before the update (0x414140, mode 0 = linear): the hitbox scale eases from start to
        end over `limit` frames; at the end the effect clears, and flag 0x40 too if the scale is 1."""
        if self.scale_limit > 0:
            self.scale_timer.up()
            if self.scale_timer.cur >= self.scale_limit:
                self.scale_timer.reset(self.scale_limit)
                self.scale_limit = 0
                value = self.scale_start if self.scale_mode in (7, 0x11) else self.scale_end
            else:
                if self.scale_mode != 0:
                    raise Unmodelled(f"hitbox scale mode {self.scale_mode}")
                frac = F(self.scale_timer.f / F(self.scale_limit))
                value = F(F(F(self.scale_end - self.scale_start) * frac) + self.scale_start)
        elif self.scale_limit == 0:
            value = self.scale_start if self.scale_mode in (7, 0x11) else self.scale_end
        else:
            raise Unmodelled("hitbox scale with a negative length")
        self.scale = value
        if self.scale_limit == 0:
            self.effects &= ~0x400000
            if value == F(1.0):
                self.flags &= ~0x40

    def do_turn(self):
        if self.turn.cur >= self.turn_limit:
            self.effects &= ~0x8
            return 1
        self.angle = norm(norm(F(F(self.turn_rate) + self.angle)))
        self.speed = F(self.turn_speed + self.speed)
        self.vx, self.vy = polar(self.angle, self.speed)
        self.turn.up()
        return 0

    def do_stop(self, player):
        if self.stop.cur >= self.stop_wait:
            self.stop_count += 1
            m = self.stop_mode
            if m in (0, 5):
                a = F(self.angle + self.stop_offset)
            elif m in (1, 6):
                self.used.add("aimed")
                a = F(self.aim(player) + self.stop_offset)
            elif m == 2:
                a = F(self.aim(player, self.stored_x, self.stored_y) + self.stop_offset)
            elif m == 3:
                a = F(self.stored_angle + self.stop_offset)
            elif m == 4:
                a = self.stop_offset
            else:
                raise Unmodelled(f"0x10 mode {m}")
            self.angle = norm(a)
            self.speed = self.stop_speed
            self.stop.reset(0)
            if self.stop_count >= self.stop_max:
                self.vx, self.vy = polar(self.angle, self.speed)
                self.effects &= ~0x10
                return 1
            s = self.speed
        else:
            s = F(self.speed - F(F(self.stop.f * self.speed) / F(self.stop_wait)))
        self.vx, self.vy = polar(self.angle, s)
        self.stop.up()
        return 0

    def do_keep(self):
        self.keep.down()
        if self.keep_mode:
            raise Unmodelled("0x100 with a mode")
        return 0  # not read past here: the flag's end isn't modelled yet

    # --- one frame (0x416700) ---

    def update(self, player, aim_player):
        self.used.add("frame")
        if self.effects & 0x400000:
            self.used.add("hitbox scale")
            self.do_scale()
        if self.state == 2:
            self.x = F(self.x + F(F(self.vx * F(1.0)) * F(0.5)))
            self.y = F(self.y + F(F(self.vy * F(1.0)) * F(0.5)))
            self.z = F(self.z + F(F(self.vz * F(1.0)) * F(0.5)))
            if not self.spawn_ends_now():
                self.after_move()
                return
            self.state = 1
            self.used.add("spawn ends")
        elif self.state != 1:
            raise Unmodelled(f"state {self.state}")
        while True:
            if not self.effects & 0x4000000:
                self.run_queue(aim_player)
                if self.gone:
                    return
            if self.effects == 0:
                break
            for bit in (0x1, 0x4, 0x8, 0x10, 0x100, 0x1000, 0x200000, 0x400000, 0x4000000, 0x80000000):
                if self.effects & bit:
                    self.used.add(f"effect 0x{bit:x}")
            done = 0
            if self.effects & 0x1:
                done += self.do_burst()
            if self.effects & 0x4:
                done += self.do_accel(self.acc, self.acc_speed, self.acc_limit, self.acc_vec, 0x4)
            if self.effects & 0x200000:
                done += self.do_accel(self.acc2, self.acc2_speed, self.acc2_limit, self.acc2_vec, 0x200000)
            if self.effects & 0x8:
                done += self.do_turn()
            if self.effects & 0x10:
                done += self.do_stop(aim_player)
            for bit in (0x40, 0x20000, 0x80000):
                if self.effects & bit:
                    raise Unmodelled(f"effect 0x{bit:x}")
            if self.effects & 0x100:
                done += self.do_keep()
            if self.effects & 0x80000000:
                if self.wait.cur <= 0:
                    self.effects ^= 0x80000000
                    done += 1
                else:
                    self.wait.down()
            if self.effects & 0x4000000:
                if self.freeze.cur <= 0:
                    self.flags &= ~0x200
                    self.effects ^= 0x4000000
                    done += 1
                else:
                    self.flags |= 0x200
                    self.freeze.down()
            if self.hit_keep:
                self.hit_keep -= 1
            if not done:
                break
        if not self.flags & 0x200:
            self.x = F(self.x + F(self.vx * F(1.0)))
            self.y = F(self.y + F(self.vy * F(1.0)))
            self.z = F(self.z + F(self.vz * F(1.0)))
        self.after_move()

    def spawn_ends_now(self):
        """The game switches to flying when its sprite says so (+0x4d4), which this copy can't see.
        Measured: a new bullet flies on the update that starts with its timer at 14; one sent back to
        spawning by its queue (0x2) flies again on the very next update."""
        return getattr(self, "respawned", False) or self.timer + 1 >= 15

    def after_move(self):
        """0x416c40: wrap (0x1000), then removal off screen unless 0x100 or the grace count."""
        if self.has_sprite:
            if self.effects & 0x1000:
                self.used.add("wrap")
                self.do_wrap()
            if not self.effects & 0x100 and self.grace < 1:
                hx = F(F(self.sprite_h * self.scale) * F(0.5))
                hy = F(F(self.sprite_w * self.scale) * F(0.5))
                if (F(self.x + hx) <= F(-192.0) or F(self.x - hx) >= F(192.0) or F(self.y + hy) <= F(-64.0)
                        or F(self.y - hy) >= F(448.0)):
                    self.gone = "off screen"
                    return
        if self.hit_keep:
            self.hit_keep -= 1
        if self.grace > 0:
            self.grace -= 1
        self.timer += 1

    def do_wrap(self):
        hx = F(self.sprite_h * F(0.5))
        hy = F(self.sprite_w * F(0.5))
        if (F(-192.0) < F(self.x + hx) and F(self.x - hx) < F(192.0) and F(0.0) < F(self.y + hy)
                and F(self.y - hy) < F(448.0)):
            return 0
        s = self.wrap_sides
        if s & 1 and self.y < 0:
            self.y = F(F(self.sprite_w + F(448.0)) + self.y)
        elif s & 2 and self.y > F(448.0):
            self.y = F(self.y - F(self.sprite_w + F(448.0)))
        elif s & 4 and self.x < F(-192.0):
            self.x = F(F(self.sprite_h + F(384.0)) + self.x)
        elif s & 8 and self.x > F(192.0):
            self.x = F(self.x - F(self.sprite_h + F(384.0)))
        else:
            return 0
        self.wrap_count += 1
        if self.wrap_count >= self.wrap_max:
            self.effects ^= 0x1000
            return 1
        return 0


def check(args):
    snaps = read_record(args.record)
    stats = collections.defaultdict(lambda: collections.Counter())
    worst = collections.defaultdict(float)
    examples = []
    unmodelled = collections.Counter()
    per_key = collections.Counter()
    for s in snaps:
        for k, rb in enumerate(s["bullets"]):
            b = Bullet(rb["raw"], rb["sprite"])
            age0 = struct.unpack_from("<i", rb["raw"], 0x13D8)[0]
            if b.state not in (1, 2):
                continue
            seen_effects = b.effects
            first_bad = None
            for t in range(1, len(s["rows"]) + 1):
                row = s["rows"][t - 1][k]
                real_there = row["present"] and row["age"] == age0 + t and row["state"] in (1, 2)
                if row["present"] and row["age"] == age0 + t and row["state"] == 3:
                    break  # hit the player: left out
                aim_player = s["player"][t - 1] if args.aim_player == "now" else s["player"][t]
                if args.sprite == "recorded" and t > 1:
                    # The sprite is the game's animation, which this copy doesn't run: its size as the
                    # game had it at the end of the frame before (the off-screen test comes before the
                    # animation's step).
                    prev = s["rows"][t - 2][k]
                    b.sprite_w, b.sprite_h = F(prev["sprite_w"]), F(prev["sprite_h"])
                try:
                    if not b.gone:
                        b.update(s["player"][t - 1], aim_player)
                except Unmodelled as e:
                    unmodelled[(s["stage"], str(e))] += 1
                    break
                seen_effects |= row["effects"] & 0xFFFFFFFF if real_there else 0
                key = (s["stage"], ",".join(sorted(b.used - {"frame"})) or "plain")
                cleared = row["present"] and row["age"] == age0 + t and row["state"] == 4
                if cleared and not b.gone:
                    stats[key]["cleared"] += 1  # cancelled by the game (a bullet clear): left out
                    break
                if b.gone or not real_there:
                    if bool(b.gone) != (not real_there):
                        stats[key]["removal wrong"] += 1
                        if len(examples) < args.examples and per_key[key] < 3:
                            per_key[key] += 1
                            examples.append((s["stage"], s["frame"], k, t, f"predicted gone: {b.gone}",
                                             f"real present {row['present']} state {row['state']} age {row['age']}"
                                             f" (expected {age0 + t}); pred ({float(b.x):.2f},{float(b.y):.2f})"
                                             f" real ({row['x']:.2f},{row['y']:.2f})"))
                    else:
                        stats[key]["removal right"] += 1
                    break
                err = math.hypot(float(b.x) - row["x"], float(b.y) - row["y"])
                stats[key]["checks"] += 1
                if abs(float(b.scale) - row["scale"]) > 1e-5 or bool(b.flags & 0x40) != bool(row["flags"] & 0x40):
                    stats[key]["scale wrong"] += 1
                if err > TOL:
                    stats[key]["over"] += 1
                    if first_bad is None:
                        first_bad = t
                        if len(examples) < args.examples and per_key[key] < 3:
                            per_key[key] += 1
                            examples.append((s["stage"], s["frame"], k, t, f"error {err:.4f}",
                                             f"pred ({float(b.x):.3f},{float(b.y):.3f}) real ({row['x']:.3f},"
                                             f"{row['y']:.3f}) state {row['state']} eff 0x{row['effects'] & 0xFFFFFFFF:x}"
                                             f" used {sorted(b.used - {'frame'})}"))
                worst[key] = max(worst[key], err)
    print(f"{len(snaps)} recordings, {sum(len(s['bullets']) for s in snaps)} bullets; aim at the player "
          f"{args.aim_player}")
    print("\nby stage and the rules a bullet went through: checks, over 0.01 px, worst, removal right/wrong,"
          " cleared by the game (left out), hitbox scale wrong")
    for key in sorted(stats):
        c = stats[key]
        print(f"  stage {key[0]} {key[1][:90]:90s} {c['checks']:7d} {c['over']:6d} {worst[key]:9.4f}"
              f"  {c['removal right']:5d}/{c['removal wrong']:<5d} {c['cleared']:5d} {c['scale wrong']:5d}")
    print("\nnot modelled (stage, what): bullets")
    for (st, what), n in sorted(unmodelled.items()):
        print(f"  stage {st}: {what}: {n}")
    print("\nexamples (stage, recording frame, bullet, frames ahead, what):")
    for e in examples:
        print("  ", *e)


def show(args):
    """One recorded bullet, frame by frame: the copy's prediction against the game."""
    snaps = read_record(args.record)
    s = next(x for x in snaps if x["frame"] == args.frame and x["stage"] == args.stage)
    rb = s["bullets"][args.bullet]
    b = Bullet(rb["raw"], rb["sprite"])
    sp = struct.unpack_from("<16f", rb["sprite"], 0)
    print(f"stage {s['stage']} frame {s['frame']} bullet {args.bullet}: state {b.state} flags 0x{b.flags:x} effects "
          f"0x{b.effects:x} timer {b.timer} grace {b.grace} scale {float(b.scale)} queue next {b.queue_next}")
    print("  sprite floats:", " ".join(f"{v:.4g}" for v in sp))
    for k, e in enumerate(b.queue):
        kind = struct.unpack_from("<I", e, 0x20)[0]
        if kind:
            print(f"  entry {k}: 0x{kind:x} f {[round(v, 4) for v in struct.unpack_from('<4f', e, 0)]} "
                  f"i {list(struct.unpack_from('<4i', e, 0x10))} force {struct.unpack_from('<i', e, 0x24)[0]}")
    for t in range(1, len(s["rows"]) + 1):
        row = s["rows"][t - 1][args.bullet]
        if t > 1:
            prev = s["rows"][t - 2][args.bullet]
            b.sprite_w, b.sprite_h = F(prev["sprite_w"]), F(prev["sprite_h"])
        try:
            if not b.gone:
                b.update(s["player"][t - 1], s["player"][t])
        except Unmodelled as e:
            print("  unmodelled:", e)
            break
        print(f"  t={t:2d} pred ({float(b.x):9.3f},{float(b.y):9.3f}) v ({float(b.vx):7.3f},{float(b.vy):7.3f}) "
              f"st {b.state} eff 0x{b.effects:x} gone {b.gone} | real ({row['x']:9.3f},{row['y']:9.3f}) "
              f"v ({row['vx']:7.3f},{row['vy']:7.3f}) st {row['state']} eff 0x{row['effects'] & 0xFFFFFFFF:x} "
              f"present {row['present']} age {row['age']} scale {row['scale']:.3f} flags 0x{row['flags'] & 0xFFFFFFFF:x}")


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest="command", required=True)
    c = sub.add_parser("check")
    c.add_argument("--record", required=True)
    c.add_argument("--aim-player", choices=("now", "next"), default="next",
                   help="the player's place used for aiming during an update: recorded before it, or after")
    c.add_argument("--examples", type=int, default=40)
    c.add_argument("--sprite", choices=("recorded", "first"), default="recorded",
                   help="sprite size for wrap and off-screen removal: as the game had it each frame, or the one "
                        "at the start of the prediction throughout")
    w = sub.add_parser("show")
    w.add_argument("--record", required=True)
    w.add_argument("--stage", type=int, required=True)
    w.add_argument("--frame", type=int, required=True)
    w.add_argument("--bullet", type=int, required=True)
    args = p.parse_args()
    check(args) if args.command == "check" else show(args)


if __name__ == "__main__":
    sys.exit(main())
