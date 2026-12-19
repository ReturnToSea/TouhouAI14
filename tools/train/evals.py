"""One table of every evaluation of one or more training runs, greedy policy, by checkpoint update.

    .venv\\Scripts\\python tools/train/evals.py --runs stage1-run2-train[,stage1-run1-train] [--seeds 1001,...]

Reads runs/*/results.json. Evaluations of the same checkpoint (same run, same update and the same
input layout) are merged, so seeds evaluated separately add up. --seeds keeps only those seeds, so
rows compare like with like; rows missing any of them are marked. Writes runs/<first run>/evals.md.
"""

import argparse
import json
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SECTIONS = {1: "Section 1", 2: "Midboss", 3: "Section 3", 4: "Boss"}
OLD_STARTS = {"eval-8040-legacy-run"}  # fixed starts from unconstrained random moves, replaced the same day


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--runs", required=True)
    parser.add_argument("--seeds", default="", help="only these seeds (default: every seed found)")
    parser.add_argument("--policy", default="greedy")
    args = parser.parse_args()
    runs = args.runs.split(",")
    want = {int(s) for s in args.seeds.split(",") if s}
    rows = {}
    for path in sorted((REPO / "runs").glob("*/results.json")):
        try:
            data = json.loads(path.read_text())
        except (OSError, ValueError):
            continue
        a = data.get("args", {})
        # Only the current fixed starts compare. Evaluations from before starts_version was recorded
        # are version 2 if they record ai_flags, except the one run with unconstrained random moves.
        version = a.get("starts_version", 2 if "ai_flags" in a and path.parent.name not in OLD_STARTS else 1)
        if a.get("run") not in runs or a.get("no_fixed_starts", True) or version != 2:
            continue
        key = (a["run"], data["update"], a.get("ai_flags", 0), a.get("build", "build"))
        row = rows.setdefault(key, {"evals": [], "results": []})
        row["evals"].append(path.parent.name)
        # Full Stage 1 runs (evaluate.py --full-runs) are reported in each evaluation's results.md.
        row["results"] += [dict(r, _time=path.stat().st_mtime) for r in data["results"]
                           if r["policy"] == args.policy and not r.get("full") and (not want or r["seed"] in want)]
    # A checkpoint evaluated twice (e.g. again after a hook fix into the same build folder): only the
    # newest result for each seed and section counts, so no seed weighs double.
    for row in rows.values():
        newest = {}
        for r in row["results"]:
            k = (r["seed"], r["section"])
            if k not in newest or r["_time"] > newest[k]["_time"]:
                newest[k] = r
        row["results"] = list(newest.values())
    lines = [f"# Evaluations of {', '.join(runs)}, {args.policy}", "",
             "Each cell: clear rate, deaths per episode. Fixed starts.", "",
             "| Run | Update | Inputs | Build | Seeds | " + " | ".join(SECTIONS.values()) + " |",
             "|---|---|---|---|---|" + "---|" * len(SECTIONS)]
    for (run, update, flags, build), row in sorted(rows.items(), key=lambda kv: (kv[0][0], kv[0][1])):
        seeds = sorted({r["seed"] for r in row["results"]})
        cells = []
        for section in SECTIONS:
            eps = [e for r in row["results"] if r["section"] == section for e in r["episodes"]]
            if not eps:
                cells.append("—")
                continue
            cleared = sum(e["cleared"] for e in eps) / len(eps)
            deaths = sum(e["death"] for e in eps) / len(eps)
            cells.append(f"{100 * cleared:.0f}%, {deaths:.2f}")
        missing = want and set(seeds) != want
        lines.append(f"| {run} | {update} | {'old (589)' if flags & 0x10 else 'new'} | {build} | "
                     f"{len(seeds)}{' (missing some)' if missing else ''} | " + " | ".join(cells) + " |")
    text = "\n".join(lines) + "\n"
    (REPO / "runs" / runs[0] / "evals.md").write_text(text)
    print(text)


if __name__ == "__main__":
    main()
