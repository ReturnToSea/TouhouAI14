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
H = 30
# native/observe.h ObsAuditPath: dx, dy, radius (31 floats each), tests, alive (31 bytes each), aimed,
# then tx, ty (31 floats each: where its last test in each frame is)
LOOK = struct.Struct(f"<{H + 1}f{H + 1}f{H + 1}f{H + 1}B{H + 1}B2xi{H + 1}f{H + 1}f")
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
            if pos + c * (4 + STRIDE + SPRITE + LOOK.size) > len(data):
                break
            snap = {"stage": a, "frame": b, "player": [(px, py)], "speed": [gs], "action": [act], "bullets": [],
                    "rows": []}
            for _ in range(c):
                ptr = struct.unpack_from("<I", data, pos)[0]
                v = LOOK.unpack_from(data, pos + 4 + STRIDE + SPRITE)
                n = H + 1
                look = {"dx": v[0:n], "dy": v[n:2 * n], "radius": v[2 * n:3 * n], "tests": v[3 * n:4 * n],
                        "alive": v[4 * n:5 * n], "aimed": v[5 * n], "tx": v[5 * n + 1:6 * n + 1],
                        "ty": v[6 * n + 1:7 * n + 1]}
                snap["bullets"].append({"ptr": ptr, "raw": data[pos + 4:pos + 4 + STRIDE],
                                        "sprite": data[pos + 4 + STRIDE:pos + 4 + STRIDE + SPRITE], "look": look})
                pos += 4 + STRIDE + SPRITE + LOOK.size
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


# --- the bullet's animation (the game's interpreter 0x46fe50, the instructions bullet scripts use) ---

ANM_TYPE_TABLE = 0x4D1E90
# Instructions that only change how the bullet is drawn: they never move the script, its clock, its
# sprite or its variables (read from their handlers). Types 0 and 5 (a label) do nothing at all.
ANM_DRAW_ONLY = {0, 5, 302, 303, 304, 401, 402, 403, 409, 412, 415, 424, 436}


class AnmData:
    """The game's animation data the recorded bullets use (<record>.anm, written by native/audit.c)."""

    def __init__(self, path):
        d = open(path, "rb").read()
        self.scripts, self.sprites, self.script_tables, self.types = {}, {}, {}, b""
        pos = 0
        while pos + 16 <= len(d):
            tag, a, b, n = d[pos:pos + 4], *struct.unpack_from("<3I", d, pos + 4)
            body = d[pos + 16:pos + 16 + n]
            pos += 16 + n
            if tag == b"SCRP":
                self.scripts[a] = body
            elif tag == b"SPRT":
                self.sprites[a] = body
            elif tag == b"SCPT":
                self.script_tables[a] = struct.unpack(f"<{n // 4}I", body)
            elif tag == b"TYPE":
                self.types = body

    def type_int(self, addr):
        return struct.unpack_from("<i", self.types, addr - ANM_TYPE_TABLE)[0]

    def sprite_size(self, file, index):
        table = self.sprites.get(file)
        if table is None or (index + 1) * 0x48 > len(table):
            raise Unmodelled("sprite not in the dump")
        return tuple(F(v) for v in struct.unpack_from("<2f", table, index * 0x48 + 0x34))

    def ins(self, ip):
        for start, body in self.scripts.items():
            if start <= ip < start + len(body):
                off = ip - start
                t, size, time, mask = struct.unpack_from("<hHhH", body, off)
                return t, size, time, mask, body[off + 8:off + size]
        raise Unmodelled("script not in the dump")


