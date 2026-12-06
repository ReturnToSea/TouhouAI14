"""Logs TH14's state from memory while it runs, to check the memory map against the live game.

The process is opened with read permission only, so this can't change anything in the game.
Runs on the PC with only the standard library. Writes one JSON object per line.

    python read_state.py --pid PID --out state.jsonl [--hz 10]

Addresses are for th14.exe v1.00b. See docs/notes/th14-map.md.
"""

import argparse
import ctypes
import ctypes.wintypes as wt
import json
import struct
import time

PROCESS_VM_READ = 0x0010
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
STILL_ACTIVE = 259

# Globals: name -> (address, struct format)
GLOBALS = {
    "character": (0x4F5828, "<i"),
    "shot": (0x4F582C, "<i"),
    "score": (0x4F5830, "<i"),
    "difficulty": (0x4F5834, "<i"),
    "continues": (0x4F5838, "<i"),
    "power": (0x4F5858, "<i"),
    "power_max": (0x4F585C, "<i"),
    "power_per_level": (0x4F5860, "<i"),
    "lives": (0x4F5864, "<i"),
    "life_pieces": (0x4F5868, "<i"),
    "bombs": (0x4F5870, "<i"),
    "bomb_pieces": (0x4F5874, "<i"),
    "stage": (0x4F58A4, "<i"),
    "start_stage": (0x4F58A8, "<i"),
    "mode": (0x4D9648, "<i"),
    "mode_next": (0x4D964C, "<i"),
    "input_hw": (0x4D6878, "<I"),
    "input_hw_new": (0x4D6884, "<I"),
    "input_game": (0x4D6A90, "<I"),
    "input_game_new": (0x4D6A9C, "<I"),
    "rng_a": (0x4DB508, "<H"),
    "rng_b": (0x4DB510, "<H"),
}

PLAYER_PTR = 0x4DB67C
PLAYER_FIELDS = {
    "x": (0x5E0, "<f"),
    "y": (0x5E4, "<f"),
    "x_int": (0x5EC, "<i"),
    "y_int": (0x5F0, "<i"),
    "state": (0x684, "<i"),
    "state_frames": (0x690, "<i"),
    "box_left": (0x630, "<f"),
    "box_top": (0x634, "<f"),
    "box_right": (0x63C, "<f"),
    "box_bottom": (0x640, "<f"),
    "invincible": (0x182C4, "<i"),
}
PLAYER_HIT_DATA = 0x688

ENEMY_MGR_PTR = 0x4DB544
ENEMY_LIST_HEAD = 0xD0
ENEMY_FIELDS = {
    "x": (0x1234, "<f"),
    "y": (0x1238, "<f"),
    "abs_x": (0x1278, "<f"),
    "abs_y": (0x127C, "<f"),
    "box_x": (0x5150, "<f"),
    "box_y": (0x5154, "<f"),
    "box_w": (0x5158, "<f"),
    "box_h": (0x515C, "<f"),
    "hp": (0x5164, "<i"),
    "hp_max": (0x5168, "<i"),
    "flags": (0x5244, "<I"),
}
ENEMY_LOG_LIMIT = 30

LASER_MGR_PTR = 0x4DB664
LASER_COUNT = 0x5D4
LASER_LIST_HEAD = 0x18
LASER_NEXT = 0x8
LASER_FIELDS = {
    "vtable": (0x0, "<I"),
    "x": (0x54, "<f"),
    "y": (0x58, "<f"),
    "angle": (0x6C, "<f"),
    "length": (0x70, "<f"),
    "width": (0x74, "<f"),
}
LASER_LOG_LIMIT = 30

SPELL_PTR = 0x4DB534
SPELL_FLAGS = 0x7C
SPELL_FRAMES = 0x28
SPELL_BONUS = 0x80

BULLET_MGR_PTR = 0x4DB530
BULLET_LIST_HEAD = 0x80
BULLET_ARRAY = 0x8C
BULLET_COUNT = 2001
BULLET_SIZE = 0x13F4
BULLET_FLAGS = 0x20
BULLET_POS_VEL = 0xBC0  # x, y, z, vx, vy, vz as floats
BULLET_HITBOX = 0xBE0  # width, height as floats
BULLET_STATE = 0xC0E
BULLET_LOG_LIMIT = 30

