"""Which section a training copy practises next (whole-game training).

No section waits longer than about `max_gap` updates: any that has waited that long goes first, the
longest wait first. Otherwise the pick is by chance, in proportion to BASE + the section's training death
rate. A section keeps its last known death rate while nobody practises it.

The earlier rule (half to the fewest copy-updates, half to the highest death rate over the last 250
updates) dropped hard sections for thousands of updates: extra practice early made their total high, and
with no recent episodes they had no rate. Stage 6's boss, phases 5-8, went about 6,000 updates without
practice and fell to 0 of 60 cleared; 1,000 updates of practice brought it to 32 of 60 (2026-12-21).

    .venv\\Scripts\\python tools/train/choose.py runs/whole-run1    simulates the rest of a run
"""

import collections
import json
import sys
from pathlib import Path

BASE = 0.02      # so a section that never dies still gets picked between its turns
UNKNOWN = 0.5    # the death rate assumed for a section with no episodes yet
WINDOW = 250     # updates the death rate is counted over


class SectionChooser:
    def __init__(self, sections, rng, max_gap):
        self.sections, self.rng, self.max_gap = list(sections), rng, max_gap
        self.last = {x: 0 for x in self.sections}   # the last update a copy practised it
        self.rate = {}                              # its last known death rate
        self.window = collections.deque(maxlen=WINDOW)

    def practised(self, update, held, stats):
        """After an update: the sections copies held in it, and {section: (deaths, episodes)}."""
        for x in held:
            if x in self.last:
                self.last[x] = max(self.last[x], update)
        self.window.append({x: v for x, v in stats.items() if x in self.last and v[1]})
        for x in self.window[-1]:
            rows = [w[x] for w in self.window if x in w]
            self.rate[x] = sum(d for d, _ in rows) / sum(n for _, n in rows)

    def load(self, rounds):
        """Carries on from a run's rounds.jsonl."""
        for line in rounds:
            try:
                row = json.loads(line)
            except ValueError:
                continue  # a line cut off by a crash
            stats = {int(k): (v.get("deaths", 0), v["episodes"]) for k, v in (row.get("sections") or {}).items()
                     if k.isdigit()}
            held = [int(k.split(":")[1]) for k in (row.get("quotas") or {}) if k.split(":")[1].isdigit()]
            self.practised(row["update"], held or stats, stats)

    def choose(self, held, update):
        """The section for a copy changing at `update`. held: the other copies' sections, left out while
        any other is free. Returns it and why."""
        update = max(update, *self.last.values())  # a resume picks before it has loaded its update number
        free = [x for x in self.sections if x not in held] or self.sections
        late = [x for x in free if update - self.last[x] >= self.max_gap]
        if late:
            return min(late, key=lambda x: self.last[x]), "waited longest"
        weights = [BASE + self.rate.get(x, UNKNOWN) for x in free]
        total = sum(weights)
        return int(self.rng.choice(free, p=[w / total for w in weights])), "death rate"


def simulate(run, max_gap, copies=9, every=150, until=30000, seed=0):
    import numpy as np
    import sections as S
    c = SectionChooser([k for k in S.SECTIONS if k not in S.NOT_TRAINED], np.random.default_rng(seed), max_gap)
    path = Path(run) / "rounds.jsonl"
    c.load(path.read_text().splitlines())
    start = max(c.last.values())
    held, gap, used = [], collections.Counter(), collections.Counter()
    for _ in range(copies):
        held.append(c.choose(held, start)[0])
    for u in range(start + 1, until + 1):
        for i in range(copies):
            if (u - start) % every == i * every // copies and u - start >= every // 2:
                held[i] = c.choose(held[:i] + held[i + 1:], u)[0]
        for x in held:
            if u - start > max_gap + 2 * every:  # once the sections already waiting have had their turn
                gap[x] = max(gap[x], u - c.last[x] - 1)
            used[x] += 1
        c.practised(u, held, {})
    late = max(until - v for v in c.last.values())
    return c, gap, used, late


if __name__ == "__main__":
    for max_gap in (450, 600, 900):
        for seed in range(3):
            c, gap, used, late = simulate(sys.argv[1], max_gap, seed=seed)
            total = sum(used.values())
            print(f"max gap {max_gap}, seed {seed}: longest wait {max(max(gap.values()), late)}; sections never "
                  f"practised {[x for x in c.sections if not used[x]]}")
            if seed == 0:
                print("   share of practice (last death rate): " + ", ".join(
                    f"{x}: {100 * used[x] / total:.1f}% ({c.rate.get(x, UNKNOWN):.2f})" for x in c.sections))
