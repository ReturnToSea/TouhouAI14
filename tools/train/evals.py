"""One table of every evaluation of one or more training runs, greedy policy, by checkpoint update.

    .venv\\Scripts\\python tools/train/evals.py --runs stage1-run2-train[,stage1-run1-train] [--seeds 1001,...]

Reads runs/*/results.json. Evaluations of the same checkpoint (same run, same update and the same
input layout) are merged, so seeds evaluated separately add up. --seeds keeps only those seeds, so
rows compare like with like; rows missing any of them are marked. Each run ends with the average of its
last 4 evaluations (decided 2026-12-19: report the late-run level, not the best checkpoint). Writes
runs/<first run>/evals.md.
"""

import argparse
import json
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
import sys  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parent))
import sections as S  # noqa: E402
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
        row = rows.setdefault(key, {"evals": [], "results": [], "whole": False})
        row["whole"] = row["whole"] or bool(a.get("whole_game"))
        row["evals"].append(path.parent.name)
        # Full Stage 1 runs (evaluate.py --full-runs) are reported in each evaluation's results.md.
        row["results"] += [dict(r, _time=path.stat().st_mtime) for r in data["results"]
                           if r["policy"] == args.policy and (not want or r["seed"] in want)]
    # A checkpoint evaluated twice (e.g. again after a hook fix into the same build folder): only the
    # newest result for each seed and section counts, so no seed weighs double.
    for row in rows.values():
        newest = {}
        for r in row["results"]:
            k = (r["seed"], r["section"], bool(r.get("full")))
            if k not in newest or r["_time"] > newest[k]["_time"]:
                newest[k] = r
        row["results"] = list(newest.values())
    lines = [f"# Evaluations of {', '.join(runs)}, {args.policy}", "",
             "Each cell: clear rate, deaths per episode. Fixed starts. Full Stage 1: the share of full runs "
             "with no death, deaths per run.", "",
             "| Run | Update | Inputs | Build | Seeds | " + " | ".join(SECTIONS.values()) + " | Full Stage 1 |",
             "|---|---|---|---|---|" + "---|" * (len(SECTIONS) + 1)]

    def measures(row):
        """Per column: (rate, deaths) or None."""
        out = []
        for section in SECTIONS:
            eps = [e for r in row["results"] if not r.get("full") and r["section"] == section for e in r["episodes"]]
            out.append((sum(e["cleared"] for e in eps) / len(eps), sum(e["death"] for e in eps) / len(eps))
                       if eps else None)
        runs_ = [e for r in row["results"] if r.get("full") for e in r["episodes"]]
        out.append((sum(e["deaths"] == 0 for e in runs_) / len(runs_), sum(e["deaths"] for e in runs_) / len(runs_))
                   if runs_ else None)
        return out

    def cell(m):
        return "—" if m is None else f"{100 * m[0]:.0f}%, {m[1]:.2f}"

    ordered = sorted(rows.items(), key=lambda kv: (kv[0][0], kv[0][1]))
    for i, ((run, update, flags, build), row) in enumerate(ordered):
        seeds = sorted({r["seed"] for r in row["results"]})
        missing = want and set(seeds) != want
        lines.append(f"| {run} | {update} | {'old (589)' if flags & 0x10 else ('623, no danger flags' if flags & 0x20 else 'new')} | {build} | "
                     f"{len(seeds)}{' (missing some)' if missing else ''} | " +
                     " | ".join(cell(m) for m in measures(row)) + " |")
        if i + 1 == len(ordered) or ordered[i + 1][0][0] != run:
            last = [measures(r) for (rn, *_), r in ordered if rn == run][-4:]
            avg = []
            for col in range(len(SECTIONS) + 1):
                vals = [m[col] for m in last if m[col] is not None]
                avg.append((sum(v[0] for v in vals) / len(vals), sum(v[1] for v in vals) / len(vals)) if vals else None)
            lines.append(f"| **{run}: average of the last {len(last)}** | | | | | " +
                         " | ".join(cell(m) for m in avg) + " |")
    # Only evaluations of every section (not short trials of a few).
    whole = [(k, r) for k, r in ordered
             if r["whole"] and len({x["section"] for x in r["results"] if not x.get("full")}) >= len(S.SECTIONS) - 1]
    if whole:
        lines += whole_tables(whole)
    text = "\n".join(lines) + "\n"
    (REPO / "runs" / runs[0] / "evals.md").write_text(text)
    print(text)


def whole_tables(ordered):
    """Whole-game evaluations (evaluate.py --whole-game): each stage's mean clear rate over its
    sections, the whole-game runs, then every section by checkpoint."""
    def clear(row, section):
        eps = [e for r in row["results"] if not r.get("full") and r["section"] == section for e in r["episodes"]]
        return sum(e["cleared"] for e in eps) / len(eps) if eps else None

    lines = ["", "## Whole game", "",
             "Stage columns: the mean clear rate of the stage's sections (fixed starts). Whole-game runs: the "
             "share with no death, deaths per run, and the share that beat Stage 6's last boss.", "",
             "| Run | Update | Seeds | " + " | ".join(f"Stage {s}" for s in range(1, 7)) +
             " | Whole game: no death | Deaths per run | Game beaten |",
             "|---|---|---|" + "---|" * 9]
    for (run, update, _flags, _build), row in ordered:
        cells = []
        for st in range(1, 7):
            vals = [c for c in (clear(row, k) for k in S.SECTIONS if S.stage(k) == st) if c is not None]
            cells.append(f"{100 * sum(vals) / len(vals):.0f}%" if vals else "—")
        runs_ = [e for r in row["results"] if r.get("full") for e in r["episodes"] if "deaths_by_section" in e]
        if runs_:
            beaten = sum(e["end"] == 3 and e["end_section"] == 27 and e["boss_beaten"] == 1 for e in runs_)
            cells += [f"{100 * sum(e['deaths'] == 0 for e in runs_) / len(runs_):.0f}%",
                      f"{sum(e['deaths'] for e in runs_) / len(runs_):.2f}", f"{100 * beaten / len(runs_):.0f}%"]
        else:
            cells += ["—", "—", "—"]
        seeds = len({r["seed"] for r in row["results"]})
        lines.append(f"| {run} | {update} | {seeds} | " + " | ".join(cells) + " |")
    lines += ["", "### Every section: clear rate, and whole-game deaths per run in it", "",
              "| Section | " + " | ".join(f"{u}" for (_r, u, _f, _b), _ in ordered) + " |",
              "|---|" + "---|" * len(ordered)]
    for k in S.SECTIONS:
        cells = []
        for _key, row in ordered:
            c = clear(row, k)
            runs_ = [e for r in row["results"] if r.get("full") for e in r["episodes"] if "deaths_by_section" in e]
            d = sum(e["deaths_by_section"][k - 1] for e in runs_) / len(runs_) if runs_ else None
            cells.append(("—" if c is None else f"{100 * c:.0f}%") + ("" if d is None else f", {d:.2f}"))
        lines.append(f"| {k}. {S.name(k)} | " + " | ".join(cells) + " |")
    return lines


if __name__ == "__main__":
    main()
