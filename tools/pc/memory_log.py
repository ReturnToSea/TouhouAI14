"""Logs every running game copy's memory use at a fixed interval, to check for leaks over long runs.

    .venv\\Scripts\\python tools/pc/memory_log.py --out runs/NAME/memory.csv [--seconds 300]

Start it as a desktop.ps1 job. Each row: time, process id, working set and private bytes in MB.
Runs until runs/<the out file's folder>/stop-memory exists.
"""

import argparse
import csv
import ctypes
import ctypes.wintypes as wt
import subprocess
import time
from pathlib import Path


class Counters(ctypes.Structure):
    _fields_ = [("cb", wt.DWORD), ("PageFaultCount", wt.DWORD), ("PeakWorkingSetSize", ctypes.c_size_t),
                ("WorkingSetSize", ctypes.c_size_t), ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
                ("QuotaPagedPoolUsage", ctypes.c_size_t), ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
                ("QuotaNonPagedPoolUsage", ctypes.c_size_t), ("PagefileUsage", ctypes.c_size_t),
                ("PeakPagefileUsage", ctypes.c_size_t), ("PrivateUsage", ctypes.c_size_t)]


kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)
kernel32.OpenProcess.restype = ctypes.c_void_p
kernel32.OpenProcess.argtypes = (wt.DWORD, wt.BOOL, wt.DWORD)
kernel32.CloseHandle.argtypes = (ctypes.c_void_p,)
psapi.GetProcessMemoryInfo.argtypes = (ctypes.c_void_p, ctypes.POINTER(Counters), wt.DWORD)


def game_pids():
    out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq th14.exe", "/FO", "CSV", "/NH"],
                         capture_output=True, text=True).stdout
    return [int(row[1]) for row in csv.reader(out.splitlines()) if len(row) > 1 and row[1].isdigit()]


def memory(pid):
    handle = kernel32.OpenProcess(0x1000 | 0x0010, False, pid)  # query limited information, read
    if not handle:
        return None
    counters = Counters()
    counters.cb = ctypes.sizeof(Counters)
    ok = psapi.GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.cb)
    kernel32.CloseHandle(handle)
    return (counters.WorkingSetSize / 2**20, counters.PrivateUsage / 2**20) if ok else None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", required=True)
    parser.add_argument("--seconds", type=float, default=300)
    args = parser.parse_args()
    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    stop = out.parent / "stop-memory"
    if stop.exists():
        stop.unlink()
    new = not out.exists()
    with open(out, "a", newline="") as f:
        writer = csv.writer(f)
        if new:
            writer.writerow(["time", "pid", "working_set_mb", "private_mb"])
        while not stop.exists():
            now = time.strftime("%Y-%m-%dT%H:%M:%S")
            for pid in game_pids():
                m = memory(pid)
                if m:
                    writer.writerow([now, pid, round(m[0], 1), round(m[1], 1)])
            f.flush()
            waited = 0.0
            while waited < args.seconds and not stop.exists():
                time.sleep(5)
                waited += 5


if __name__ == "__main__":
    main()