ITEM_MGR_PTR = 0x4DB660
ITEM_ARRAY = 0x14
ITEM_COUNT = 3096
ITEM_SIZE = 0x1258
ITEM_STATE = 0xBF0
ITEM_POS = 0xBAC  # x, y as floats
ITEM_VEL = 0xBB8  # x, y as floats
ITEM_TYPE = 0xBF4
ITEM_LOG_LIMIT = 30

LINKED_LIST_LIMIT = 5000

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
kernel32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
kernel32.OpenProcess.restype = wt.HANDLE
kernel32.ReadProcessMemory.argtypes = [
    wt.HANDLE,
    wt.LPCVOID,
    wt.LPVOID,
    ctypes.c_size_t,
    ctypes.POINTER(ctypes.c_size_t),
]
kernel32.ReadProcessMemory.restype = wt.BOOL
kernel32.GetExitCodeProcess.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD)]
kernel32.GetExitCodeProcess.restype = wt.BOOL
kernel32.CloseHandle.argtypes = [wt.HANDLE]


class Game:
    def __init__(self, pid):
        self.handle = kernel32.OpenProcess(
            PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION, False, pid
        )
        if not self.handle:
            raise OSError(f"Could not open process {pid}: error {ctypes.get_last_error()}")

    def close(self):
        kernel32.CloseHandle(self.handle)

    def alive(self):
        code = wt.DWORD()
        return bool(kernel32.GetExitCodeProcess(self.handle, ctypes.byref(code))) and (
            code.value == STILL_ACTIVE
        )

    def read(self, address, size):
        """Returns the bytes, or None if the memory can't be read."""
        buffer = ctypes.create_string_buffer(size)
        done = ctypes.c_size_t()
        ok = kernel32.ReadProcessMemory(
            self.handle, address, buffer, size, ctypes.byref(done)
        )
        return buffer.raw if ok and done.value == size else None

    def value(self, address, fmt):
        data = self.read(address, struct.calcsize(fmt))
        return struct.unpack(fmt, data)[0] if data else None

    def pointer(self, address):
        return self.value(address, "<I") or 0


def read_player(game):
    base = game.pointer(PLAYER_PTR)
    if not base:
        return None
    player = {"ptr": hex(base)}
    for name, (offset, fmt) in PLAYER_FIELDS.items():
        player[name] = game.value(base + offset, fmt)
    hit_data = game.pointer(base + PLAYER_HIT_DATA)
    player["hit_radius"] = game.value(hit_data + 4, "<f") if hit_data else None
    return player


def read_bullets(game, player):
    """Walks the active list. Returns the count, plus the bullets nearest the player."""
    manager = game.pointer(BULLET_MGR_PTR)
    if not manager:
        return None
    bullets = []
    node = game.pointer(manager + BULLET_LIST_HEAD)
    count = 0
    while node and count < LINKED_LIST_LIMIT:
        bullet = game.pointer(node)
        if bullet:
            data = game.read(bullet + BULLET_POS_VEL, 24)
            state = game.value(bullet + BULLET_STATE, "<H")
            flags = game.value(bullet + BULLET_FLAGS, "<I")
            box = game.read(bullet + BULLET_HITBOX, 8)
            if data:
                x, y, _z, vx, vy, _vz = struct.unpack("<6f", data)
                w, h = struct.unpack("<2f", box) if box else (None, None)
                bullets.append(
                    {"x": x, "y": y, "vx": vx, "vy": vy, "w": w, "h": h, "state": state, "flags": flags}
                )
        count += 1
        node = game.pointer(node + 4)
    if player and player.get("x") is not None:
        px, py = player["x"], player["y"]
        bullets.sort(key=lambda b: (b["x"] - px) ** 2 + (b["y"] - py) ** 2)
    return {"ptr": hex(manager), "list_count": count, "nearest": bullets[:BULLET_LOG_LIMIT]}


def read_enemies(game):
    manager = game.pointer(ENEMY_MGR_PTR)
    if not manager:
        return None
    enemies = []
    node = game.pointer(manager + ENEMY_LIST_HEAD)
    count = 0
    while node and count < LINKED_LIST_LIMIT:
        enemy = game.pointer(node)
        if enemy and len(enemies) < ENEMY_LOG_LIMIT:
            enemies.append(
                {name: game.value(enemy + o, f) for name, (o, f) in ENEMY_FIELDS.items()}
            )
        count += 1
        node = game.pointer(node + 4)
    return {"ptr": hex(manager), "list_count": count, "list": enemies}


