"""Summarizes a multi-copy speed test from tools/pc/speedtest.ps1.

    python tools/pc/speed_report.py NAME [COPIES]

Reads runs/NAME-<n>/speed.jsonl. Counts real game frames only, and only the seconds where
every copy reporting results was advancing (real_fps above 0), as earlier tests did.
"""

import json
import statistics
import sys
from pathlib import Path


def main():
    name = sys.argv[1]
    copies = int(sys.argv[2]) if len(sys.argv) > 2 else 12
    runs = Path(__file__).resolve().parents[2] / "runs"
    results = {}
    for n in range(1, copies + 1):
        path = runs / f"{name}-{n}" / "speed.jsonl"
        if path.exists():
            rows = [json.loads(line) for line in path.read_text().splitlines() if line.strip()]
            results[n] = rows
        else:
            print(f"copy {n}: no results")
    if not results:
        return
    seconds = min(len(rows) for rows in results.values())
    totals, per_copy = [], {n: [] for n in results}
    for i in range(seconds):
        values = {n: rows[i]["real_fps"] for n, rows in results.items()}
        if all(v > 0 for v in values.values()):
            totals.append(sum(values.values()))
            for n, v in values.items():
                per_copy[n].append(v)
    print(f"copies with results: {len(results)} of {copies}; seconds counted: {len(totals)} of {seconds}")
    if not totals:
        return
    print(f"total real frames/s: median {statistics.median(totals):,.0f}, "
          f"min {min(totals):,.0f}, max {max(totals):,.0f}")
    medians = [statistics.median(v) for v in per_copy.values() if v]
    print(f"per copy, median of medians: {statistics.median(medians):,.0f} "
          f"(slowest {min(medians):,.0f}, fastest {max(medians):,.0f})")
    decisions = [rows[-1].get("decisions", 0) for rows in results.values()]
    if any(decisions):
        print(f"AI decisions, total across copies: {sum(decisions):,}")


if __name__ == "__main__":
    main()