class Anm:
    """A bullet's animation player (bullet +0x28, 0x5cc bytes): what it decides for the bullet is its
    sprite (the size the off-screen test and wrapping use), when its spawn ends (I0 at +0x4ac, which the
    script sets) and whether the script ends (which deletes the bullet)."""

    def __init__(self, data, raw, base=0x28):
        self.data = data
        u = lambda o: struct.unpack_from("<I", raw, base + o)[0]
        i = lambda o: struct.unpack_from("<i", raw, base + o)[0]
        self.ip, self.start, self.file = u(0x28), u(0x38), u(0x30)
        self.sprite = struct.unpack_from("<H", raw, base + 0x34)[0]
        self.flags18, self.flags1c = u(0x18), u(0x1C)
        self.cur, self.clock = i(0x54C), F(struct.unpack_from("<f", raw, base + 0x550)[0])
        self.ivars = [i(0x4AC + 4 * k) for k in range(4)]
        self.interrupt = i(0x4A0)
        self.cb_sprite = u(0x5AC)
        self.cb_interrupt = u(0x5C4)
        for off, what in ((0x5B8, "a callback before its step"), (0x5A8, "a callback after its step"),
                          (0x594, "a slowdown object")):
            if u(off):
                raise Unmodelled(f"animation with {what}")
        if struct.unpack_from("<f", raw, base + 0x598)[0] > 0:
            raise Unmodelled("animation with a slowdown")
        if self.cb_sprite not in (0, 0x41BB70):
            raise Unmodelled("animation with another sprite callback")

    def load(self, script_number):
        """A type change (0x4186ae): the player is cleared (0x40cc90), the bullet's sprite callback set
        again, the type's script loaded at clock 0 (0x46f520) and stepped once straight away."""
        table = self.data.script_tables.get(self.file)
        if table is None or script_number >= len(table):
            raise Unmodelled("script table not in the dump")
        self.ip = self.start = table[script_number]
        self.flags18 = self.flags1c = 0
        self.ivars = [0, 0, 0, 0]
        self.interrupt = 0
        self.sprite = 0
        self.cb_sprite = 0x41BB70
        self.cb_interrupt = 0
        self.cur, self.clock = 0, F(0.0)

    def int_var(self, n):
        if 10000 <= n <= 10003:
            return n - 10000
        raise Unmodelled(f"animation variable {n}")

    def step(self, bullet_type, bullet_color):
        """One step (0x46fe50). Returns 1 if the script ended (the bullet is deleted)."""
        if not self.ip or self.flags18 & 0x100000:
            return 0
        if self.interrupt:
            # Jump to the label for it (type 5 with that number), or one numbered -1 (0x46ffe1).
            found = fallback = None
            ip = self.start
            while True:
                t, size, time, mask, args = self.data.ins(ip)
                if t == -1:
                    break
                if t == 5:
                    n = struct.unpack_from("<i", args, 0)[0]
                    if n == self.interrupt:
                        found = ip
                        break
                    if n == -1:
                        fallback = ip
                ip += size
            self.flags18 &= ~0x4000
            self.interrupt = 0
            target = found if found is not None else fallback
            if target is None:
                raise Unmodelled("animation interrupt with no label")
            t, size, time, mask, args = self.data.ins(target)
            self.cur, self.clock = time, F(float(time))
            self.ip = target + size
            self.flags18 |= 1
        while True:
            t, size, time, mask, args = self.data.ins(self.ip)
            if time > self.cur:
                break
            a = struct.unpack_from(f"<{len(args) // 4}i", args) if len(args) >= 4 else ()
            if t in (-1, 1):
                self.ip = 0
                return 1
            if t == 2:
                self.ip = 0
                return 0  # no clock step
            if t in (3, 4):
                # Waits here for an interrupt: the clock is wound back one step and stepped again below.
                self.flags18 |= 0x4000
                self.cur, self.clock = self.cur - 1, F(self.clock - F(1.0))
                break
            if t == 100:
                value = self.ivars[self.int_var(a[1])] if mask & 2 else a[1]
                if mask & 1:
                    self.ivars[self.int_var(a[0])] = value
            elif t == 200:
                self.cur, self.clock = a[1], F(float(a[1]))
                self.ip = self.start + a[0]
                continue
            elif t == 300:
                n = self.ivars[self.int_var(a[0])] if mask & 1 else a[0]
                if self.cb_sprite:
                    # The bullet's callback (0x41bb70): a sprite by type and colour, unless the type has none.
                    row = ANM_TYPE_TABLE + 4 + bullet_type * 0x114
                    if self.data.type_int(row) >= 0:
                        n = self.data.type_int(ANM_TYPE_TABLE + 4 + 4 * (bullet_type * 0x45 + n + bullet_color * 4))
                if n < 0:
                    raise Unmodelled("animation's default sprite")
                self.sprite = n
            elif t not in ANM_DRAW_ONLY:
                raise Unmodelled(f"animation instruction {t}")
            self.ip += size
        self.cur, self.clock = self.cur + 1, F(self.clock + F(1.0))
        return 0

    def size(self):
        return self.data.sprite_size(self.file, self.sprite)


