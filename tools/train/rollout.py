"""Shared memory between the game copies and training: each copy's step buffer, and the weights.

Layouts are in native/shared.h (StepsHeader, StepRecord) and native/net.h (the weight block).
"""

import ctypes
import mmap
import struct
import time
import zlib

import numpy as np

from net import NET_HEADER_BYTES, weight_block

STEPS_MAGIC = 0x50545354  # "TSTP"
STEPS_VERSION = 1
STEPS_HEADER_BYTES = 64
HEADER = struct.Struct("<9If")  # magic, version, inputs, capacity, step_bytes, record_bytes, count, full, update, tail_value
WEIGHTS_NAME = "Local\\TouhouAI14_weights"
UPDATE_OFFSET = 24  # the weight block header's `update`, written last

END_NONE, END_DEATH, END_CUTOFF, END_BOSS_DONE = 0, 1, 2, 3


_kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
_kernel32.OpenFileMappingW.restype = ctypes.c_void_p
_kernel32.OpenFileMappingW.argtypes = (ctypes.c_uint32, ctypes.c_int, ctypes.c_wchar_p)
_kernel32.CloseHandle.argtypes = (ctypes.c_void_p,)
FILE_MAP_ALL_ACCESS = 0x000F001F


class Steps:
    """One game copy's step buffer, which the hook makes when its AI starts."""

    def __init__(self, pid):
        name = f"Local\\TouhouAI14_{pid}_steps"
        # mmap with a tag name creates the mapping when it doesn't exist yet. If Python got there
        # first, the hook's own CreateFileMapping would find this small one and fail to map its
        # buffer. So open only: until the hook has made it, say so and let the caller retry.
        handle = _kernel32.OpenFileMappingW(FILE_MAP_ALL_ACCESS, False, name)
        if not handle:
            raise FileNotFoundError(f"no step buffer yet for {pid}")
        try:
            head = mmap.mmap(-1, STEPS_HEADER_BYTES, tagname=name)
        finally:
            _kernel32.CloseHandle(handle)
        magic, version, inputs, capacity, step_bytes, record_bytes = struct.unpack_from("<6I", head)
        head.close()
        if magic != STEPS_MAGIC or version != STEPS_VERSION:
            raise RuntimeError(f"step buffer of {pid}: magic {magic:#x}, version {version}")
        self.inputs, self.capacity = inputs, capacity
        self.memory = mmap.mmap(-1, STEPS_HEADER_BYTES + step_bytes * capacity, tagname=name)
        self.dtype = np.dtype([
            ("action", "<i4"), ("log_probability", "<f4"), ("value", "<f4"), ("reward", "<f4"),
            ("end", "<i4"), ("end_value", "<f4"), ("section", "<i4"), ("episode", "<i4"),
            ("inputs", "<f4", (inputs,)),
        ])
        assert self.dtype.itemsize == step_bytes and record_bytes == 32
        self.records = np.ndarray((capacity,), dtype=self.dtype, buffer=self.memory, offset=STEPS_HEADER_BYTES)

    def header(self):
        values = HEADER.unpack_from(self.memory)
        names = ("magic", "version", "inputs", "capacity", "step_bytes", "record_bytes", "count", "full", "update",
                 "tail_value")
        return dict(zip(names, values))

    def wanted(self):
        return struct.unpack_from("<I", self.memory, 44)[0] or self.capacity

    def set_wanted(self, n):
        """Steps in this copy's next rollouts (its quota); read by the copy at each decision."""
        struct.pack_into("<I", self.memory, 44, max(1, min(int(n), self.capacity)))

    def full(self):
        return struct.unpack_from("<I", self.memory, 28)[0] == 1

    def take(self):
        """A copy of the steps written so far, and the header."""
        h = self.header()
        return self.records[: h["count"]].copy(), h


_kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
_kernel32.OpenFileMappingW.restype = ctypes.c_void_p
_kernel32.OpenFileMappingW.argtypes = (ctypes.c_uint32, ctypes.c_int, ctypes.c_wchar_p)
_kernel32.CloseHandle.argtypes = (ctypes.c_void_p,)


def evaluation_weights(model):
    """A weights block under a tag of its own for an evaluation, and the tag. Tags start above
    1,000,000, where training tags (weights_tag, at most 999,983) never are, and one in use is
    passed over."""
    tag = 1_000_001 + int(time.time() * 1000) % 1_000_000
    for _ in range(1000):
        try:
            return Weights(model, tag), tag
        except FileExistsError:
            tag += 1
    raise RuntimeError("no free weights tag")


def weights_tag(name):
    """Each run's own weights block. With one shared block, two runs at once overwrote each other's
    weights (found when a trial ran beside the main run). Nonzero, and the same on every resume."""
    return zlib.crc32(name.encode()) % 999983 + 1


class Weights:
    """The weights block every copy reads. Made here; it lasts as long as this object."""

    def __init__(self, model, tag=0):
        """tag 0 is the block training copies read; another tag makes WEIGHTS_NAME_<tag>, which only
        copies with that ai_weights_tag read (evaluation)."""
        self.size = len(weight_block(model))
        name = WEIGHTS_NAME if not tag else f"{WEIGHTS_NAME}_{tag}"
        # mmap quietly opens a block that already exists: two runs or evaluations sharing a name
        # would overwrite each other's weights.
        existing = _kernel32.OpenFileMappingW(0x0004, False, name)  # FILE_MAP_READ
        if existing:
            _kernel32.CloseHandle(existing)
            raise FileExistsError(f"weights block {name} is already in use")
        self.memory = mmap.mmap(-1, self.size, tagname=name)
        self.update = 0

    def publish(self, model, update):
        block = weight_block(model, 0)
        assert len(block) == self.size
        # Everything but the update number first, then the number: a copy that sees the new number
        # then reads finished weights.
        self.memory[:UPDATE_OFFSET] = block[:UPDATE_OFFSET]
        self.memory[UPDATE_OFFSET + 4:] = block[UPDATE_OFFSET + 4:]
        struct.pack_into("<I", self.memory, UPDATE_OFFSET, update)
        self.update = update
