---
description: "How good the Touhou 14 AI is today, where it still dies and what it can't do."
hide:
  - navigation
---

# Where it is now

*December 22, 2026. The project is taking a break here.*

**The main goal is done:** it clears Lunatic on one credit with no bombs. The bigger goal, never dying at all, works a bit more than half of the time.

<div class="numbers" markdown="0">
<div><span>full test playthroughs</span><strong>320</strong></div>
<div><span>would clear on one credit</span><strong>100%</strong></div>
<div><span>had no deaths</span><strong>56%</strong></div>
<div><span>deaths in the worst one</span><strong>4</strong></div>
</div>

You start the game with two spare lives, and the AI picks up more on the way. Even the playthrough with four deaths still had lives to spare. The tests do top its lives up if they run low, but that only happened in 4 of the 320, after a single early death each time.

## Where it still dies

<div class="chart" markdown="0" data-chart="{&quot;kind&quot;: &quot;bars&quot;, &quot;title&quot;: &quot;Deaths by stage in 320 playthroughs&quot;, &quot;valueName&quot;: &quot;deaths&quot;, &quot;yMax&quot;: 100, &quot;labelWidth&quot;: 70, &quot;columns&quot;: [&quot;Stage&quot;, &quot;Deaths&quot;], &quot;points&quot;: [{&quot;label&quot;: &quot;Stage 1&quot;, &quot;y&quot;: 1}, {&quot;label&quot;: &quot;Stage 2&quot;, &quot;y&quot;: 18, &quot;note&quot;: &quot;15 at the boss&quot;}, {&quot;label&quot;: &quot;Stage 3&quot;, &quot;y&quot;: 11, &quot;note&quot;: &quot;8 at the boss&quot;}, {&quot;label&quot;: &quot;Stage 4&quot;, &quot;y&quot;: 51, &quot;note&quot;: &quot;32 in the two enemy sections&quot;}, {&quot;label&quot;: &quot;Stage 5&quot;, &quot;y&quot;: 25, &quot;note&quot;: &quot;13 on one attack&quot;}, {&quot;label&quot;: &quot;Stage 6&quot;, &quot;y&quot;: 88, &quot;note&quot;: &quot;67 at the final boss&quot;}]}"></div>

The worst spots:

| Where | Deaths | What happens |
|---|---|---|
| [Final boss](the-game/stage-6.md), four of her ten attacks | 65 | Very little room, and few safe moves left |
| [Stage 4](the-game/stage-4.md), the two enemy sections | 32 | Lasers close off the space around it |
| [Stage 6 opening](the-game/stage-6.md) | 19 | Enemies appear without warning, and it touches them |
| [Stage 5 boss](the-game/stage-5.md), last attack | 13 | It had drifted left each time, which is risky but often survivable |
| [Stage 2 boss](the-game/stage-2.md), one attack | 12 | Lasers from several sides at once |

## What it doesn't do

- **Pick up items on purpose.** Once its power is full, items aren't worth anything to it. It still picks up plenty by accident, including extra lives.
- **Play for score.** It has never been told what the score is. The playthrough in the clips ended with about 617 million points, but that wasn't what it was trying to do.
- **Play anything else.** It only knows Reimu's first weapon type on Lunatic.

## Known problems

- **Practice doesn't always start where real play does.** The AI practises the game in pieces. To reach a piece, training uses a beginner network that can't be hurt, and it arrives later and in different places than the real one would. So some moments hardly get practised.
- **It sometimes ignores its own warnings.** It's told how long each move stays safe, which we call the [look-ahead](how-it-works.md#what-it-sees). In about a third of its deaths, it still had a safe move at its last chance and picked another.
- **Single networks go up and down.** The best one is [ten saved networks averaged into one](progress.md#the-trick-that-worked-best-averaging).

??? note "For whoever picks this up again"
    1. **Use the averaged network,** `average-wide22`. It's in the backup folder `runs/backup-2026-12-22-best-063` with the game tool it was tested with. Neither is on GitHub.
    2. **Watch it play** with `tools/train/view.py`, which can also record a playthrough with sound.
    3. **Fix the practice starts first.** That's at the top of [What's next](next.md), and it should come before any new training.
    4. **Then train on from the averaged network,** with less randomness, instead of starting again.