class Bullet:
    def __init__(self, raw, sprite, anm=None):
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
        self.btype, self.bcolor = struct.unpack_from("<2h", raw, 0x13EC)
        self.anm = Anm(anm, raw) if anm is not None else None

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
                if self.anm is not None:
                    # 0x4113e0: its animation gets interrupt 7 + the entry's first int (the spawn labels).
                    if self.anm.cb_interrupt:
                        raise Unmodelled("animation with an interrupt callback")
                    self.anm.interrupt = ei[0] + 7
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
                    self.btype, self.bcolor = ei[0] & 0xFFFF, ei[1] & 0x7FFF
                    if self.anm is not None:
                        self.anm.load(self.anm.data.type_int(ANM_TYPE_TABLE + self.btype * 0x114))
                        if self.anm.step(self.btype, self.bcolor):
                            raise Unmodelled("animation ended at a type change")
                        if ei[1] & 0x8000:
                            self.anm.interrupt = 2  # 0x41bd80: straight to its label 2
                        # Its sprite changes now: this update's wrap and off-screen test use the new one.
                        self.sprite_w, self.sprite_h = self.anm.size()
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
        """0x100 (0x41a830): counts down; with mode 0 the flag clears once the count is 0 or less."""
        self.keep.down()
        if self.keep_mode:
            raise Unmodelled("0x100 with a mode")
        if self.keep.cur <= 0:
            self.effects ^= 0x100
            return 1
        return 0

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
                self.animate()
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
        self.animate()

    def animate(self):
        """0x416d25: at the end of the update, unless frozen (0x200), the animation steps; its sprite is
        the one the next update's off-screen test uses, and the end of its script deletes the bullet."""
        if self.anm is None or self.gone or self.flags & 0x200:
            return
        if self.anm.step(self.btype, self.bcolor):
            self.gone = "its animation ended"
            return
        self.sprite_w, self.sprite_h = self.anm.size()

    def spawn_ends_now(self):
        """0x41686a: flying from this update once its animation has set I0 (+0x4d4), which the spawn part
        of its script does at its end. Without the animation (no dump): measured, a new bullet flies on
        the update that starts with its timer at 14; one sent back to spawning by its queue (0x2) flies
        again on the very next update."""
        if self.anm is not None:
            return self.anm.ivars[0] != 0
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
    anm = AnmData(args.record[:-len(".record")] + ".anm") if args.sprite == "anm" else None
    for s in snaps:
        for k, rb in enumerate(s["bullets"]):
            try:
                b = Bullet(rb["raw"], rb["sprite"], anm)
            except Unmodelled as e:
                unmodelled[(s["stage"], str(e))] += 1
                continue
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
                if args.sprite == "recorded" and t > 1 and b.anm is None:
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
                if b.state != row["state"]:
                    stats[key]["state wrong"] += 1
                if b.anm is not None and (float(b.sprite_w), float(b.sprite_h)) != (row["sprite_w"], row["sprite_h"]):
                    stats[key]["sprite wrong"] += 1
                    if len(examples) < args.examples and per_key[(key, "sprite")] < 2:
                        per_key[(key, "sprite")] += 1
                        examples.append((s["stage"], s["frame"], k, t, f"sprite {float(b.sprite_w)}x{float(b.sprite_h)}"
                                         f" (number {b.anm.sprite}), real {row['sprite_w']}x{row['sprite_h']}",
                                         f"used {sorted(b.used - {'frame'})}"))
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
          " cleared by the game (left out), hitbox scale wrong, state wrong, sprite size wrong")
    for key in sorted(stats):
        c = stats[key]
        print(f"  stage {key[0]} {key[1][:90]:90s} {c['checks']:7d} {c['over']:6d} {worst[key]:9.4f}"
              f"  {c['removal right']:5d}/{c['removal wrong']:<5d} {c['cleared']:5d} {c['scale wrong']:5d}"
              f" {c['state wrong']:5d} {c['sprite wrong']:5d}")
    print("totals:", {k: sum(c[k] for c in stats.values()) for k in ("checks", "over", "removal right",
                                                                     "removal wrong", "state wrong", "sprite wrong")})
    print("\nnot modelled (stage, what): bullets")
    for (st, what), n in sorted(unmodelled.items()):
        print(f"  stage {st}: {what}: {n}")
    print("\nexamples (stage, recording frame, bullet, frames ahead, what):")
    for e in examples:
        print("  ", *e)