def read_lasers(game):
    manager = game.pointer(LASER_MGR_PTR)
    if not manager:
        return None
    lasers = []
    laser = game.pointer(manager + LASER_LIST_HEAD)
    count = 0
    while laser and count < LINKED_LIST_LIMIT:
        if len(lasers) < LASER_LOG_LIMIT:
            row = {name: game.value(laser + o, f) for name, (o, f) in LASER_FIELDS.items()}
            row["vtable"] = hex(row["vtable"] or 0)
            lasers.append(row)
        count += 1
        laser = game.pointer(laser + LASER_NEXT)
    return {
        "ptr": hex(manager),
        "count": game.value(manager + LASER_COUNT, "<i"),
        "list_count": count,
        "list": lasers,
    }


def read_spell(game):
    spell = game.pointer(SPELL_PTR)
    if not spell:
        return None
    return {
        "flags": game.value(spell + SPELL_FLAGS, "<I"),
        "frames": game.value(spell + SPELL_FRAMES, "<i"),
        "bonus": game.value(spell + SPELL_BONUS, "<i"),
    }


def read_items(game, data):
    """Takes the whole item array, and returns the count plus the first active items."""
    items = []
    used = 0
    for i in range(ITEM_COUNT):
        slot = i * ITEM_SIZE
        state = struct.unpack_from("<i", data, slot + ITEM_STATE)[0]
        if state == 0:
            continue
        used += 1
        if len(items) < ITEM_LOG_LIMIT:
            x, y = struct.unpack_from("<2f", data, slot + ITEM_POS)
            vx, vy = struct.unpack_from("<2f", data, slot + ITEM_VEL)
            kind = struct.unpack_from("<i", data, slot + ITEM_TYPE)[0]
            items.append({"x": x, "y": y, "vx": vx, "vy": vy, "state": state, "type": kind})
    return {"in_array": used, "list": items}


def count_in_array(data, count, size, offset, fmt):
    """Counts slots whose state isn't 0, as a check on the lists."""
    used = 0
    for i in range(count):
        if struct.unpack_from(fmt, data, i * size + offset)[0] != 0:
            used += 1
    return used


def sample(game, start, full):
    row = {"t": round(time.perf_counter() - start, 3), "wall": round(time.time(), 3)}
    for name, (address, fmt) in GLOBALS.items():
        row[name] = game.value(address, fmt)

    player = read_player(game)
    row["player"] = player
    row["bullets"] = read_bullets(game, player)

    row["enemies"] = read_enemies(game)
    row["lasers"] = read_lasers(game)
    row["spell"] = read_spell(game)

    # Reading whole arrays is slow, so these checks only run about once per second.
    if full:
        bullet_manager = game.pointer(BULLET_MGR_PTR)
        if bullet_manager:
            data = game.read(bullet_manager + BULLET_ARRAY, BULLET_COUNT * BULLET_SIZE)
            if data:
                row["bullets_in_array"] = count_in_array(
                    data, BULLET_COUNT, BULLET_SIZE, BULLET_STATE, "<H"
                )
        item_manager = game.pointer(ITEM_MGR_PTR)
        if item_manager:
            data = game.read(item_manager + ITEM_ARRAY, ITEM_COUNT * ITEM_SIZE)
            if data:
                row["items"] = read_items(game, data)
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--hz", type=float, default=10.0)
    args = parser.parse_args()

    game = Game(args.pid)
    period = 1.0 / args.hz
    start = time.perf_counter()
    samples = 0
    print(f"Logging process {args.pid} to {args.out}", flush=True)
    try:
        with open(args.out, "w", encoding="utf-8") as out:
            while game.alive():
                began = time.perf_counter()
                row = sample(game, start, full=samples % round(args.hz) == 0)
                row["read_ms"] = round((time.perf_counter() - began) * 1000, 2)
                out.write(json.dumps(row) + "\n")
                out.flush()
                samples += 1
                time.sleep(max(0.0, period - (time.perf_counter() - began)))
    finally:
        game.close()
    print(f"Game exited after {samples} samples", flush=True)


if __name__ == "__main__":
    main()
