---
hide:
  - navigation
---

# Where it is now

*December 22, 2026. The project is taking a break here.*

**The main goal is done:** it clears Lunatic on one credit with no bombs. The bigger goal, never dying at all, works in a bit more than half of its runs.

<div class="numbers" markdown="0">
<div><span>full test runs</span><strong>320</strong></div>
<div><span>beat the final boss</span><strong>100%</strong></div>
<div><span>had no deaths</span><strong>56%</strong></div>
<div><span>had two deaths or fewer</span><strong>97%</strong></div>
</div>

You start the game with two spare lives, so two deaths or fewer is a clear even without picking up a single extra life. The worst run had four.

## Where it still dies

<div class="chart" markdown="0"><script type="application/json">
{"kind": "bars", "title": "Deaths by stage in 320 runs", "valueName": "deaths", "yMax": 100, "labelWidth": 70, "columns": ["Stage", "Deaths"], "points": [{"label": "Stage 1", "y": 1}, {"label": "Stage 2", "y": 18, "note": "15 at the boss"}, {"label": "Stage 3", "y": 11, "note": "8 at the boss"}, {"label": "Stage 4", "y": 51, "note": "32 in the two enemy sections"}, {"label": "Stage 5", "y": 25, "note": "13 on one attack"}, {"label": "Stage 6", "y": 88, "note": "67 at the final boss"}]}
</script></div>

The worst spots:

| Where | Deaths | What happens |
|---|---|---|
| [Final boss](the-game/stage-6.md), four of her ten attacks | 65 | Very little room, and it gets boxed in |
| [Stage 4](the-game/stage-4.md), between the bosses | 32 | Lasers close off the space around it |
| [Stage 6 opening](the-game/stage-6.md) | 19 | Enemies appear without warning, and it touches them |
| [Stage 5 boss](the-game/stage-5.md), last attack | 13 | It's too far to one side when the pattern closes in |
| [Stage 2 boss](the-game/stage-2.md), "Nine's Head" | 12 | Lasers and bullets from several sides |

## What it doesn't do

- **Pick up items on purpose.** Once its power is full, items aren't worth anything to it, so it ignores them.
- **Play for score.** It has never been told what the score is. The run in the clips ended with about 617 million points, but only because it survived.
- **Play anything else.** It only knows Reimu's first weapon type on Lunatic.

## Known problems

- **Practice doesn't always start where real play does.** An untrained network plays the lead-up to each part, and it plays very differently from the trained one. Some moments hardly get practised.
- **It sometimes ignores the look-ahead.** In about a third of its deaths, it was still being shown a safe move at its last chance to escape and picked something else.
- **It's better as an average.** The best network is [ten saved networks averaged into one](progress.md#the-trick-that-worked-best-averaging). Every single saved network we've tested does worse.

## Picking it back up

1. **Use the averaged network,** `average-wide22`. It's in the backup folder `runs/backup-2026-12-22-best-063` with the game tool it was tested with. Neither is on GitHub.
2. **Watch it play** with `tools/train/view.py`, which can also record a run with sound.
3. **Start with practice starts.** It's first on the [What's next](next.md) list, and it should come before any new training run.
4. **Then train on from the averaged network,** with less randomness, instead of starting again.