def compare(args):
    """The C look-ahead's own prediction (recorded with each bullet) against the game and this copy,
    for the action held throughout: where C is off and this copy isn't, C has a bug."""
    snaps = read_record(args.record)
    stats = collections.defaultdict(collections.Counter)
    examples = []
    for s in snaps:
        for k, rb in enumerate(s["bullets"]):
            look = rb["look"]
            b = Bullet(rb["raw"], rb["sprite"])
            if b.state not in (1, 2):
                continue
            age0 = struct.unpack_from("<i", rb["raw"], 0x13D8)[0]
            for t in range(1, len(s["rows"]) + 1):
                if s["action"][t - 1] != s["action"][0] and look["aimed"]:
                    break  # C predicted for the action held at the start
                row = s["rows"][t - 1][k]
                there = row["present"] and row["age"] == age0 + t
                if there and row["state"] in (3, 4):
                    break
                if t > 1:
                    prev = s["rows"][t - 2][k]
                    b.sprite_w, b.sprite_h = F(prev["sprite_w"]), F(prev["sprite_h"])
                try:
                    if not b.gone:
                        b.update(s["player"][t - 1], s["player"][t])
                except Unmodelled:
                    break
                key = (s["stage"], ",".join(sorted(b.used - {"frame"})) or "plain")
                c_alive = bool(look["alive"][t])
                if not there or not c_alive or b.gone:
                    stats[key]["removal C right" if c_alive == there else "removal C wrong"] += 1
                    if c_alive != there and len(examples) < args.examples:
                        examples.append((s["stage"], s["frame"], k, t, f"C alive {c_alive}, real there {there}, "
                                         f"python gone {b.gone}; C ({look['dx'][t]:.2f},{look['dy'][t]:.2f}) "
                                         f"python ({float(b.x) - struct.unpack_from('<f', rb['raw'], 0xBC0)[0]:.2f},"
                                         f"{float(b.y) - struct.unpack_from('<f', rb['raw'], 0xBC4)[0]:.2f}) "
                                         f"used {sorted(b.used - {'frame'})}"))
                    break
                x0, y0 = struct.unpack_from("<2f", rb["raw"], 0xBC0)
                ce = math.hypot(look["dx"][t] - (row["x"] - x0), look["dy"][t] - (row["y"] - y0))
                pe = math.hypot(float(b.x) - row["x"], float(b.y) - row["y"])
                stats[key]["checks"] += 1
                if ce > TOL:
                    stats[key]["C over"] += 1
                    if pe <= TOL and len(examples) < args.examples:
                        examples.append((s["stage"], s["frame"], k, t, f"C off {ce:.3f}, python {pe:.4f}; used "
                                         f"{sorted(b.used - {'frame'})}"))
                if pe > TOL:
                    stats[key]["python over"] += 1
    print("stage, rules: checks, C over 0.01 px, python over, C removal right/wrong")
    for key in sorted(stats):
        c = stats[key]
        if c["C over"] or c["removal C wrong"] or c["python over"]:
            print(f"  stage {key[0]} {key[1][:90]:90s} {c['checks']:7d} {c['C over']:6d} {c['python over']:6d}"
                  f"  {c['removal C right']}/{c['removal C wrong']}")
    print("totals:", {k: sum(c[k] for c in stats.values()) for k in ("checks", "C over", "python over",
                                                                     "removal C right", "removal C wrong")})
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
    c.add_argument("--sprite", choices=("recorded", "first", "anm"), default="recorded",
                   help="sprite size for wrap and off-screen removal: as the game had it each frame, or the one "
                        "at the start of the prediction throughout")
    m = sub.add_parser("compare")
    m.add_argument("--record", required=True)
    m.add_argument("--examples", type=int, default=30)
    w = sub.add_parser("show")
    w.add_argument("--record", required=True)
    w.add_argument("--stage", type=int, required=True)
    w.add_argument("--frame", type=int, required=True)
    w.add_argument("--bullet", type=int, required=True)
    args = p.parse_args()
    {"check": check, "compare": compare, "show": show}[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
