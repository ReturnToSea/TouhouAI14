# Log

Newest first.

## 2026-12-22

### A smarter look-ahead, tested on recordings: not worth building now

- **Idea:** today's look-ahead says how long each of the 18 moves can be *held*. The smarter one lets the player change direction at every decision (2 frames), and gives for each first move how long the best sequence lasts and how much room is left. Tested on recordings, with no training and no hook change.
- **Data:** 40 new whole-game runs of the best network (`average-wide22`, seeds 2001-2008, `evaluate.py --save-steps`, new): 62% with no death, 0.45 deaths per run. With the earlier 280 runs: 320 runs, 194 deaths, 0.61 per run, 56% with no death, final boss beaten in all. Normal moments: 200 per section and copy, none within 90 decisions of a death.
- **Method:** both look-aheads were worked out from the same network inputs (`native/reach.c`, `tools/train/lookahead_test.py`): the 64 bullets flying straight, enemies as 8 px circles and bosses as 24 px, lasers from their nearest point. Held moves worked out this way match the game's look-ahead in 77-99% of cases by section when something is in the way (weakest: Stage 1 and 3 midbosses).
- **Earlier warning: no.** With false alarms set to 5% of normal moments in the same section, share of deaths flagged:

| Frames before the hit | 10 | 20 | 30 | 40 | 60 |
|---|---|---|---|---|---|
| Today's look-ahead (number of clear moves) | 67% | 52% | 33% | 23% | 20% |
| Smarter, room left after 20 frames (its best measure) | 42% | 39% | 26% | 10% | 6% |

- **Looking 60 frames ahead** instead of 30 didn't help either version much.
- **Ways out: partly.** 20 frames before the hit, a held move was clear for 30 frames in 75% of deaths, and some sequence in 87%. The last time a way out existed and the move taken closed it (median 5 frames before the hit), by death:
    - 61 (31%): today's look-ahead already showed a clear held move, and the network didn't take it.
    - 69 (36%): no held move was clear, but the one that could be held longest was a way out.
    - 28 (14%): only the smarter look-ahead shows the way out.
    - 36 (19%): no such moment in the last 3 seconds.
- **Cost:** about 55 ms a decision on one thread for 30 frames, 390 ms for 60. A whole-game run is about 40,000 decisions, so 37 minutes of searching for a run that now takes about 25 seconds. It would need a far faster version.
- **Decision:** shelved. In most deaths the network already had the information and didn't use it well, which points at practice (starts that match real play) rather than more inputs.
- **Limits:** "a way out" means clear for 30 frames in the rebuilt scene, not a death avoided. New bullets, curving bullets and the bend of curved lasers aren't in it.

### Watching and recording full runs with sound (`build-v16`, `tools/train/view.py`)

- **Sound on:** copies with sound couldn't be set up, since the setup pass saves snapshots and those need `nosound`. Whole-game evaluation runs never restore
  one (each starts with the game's restart), so with sound on they now go without. The hook also unmutes the game: Windows had remembered the mute from
  training copies, which recorded as silence.
- **Picture:** capturing the window from outside (Windows' own window capture, through ffmpeg) got only 32 and then 21 different pictures a second of 60. The hook now copies each picture as the game
  presents it (`native/video.c`) into shared memory for `view.py`, which passes them to the graphics card's encoder: 60.0 a second in two tests, with
  5 or 6 lost only while the encoder starts, before the run.
- **Sound recording:** `native/game_audio.c` records one process's sound only. Each frame's sound is taken from the time it was drawn, because the
  game runs at slightly under 60 frames a second. **Not checked by ear yet.**
- **First full recording:** seed 1007, no deaths, final boss beaten, 79,744 frames, score about 617 million, 22 min 20 s, 4.0 GB; no frame lost during the run, 60 different pictures a
  second at three places checked. In `runs/full-video/` (not in git). The same seed watched live earlier lasted 79,875 frames, so it isn't the same run move for move (a copy's first
  runs don't always repeat).
- Training and evaluation copies start with sound off and never wrap the present call. **Not yet checked:** a training or evaluation run on `build-v16`; do that before using it for either.

### Sharper choices: random play can match top-choice play without training

Training plays by rolling the policy's odds; evaluations take the top choice. Test: the best network with its last actor layer multiplied by 2 and by 4,
which sharpens the odds and leaves the top choice the same. 120 full runs each, seeds 1001-1006, `build-v15`:

| Play | Deaths per run (95%) | Runs without a death |
|---|---|---|
| Random, as trained | 1.93 (1.69-2.17) | 15 |
| Random, sharpened x2 | 0.82 (0.68-0.97) | 46 |
| Random, sharpened x4 | 0.64 (0.50-0.78) | 62 |
| Top choice | 0.64 | 66 |

**Verified:** about two thirds of the deaths in random play come from the randomness, and at x4 random play is as good as the top choice. So a
follow-up run can start sharpened and practise nearly the play that is evaluated. **Not shown:** that training this way improves the top choice; it explores
less. The entropy bonus (0.01) would also pull the odds flat again, so it has to come down with it.

### Two independent reviews of the deaths

One reviewer saw the findings and proposed fixes, the other the raw data (and, by accident, some commit titles). Both put the practice starts first and lower
entropy in the next run. Checked here and changed because of them:

- **Stage 5 boss:** "other passes stay near x 0" was wrong. 18 of 84 passes drifted to x -43 or further and 15 of them survived. It is a risk, not the whole cause.
- **Stage 4 midboss:** half of practice starts after frame 5,042 because the 4 snapshots are 20 frames apart (5,003 to 5,063), not because of the untrained
  setup pass. The setup pass explains the wrong place.
- **Stage 6 opening, measured on 60 more full runs:** enemies appear at exact frames, 30 apart in groups, in a box of about 32 by 64 px (x 128 to 160 either side, y 97 to
  160), and can kill on the frame they appear. None of the 16 deaths was by a group's first enemy, and the player moved into the box within the last 30 frames. Why it does is
  **unknown**: damage reward against a small death penalty (34, 200 at bosses) and the coarse time input (frames / 3,000) are both possible.
- **A practice bug:** from update 27,695 to 27,865 one copy's 4 Stage 2 boss snapshots were taken where the player was hit at once: 191,634 episodes of 2 frames, all
  deaths. After the best network's last checkpoint, so it isn't affected. Starts like that need rejecting.
- **The look-ahead only holds one move.** One reviewer searched move sequences before the Stage 6 boss phases 5-8 deaths (bullets flying straight, none fired later): 20 frames before the hit a held move was
  clear for 30 frames in 61% and some sequence in 100%. **Not rechecked here.**

### Backup

`runs/backup-2026-12-22-best-063` (not in git): the best network, its 10 checkpoints, `build-v15`, the code and the results, with checksums (verified).

### Where and why the best network still dies

All 176 deaths of the 10-checkpoint average's 280 full runs, from the death logs (the last 3 s of inputs, replayed through the network: the
recorded move was its top choice every time), plus the player's position in 84 more full runs.

| Group | Deaths | What happens |
|---|---|---|
| Stage 6 boss, phases 5-end | 58 | Dense bullets. Usually down to 3 or fewer clear moves of 18 by 30 frames before the hit |
| Lasers in Stages 2 and 4 | 31 | Cornered early: by 20-24 frames before the hit there is usually one clear move or none |
| Enemies or a midboss at a fixed time and place | about 27 | Stage 6 opening 16 (enemies appear on the player, no warning), Stage 4 midboss 7, Stage 2 midboss 3, Stage 5 second stretch 1 |
| Stage 5 boss, frames 14,679-14,997 | 13 | All 13 had drifted left to x -43 to -61; other passes mostly stay near x 0 (corrected above) |
| Everything else | 47 | Spread over 14 sections |

- **It gets cornered before the final mistake.** 136 deaths are "wrong choice" (a clear move existed in the last 3 s), but the last one usually came
  about 8 frames before the hit, with one clear move left, which the network gave about 5%. 140 of the 176 last had 6 or more clear moves at least 15 frames before.
- **Stage 4 midboss:** all 7 at frame 5,042, when it turns solid. In the two looked at step by step, the network steered at it for up to 28 frames with
  its own look-ahead showing the hit and 14 to 17 other moves clear.
- **Stage 6's last phases:** survivors stand in the same place as the deaths (x 0, y 150-180), so there the place isn't the mistake.

**Practice also starts in the wrong place** (the untrained setup pass again), in almost every section. Medians:

| Section | Real runs (x, y) | Practice (x, y) |
|---|---|---|
| Stage 4 midboss | 140, 32 | -19, 285 |
| Stage 5 midboss | 27, 37 | 47, 327 |
| Stage 5 boss, phases 5-end | 20, 168 | -108, 171 |
| Stage 6 midboss | 161, 45 | 22, 205 |
| Stage 6 boss, phases 9-end | 171, 55 | 121, 209 |

For the Stage 4 midboss, half of practice starts at or after frame 5,042, once the danger has passed, and the rest from a different place.
**Verified:** the mismatch. **Not shown:** that it causes these deaths, though it fits the Stage 4 midboss.

### Whole-game run 1 finished; its result is an average of 10 saved networks

Reached 30,000 updates at 8:45 AM, no errors, no replacements since the restart; 1.35 billion steps, 1.16 million episodes. Greedy full runs on `build-v15`:

| Network | Runs | Deaths per run (95%) | Runs without a death |
|---|---|---|---|
| **Average of 10, 18,033-22,191** | 280 | **0.63 (0.54-0.72)** | **153 (55%)** |
| Average of all 25, 18,033-29,754 | 280 | 0.83 (0.74-0.93) | 113 (40%) |
| Average of the last 10, 25,159-29,754 | 120 | 0.88 (0.72-1.05) | 45 (38%) |
| Final network, 30,000 | 120 | 0.90 (0.73-1.07) | 48 (40%) |

The first two played seeds 1001-1006 and then 1007-1014, which weren't used to choose them: 0.62 and 0.93 there. **Verified:** the 10-checkpoint average is the best of these.
Kept as `average-wide22.pt` in `runs/avg-test/checkpoints/`. Its 176 deaths: Stage 6 boss phases 5-8 31 and 9-end 27,
Stage 4 second stretch 19, Stage 6 opening 16, Stage 4 opening 13, Stage 5 boss phases 5-end 13, Stage 2 boss 12.

### Practice in the "second stretch" sections starts later than real runs do

**Correction:** the entry for update 26,000 guessed that randomness in training hides the left-wall habit in Stage 5. Tested: the same network played
Stage 5's second stretch as a practice section 300 times each way, with 4 deaths greedy and 12 sampled, against 29 in 120 greedy
full runs. So the difference is between practice and full runs, not the randomness.

**Cause of the difference (measured):** training's setup pass is played by the untrained network, invincible, which usually lets the midboss time out. The trained
network beats it much sooner. The stage's enemies come at fixed frames, so late practice skips the first ones. Real starts are from 60
full runs of the best network, practice starts from all of this run's training copies:

| Second stretch of | Real start, median (5-95%) | Practice start, median (5-95%) | Practice later than 95% of real runs |
|---|---|---|---|
| Stage 1 | 3,528 (3,506-3,555) | 3,865 (3,865-5,312) | 100% |
| Stage 2 | 3,516 (3,451-3,588) | 5,344 (4,127-5,885) | 100% |
| Stage 3 | 4,355 (4,305-4,414) | 5,175 (4,598-6,165) | 100% |
| Stage 4 | 6,094 (6,050-6,174) | 6,990 (6,382-7,752) | 100% |
| Stage 5 | 5,961 (5,923-5,999) | 7,099 (6,498-7,554) | 100% |

Only the 3 whole-game copies practise the skipped parts. The later parts of split boss fights also start late, but boss
phases run on their own timers, so that probably matters little (not checked). Power matches from Stage 3 on.

**How much it matters:** in four other networks from this run (one is the final), 57 of 76 deaths in Stage 5's second stretch and 16 of 33 in
Stage 4's came at frames that under half of practice reaches. In the best network it is only 7 of its 176 deaths (all in Stage 4), so the fix would mostly stop habits like
the left wall from forming. It wouldn't by itself remove most of what's left. **Not shown:** that better starts fix the habit.

The late starts were known for Stage 1 on 2026-12-18 but only the section's end was changed then. Section evaluations use the same kind of
starts, so they understate deaths in these sections too.

### Update 26,000: the newest 10-checkpoint average is worse, at one spot in Stage 5

The mean of the 10 newest kept checkpoints (20,986-25,683), 120 greedy full runs on seeds 1001-1006, no errors: **0.92 deaths per run
(0.74-1.10), 49 of 120 without a death.** The best so far, the 10 from 18,033-22,191, had 0.64 and 66 on the same seeds (difference +0.04 to
+0.51, 95%).

Stage 5's second stretch explains most of it: 29 deaths against 2, 27 of them by touching an enemy (the left-wall habit below). Without
that section the two are about equal: 0.68 and 0.63.

**Training hardly sees it.** Practising that section, the run dies in about 3% of attempts, flat since 19,000, while greedy full runs died there
24 times per 100. (Tested later and wrong, see above:) Training plays with randomness, which probably keeps moving the player off the wall, so there is little to learn
from. The entropy hasn't fallen since 18,000 (2.13 to 2.18). This is a reason to try a lower entropy weight in a follow-up run.

### Averages of saved networks to update 23,691: the best is 0.64 deaths per run

Greedy full runs on `build-v15`, 60 on seeds 1001-1003 and 60 on 1004-1006. All are plain means of kept checkpoints.

| Network | Seeds 1001-1003 | Seeds 1004-1006 | Both (95%) | Runs without a death |
|---|---|---|---|---|
| 18,034 alone | 1.10 | 1.07 | 1.08 (0.90-1.27) | 43 of 120 |
| 7, 18,033-20,020 | 0.88 | 0.80 | 0.84 (0.68-1.02) | 53 of 120 |
| 5, 20,174-22,191 | 0.70 | 0.87 | 0.78 (0.62-0.96) | 53 of 120 |
| **10, 18,033-22,191** | 0.72 | 0.57 | **0.64 (0.50-0.79)** | **66 of 120** |
| 13, 18,033-23,691 | 0.83 | 0.70 | 0.77 (0.61-0.93) | 58 of 120 |
| 3, 22,636-23,691 | 1.00 | - | - | 21 of 60 |
| 5, 21,696-23,691 | 1.20 | - | - | 19 of 60 |

**Verified:** the three averages tested on both seed sets since the last entry beat 18,034 alone. **Not shown:** which of the averages is best;
the 10 against the first 7 is -0.42 to +0.02. The 10 was the best of several tried, but the second seed set was new to it.

**The newest checkpoints have picked up a bad habit.** The average of 21,696-23,691 died 20 times in Stage 5's second stretch (1 for
20,174-22,191), 16 of them by touching an enemy. There, an enemy appears at the left edge every 40 frames, at a height that varies by about
60 px, and these networks sit against the left wall at that height. All 36 contact deaths there, checked across six networks, were at
the left wall (x -183 or -184, y 98 to 188). The look-ahead can't show an enemy before it exists, but the time and area are fixed, so it can be learned.

**So** the last network isn't automatically the run's best; the result should be picked by testing, on seeds not used to pick it.

### Update 22,072: 2.25 deaths per run alone, 0.70 averaged

60 greedy full runs each (seeds 1001-1003, `build-v15`). Averages are plain means of the checkpoints' weights.

| Network | Deaths per run (95%) | Runs without a death | Most in a run |
|---|---|---|---|
| 18,034 | 1.10 (0.83-1.38) | 21 | 4 |
| 22,072 | 2.25 (1.82-2.72) | 7 | 7 |
| Average of 7, 18,033-20,020 | 0.88 (0.67-1.12) | 24 | 3 |
| Average of 5, 20,174-22,191 | 0.70 (0.52-0.88) | 26 | 3 |
| Average of 10, 18,033-22,191 | 0.72 (0.50-0.95) | 33 | 3 |

**Verified:** 22,072 is a bad moment, not a decline: the average of the checkpoints around it has 1.07 to 2.03 fewer
deaths per run. **Not shown:** that the new averages beat the earlier one (0.70 against 0.88, difference -0.48 to
+0.12), or that 10 checkpoints beat 5.

22,072's extra deaths are mostly the Stage 4 boss (33 in 60 runs, 5 at 18,034; 4 with the average of 5), the Stage 4
second stretch (28, 11; 5) and the Stage 2 boss (19, 6; 3). The Stage 4 boss had roughly half its earlier practice from about 20,500 on
(the false stalls probably explain part of it), but its death rate in sampled training stayed near 20%.

**In training, 16,000 to 22,000:** most sections' death rates are flat and the entropy hasn't fallen (2.14 to 2.17).
Single checkpoints are too noisy to judge the run by, so the next check, at 24,000, tests an average.

### Whole-game run 1 restarted with the stall fix

Stopped at update 21,149 (11:57 PM on 2026-12-21, on 11 copies) and resumed at 11:58 PM with 12 copies, the same build (`build-v15`) and
settings. The network before the restart is kept as `update-21150.pt`. The first 5 new copies each started at 512
steps and had a share set by their own speed one round later (Stage 3 midboss 3,295, Stage 6 opening 4,741, Stage 2 midboss 2,589); rounds of 2.3 to 5.3 s, no replacement.
**The Stage 4 boss, the section that stalled:** a copy switched to it at update 21,382; 512 steps, then 967 and about 1,150 from there, with
rounds of 2.4 to 5.1 s and no stall.

## 2026-12-21

### Whole-game plan, and step a: sections for all six stages

Decided to build every stage's setup and train on the whole game (plan:
[whole-game training](notes/plan.md#whole-game-training-the-plan-agreed-2026-12-21)): Stage 5's
boss in 2 sections and Stage 6's in 3; 21 inputs for stage, kind of section and boss phase; copies
switching section every 150 updates by need; evaluation every 1,000 updates; Stage 1's reward sizes
for the first run. Every stage has Stage 1's shape (measured from the whole-game audit).

**Step a, built (`native/episode.c`, `build-v5`):** a table of 27 sections in play order (Stage 1's
are 0-3, as before); a count of the phases ended in the current boss or midboss fight, set from the
table when an episode starts from a snapshot (the count isn't in game memory); a split boss section
ends when its last phase ends; the boss section starts after the dialogue in Stages 2-6 (Stage 1
keeps its frame rule, so its starts are unchanged); the stage boss hands over to the next stage's
opening once the stage number changes. The second stretch's safety limit (frame 8,000) was passed
before the dialogue in Stages 3-5 on the first check, so in Stages 2-6 it counts 12,000 frames into
the section instead.

**Checked:** an invincible whole-game play-through with the random network (`check_episodes.py
--whole-game`): all 27 sections in order, each ending at the right event (the midboss arriving or
leaving, the dialogue, the Stage 5 boss after its 4th phase, the Stage 6 boss after its 4th and 8th,
the boss leaving), none at the safety limit. **Stage 6's second stretch is only 180 frames** (no
enemies before the dialogue): not worth training as a section. The 13,000-frame trace with the AI on
is identical to the reference, and run 6's final network on `build-v5` played every episode of seed
1001 (100 per section and 100 full runs) exactly as on `build-v3`.

### Step b: snapshots for any section

Decided to change section through the existing refresh instead of a restart inside the same copy:
training waits for every copy each round, so a copy playing through to its new section (30-90 s)
would hold up all the others, while a refresh sets up a new copy beside the old one and swaps them
(399 refreshes in run 6, median 25 s, never holding training up). The PC has 24 threads for 12
copies. A whole-game play-through takes about a minute, launch included.

Built (`native/hook.c`): each section's snapshots go in slots `slot_base(section)` to +3, Stage 1's
unchanged (section × 4), later sections reusing the slots of the Stage 1 section in the same place
(a copy holds one section); the opening of any stage gets the random warm-up and the evaluation's
stage-start slot. `check_rollout.py --section` takes 1-27, `evaluate.py` finds any section's slots.

**Checked** with `check_rollout.py` (setup pass to the section, then 3 synchronous rollouts, every
step's value and action probability recomputed in PyTorch, rewards summed per episode against the
hook's episodes file) on sections 6 (Stage 2's midboss), 21 (Stage 5's boss, second part) and 27
(Stage 6's boss, last part): every copy reached its section and took its snapshots; values and
probabilities matched (differences under 1.3e-7). In section 27 a few episodes' step rewards came to
0.13 or 0.26 less than the hook's total: damage on the first frames of an episode, from the player's
shots already in flight in the snapshot, before the network's first decision. Those frames are
credited to no step by design (the network didn't cause them), so this isn't a fault, and it's the
same in every section (it just shows in a boss that's hit right away). Not changed.

### The game's exe made "large address aware"; step c: stage, section and phase inputs

**Snapshots in later stages didn't fit.** A second check of section 21 failed at its 4th snapshot:
"no memory for 234,897,408 bytes". A snapshot copies the game's memory region up to its highest use,
about 98 MB in Stage 1 but about 224 MB by Stage 5, so 4 snapshots need about 900 MB, and a 32-bit
copy has 2 GB of address space in all (the first check of the same section had passed by luck of
layout). **Decided:** set the "large address aware" flag in the working copy's `th14.exe` header
(`editbin /LARGEADDRESSAWARE`, `tools/pc/large_address.bat`), which gives it 4 GB on 64-bit Windows.
Header characteristics 0x103 became 0x123; nothing else in the file changes. The clean backup is
untouched, and `game/th14.exe` keeps the original. **Checked:** the 13,000-frame trace with the AI
on is identical to the reference, and sections 21 and 27 took all 4 snapshots (17-20 ms each).

**Step c, built (`native/observe.c`):** the 5 section inputs become 21: the stage (6), the kind of
section (4), the phase of the current midboss or boss fight (10, from the hook's phase count; none
in enemy sections), frames into the section (1). 693 inputs. Older networks keep theirs: 677 with
`OBS_OLD_SECTION`, 623 and 589 as before, chosen from the input count. **Checked** in synchronous
rollouts: section 21 gives stage 5, boss, phase 4 on every step; section 27 stage 6, boss, phase 8;
section 15 stage 4, second stretch, no phase; section 6 (Stage 2's midboss) stage 2, midboss,
phases 0 and 1. Stage 2's midboss counts a short opening phase first (360 frames, no bullets, seen in
the audit too), so its real attacks are phases 1 and 2; harmless, since the numbering is always the same.
The trace with the AI on is identical to the reference.

### Steps d, e and g: whole-game episodes, section choice, step quotas; checks

**d. Whole-game episodes** (`native/hook.c`, `ai_full_stage` 2): a full run goes on past each
stage's boss into the next stage (as it already waited between sections), ending at a death, after
Stage 6's boss, or at 120,000 frames. Deaths are counted per section (27), and the full-runs file
gains `end_section` and `deaths_by_section`. A hit between sections costs the next section's death
penalty. **Checked:** random play, invincible, synchronous rollouts from the Stage 1 start: one
episode ran Stage 1 to Stage 5 with every section's inputs right and no wrong end, until the
80,000-frame cap then in force (random play only passes bosses by timing out every phase, hence the
raise to 120,000).

**e. Section choice** (`train.py --whole-game N`): N copies each train one section and change it
at each refresh (`--refresh-updates`): evenly (fewest copy-updates, kept in `sections.json` for a
resume) until `--even-updates`, then half evenly, half the highest training death rate over the
last 250 updates; never section 24 (Stage 6's 180-frame second stretch); a section another copy
holds is left out while others are free. `--full-copies` play whole-game episodes. **Checked** in
trials of 16 and 30 updates: switches by both rules, no failures, every copy closed at the end.

**Rounds were 10 times slower than run 6** (about 18 s, against 1.75 s). Each copy's own speed,
sampled during a trial: Stage 4's second stretch 430 frames/s, Stages 5-6 1,000-1,900, Stage 1 and
the whole-game copies 4,100-4,900; every copy waited for the slowest (the fast ones idle about 90%
of each round). Stage 4's cost is the look-ahead's curved lasers (2026-12-19 audit: 1,105 of 1,668
µs a decision). Not the refresh: a trial with no refreshes was as slow.

**Per-copy step quotas** (agreed): each copy's share of the round's 49,152 steps follows its own
measured speed (steps per second while collecting, averaged over rounds, a copy's first round left
out since its buffer began early), at least 512 steps, up to the buffer's new size of 16,384. The
hook's step header has a `wanted` count (default 4,096, so other tools are unchanged). On by
default with `--whole-game`. Every step is still collected with the current network. **Result:**
rounds of about 4 s (30-update trial: 3.6-4.8 s), 4.5 times faster. Slow sections now give fewer
steps per update (the Stage 4 copy about 800-1,500 of 49,152), which the death-rate choice can
make up for; the curved-laser speed-up is next in the plan.

**Stage 5's wrapping bullets:** with quotas, buffers from Stage 5 copies began to be left out by
the input check: a bullet's next-frame movement input of about 60, a bullet wrapping to the other
edge of the screen (about 480 px in a frame). In the 693-input layout the two movement inputs are
now capped at ±4 (32 px a frame); older layouts are unchanged. **Checked:** a 30-update trial with
no buffer left out; the AI-on trace identical.

**g. Checks:** 60,000-frame invincible traces at normal and no-draw speed are identical (they
reached Stage 3); the AI-on Stage 1 trace is identical to the reference.

### Whole-game run 1 started

`whole-run1`, started 2:56 AM on `build-v6` (frozen copy of this code): `--whole-game 9
--full-copies 3 --refresh-updates 150 --even-updates 1000 --total-updates 30000`, a new network
(693 inputs, 128 units), the same rewards and PPO settings as run 6, quotas on, no automatic
evaluations (the evaluation covers only Stage 1 until step f). The learning rate is planned over
30,000 updates (about 33 hours at about 4 s a round), against run 6's 10,000: each section gets
roughly a ninth of the practice Stage 1's sections had in run 6, so 10,000 would have run the
learning rate down first. Run in parts, resumed with `--resume`. First 24 rounds: 3.4-4.2 s each,
all 12 copies alive, no problems. Run 6 and its builds are untouched.

### Whole-game run 1 overnight, the whole-game copies' crash, and the resume

**Overnight** (update 9,393 by 10:34 AM; rounds about 2.6 s). The 9 section copies ran from 3:30
to 9:30 AM without a single failure. Training death rates fell in the hard sections (update 1,341 →
8,314: Stage 3 midboss 51% → 24%, Stage 4 opening 73% → 48%, Stage 6 boss part 1 87% → 48%), with
Stages 1 and 2 at 1-6%. A viewer playing the network's most likely move (update about 590, lives
topped up) went from Stage 1 through Stage 6's last boss in one run: 96,070 frames, 11 deaths
(none in Stages 1, 2 and 5).

**The whole-game copies crashed** (5 crashes at `0x47d8ae`/`0x47d8b1`, and 2 freezes, in their first
35 minutes), until the 3-per-hour replacement limit dropped all three. Section copies never did.
`0x47d830` unloads an animation file and walks the animation manager's lists of running
animations; the call chain (`0x436409` → `0x422800`) is the game setting up a new stage. So the
pattern is a snapshot restore followed later by the game unloading a stage, which only whole-game
copies do (a section episode always ends inside its stage). The cause inside the game isn't known:
the manager's memory is inside the snapshot (all game allocations are in the hook's heap region),
so it isn't simply unsaved. The viewer, back at Stage 1 after the whole game, crashed in `d3d9.dll`.

**Fix (`build-v7`):** when a whole-game episode ends outside its starting stage, the game's own
restart first (counted in the new `train_restarts`, shared block version 26), then the restore once
Stage 1 plays. **Test:** 4 copies playing whole-game training episodes with the update-9,300 network
for 20 minutes: copies 1-3 made 618 returns from later stages (furthest section 25) with no crash;
copy 4 crashed on its first return, in the same function during the restart. About 1 in 600, against
about 1 in 30 before: much rarer, not gone. Also in `train.py`: a new copy starts with the quota of
the copy it replaces (a new Stage 4 boss copy at 4,096 steps took over 30 s and was replaced as
stalled, update 1,241), and a buffer over its quota is accepted.

**Resumed** at 10:38 AM on `build-v7` with `--resume` and `--max-replacements 10`, so a rare crash
relaunches a copy instead of dropping it: 12 copies, rounds about 1.9 s. If crashes stay frequent,
the stronger fix is whole-game episodes that never restore a snapshot (a game restart and a new seed
each time).

**The restart-first fix wasn't enough in training:** 9 whole-game copy failures in the first 12
minutes after the resume, all straight after the game restart began, nearly always on a copy's first
or second return (in the test, the copies that survived their first return then made 200 more each).
So a restore followed by a stage unload can crash even with the restart. **Second fix
(`build-v8`):** whole-game episodes never restore a snapshot. Each starts with the game's own
restart to the Stage 1 start, then two new random numbers and a 0-60-frame random warm-up (none in
evaluation), as normal play's restart does; section copies keep their snapshots (a section never
unloads a stage). **Test:** 6 copies, whole-game training episodes with the current network, 15
minutes alongside training: 1,063 restarts, no crash, all copies alive; 178 of 178 episodes in one
copy had different seeds. The `build-v7` whole-game copies were meanwhile dropped again at 10:52 (10
replacements in an hour). **Resumed** on `build-v8` at 11:11 AM from update 9,988: 12 copies, rounds
about 1.9 s.

**Sleep:** the PC slept at 9:30 AM (5 hours idle) and woke at 9:47; 8 copies crashed around it and
were relaunched. The sleep setting is left as it is, by choice.

### Curved lasers carried on between decisions

Stage 4's decisions were slow because every curved laser's future was worked out afresh each time.
Now each laser's copied states and rectangles are kept, and carried on at the next decision if the
laser read now is byte for byte the state predicted for it and the game memory the copy reads is
unchanged. **Checked** over the whole game in 2 copies: 4.2 million frame checks, 0 differences.
Stage 4: decision 2,319 to 1,462 us, frames per second per copy 671 to 966 (+44%). The same
evaluation on the old and new builds gave 1,620 of 1,620 identical section episodes.

### Whole-game evaluation

`evaluate.py --sections all --whole-game` plays every trained section and whole games, and counts
deaths by stage and section. Whole-game run 1 so far (greedy, 3 seeds; section clear rates averaged
by stage, then deaths per whole-game run):

| Update | S1 | S2 | S3 | S4 | S5 | S6 | Deaths per run |
|---|---|---|---|---|---|---|---|
| 2,242 | 100 | 82 | 58 | 78 | 87 | 78 | 10.37 |
| 5,123 | 98 | 92 | 67 | 71 | 92 | 66 | 7.98 |
| 8,311 | 100 | 82 | 64 | 57 | 83 | 69 | 12.03 |
| 10,558 | 99 | 83 | 88 | 61 | 91 | 66 | 12.52 |

At 10,558 the Stage 6 boss's phases 5-8 alone cost 6.03 deaths per run, up from 1.3 at the first
evaluation. Cause unknown so far.

### Stage 3 deaths with no warning: a bullet's last test

A bullet removed by its own queue (a cancel, `0x400`, or a split, `0x2000`) is still moved and tested
once more in that update (`0x416700` never checks its state after the queue). The look-ahead took it
as already gone. Now it is moved and tested that last time. **Checked** by replaying update 2,242 on
the same Stage 3 starts: midboss clears 13 to 33 of 40, unwarned deaths 61 to 0 over the midboss and
boss (the boss still killed 39 of 40, by contact and wrong moves). Whole-game audit clean.

### Enemies that turn solid: contact timing in the look-ahead

**Cause.** Many enemies come in with the no-contact flag set, and their script clears it after a wait.
The look-ahead judged contact by the flags now, so an enemy over the player could turn solid and kill
in the same frame with no warning. The Stage 4 and 5 midbosses do it too, at fixed frames (5,042 and
4,832-4,833), which only whole-game runs showed: the sections start after it.

**Fix (`build-v11`).** The look-ahead plays each enemy's script threads forward for what decides
contact, and tests the enemy only in the updates the game would
([rules](notes/audit.md#when-an-enemy-can-be-touched-2026-12-21)). The input layout is unchanged.

**Checked:**
- Whole-game audit, 3 copies: about 12 million predictions 1, 8 and 30 frames ahead, 0 wrong either
  way. Enemies turned solid 405 times, all known from every earlier frame checked. Taking the state as
  staying the same, as before, was wrong 11,860 times at 30 frames.
- The same network (update 10,558) and seeds, 60 whole-game runs. The new build also has the Stage 3
  fix, so Stages 2-4 can include its effect:

| | Before | After |
|---|---|---|
| Deaths per run | 12.52 | 9.63 |
| Stage 4 deaths per run | 2.62 | 1.63 |
| Stage 5 deaths per run | 1.42 | 0.07 |
| Stage 5 runs without a death | 17% | 93% |
| Unwarned enemy contact deaths, all runs | 149 | 9 |

**Not fixed:** 9 unwarned contact deaths remain (Stage 3 boss 2, Stage 4 boss 5, Stage 6 opening 2);
cause not checked. In section episodes the Stage 3 boss got worse, 22 to 33 deaths in 60, mostly
contact with the boss; not explained yet. Stage 6 hardly changed (7.32 to 7.05).

### The first whole-game runs in a copy don't repeat exactly

The same network, seeds and build (`build-v8`) played 60 whole-game runs twice: 44 were identical
from start to finish and 16 differed, always the first runs of a copy (the first 4, 12 and 0 of 20 in
the three copies). From then on every run matched. The new builds show the same pattern, so they
didn't cause it. Section episodes always repeat exactly. **Cause unknown.** Whole-game results should
be compared as averages, not run by run.

### Whole-game run 1 moved to `build-v11`

Stopped at update 12,441 and resumed on `build-v11` with the same network and settings, for the
better warnings. The first resume failed at once: a variable in `train.py` hid the `sections` module
(a mistake from the evaluation change, not run until now). Fixed; training was stopped for about 8
minutes and lost nothing. **Speed** (one copy each, with training on the same PC): enemy paths take
at most 6 us more per decision; other differences, up to 11% slower in Stage 4, are unconfirmed.

Causes of the 578 deaths in the 60 whole-game runs above (`eval-contact1`): 511 wrong choice, 43
contact with an enemy or boss (31 at the Stage 3 boss), 24 boxed in. Of the 43, 9 had no warning and
17 only 3-4 frames' warning.

### Hard sections were going without practice; new rule for choosing them

**Found** while asking why the Stage 6 boss's phases 5-8 cost 6 deaths per run: training had given
that section no practice from about update 5,000 to 11,000. Half the picks went to the section with
the fewest copy-updates, which skipped a hard section once it had had extra practice; the other half
to the highest death rate over the last 250 updates, which a section nobody practises doesn't have.
Stage 4's opening and second stretch and Stage 5's opening were being skipped the same way.

**Test:** update 10,558 against 12,391, on `build-v11`, 60 episodes per section:

| Section | Updates practised in between | Cleared before | After |
|---|---|---|---|
| Stage 6 boss, phases 5-8 | 1,003 | 0 | 32 |
| Stage 4 opening | 0 | 22 | 7 |
| Stage 4 second stretch | 0 | 36 | 29 |
| Stage 5 opening | 0 | 56 | 58 |

So hard sections are forgotten without practice; easier ones hold up. Practice isn't the whole
answer: most of the deaths in phases 5-8 come in about 30 seconds of fast bullets, where 10 frames
before the hit only 1-2 of the 18 moves were still safe for 30 frames.

**New rule** (`tools/train/choose.py`): a section not practised for 600 updates goes first, the
longest wait first; otherwise by chance in proportion to 0.02 + its last known death rate. Simulated
on this run's records, no section waits past the limit. Resumed with it at update 12,655 (still
`build-v11`, everything else unchanged). The first picks after the resume were by death rate only,
because they're made before the update number is loaded; fixed for the next resume.

### The network's inputs checked in all six stages; more lasers added, section time fixed

`check_game_inputs.py` (new) plays whole games with a trained network, holds the game every 41 frames
on a decision, reads its memory separately from `observe.c`, rebuilds the inputs and compares; it
holds the next frame too, to check speeds. First full check: 11,281 decisions over 6 games
(`inputs-2`, `build-v12`: the hook can now hold a frame during play).

**Right every time:** player, stage, kind of section, boss phase, bullet and enemy positions, straight
lasers, boss place, timer and flags, danger flags. **Wrong or missing:**

- **Section time stuck at 0** in the openings of later stages in whole-game runs (25% of the
  decisions wrong): a new stage's number shows before its frame count restarts. Single-section
  training had it right, so the network met a value there it wasn't trained on.
- **Lasers:** 8 were given; more were out in 73% of decisions with lasers (61 at most), and in 54% of
  those one within 100 px was missing. Curved lasers were given as straight lines: the real curve was
  more than 10 px from the line in 98.5%. In 60 whole-game runs 76 of 578 deaths were by laser, none of
  them at the Stage 4 boss, where the curved ones are.
- **Enemies:** nothing said which couldn't be touched (42% of those given).
- **Left as they are:** items are up to 16 frames old (37% more than 10 px off); bullets past the 64
  most threatening (none of the 578 deaths was by one); enemies past 16 (one Stage 4 boss attack).

**Built (`build-v13`):** the section time starts again when the frame count does; 256 inputs added at
the end (949 in all): the 24 nearest lasers by real shape (nearest point, direction, length ahead and
behind, half width, whether it can hurt, speed) and when each enemy given can hurt. The old inputs are
unchanged; `OBS_NO_EXTRA` gives the 693 again. `net.py`'s `grow_inputs` carries a network on with the
new weights at 0.

**Checked:** the grown network and the original played 120 of 120 episodes the same (6 sections).
Checker, 7,358 decisions over 4 games (`inputs-3`): new straight lasers and enemy values all right;
curved, 5 of 2,789 off by up to 2.4 in the summed measure; section time right except 12 at the
splits inside a boss fight, where it does start again. With 24 given, a laser within 100 px was left
out in 18 decisions.

### Movement orders in enemy scripts followed by the look-ahead

**Why:** 29 of the 31 Stage 3 boss contact deaths in 60 whole-game runs (update 10,558) were one
attack: the boss stands still about 90 frames, then dashes across the screen at 22 px a frame. The
look-ahead kept it standing, so every move looked safe until 1-2 frames before. The dash is a "move to
a point" order readable 30 frames ahead. The network's boss speed input also read 0 then: speeds over
16 px a frame were taken for a glitch.

**Built (`build-v14`):** the script reader also collects movement orders, and the copy of the enemy's
movement runs each from the update the script would
([which](notes/audit.md#movement-orders-2026-12-21)). The speed limit is 32 (the glitch values are 192
and up).

**A mistake the audit caught:** the first version made the Stage 4 boss worse. Script instruction 519
waits while a dialogue runs, and the audit, which doesn't tap through dialogue, stood there for
thousands of frames while the look-ahead expected the boss to go. 519, 520 (waits while there is a
boss) and 566 now stop the reading.

**Whole-game audit, before and after (same seeds):** positions off 30 frames ahead: enemies 7.95% to
6.07%, Stage 3's midboss and boss 20.9% to 10.2%, all bosses 56.0% to 55.3% (nearly all of it Stage 4's
objects, which orbit or ease on values this doesn't follow). No attack got notably worse; one stretch
had 57 instead of 47 of 72,000 off at 8 frames and fewer at 30. Bullets, lasers and contact: unchanged.

**No effect on deaths shown:** update 12,391 cleared the Stage 3 boss 58 of 60 without this and 55 of
60 with it, with no contact deaths either way. It had 625 more updates of practice there than 10,558,
and seems to have learned the dash.

### Update 14,050: 2.03 deaths per whole-game run, and the first runs with none

The same evaluation as at 10,558 (`build-v11`, greedy, 3 seeds, 60 whole-game runs, no bombs; the
network has no bomb action):

| | 10,558 | 14,050 |
|---|---|---|
| Deaths per run | 9.63 | 2.03 |
| Range over the 60 runs | 6-13 | 0-6 |
| Runs with 2 deaths or fewer | 0 | 40 |
| Runs without a death | 0 | 8 |
| Stage 4 deaths per run | 1.63 | 0.95 |
| Stage 6 deaths per run | 7.05 | 0.57 |
| Stage 6 boss, phases 5-8, deaths per run | 5.95 | 0.50 |

**The 8 runs without a death** were checked in their records: invincibility off, no death counted or
recorded, all the way to the final boss's end (about 80,000 frames each). They were played without
drawing, at full speed; one hasn't been watched at normal speed yet. An evaluation tops lives back up
after a death, so runs with deaths don't show whether a real game would have gone on.

**Why:** between the two, training moved to `build-v11` (update 12,441: removed bullets' last test,
enemies that turn solid) and to the new section choice (12,655). The 10,558 figures already have the
better warnings, so the gain is from training since then. How much is the new section choice isn't
separated: phases 5-8 had come back into practice at about 11,000, before it.

Section starts, cleared of 60: Stage 6 boss phases 1-4 59, phases 5-8 25 (32 at 12,391), Stage 3
midboss 46, Stage 4 opening 50, second stretch 49. Whole-game deaths are lower than these suggest;
section starts come from a random player.

**Moved to `build-v14`** at update 14,294, with the 256 new inputs' weights at 0
(`update-14295-693.pt` is the network before the move).

The same network on `build-v14` (`eval-14050-v14`): also 2.03 deaths per run, 41 runs with 2 deaths or
fewer, 3 without a death, so the build change did no harm.

### Update 16,128: 2.10 deaths per run; what kills in Stages 4 and 6; the hitbox size input (`build-v15`)

Same evaluation, on `build-v14`. Whole-game deaths by section, 60 runs each:

| Section | 14,050 | 14,050 on v14 | 16,128 |
|---|---|---|---|
| Stage 2 boss | 5 | 7 | 21 |
| Stage 3 midboss | 12 | 15 | 3 |
| Stage 4 opening | 24 | 24 | 12 |
| Stage 4 second stretch | 24 | 19 | 24 |
| Stage 6 boss, phases 1-4 | 0 | 2 | 11 |
| Stage 6 boss, phases 5-8 | 30 | 32 | 20 |
| Stage 6 boss, phases 9-end | 4 | 5 | 11 |
| **Deaths per run, whole game** | **2.03** | **2.03** | **2.10** |
| Runs without a death | 8 | 3 | 6 |

No overall gain in 2,000 updates: some sections improved while others got worse. That is what a
network too small for all the sections would look like, but one evaluation can't show it (**unknown**).

**Stage 4: lasers.** On v14 at 14,050 they were nearest in 38 of the 43 deaths before the boss, and 16 of
the 24 opening deaths were at the left wall. In 14 of the 43 nearly every move went from clear to not
clear in one decision, as a laser was fired close by. Checked decision by decision: in 5 of the 14 no
move was clear for 30 frames at any later point, and in 9 there was one. At 16,128, 13 such deaths, all
with a clear move at some point. So a warning before a laser is fired would save few deaths; put off.

**Stage 6: the hitbox-growing spell.** The boss's 8th phase had 27 of the 40 Stage 6 deaths (v14,
14,050) and 17 of 46 at 16,128, nearly all at the bottom of the screen. Every bullet nearest at those
deaths was 5 to 17 px too far to touch the usual hitbox, which fits the grown one (that this phase is
the fourth spell is inferred from it). The look-ahead has used the grown size since the audit, but the
network wasn't told it.

**Added:** one input, the 950th: the player's hitbox radius over its usual, in 20 px, so 0 except in that
spell. Current size only: the growth takes 2 seconds, and the look-ahead has the coming sizes. 949-input
networks get theirs back with `OBS_NO_HITBOX`. **Checked:** right in all 4,822 decisions compared with
the game's memory over two whole games (`inputs-4`), 156 of them grown, up to 21.60 px; and update
16,128 with and without it played 120 of 120 episodes the same (6 sections).

**Moved to `build-v15`** at update 16,494 (`update-16494-949.pt` is the network before the move). Still not
known in the look-ahead: the growth before the enemy script starts it.

### Slow copies no longer replaced as stalled: new copies start at the smallest step share

Stage 4's boss was replaced as "stalled" again: twice in a row at update 16,961, ten times in a row at
10,881, 17 times in whole-game run 1 so far. The copies weren't frozen: their games were still running
(57 to 1,338 game frames a second) and they were recording steps.

**Cause:** a new copy started at the step share of the copy it replaced, which after a refresh is often
another section's. At 16,961 a copy went from Stage 2's second stretch (fast, about 8,470 steps a round)
to the Stage 4 boss, whose share is about 1,250. It couldn't record 8,470 steps in the 30 s limit, and
its replacement started with the same share. Cost: about 30 s for all copies each time, and that copy's
practice; no bad data went into training.

**Changed in `train.py`:**
- A new copy starts at the smallest share (512 steps) and stays there until its speed is measured, one
  or two rounds later. Before, an unmeasured copy also got a share based on the median speed, about
  4,000 steps, so the first round after a switch to a slow section was slow even without a stall.
- 30 s into a round, a copy still recording steps is waited for, up to 2 minutes, and a `slow copies`
  event is written. It checks steps, not frames: a copy taken out of AI mode keeps running its game but
  never fills its buffer.

**Checked** without the game, running `train.py`'s own wait loop and share calculation on pretend copies:
shares are the same as before in 2,000 of 2,000 random cases with no new copy; slow copies are waited for;
frozen, exited and far-too-slow ones are replaced, also when another copy is slow at the same time.
**Not yet run in training:** whole-game run 1 carries on with the old script until its next stop.

### Update 18,034: 1.10 deaths per run, 21 of 60 runs without a death

Same evaluation, on `build-v15`. Every run beat the game, none hit the time limit, no errors.

| | 16,128 | 18,034 |
|---|---|---|
| **Deaths per run** | **2.10** | **1.10** |
| Runs without a death, of 60 | 6 | 21 |
| Runs with 2 deaths or fewer | 37 | 52 |
| Stage 1 / 2 / 3 | 0.10 / 0.35 / 0.07 | 0.00 / 0.10 / 0.03 |
| Stage 4 / 5 / 6 | 0.73 / 0.08 / 0.77 | 0.48 / 0.07 / 0.42 |

- **More than chance:** resampling the 60 runs of each puts the change between -1.4 and -0.6 (95%), and
  1.10 itself between 0.83 and 1.38. That assumes the runs are independent; some follow the same path and
  die at the same spot, so the real ranges are wider.
- **Fewer deaths in total:** Stage 2 boss 21 to 6, Stage 4 second stretch 24 to 11, Stage 6 boss phases
  1-4 11 to 0, phases 9-end 11 to 4. No section got worse by more than 1 death. So this evaluation doesn't
  show the trading between sections seen at 16,128, and gives no reason to change to a larger network now.
- **Stage 4's second stretch:** 12 of its deaths at 16,128 were the same moment at the left wall, 5 frames
  before the hit in each. At 18,034, 4 of 11 were at that wall.
- **The hitbox-growing spell hasn't improved:** 17 deaths, as before, now the largest single cause (26%).
  The new input had about 1,500 updates of training. At half of those deaths only 1 of the 18 moves was
  still clear 30 frames before the hit or fewer, so the mistake comes earlier than the last half second.
- **Causes:** wrong choice 52, enemy contact 11, boxed in 2, missed by the look-ahead 1.

### The hitbox-growing spell: every death could still be avoided just before it happened

Replayed update 18,034's 60 attempts at Stage 6 boss phases 5-8 (seeds 1001-1003, greedy; all 60 ended
exactly as in the evaluation) and recorded the whole spell: every 4 frames, all bullets, the player and
the network's inputs. 53 reached the spell, 35 survived it, 18 died.

**The spell (seen in all 53):** the boss has 1 HP throughout and the spell lasts about 2,700 frames whatever
the player does, so it can only be survived. The hitbox starts growing at timer 208 every time; the first
bullets come at about 300, and it is full size at about 330. Small slow rings, and large bullets (radius 10.8) that
turn fast (5.85 px a frame) in waves, three ways: at the player and about 35 degrees either side.
So **no warning before the growth is needed**: nothing can hit until it is almost over.

**Could the deaths be avoided?** For the 17 deaths after timer 600, worked backwards over every
possible sequence of moves against the recorded bullets, with the game's own hit test (distance² < r² + R²; with it,
no recorded position before a death counts as a hit). A way to survive existed until a median of 8 frames before the
hit (0 to 16), or 16 frames with 3 px to spare. It assumes bullets keep straight after the death and none
fired later matter. The look-ahead covers 30 frames, so its range isn't what limits this spell.

**The network:** the look-ahead alone (policy `dodge`) survived 5 of 42, the network 35 of 53. The hitbox
input is starting to be used: setting it to 0 changes 10% of the choices. The network's own estimate of what is to come only
falls about 20 to 30 frames before a death. 17 of the 18 deaths were within 10 px of the bottom edge, but the
network spends 63% of its time below y 415 and survivors stand there too, so height alone doesn't explain them.

**Practice:** this section gets about 5% of the training steps, and about half of an attempt is spent before the spell.
Its practice death rate: 57% (updates 12,000-13,500), 43%, 39%, 36%, 31% (18,000 on, 632 attempts). It got
almost no practice from 4,500 to 10,500. **Most likely cause (inferred): too little practice of the spell itself.**

### Review of the spell analysis, and greedy against sampled play

An independent session reviewed the entry above from the raw recordings. It reproduced the 8-frame median and agreed that a
warning before the growth wouldn't help, but found **"too little practice" overstated**: the practice figures above
are for the whole section, and the spell itself is improving faster. Checked again from the copies' episode files
(sampled play; a death after 650 damage is in the spell): 36% of attempts that reached it at updates 13,000-13,999, 28% at
15,000, 23% at 16,000, 21% at 17,000, 17% from 18,000 (180 of 1,054). It also found that starting half the attempts at the spell
would give only an estimated 1.1 to 1.3 times the spell practice, because shorter attempts lower the section's death rate and
so its share of practice, and about half the practice of the phases before it.

It also asked whether greedy play does worse there than sampled play (34% in the evaluation against 17% in practice). Tested on
update 18,034 (`gs-18034-s26`, 10 seeds of 30 attempts each; `gs-18034-sample`, the usual evaluation, sampled):

| | Greedy | Sampled |
|---|---|---|
| Deaths in the spell, of attempts reaching it | 71 of 283 (25%) | 51 of 252 (20%) |
| Deaths before it, of 300 | 17 | 48 |
| **Whole game, deaths per run** | **1.10** | **3.20** |
| Runs without a death, of 60 | 21 | 3 |

- **No clear gap in the spell:** resampling the seeds puts greedy minus sampled between -1.5 and +11 points (95%). The evaluation's 34%
  was partly bad luck: 25% is the better figure for this network.
- **Greedy is far better over the whole game,** in every stage, so evaluations stay greedy.
- **Not changed:** neither the start point nor the entropy weight. The first gains little, and this gives no evidence for the second as a fix
  for the spell. Whether a lower entropy weight late in a run helps greedy play is **untested**.

### Enemy contact deaths while the look-ahead showed clear moves

Replayed the first 17 whole-game runs of each seed of update 18,034's evaluation (deaths per run the same in all 51) and recorded
the enemies near 7 of its 11 contact deaths.

- **5 were enemies that had only just appeared** (Stage 2 boss's spell, Stage 5's second stretch at 6,853, Stage 6's opening at
  2,761 and 3,152, and 2,882): in the first four the enemy wasn't in memory until 0 to 6 frames before the hit. In
  Stages 5 and 6 they appear at fixed frames (6,812 and 6,852; 2,731, 2,761, 2,852, 2,882, 3,122 and 3,152) in a fixed area with a random
  offset of about 20 px sideways and 60 px in height. The look-ahead only knows enemies that exist, so this isn't an error in its sums, and the exact place can't be known. The time and area can be learned.
- **2 were the Stage 4 boss's moving objects,** whose movement the look-ahead doesn't follow exactly (known).

**Not changed:** at most 5 of 66 deaths, and a fix would mean reading the stage's own script ahead.

### Update 20,020: 1.88 deaths per run, worse than 18,034

Same evaluation, no errors: 1.88 deaths per run (1.10 at 18,034, 2.10 at 16,128), 9 of 60 runs without a death (21, 6). The rise is more than chance
between runs (+0.33 to +1.23, 95%, resampling runs). Most of it: Stage 5 boss phases 5-end 0 to 11 deaths, Stage 4 second stretch 11 to 22,
Stage 3 midboss 0 to 9, Stage 2 boss 6 to 11. The hitbox-growing spell's section stayed at 18, though its own attempts improved from 35 to 48 of 60 cleared.
So 1.10 wasn't a level the training had settled at. **Being checked:** whether networks saved in between swing as much, and whether averaging their weights helps.

### Averaging saved networks: 0.84 deaths per run

Is 1.88 at 20,020 a decline or a swing? The networks saved in between, 60 whole-game runs each (seeds 1001-1003, greedy, `build-v15`):

| Network | Deaths per run | Runs without a death |
|---|---|---|
| 18,034 | 1.10 | 21 |
| 18,416 | 1.43 | 9 |
| 18,882 | 1.23 | 7 |
| 19,268 | 1.27 | 14 |
| 19,764 | 1.25 | 16 |
| 20,020 | 1.88 | 9 |
| **Average of their weights** | **0.88** | **24** |

- **A swing.** Sections go up and down between networks an hour or less apart (Stage 2 boss: 6, 3, 15, 16, 13, 11), so one network's
  evaluation can mislead by several tenths.
- **The average** is the plain mean of the weights of the 7 checkpoints from 18,033 to 20,020 (18,033 and 18,034 are nearly the same network, so that one
  counts about double). On new seeds (1004-1006): 0.80 and 29 runs without a death, against 1.07 and 22 for 18,034. Both sets together: **0.84 (0.68 to 1.01,
  95%), 53 of 120 runs without a death**. Better than a typical checkpoint; against 18,034, the best, the difference is -0.49 to +0.01, so not quite certain.
- What is left for the average, 120 runs: Stage 6 boss phases 5-8 20 deaths, phases 9-end 16, Stage 4 boss 9, Stage 4 opening 8, 7 each for the Stage 2 boss and Stage 6 opening.
- **Network size:** one 128-unit network can do most sections well at once, so size isn't shown to be the limit yet.

**The false stalls started again** (Stage 4 boss, old script still running): 10 replacements from 23:13 to 23:26, then the copy was dropped at update 20,582, so the run is on
11 copies until it is restarted. The extra evaluations slowed the game copies, which likely set it off.

## 2026-12-20

### Look-ahead danger flags

The plan agreed after run 6 (PLAN, "Next: toward full-game training"): the look-ahead gives each
move one number, the first frame it would hit / 30, so the deadly range sits close together near 0,
and run 6's remaining deaths were all moves shown hitting within 2 frames while other moves were
clear. Added 3 inputs per move, 1 if holding it hits within 2, 4 or 8 frames (54 inputs, 677 in all;
`native/observe.c`, after the items). Older networks keep their inputs: 623 with `OBS_NO_DANGER`,
589 with `OBS_LEGACY`, chosen from the network's input count (`evaluate.py obs_flags`; also used by
`decisiveness.py`, and replays now take the evaluation's own setting). New build folder `build-v4`.

Checks, all passed:
- **Gameplay:** the 13,000-frame trace with the AI deciding throughout (6,576 decisions) is identical
  to the reference `eval-trace-v22`.
- **The flags match the look-ahead:** a 20-update trial (`stage1-danger-trial`) trained a 677-input
  network; every step in its evaluation's death logs was checked, 754,740 move checks, 0 flags that
  disagree with the look-ahead value they come from (14,819 "within 2 frames" flags set).
- **Older networks unchanged:** run 6's final network on `build-v4` (seed 1001, 100 episodes per
  section and 100 full runs) played every episode exactly as in its original evaluation on `build-v3`.
- **Speed:** the six-stage speed test on `build-v4` against the last one: decision time within 2%
  in every stage (Stage 1 168.4 µs against 168.2, Stage 4 1,677 against 1,668), which is run-to-run noise.

Also `train.py --stop-at N`: stops after N updates while the learning rate keeps falling as planned
for `--total-updates`, so a short test uses the same rates as a long run's first N updates. Tested
with 8 updates: stopped with "stop-at reached", learning rate 3e-4 × (1 − 7/10,000).

### Stage 1 run 6 finished: the best Stage 1 network so far

`stage1-run6-train` (from scratch on `build-v3`, learning rate falling to 0 over 10,000 updates)
stopped at update 10,000 at 3:26 AM, 7 h 23 min after it started; every game copy closed. The final
network (update 10,000), greedy, 6 seeds × 100 episodes per section and 100 full runs per seed:
Section 1 100% cleared (0.01 deaths per episode), midboss 100%, Section 3 100%, boss 99% (0.01),
**full Stage 1 98% of runs without a death** (0.02 deaths per run; 96-100% by seed; the boss beaten
in every run). Average of the last 4 evaluations (8,500-10,000): 100%, 100%, 100%, 98% and full
runs 97%. For comparison, run 5's last 4 averaged 92% on full runs, and run 4b's checkpoints were
mostly 91-96% (best 97-98%), on the old look-ahead.

Over the run: 90% of full runs without a death at update 1,000, 93% at 2,000, a dip to 89-91% at
4,000-5,500 (mostly the boss), then 96-98% from 6,000 on, as the learning rate fell. Death rate in
training over the last 250 updates (sampled actions, so higher than greedy): Section 1 2.0%,
midboss 2.7%, Section 3 2.4%, boss 10.6%, full runs 18%.

**Section 1 deaths high up the screen:** at update 1,500 most Section 1 deaths (84 of 92 in two
evaluations) were in the top 192 px of the 448 px screen, about half at one place (frames
1,040-1,110), always with a safe move the look-ahead showed. By update 2,000 that was 15 deaths
(9 high up, 4 at that place), and in the final evaluation Section 1 had 3. Raising the enemy
sections' death penalty (-34) was considered: an independent review worked out that a death there
costs about 16 s of the section's pay as the network sees it (discount 0.995), against about 28 s in
the boss, and suggested -100 for Sections 1 and 3 if needed. Not done, since the deaths fell away
with training; kept as the fallback. A height-based death penalty was rejected (a death costs the
same life anywhere, and some later attacks are best dodged high up).

The deaths left in the final evaluation: from the section starts 10 (Section 1 3, Section 3 1, boss 6), in the 600 full runs 12 (Section 1 3, Section 3 1, boss 8; the Section 1 ones are the same games as the section starts'). All were bullets the network was given (the nearest one in its threat order), small and 1-3 px a frame, at least 55 frames old in Section 1, with 1-9 moves clear for 30 frames at the last decision 2 frames before the hit: wrong choices, none missed by the look-ahead. 5 of the 8 full-run boss deaths were in its first 800 frames.

## 2026-12-19

### Stage 1 run 6 started: from scratch, exact look-ahead, planned length 10,000

`stage1-run6-train` on `native/build-v3` (the exact look-ahead, lasers, enemy movement and the two
speed-ups), from scratch, with the agreed training changes: learning rate falling in a straight
line from 3e-4 to 0 over 10,000 updates, entropy weight 0.01, the final network used. Same copies as
run 5 (3, 2, 2 and 2 per section plus 3 full-stage copies), weights refreshed every 300 updates,
evaluations every 500. Started 8:03 PM; about 2.1 s per update at the start, so roughly 6 hours.

A 20-update trial first (`stage1-run6-trial`) checked the changes: the learning rate at update 20
was 1.5e-5 (3e-4 × (1 − 19/20)), the status file showed the 250-update death rates per section and
for full runs, the run stopped at update 20 with "planned length reached", and an evaluation ran and
appeared in `evals.py`'s new Full Stage 1 column and last-4 average.

### Speed of the exact look-ahead, and two exact speed-ups

Measured with a new speed mode of the audit (`audit.py run --speed`): the same wandering game
through all six stages with the checks off, timing every frame and, every 2 frames, a decision as
in training; 12 copies at once. Per copy, real frames per second with the AI and look-ahead, first
as built and then after two speed-ups: Stage 1 6,631 → 6,749 (no AI: 17,146); Stage 2 3,017 →
3,398; Stage 3 7,110 → 7,497; Stage 4 594 → 992 (no AI: 7,717); Stage 5 2,338 → 4,432; Stage 6
3,086 → 4,382. The costs are the bullet copy (in every stage, also without the look-ahead, since the
bullet inputs use it) and, in Stage 4, the curved lasers. Both speed-ups keep the look-ahead exact:
each laser rectangle's sin and cos are worked out once rather than once per move, with far
rectangles skipped; and a bullet's path is carried on from the last observation when its whole
copied state matches byte for byte (95% of paths). Whole-game audits through the new code
(`audit-v3-full19`, `-full20`) gave the same results as before. Details and the full table:
[audit notes](notes/audit.md#speed-of-the-exact-look-ahead-2026-12-19).

**Gameplay unchanged:** the 13,000-frame trace with the AI making decisions throughout (6,537, with
the look-ahead) is identical to the reference `eval-trace-v22`. That trace is Stage 1 only; in the
speed runs, the games with and without the look-ahead played exactly the same number of frames in
each of stages 2 to 6, which they wouldn't if the look-ahead changed play.

### Lasers and enemy bodies in the look-ahead, exact one frame ahead

Items 13 and 14. The look-ahead now runs copies of both laser updates (line and curved), their hit
rectangles and the reflect effect, and of the enemy movement update (calling the game's own
movement helpers on a copy of each enemy's movement record), and gives each enemy body a full path
instead of a straight line. The audit gained a laser check (rectangles 1, 8 and 30 frames ahead) and
an enemy-body check (positions at the same horizons, contact shape and radius).

Whole-game audit `audit-v3-full18` (3 copies): every laser rectangle **exact** at all three
horizons in stages 2, 3, 4 and 6 (about 100 million curved and 6 million line rectangles), apart
from a few hundred lasers per million checks removed early, probably by the laser queue (not
copied); enemy positions **exact one frame ahead** apart from about 400 of 2.3 million (the straight
line missed 50–90%). Further ahead, enemy scripts change course, which the look-ahead can't follow
without a copy of the script interpreter. No enemy in the game uses the rotated-box or custom contact
test, so the circle test is exact.

Found on the way: the game cuts a laser around the player whenever it touches them; the audit plays
with the player unable to die, so it now hooks the three cut functions and leaves out predictions
across a cut. Stage 6's lasers reflect off the screen edges; copying that took them from 594,678
rectangles off to 0. Details: [audit notes](notes/audit.md#lasers-and-enemy-bodies-2026-12-19).

The training changes agreed for the next run are written too: the learning rate falls in a straight
line to 0 over a planned length (`--total-updates`, 10,000), training status shows the full-stage
death rate over the last 250 updates, and the evaluation summary shows a Full Stage 1 column and the
average of each run's last 4 evaluations.

### Look-ahead bullets exact in the whole game, apart from the ending and script timing

Step 4 of the look-ahead fixes. The C copy now follows each bullet's animation script, the Stage 6
spell where bullets react to the player's distance (special enemy-script function 4, which the hook
now wraps to learn when it runs and its two distances), the place of each test (before the wrap),
and the player's grown hitbox in the final boss's fourth spell (with the growth stepped frame by
frame). Whole-game audit `audit-v3-full9` (3 copies, about 240,000 frames each): **bullet paths,
hitbox sizes, test timing, test places and removals exact in all six stages** except the
post-defeat ending, the 30 frames before an enemy script grows or shrinks the player, end-of-attack
clears (left out by decision), and one unexplained case (9 bullets tested twice in one update, once
in one copy). Details and the code addresses: [audit notes](notes/audit.md#the-c-copy-in-the-look-ahead-made-exact-2026-12-19).

Audit fixes found on the way: game tests are matched to a bullet by its age, because a new bullet
can take a removed bullet's slot in the same frame (this was all 25,576 of Stage 4's "game tested
more"); predictions across a hit by a bullet that stays in play are left out, because a hit ends
that bullet's update.

### C copy of the bullet rules in the look-ahead; the bullet animation decides spawns and sprites

Step 4 (in progress). `native/observe.c` now runs a copy of the game's bullet update (the same rules
as `tools/train/bullet_rules.py`) for every bullet that isn't flying straight. It gives a place, a
hitbox size, a hit-test count and removal for each frame ahead, with a path per move for aimed
bullets. Whole-game audit (3 copies, `audit-v3-full3`): bullet paths, hitbox sizes and test timing
**exact in stages 1, 2 and 4** (paths), and hitbox sizes exact everywhere. Fixed in the audit itself:
bullets are told apart by their age (`+0x13d8`), not their timer; bullet clears (state 4) are left
out; once a bullet is predicted gone it isn't compared further.

What's left came from two causes, both found from the code:
- **The bullet's animation script** (animation player at bullet `+0x28`, the game's interpreter
  `0x46fe50`) decides when a spawn ends (the bullet flies once the script sets its variable `I0`
  at `+0x4d4`; interrupt labels 7/8/9 give spawns of 8, 15 or 25 frames), its sprite (used by the
  off-screen test and wrapping), and restarts after a type change (interrupt 2 if the colour has bit
  `0x8000`) or a respawn (interrupt `7 + entry int0`). Bullet scripts use 18 instruction types; a
  Python copy of the interpreter for those, checked on a new recording (`record7`, with the scripts
  and sprite tables dumped to `runs/`): **772,633 checks, spawn ends 0 wrong, sprite sizes 0 wrong,
  removals 0 wrong** (before: 608 sprite sizes and 5 removals wrong). Not yet in C.
- **A Stage 6 spell where bullets react to the player:** special enemy-script function 4
  (`0x42cb00`, table `0x4d4cf0`) moves a bullet with `+0xbe8` = 1 to queue entry 5 when the player
  comes within the enemy's `+0x29c`, and one with `+0xbe8` = 2 to entry 14 when the player is
  beyond `+0x2a0`, clearing its effects. This is all 396 remaining errors in the recording (up to
  31 px). Not modelled yet: needs the radii and where in the frame enemy scripts run (enemies update
  at priority `0x15`, after the player `0x12` and before bullets `0x17`, from the manager table:
  to be confirmed).
- Not yet investigated: Stage 5 "tested before its move" (~7,500), the final boss's post-defeat
  slowdown (doesn't matter for play), the grown player hitbox (item 10).

### Python copy of the bullet rules: exact on recorded bullets

Step 3 of the look-ahead fixes. The audit can now record bullets (`audit.py run --record`): every 300
frames, up to 32 whole bullets and where each really goes for the next 30 frames.
`tools/train/bullet_rules.py` runs a copy of the game's bullet update, written from the code, on
each and compares. One whole game, 14,726 bullets: **389,474 position checks, all within 0.0001 px
except 19** (one bullet whose type change made its sprite smaller just before a screen wrap);
removal on the right frame 2,735 times, wrong 3 (the same cause); hitbox scale always right.

Found on the way, all now in the copy and in `notes/audit.md`:
- Aimed bullets aim at the player's place **after** the player's move in the same frame (up to 7 px
  off otherwise).
- `0x200000` acceleration doesn't recompute the speed (my reading had it as the same as `0x4`).
- Off-screen removal uses half the sprite size × the hitbox scale against x ±192 and y −64 to 448,
  after the move and the wrap; the sprite is last frame's. 389,062 of 389,065 frames agree.
- A bullet the queue sends back to spawning (Stage 3) flies again on the next update.
- The sprite size changes only with a type change; after one, the size isn't known in advance
  (open: affects Stage 5's wrapping bullets).
- The audit counted bullet slots with the wrong bullet size (`0x13c8`, really `0x13f4`); harmless,
  fixed.

### Audit upgraded; player movement and first hit test made exact

**Audit upgrade** (first step of the look-ahead fixes, from the second review): every frame 1 to 30
ahead is checked (not only 1, 2, 4, 8, 16, 30), with a 0.01 px tolerance; also the predicted hitbox
radius, the number of hit tests the game makes in each frame and whether it tests after the move,
bullets disappearing against what was predicted, predictions made in an earlier attack left out,
path-pool overflows (also in the hook log), and the player's step sizes and speed factor. The
wandering now also presses into walls and corners and stands still. Built in `native/build-audit2`.
Whole game, 3 copies, about 242,000 frames each, 3 minutes. Details in `notes/audit.md`.

**Found and fixed in the look-ahead:**
- Player diagonals: the game moves the player in whole 1/128 px steps, 407 per axis on a fast
  diagonal (3.1797 px) and 181 focused, not 4.5 / sqrt 2. The look-ahead was up to 0.097 px off at
  30 frames; now 0.000 px everywhere except item 12's position jumps (stages 2, 3, 6). The walls
  (x -184 to 184, y 32 to 432) are confirmed from the code.
- Focus: the game ignores the focus key while the enemy manager's `+0xd8` is 0 (about the first 30
  frames of every stage after the first) or the player's `+0x6a4` is below 4. The look-ahead now
  reads both. Player movement is exact (0.000 px) in stages 1 to 5; Stage 6 moves the player twice
  by script (frames 59,565 and 59,777, once per run each), which nothing can predict.
- A spawning bullet's first hit test is 9 − timer frames ahead, not 8 − timer (the game checks the
  timer before increasing it). Test timing now exact in stages 1, 2 and 5.

**Still open, as expected:** paths for the unmodelled queue effects, removal (never predicted yet),
Stage 6's growing bullets (13.4 million radius checks off) and grown player hitbox (709 hits),
test timing in stages 3, 4 and 6 (queue steps), position jumps (item 12). Every one of about 133
million other game hit tests agreed with the look-ahead.

### Run 5 wasn't worse than run 4: training never settles

**Run 5 continued** (`stage1-run5b-train`, from run 5's update 16,500, build-fix) was stopped at
update 19,289. Its evaluations (600 full runs each, no-death rate): 17,000 96%, 17,500 93%, 18,000
90%, 18,500 94%.

**Two independent reviews** (read-only, working separately) of why run 5 scored below run 4's
update-14,500 network both found it didn't get worse:
- Run 4's own evaluations average about 93.2% (36 evaluations, spread 2.65 points); run 5 and 5b's
  seven average 92.9%. Chance alone with 600 runs is about ±1 point, so checkpoints really differ.
- Update 14,500 (97%) was joint-best of run 4's 36. Run 4 itself, on the old code, scored 92%,
  94%, 86% at 15,000, 15,500 and 16,000 (verified in its result files): the same fall run 5 had.
- Training metrics (value loss, explained variance, KL, entropy) carry on smoothly from run 4 into
  run 5, with no sign the reward-timing fix upset the value function.
- The earlier comparison set a best-of-36 checkpoint against ordinary ones. Only run 4's best
  checkpoints were ever retested with 3,000 runs.
- The greedy score evaluated doesn't follow training's own death rate (correlation −0.05 over 36
  checkpoints): training improves the sampled play, and greedy play drifts as near-ties flip.

**Taken from it:** keep all the fixes. The real problem is that the learning rate and entropy
weight never drop, so the policy keeps drifting. Added to the plan as items 17–20: lower both
toward the end of a run, keep an averaged copy of the weights, pick networks in two stages with an
ordinary checkpoint as a baseline, and judge runs by averages and by the sampled play's death rate.
Not yet tested: a retest of unselected run-4 checkpoints (15,000 and 16,000) with 3,000 runs would
confirm it directly.

**Look-ahead fixes, decisions:** a survey of 964,420 bullets found no random turns in the main game
and aimed effects only in stages 4 and 6; seven decisions for the fix were agreed, and a second
independent review added audit upgrades to do first. Details in `notes/audit.md`.

### Look-ahead audit: the whole game checked against the look-ahead

A permanent test that what the network is told about bullets matches the game, on every frame and every bullet, for stages 1 to 6. Built after measuring the Stage 1 midboss by hand showed its stop-and-turn bullets were predicted wrongly while every other check had passed. Method and code: [Look-ahead audit](notes/audit.md).

**Known-answer check first (Stage 1):** straight and burst bullets 0.00 px error; stop-and-turn (effect `0x10`) bullets about 30 px off on average 30 frames ahead, max 62.02, the same as the earlier measurement. **Verified.**

**Independent code review:** calling convention, bullet identity, the horizon loop and the reuse of the look-ahead's own code checked correct. Fixed: attack end frames at stage changes (the frame counter restarts each stage, confirmed), errors filed under the attack the prediction was made in, a hash for result groups, non-finite numbers in the report, a failed start, the hit-test wrapper after stopping, a stop in any mode, a report counter Python waits for, bullets whose timer goes back in place, effects in hit examples, the driver's status file under a lock, all games stopped on any exit, relaunched copies keeping their report, and a check that copies saw the same attacks. Added a check of the player's own movement against the look-ahead's. Found while testing: shooting while wandering didn't beat the Stage 1 midboss's first attack in time, so its spell card never came; the audit now stays under a midboss while shooting it.

**Checks that the audit doesn't change training:** with the audit off, a 13,000-frame gameplay trace is identical to the previous build's. The movement code it shares with the look-ahead was moved into a function; 20 full runs of the same checkpoint gave byte-identical per-run records on the old and new builds.

**Whole-game run** (`audit-full1`, 3 copies, wandering seeds 1 to 3, about 242,000 frames each, about 1 minute; all three saw the same attacks):
- **Hits: exact everywhere except one attack.** The game's own verdict and the look-ahead's agreed on every test in all six stages, including about 1,900 real hits on scaled bullets, **except in Stage 6's fourth boss spell card**, where the player's hitbox grows (factor up to 3.0, 7,470 frames): 572 hits the look-ahead didn't see, none the other way. That spell card is the only place the hitbox grows. **Verified.**
- **Every bullet in the main game uses the circle test.** No box bullets at all. Sizes 2.4 to 12, with scaled ones (scale 0.39 to 3.57). So the box-test approximation never applies.
- **Lasers:** two types, in stages 2, 4 and 6. Counted only; the audit doesn't yet check laser hits.
- **Player movement:** exact (at most 0.10 px at 30 frames) everywhere except a few frames at the start of stages 2 and 5 (2.5 px a frame less movement than predicted, 42 checks) and one jump of 338 px in Stage 6. **Unknown cause.**
- **Bullet paths: the main gap.** Straight, burst and turn bullets are exact almost everywhere. Unmodelled movement effects, at 30 frames ahead, as a share of that stage's checks:

| Stage | Effects not modelled (share of checks; share off by more than 2 px; max px) |
|---|---|
| 1 | `0x80000000` 23% (27%, 29); `0x10` 0.5% (100%, 62) |
| 2 | `0x80000000` 76% (5%, 35); `0x200000` 11% (95%, 35); `0x4` 4% (98%, 17) |
| 3 | `0x80000000` 8% (39%, 16); `0x4000000` 5% (9%, 14); `0x200000` 3% (96%, 37); `0x4` 1% (83%, 12) |
| 4 | `0x200000` 27% (85%, 61); `0x80000000` 20% (19%, 47); `0x10` 4% (99%, 105); `0x100` 0.1% (38%, 47) |
| 5 | `0x200000` 57% (94%, 23); `0x1000` 5% (22%, 632); `0x4` 5% (98%, 632); `0x80000000` 5% (2%, 9) |
| 6 | `0x200000` 19% (97%, 79); `0x4` 5% (99%, 31); `0x10` 2% (97%, 195); `0x400000` 2% (92%, 19); `0x80000000` 2% (26%, 31) |

Also: Stage 4's boss has turning (`0x8`) bullets the turn rule gets wrong (mean 1.1 px, max 8.9), and a few bullets with no effect flag jump in Stage 3's boss (75 of 656,190 checks). `0x80000000` alone predicts exactly; the errors come when a new effect starts partway through a bullet's flight, so it probably marks a queue of effects. The 632 px errors are probably bullets wrapping or bouncing at the screen edge. **None of this is decoded yet.**

**Not covered yet:** laser and enemy-body hits, and whether the look-ahead's timing rules (harmless for 8 frames, the double test when spawning ends) match the frames the game tests.

### What makes the player's hitbox grow

The open question from the reviews: the game multiplies the player's hit radius by `+0x18308` × 3.6 while bit `0x10` of `+0x182d4` is set, and the look-ahead doesn't. Nothing about it turned up online (searches only confirm that Reimu's hitbox is smaller than other characters'). In the disassembly of the local game copy (`dumpbin`), only one function sets the bit, and it's reached only through two entries of a special-function table that enemy scripts call by number: one grows the player (sprite and hitbox, over 120 frames) to a size the script gives, the other puts it back. So it happens only where a stage's script asks for it. Not yet checked: which stages do (that needs the stage scripts, or logging the bit in play, which is deferred). Details in `th14-map.md`.

### Code reviews of the whole codebase, and fixes

Seven independent reviews, one per area: learning maths, the network in the hook against PyTorch, episodes and rewards, observations, snapshots, evaluation tools, and running copies. Every finding below was checked against the code (and logs where possible) before fixing. Reviews of the observations and snapshots found nothing important.

**Best checkpoint of run 4** (3,000 full runs each): update 10,000 96.2%, 12,500 95.8%, **14,500 97.0%** (0.030 deaths per run), 17,000 96.1%. Its 91 deaths: 77 wrong choices, 6 missed by the look-ahead, 5 enemy contact, 3 boxed in.

**Training fixes, each tested:**
1. **Rewards and episode ends went to the wrong step.** The hook recorded a new decision first and then scored the frame, whose state came from the previous input. On the old build, 72 of 91 deaths had a decision made after the hit, and in training that step took the death. Decisions now come after the frame is scored. Fixed build: 0 of 20 deaths.
2. **A midboss phase that timed out as the midboss left paid "beaten" (+5).** The timeout flag can't be read once the boss is gone; a phase that reached its time limit now counts as timed out. Same seeded setup play, old against new: seed 1001 at frame 3,862, +5 became 0; seed 1002 at frame 4,901, +5 became the spell timeout's +3; a phase really beaten at frame 3,401 is unchanged (+8.2).
3. Deaths caught by the safety net now get the death penalty (code checked; these are rare).
4. **A copy that refused new weights labelled its steps with the new update anyway.** Its steps now keep the number of the weights in use, so the trainer never takes them. Tested with a 64-wide copy given 128-wide weights: two refusals, buffer kept update 0. `train.py` also gives copies its own network width.
5. **Buffers that fail the sanity check are left out of the round** (logged as an event), and the check now covers log-probabilities, end values and the tail value. A network with non-finite weights is never published or saved. Unit-checked.
6. The hook cleared "full" after writing the new update number, so the trainer could take an empty buffer; the order is reversed, and the trainer also checks the step count.
7. In training, each episode now starts with a clean input history (last action, items, boss phase), as evaluation already did.
8. Sampling can no longer pick an action whose probability rounded to 0.

**Copy handling fixes, each tested:**
- **A new game that got a dead copy's process id opened that copy's old shared block**, stale settings and all: it skipped the menu wait and landed on Normal, and its AI started at once. This was behind most "menu slips" (34 of run 4's 46). The hook now clears a block that already exists. Tested with a junk block made for every possible id: the game cleared it and reached Lunatic Reimu A.
- **Two job starts at the same moment raced** on the one scheduled task (one job never started, the other ran twice). Starts now take turns behind a lock until their job has begun. Tested with three starts at once: each ran exactly once.
- **Stopping by an old process id could kill another run's game.** Each launched game's process handle is held until it's stopped, so Windows can't reuse its id meanwhile; liveness and stopping go through the handle. Tested.
- Evaluation weights blocks get tags above 1,000,000 (training's are below), and a block name already in use is refused. Tested.
- Checkpoints are written to a temporary file and renamed. Tested.

**Smaller fixes:** a section end on the frame of a death is no longer lost in full runs; a full run's next death record starts after the previous death; the episodes file records the section a full-stage episode ended in; a bullet still spawning at timer 15 or more is followed exactly; the death log's bullet rank ignores bullets that already hit or are fading; a failed snapshot leaves its slot empty and the write watch is reset before copying; launch.exe rejects over-long paths; evaluate.py counts rows after a policy restart; evals.py keeps only the newest result per checkpoint, seed and section; full-stage copies refuse a hook without them.

**Checks:** trace IDENTICAL to `eval-trace-v22` over 13,000 frames; snapshot test (5 replays of 800 frames) IDENTICAL, and the run as played matches the trace without snapshots.

**Not fixed, listed for later:** the player hit radius multiplier at shot data +0x18308 (when bit 0x10 of +0x182d4 is set) isn't applied; not known when that happens. The snapshot test slot is also boss setup slot 3 (they never run in the same copy today).

### Run 4 overnight, and fixes from a code review

**Run 4 overnight** (updates 2,501 to 20,925, 34 automatic evaluations, no problems or replaced copies): full Stage 1 runs with no death levelled off at about 93% from update 4,000. Averages by block of 4,000 updates: 93.3%, 93.1%, 93.9%, 93.3%. Single evaluations ranged from 86.5% (update 16,000) to 96.8% (update 12,500); with 600 runs, chance alone gives about ±1%, so checkpoints really differ, which points to a fixed learning rate and entropy keeping the policy from settling. Stopped in the morning; the best four checkpoints are being retested with 3,000 full runs each.

**Exit fix:** `train.py` stopped every copy it had launched at exit, including about 800 already stopped by refreshes, each through a PowerShell job, so live copies sat for many minutes (run 3 too). It now stops only running games, from one `tasklist` call.

**Code review** (independent, of the work since the bullet paths), three findings, all confirmed in the code:
1. Full-stage training copies computed the value bootstrap at a full step buffer, and at the frame limit, with the copy's own section (always section 1) instead of the section being played. Fixed.
2. A death between sections in full-stage training got no death penalty (reward 0). It now gets the penalty of the section being entered. Rare, which is probably why it didn't show.
3. `replay.py` couldn't replay full-run deaths (renamed policy, wrong snapshot, several deaths per run). It now skips them with a message.

Also: a copy is now relaunched up to 3 times, also when a relaunch never starts ("no game pid"); 9 overnight evaluations lost a copy to a second failure. Tested with fakes (a menu slip, then a failed launch, then success), and the old process id is no longer used once a relaunch starts. The hook fixes are built in `native/build-fix`: trace IDENTICAL to `eval-trace-v22` over 13,000 frames, and a 3-minute training test (165 updates, 2 full-stage copies) had no problems or missed deaths.

## 2026-12-18

### Run 4's first evaluation: the midboss gap is closed

Update 3,001 (500 updates after run 3's update-2,500 checkpoint, with 3 full-stage copies), 6 seeds:

| | Run 3, update 1,501 | Run 4, update 3,001 |
|---|---|---|
| Full runs with no death | 6% | **88.2%** (seeds 82–92%) |
| Deaths per full run | 1.07 | **0.127** |
| By section (1, midboss, 3, boss) | 0.04, 0.94, 0.05, 0.04 | 0.022, **0.010**, 0.090, 0.005 |
| Section evaluations | 98/100/99/97% | 98/100/99/99% |

Boss beaten in every full run; median power at the boss 242. Section 3 is now where most full runs die (51 of 71 first deaths). In training, full-stage episodes dying at the midboss's arrival (game frames 2,423–3,000) fell from 11% to 3% of episodes within about 15 minutes. One section copy (seed 1005 section 4) needed a relaunch.

### Full-stage training copies, and run 4

**What changed:** a new hook setting, `ai_full_stage` (shared block version 24), makes a section 1 training copy play the whole of Stage 1 as one episode: from the stage start through every section, ending at a death or when the boss is beaten. It reuses the full-run code from evaluation, except that a death ends the episode as in normal training (including a hit between sections). The point is that the network meets each section join from wherever its own play takes it, which the fixed section starts never showed it. `train.py --full-copies N` adds such copies; `--init-from RUN/CHECKPOINT` starts a new run from another run's checkpoint (network, optimizer, update count). Python still opens version 23 hooks: the new field is at the end and the block is well under one page (verified: a view larger than the mapping opens as long as it stays inside the 4 KB page).

**Checks:** a trace of `build-full` is IDENTICAL to `eval-trace-v22` over 13,000 frames. A 4-minute test (one copy per section plus 2 full-stage copies, from run 3's update 2,500) ran with no problems or missed deaths. The full-stage copies' episodes either died or reached the boss's end (none hit the frame limit); their death rate fell from 0.58 to 0.31–0.39 between the first and second halves of the test, and deaths clustered at game frames 1,000–1,500 and 2,500–3,000 (the midboss).

**Menu slips:** copies that land in the wrong game from the menus ("Not Lunatic Reimu A", e.g. Normal difficulty) are now relaunched like startup freezes. Seen twice in run 3's update-2,000 evaluation, and four times when run 4 first started while run 3's 13 copies were still closing (about 25 games at once).

**Run 3:** stopped at update 2,785. Evaluations at updates 2,001 and 2,501: 96/99/98/98% and 96/99/99/97% clear rates, about where update 1,501 was.

**Run 4** (`stage1-run4b-train`): starts from run 3's update-2,500 checkpoint, with 3,2,2,2 section copies plus 3 full-stage copies, refresh every 300 updates, evaluation every 500 with 100 full runs per seed. Its first start (`stage1-run4-failedstart`) failed: `train.py` waited only for copy 1's step buffer, for 180 s, and copy 1 needed a relaunch. It now takes whichever copy is ready first and waits up to 420 s.

### Full runs find a gap between sections

**Section evaluations:** run 3's update-1,500 evaluation matches run 2's 3,001-update baseline in every section: 98%, 100%, 99%, 97%, with 41 deaths. The boss section's drop to 65% at update 1,001 was a swing, and it recovered.

**Full runs** (100 per seed, 6 seeds, `build-full`):

| Network | Runs | No death | Deaths per run | By section (1, midboss, 3, boss) | First deaths by section |
|---|---|---|---|---|---|
| Update 1,000 | 600 | 11% | 1.42 | 0.04, 0.82, 0.02, 0.53 | 26, 460, 0, 47 |
| Update 1,500 | 600 | 6% | 1.07 | 0.04, 0.94, 0.05, 0.04 | 23, 531, 12, 0 |

**The midboss kills it in almost every full run,** while its section evaluation clears the midboss 100% of the time.
- **Checked (update 1,500):** all 565 midboss deaths were real hits (a bullet overlapping, player state 4). 534 of them came between game frames 2,600 and 2,700, about 250 frames after the midboss appears (2,423).
- **Where the player was:** about 85 frames after the midboss appears, the greedy network was at a median y of 36, the top of the screen (quartiles 32 to 49).
- **The start points never put it there.** The midboss section's start points come from setup passes: y 274 to 405 in training (the network sampling, invincible), and 301 to 316 in evaluation (random moves kept low).
- **Section 1 never pays for it either.** Its episodes end when the midboss appears, with the value estimate of section 1, so being at the top when the midboss attacks costs it nothing.

Why the greedy network goes to the top in section 1 is not verified. The likely reason is the power reward: items are collected automatically near the top of the screen. That was already on the list to check.

`tools/train/evals.py` now leaves full-run results out of its section table.

### Full Stage 1 runs in evaluation

**Why:** section evaluations start from fixed snapshots. They can't show carried-over state (the power the AI actually collects), the joins between sections, or play after a death. A full run measures the goal directly: getting through the stage without dying.

**Built:**
- **Hook (`ai_eval` 2, on a section 1 copy):** one episode plays Stage 1 from the stage start.
  - A section's end moves on to the next section (the network's section input and section clock follow), instead of ending the episode.
  - A death is logged (death record version 3, with the section it happened in) and play goes on.
  - Lives are checked every frame and put back when below the start, because the life goes a few frames after the hit, and game over would crash the copy.
  - The run ends when the boss is beaten, or after 16,000 frames.
  - Z is pulsed only while a dialogue is running. Left alone with Z held, the pre-boss dialogue scrolls by itself but took 4,405 frames, against a few hundred when paged (measured).
  - One line per run in `hook.log.fullruns`.
  - No change to the shared block's layout: the existing `ai_eval` value carries the mode.
  - Built into `native/build-full`, because run 3's copies use `build-next`.
- **`evaluate.py --full-runs N`:** one more copy per seed, with a "Full Stage 1 runs" table: no-death rate, deaths per run by section, first deaths by section, boss beaten, power at the boss, boss length, phase timeouts. `--sections none` runs full runs only.
- **`deaths.py`:** sorts full-run deaths under the section they happened in, as "greedy (full runs)".
- **`train.py --eval-full-runs`** (default 100) adds them to automatic evaluations from the next run on.

**Checks:**
- Trace identical over 13,000 frames. The first try failed in the menus: a copy landed in a game that wasn't Lunatic Reimu A, the same lost key press seen in an evaluation earlier today.
- **Run 2's update-3,001 network:** 10 of 10 runs with no death, boss beaten every time, about 8,500 frames each.
- **Run 3's update-500 network:** 20 runs, 55% with no death, 0.55 deaths per run (0.00, 0.35, 0.10, 0.10 by section), boss beaten in all 20. 11 deaths logged and sorted. Lives were back at 2 every time the boss was reached, and no game over: one run survived 3 deaths and still beat the boss.
- **Cost:** about 1.2 s per run with training running alongside, so 100 runs per seed take about 2 minutes.

**Found:** real runs reach the boss with more power than the boss section's fixed starts: a median of 223 to 255, against 183. The setup pass collects power with random moves, so it collects less. Training's boss section starts at about 70% of the power the AI actually has there. That isn't wrong for learning, but boss section numbers will understate real boss play. To discuss.

### Startup crashes: relaunch also when the copy exits

Run 3's first two automatic evaluations each lost one copy at startup (7:03 PM and 7:13 PM). Both crashed inside the graphics driver (`nvd3dum.dll`) while the game set up its graphics, the same as the earlier freezes, but these copies exited instead of hanging. The relaunch only caught a hang, so these went unrelaunched. The missing copy was re-run alone.

The relaunch now covers both cases, in one helper (`start_copy_game` in `tools/train/run_random.py`) used by training setups, evaluation and replays. Tested by stopping a copy before connecting to it: it raised the same error as the real crash, then was relaunched and reached Stage 1.

**Windows' logs (read-only check):**
- Application log: 15 crashes of `th14.exe` in 3 days. The recent ones are all in `nvd3dum.dll` (NVIDIA's Direct3D 9 driver, version 32.0.16.1664). Two older ones were in the game itself, and one in `d3d9.dll`.
- System log: no hardware error (WHEA) and no unexpected shutdown. One group of display driver resets (`nvlddmkm` 153, Display 4101) at 10:37 AM on 2026-12-16, none since.

So it looks like a software fault in the driver's 32-bit Direct3D 9 code at device setup, more likely with many copies starting at once. Not proven: the hook wraps the game's device check, and that hasn't been ruled out.

### Baseline on the new build, and run 3 started

**Baseline:** the 3,001-update network from run 2, evaluated on the new build (6 seeds, 100 episodes per section, greedy): 41 deaths, against 55 on the old build. Look-ahead misses fell from 23 to 0, including the boss sections, which couldn't be replayed before. Wrong choices: 37 (32 before). Enemy contact: 4. Two of those were flagged in time, and in the other two a fairy moving sideways overlapped the player by 0.1 pixels or less; enemy movement is still assumed straight. Clear rates: 98%, 100%, 99%, 97% by section. One copy (seed 1007, section 3) ended up in the wrong game from the menus, probably a lost key press under load, and was re-run alone.

**What it means:** with correct inputs, nearly every death left had a correct warning and a safe move available. Further gains have to come from training, not inputs. This network learned on a look-ahead that was wrong in about 40% of its deaths, so a network trained from scratch on the corrected one should rely on it more (to be tested).

**Run 3** (`stage1-run3-train`) started from scratch at 18:42 on `build-next`: copies 4, 2, 3, 3 by section, fresh start points every 300 updates, an automatic evaluation every 500. Watch: wrong-choice deaths should fall clearly below 37 per 2,400 evaluation episodes. If they level off, the next step is the entropy and learning-rate schedule. 102 updates in the first 4 minutes, 12 copies, no problems.

### Exact bullet paths in the look-ahead, enemy velocity glitch, startup freezes

**Why:** 23 of the 3,001-update network's 55 evaluation deaths were look-ahead misses: the look-ahead rated the chosen move safe for 30 frames right up to the hit. Replays showed every killer a small bullet that drifted 1.5 to 4 pixels off its straight line.

**Bullet states (read from `0x416700`, checked live):** state 2 is a spawn phase that moves at half speed and can't hit until its timer (`+0x13c4`) reaches 8. At timer 15 it switches to state 1 in the same frame, so that frame it moves 1.5 × and is hit-tested twice. States 3 (hit the player) and 4 (fading) never hit. The look-ahead had treated all of these as flying at full speed. Details in the [map](notes/th14-map.md#bullet-states-and-spawning).

**Movement effects:** 12.5% of Stage 1's flying bullet frame pairs changed velocity (1.7% in section 1, 13–15% elsewhere). Effect `0x8` (a steady turn plus speed change) made 73% of those changes, and `0x1` (a burst: base + 5 pixels a frame, easing to base over 16 frames) 23%. `0x1` is on about 40% of bullets just out of their spawn phase. It's the one the network can't react to from velocities alone: the bullet jumps from half speed to base + 5 in one frame.

**Built (`native/observe.c`):**
- Each bullet that is spawning, bursting or turning gets its next 30 frames played forward with the game's rules. The look-ahead, the threat ranking and the bullet list's velocity (now how far it moves next frame) use that path. Others go straight.
- Only states 1 and 2 count, and spawning bullets are skipped until they can hit.
- **Path check (live):** predicted against actual positions, 2 to 30 frames ahead, over every Stage 1 bullet: 0.00 pixels median and 95th-percentile error for spawning, bursting and turning bullets. A straight line was off by 1 to 113 pixels.
- **Replays:** the 17 misses that could be replayed (sections 1 and 3; boss start points differ between builds now, so boss replays don't reproduce):
  - with the spawn fix alone, 8 were flagged, but only 2 to 4 frames ahead;
  - with paths, 13 were flagged;
  - with the double hit test on the switch frame, all 17.
  
  In every one, at the network's last decision, a move rated safe for 30 frames was available and it chose a move rated "hit in 1–3 frames". So they are now wrong choices, not misses.
- **The death log missed the killer:** a bullet that hits turns to state 3, which the new rule skipped. The death log now reads every state; the inputs don't. Death records are version 3, adding each nearby bullet's state and timer (`tools/train/deaths.py` reads both versions).

**Speed:** the first version ran 129 training rounds in 4 minutes with 8 copies, against 199 for the version before (−35%).
- **Ruled out:** cos and sin per frame (replaced by a rotation, no change), and reading the extra bullet fields (now read only when needed, no change).
- **Found by profiling running copies:** the midboss section, where the hook took 55% of the game thread instead of 33%, nearly all in `build_lookahead`, which fetched each bullet's position once per action and frame.
- **Fix:** work each bullet's 30 positions out once. The result runs 121–125 rounds in 2.5 minutes, against 125 for the committed build, so within noise.
- An earlier comparison had used a `build` folder compiled before the last commit; the fair baseline (`build-head`) was built from the committed code.

**Enemy velocity glitch:** the training range check had flagged inputs of 24 and 28 in every round of run 2 (sections 1 and 3). They are enemy velocities of 192 and 224 pixels a frame, shown for one frame by newly appeared enemies, a value left from setup. Every other enemy velocity seen was at most 8. Velocities over 16 now count as 0, in the inputs, the look-ahead's enemy bodies and the boss row. After this, a 2.5-minute run had no range problems.

**Startup freezes:** a fourth and fifth copy froze today, both at game frame 194, right after the hook logs "mute result", while the game sets up its graphics. One logged a crash on the graphics driver's own thread (`nvd3dum.dll`, writing address `0xc`), like a setup check on 2026-12-16; the other logged nothing. This is probably the driver failing now and then with many copies starting, not our code. Not fixed: `setup_copy` (training setups, refreshes, replacements, `run_random.py`) and `replay.py` now relaunch a frozen copy once, as evaluation already did. Tested by forcing the first start to fail.

**Checks:** traces identical to `runs/eval-trace-v22` over 13,000 frames after each change (5 times).

**Not done:** effects other than `0x1` and `0x8`; laser movement; other stages' spawn constants. The training setup pass also places the boss start points differently since section 3 ends at the dialogue, so boss results only compare within this build. The 3,001-update network should be evaluated on it as the new baseline.

### New inputs against old, section 3's end, the boss death cost, and tools for the next run

**The new inputs, against the old, at the same update counts.** Greedy play, fixed starts, seeds 1001-1005 and 1007, 600 episodes per section. Each cell: clear rate, deaths per episode.

| Checkpoint | Section 1 | Midboss | Section 3 | Boss | Deaths in all |
|---|---|---|---|---|---|
| First run (old inputs), update 1,467 | 94%, 0.07 | 97%, 0.03 | 97%, 0.03 | 97%, 0.03 | 92 |
| First run, update 2,947 | 97%, 0.03 | 99%, 0.01 | 81%, 0.19 | 92%, 0.07 | 179 |
| First run, update 8,040 | 97%, 0.03 | 100%, 0.01 | 87%, 0.13 | 95%, 0.05 | 128 |
| New run (new inputs), update 1,631 | 97%, 0.03 | 99%, 0.01 | 96%, 0.04 | 96%, 0.04 | 74 |
| **New run, update 3,001** | **96%, 0.04** | **100%, 0.00** | **97%, 0.03** | **98%, 0.02** | **55** |

- **Enemy contact deaths: 38, 38 and 28 for the first run's checkpoints; 2, then 0, for the new run's.**
- **The new run at 3,001 beats the first run at 2,947 and at 8,040 in every section but section 1** (96% against 97%, within noise).
- **Look-ahead misses** went from 13 to 23 as the other deaths fell. They're now the main kind of death that isn't a wrong choice (see below).
- **The first run got worse after about update 1,500** in section 3 (97%, then 81%) and on the boss (97%, then 92%). Section 3's likely cause is below. The new run hasn't shown it yet, but it stopped at 3,031.
- The new run's checkpoints were copied when the 5-minute save passed the target, hence 1,631 and 3,001.
- Section 3 here still ends at frame 5,400, for every checkpoint alike.

**Section 3 was cut short in training.**
- It ended at game frame 5,400, a number from the first probe runs. But the stage clock waits for the midboss: in 9 evaluation starts the boss section began 1,791-1,890 frames after the midboss left, wherever that was.
- Training's setup passes usually let the midboss time out, so section 3 started at frames 4,722-5,264 and lasted 130-680 frames (337 on average in the first run's training) of a stretch about 1,560 long. The rest was trained in no section. The first run's section 3 episodes shrank from about 560 frames to 337 around update 2,000, which fits its section 3 getting worse.
- When the midboss leaves after about frame 5,340, the setup pass can't save all its section 3 snapshots. Seed 1006 hit this, so the comparison seeds use 1007 in its place.

**The fix: section 3 ends when the boss dialogue starts.**
- **Found:** `[0x4db550] + 0x194`, the GUI's running dialogue script (read from the code, confirmed live with screenshots; details in [the game map](notes/th14-map.md#dialogue)).
- Game frame 8,000 stays as a safety net, logged if reached. The boss section's starts are unchanged.
- **Checked** in `native/build-next` with the new run's checkpoint: section 3 episodes now last 1,500-1,660 frames, whether the midboss left at frame 3,864 or 4,903. Before, seed 1002's would have lasted about 500. No safety-net ends.

**Boss death cost -200** (midboss and boss; was -100). The first run's boss fights got shorter after update 1,500 while deaths rose, and returns stayed flat: risk paid for itself. **Checked:** 7,000+ random-policy deaths per section, -200 on sections 2 and 4, -34 on 1 and 3.

**Trace:** `native/build-next` identical across 13,000 frames.

**Fresh start points during training** (`train.py --refresh-updates N`):
- Each copy used to train from the same 4 snapshots for the whole run; section 3 had 1 copy, so 4 start points.
- Now every N updates, staggered by copy, a new copy for the same section plays its own setup pass (training setups aren't seeded, so the snapshots differ). It joins, and only then is the old copy stopped.
- **Tested:** 4 copies, every 60 updates. All 4 refreshed in turn, each about every 60 updates, each refresh taking about 24 s (12 updates) while the old copy kept training. A first test, every 20 updates, showed the lowest slots always winning the one-at-a-time turn; fixed by serving the longest-waiting slot first.

**Automatic evaluation** (`train.py --eval-updates N`, `tools/train/evals.py`): every N updates the checkpoint is kept and evaluated greedy on fixed starts as its own job, skipped if the last is still running. **Tested:** started at update 60, skipped at 120 and 180 while busy.
- That evaluation then hung: its section 1 copy froze before the game's first frame, with about 25 copies running. That's the second startup freeze seen. The title-menu wait now gives up after 2 minutes, and evaluation relaunches the copy once (not yet seen working: no freeze since).

**How decided greedy play is** (`tools/train/decisiveness.py`, new run at 3,001, seed 1001, 30,000 decisions per section, `build-next`):

| Section | All 18 moves fully safe | Some move blocked | Under 6 moves fully safe |
|---|---|---|---|
| 1 | entropy 2.61, top move 16% | 2.38, 24%, top-two gap 0.10 | 1.28, 58%; top move fully safe 73% |
| 2 | 2.38, 20% | 2.46, 19%, gap 0.06 | 1.98, 33%; fully safe 50% |
| 3 | 2.64, 15% | 2.42, 23%, gap 0.09 | 1.38, 56%; fully safe 60% |
| 4 | 2.15, 30% | 2.48, 20%, gap 0.07 | 1.86, 38%; fully safe 59% |

- 2.89 is all 18 moves equally likely. "Fully safe" means the look-ahead's full 30 frames; a move that isn't can still be safe until the next decision 2 frames later, so the last column is strict.
- **Reading:** when some move is blocked, which is most of play, the network is barely more decided than when nothing is near: its top move averages about 20%, 6-10 points ahead of the next. Only in tight spots does it commit, and there, in boss fights, its top move is fully safe only about half the time. That supports lowering the randomness later in training, after the section 3 and death cost changes have been measured.

**The look-ahead misses, replayed** (the new run's 10 at update 1,631, all 10 reproduced):
- 7 of 10 happened with the player at the top of the screen (y 32-79 of 448); the AI flies up there.
- Every killer was a small bullet (radius 2.4-4) that overlapped the player by at most 1.3 pixels.
- In the last 1-2 frames, the bullet moved 1.5-4 pixels away from where its velocity said, although its velocity didn't change. So these bullets aren't moving by the velocity field the look-ahead reads, at least at that moment.
- A guess, not checked: bullets just fired by enemies the player is hugging at the top, in some spawning state that moves them differently. Next step: find which bullet field explains the extra movement.

### Enemies in the look-ahead, the game's own hit test, and a new baseline for 8,040

**The input change** (`native/observe.c`, 589 → 623 inputs):
- **The look-ahead now includes enemy and boss bodies,** as circles moving at their current velocity (`+0x1268`, `+0x126c`). Radius `+0x1308` × 0.5 (or `+0x130c` × 0.5 with flag `0x1000`). Enemies the game skips for contact are skipped too: flags `0x22` or `0x4000000`, or `+0x51f4` above 0.
- **The touch test is now the game's:** distance² < player radius² + radius². Circle bullets are scaled by `+0x13bc`, and boxes too when their flag `0x40` is set.
- **Enemy rows gained velocity** (16 × 4 → 16 × 6), and so did the boss row (8 → 10). Both are scaled by 0.125, like bullet velocities.
- **The old inputs are kept as the setting `OBS_LEGACY` (0x10).** `evaluate.py` picks it whenever a checkpoint has 589 inputs, and checks that the weights loaded. 8,040's evaluation with it started normally (589 inputs, weights update 1).
- **Death logs (version 2)** use the real radii whatever the network's inputs. `deaths.py` counts contact when an enemy's gap under the game's test is below 2 pixels.
- **Traces:** the 13,000-frame trace was identical to the reference after each of the three rebuilds (verified).
- **Input dumps with screenshots** (`runs/inputs-enemies`, frames 1,780-1,860 and 9,300): enemy markers sit on the fairies, and the velocity lines point the way they fly (checked by eye).

**Fixed starts no longer depend on the network.** The evaluation's setup pass used to be played by the untrained network. Its moves would have changed with the input count, so the old and new networks wouldn't have got the same starts. It now plays random moves from the seed.
- **First attempt, unconstrained random moves** (`runs/eval-8040-legacy-run`): seed 1002 left all 4 boss snapshots with the player at y ≈ 108, high on the screen where the boss arrives. 8,040 died within 20 frames in 282 episodes there; the boss clear rate was 63%.
- **Fix:** in the fixed-start setup pass, moving up is dropped while the player is above y = 270, so it stays in the bottom 40% of the play area. The 16 snapshots of every seed now start between y = 300 and 412. Training's setup pass is unchanged (decided: measure first). Every setup snapshot now logs the player's position, so bad training starts can be counted later.

**New baseline: 8,040 with the old inputs on these starts** (`runs/eval-8040-legacy2-run`, seeds 1001-1003, 100 episodes per policy and section):

| Section | Greedy clear | Greedy deaths per episode | Sample clear | Dodge clear |
|---|---|---|---|---|
| 1. Opening enemies | 98% | 0.02 | 97% | 48% |
| 2. Midboss | 99% | 0.01 | 91% | 100% |
| 3. Second stretch | 83% | 0.17 | 70% | 87% |
| 4. Boss (beaten) | 94% | 0.06 | 79% | 6% |

- **Greedy's deaths:** section 1, 7, all enemy contact; midboss, 2 wrong choices; section 3, 51 (39 wrong choice, 11 boxed in, 1 contact); boss, 18 (13 wrong choice, 5 contact).
- **Section 3 is now the weakest.** Its new starts differ from the earlier evaluation's, so this is a harder set of starts, not a regression.

**The new look-ahead on the logged deaths:** 18 of greedy's deaths, replayed with the new inputs (`replay.py --log-deaths`). 18 of 18 reproduced.
- **In all 7 contact deaths,** the old look-ahead rated the chosen move fully safe (1.0, 30 frames) right up to the hit. The new one drops it to 0.13 at 4 frames before the hit and 0.07 at 2: exactly the frames left. A move rated 1.0 existed every time.
- **In several wrong-choice deaths, the best move's rating rose,** for example from 0.27-0.57 to 1.0, because the smaller real hit test opens gaps the old one counted as closed. Two "boxed in" deaths become "wrong choice" for the same reason.
- **The old network can't use any of this, though.** The test is whether a network trained on the new inputs stops dying this way.

### Deaths of checkpoint 8,040, sorted, and the enemy contact test mapped

**Full evaluation with fixed starts and death logging** (`runs/eval-8040-fixed-run`): seeds 1001-1003, 100 episodes per policy and section.
- **Greedy** (exploration off): clears 98% / 100% / 100% / 95% (boss beaten), deaths per episode 0.02 / 0.00 / 0.00 / 0.05.
- These numbers can't be compared with the earlier evaluation of 8,040: its starts were different, and not fixed.

**What killed greedy: 23 deaths.**
- **Section 1: 7, all enemy contact.** Each time an enemy's centre was 6-10 pixels from the player's, with no bullet touching. All 7 came 1,770-1,880 frames into the section except one, so it's the same moment of the stage.
- **Boss, 12 wrong choices:** a bullet flying straight into a move the look-ahead had marked blocked, at a decision where a clear move existed.
- **Boss, 4 "missed by look-ahead":** the nearest object was the boss itself, 20-23 pixels from the player, all 2,940-3,060 frames into the fight. Almost certainly contact with the boss's body. The boss's contact radius hasn't been read live yet.
- **So about half of greedy's deaths (11 of 23) are contact with an enemy or the boss,** which the look-ahead doesn't model.

**The sampling policy's 73 deaths** were mostly wrong choices (69), which fits its random moves. **The dodger's 158** were mostly enemy contact in section 1 (116); it only reads the look-ahead.

**Mapped, for adding enemies to the look-ahead** (details in [the game map](notes/th14-map.md#enemies)):
- **Contact radius:** enemy `+0x1308` × 0.5, passed to the same circle test as bullets. Read from the code. Stage 1 fairies: 16, so radius 8 (live).
- **Velocity:** enemy `+0x1268`, `+0x126c`. It matched the frame-to-frame change in position in 94% of 14,188 moving enemy frame pairs (live).
- **The game's circle test** hits when distance² < player radius² + radius². The look-ahead uses distance < player radius + radius, which is larger, so it marks some safe moves as blocked. A circle bullet's radius is also scaled by `+0x13bc`, which the look-ahead ignores.

### Fixed evaluation starts, death logging and replays

Three tools for working out why the network still dies. The hook changes only act in evaluation and replay copies; training runs as before. Shared block version 23.

**Fixed starts** (`ai_fixed_start`, on by default in `evaluate.py`):
- The copy restarts the stage after the menus. On the restart's first frame, the hook sets both game random numbers from the evaluation seed, the same way a trace does, and starts the setup pass there. Until then it holds still and decides nothing.
- **A second cause of differences, found by the first test:** the network's inputs carried history from before the episode:
  - whether the last action was focused;
  - the timing of the item scan, every 8th decision;
  - the boss phase's starting HP.

  Before the first restart request the copy plays sampling episodes for however long Python takes, so this history differed between runs. Evaluation copies now reset it at every episode start (`ai_reset_history`); training doesn't.
- **Verified:** two evaluations of the same checkpoint (seed 1001; sections 1, 3 and 4; greedy, sample and dodge, 30 episodes each) matched exactly, episode by episode, snapshots included.

**Death logging** (`ai_death_log`, on by default in `evaluate.py`):
- Each death goes to the copy's `hook.log.deaths` (`DeathHeader` in `shared.h`):
  - the last 90 decisions (3 s), each with its inputs, action and player position;
  - the 24 bullets, lasers and enemies nearest the player's hitbox at the death, with each bullet's place in the network's threat order;
  - every action of the episode.
- **Timing found while checking:** the hook notices a death on the frame after the hit, and may also make a decision on that frame with the player already hit. `deaths.py` ignores such decisions.
- `tools/train/deaths.py` sorts each death into one type:
  - doomed;
  - enemy contact;
  - missed by look-ahead;
  - wrong choice;
  - boxed in;
  - no clear action in 3 s.
- **Enemy contact** means no bullet or laser touching, and an enemy's centre within 16 pixels. The enemy hitbox isn't mapped yet; the contact deaths seen had the enemy's centre 3-12 pixels from the player's, with the nearest bullet 10-50 pixels away.

**Replays** (`ai_replay`, `ai_hold_frame`):
- `tools/train/replay.py` sets up a drawing copy with the same fixed start, then plays a death's recorded actions from its slot and gameplay seed.
- It holds the game every few frames over the last 90 for a screenshot, and makes a contact sheet per death.
- **Verified:** 8 of 8 replayed deaths reproduced exactly, with the same length, ending in a death.

**First look, on the small test (30 episodes per policy):**
- The dodger's 21 section 1 deaths: 13 enemy contact, 7 boxed in, 1 missed by look-ahead. The dodger only reads the look-ahead, which ignores enemy bodies. The replay shows it drifting to the top of the screen into a row of fairies.
- The network's 5 deaths (sample policy, sections 3 and 4) were all wrong choices. Each was a bullet that flew in a straight line, as the look-ahead assumes, into a move the look-ahead had marked blocked, at a decision where a clear move existed.

**Gameplay unchanged:** a 13,000-frame trace with the new hook was identical to the reference.

### Evaluation of the final checkpoint (update 8,040)

Same settings as the checkpoint 809 evaluation (seeds 1001-1003, 100 episodes per policy per section, exploration off for greedy), with greedy, sample and dodge only. Random and still never cleared sections 1, 2 or 4 last time. Took 9 minutes. Results are in `runs/eval-7996-run/results.md`, which is not committed.

**Greedy, checkpoint 809 → 8,040:**

| Section | Clear rate | Deaths per episode | Return |
|---|---|---|---|
| 1, opening | 92% → 97% | 0.08 → 0.03 | 129 → 135 |
| 2, midboss | 96% → 99% | 0.04 → 0.01 | 174 → 181 |
| 3, second stretch | 100% → 88% | 0.00 → 0.12 | 19 → 56 |
| 4, boss (beaten) | 97% → 98% | 0.03 → 0.02 | 482 → 491 |

- **The exploring policy ("sample") improved more:** section 1 clear 79% → 95%, midboss 84% → 93%.
- **So it was still learning in sections 1, 2 and 4,** even though the training numbers looked flat.

**The two evaluations did not face the same starts:**
- Dodge was expected to reproduce its old numbers exactly, but didn't: section 1 went 71% → 76%, and section 3's average length went 283 → 866 frames.
- **Cause, found in the hook logs:** each launch reaches the stage at a slightly different game frame. Seed 1001's section 1 snapshot was saved at frame 156 in one evaluation and 158 in the other. The game's random numbers are also not set at the start. So the same seed and slot gave a death in one evaluation and a clear in the other.
- **Not the cause:** the network being evaluated. The setup pass is played by the untrained random network with invincibility on, in training and in evaluation alike, as designed. The hook loads trained weights only when the episode loop starts (logged as "weights update" after the snapshots). An earlier version of this entry got that wrong.
- Within one evaluation every policy still faces the same starts, so the comparisons against the baselines hold. Comparisons between checkpoints are only approximate.
- **Section 3 shows this most:** its starts in this evaluation are about 3 times longer, and one seed's are much harder (greedy clears 66% on it). Greedy dies more than dodge there: 0.12 against 0.04 per episode. That is the first section where the network is worse than the dodger on deaths, although their returns are equal. Training runs only one copy on section 3 since the rebalance, so this needs checking with fixed starts before blaming the network.
- **Planned fix:** fixed starts. The evaluation copy restarts the stage and sets both random numbers at its first frame, as traces do, so the same seed always gives the same snapshots.

## 2026-12-16

### Stopped for now, and where to pick up

The main run kept going after the unattended hour, and was stopped at 23:06 at update 8,039. It stopped cleanly with no game copies left. The last checkpoint is update 7,996 (`latest.pt`); `--resume` continues from it.

- **Still clean, nearly 3 hours on the new build:** no copy replaced, no stall, no failure.
- **Training copies' memory still flat** over the whole run: -0.1 to +0.2 MB each.
- **The viewer grew 147 MB in under 3 hours,** roughly steady at about 50 MB an hour.

**Next:**
1. Evaluate the latest checkpoint the same way as checkpoint 809, to see whether the slow change in the training numbers is a plateau.
2. If it is, try a falling learning rate, a smaller entropy bonus, or a larger death penalty at bosses.
3. Map the sections of Stages 2-6.

### One unattended hour

The main run ran from 20:14 to 21:14 with no one at the PC: 12 copies (5/3/1/3), from update 1,831 to 4,015.

- **Clean:** 2,184 rounds, no problems in any buffer, no copy replaced, no stall, no failure. Median round 1.33 s.
- **Memory flat in every training copy:** private memory changed by -0.1 to +0.2 MB over the hour (about 673-684 MB each), across thousands of restores.
- **The viewer's memory did grow:** +50 MB in the hour (685 to 736 MB). It's the only copy that draws, so its graphics resources are the likely cause. Not a problem at this rate, since it starts a new copy if it dies, but worth knowing for very long viewing.
- **Learning has slowed** (training numbers, exploration on, first 20 rounds after the resume against the last 20):
  - section 1 return 117.5 → 118.5, deaths 8% → 6%;
  - midboss return 165 → 173, deaths 9% → 6%;
  - boss return 452 → 449, deaths 12% → 15%.
  - Entropy fell only from 2.37 to 2.28, and the critic explains 99% of the variance in returns, so the value side has caught up and the policy is changing slowly.
  - **Unknown:** whether this is a plateau of this setup or slow progress that an evaluation without exploration would show; checkpoint 809 already played much better with exploration off than its training numbers.

### Watchdog, rebalanced copies, and one weights block per run

**Watchdog in `train.py`:**
- **Exited copies:** checked every 2 s while a round waits.
- **Stalled copies:** a copy that doesn't fill its buffer within **30 s** while the others do. A round takes about 1.5 s, and every other copy waits while one is stuck, so this was cut from 120 s.
- **Replacement:** the run records the copy's state, stops it, and launches a new copy for the same section. The new copy plays its setup pass in the background and joins at the start of a round once ready, while training carries on without it.
- **Limit:** more than 3 replacements for one section within an hour, and a failing copy is dropped instead, so a broken section can't relaunch forever.
- **Unchanged:** if every copy stalls at once, the run keeps them and waits, recording their state.
- **Verified** on a 4-copy trial:
  - a copy killed at 20:08:25 was detected 3 s later, and its replacement joined 25 s after the kill;
  - a copy taken out of AI mode was recorded after the stall timeout (still alive, frames advancing, player dying) and replaced;
  - training continued through both, back to 4 copies.

**A bug found by the trial: every run shared one weights block.**
- The trial's copies played the main run's weights (update 1,600) instead of the trial's own, and its first publish overwrote the main run's block once.
- **The main run wasn't affected:** its policy change per update (KL) stayed at its usual 0.004-0.008 through that minute, where a round played on the trial's random weights would have shown a jump of orders of magnitude.
- **Fix:** each run publishes to `Local\TouhouAI14_weights_<tag>`, with the tag taken from the run's name, so it stays the same across resumes. Copies set `ai_weights_tag` before their episode loop starts. `watch.py` now takes `--run`, to read the run it shows.
- The device-reset checks earlier ran while the main run was stopped, so they didn't collide.

**Rebalanced:** `--per-section 5,3,1,3` puts 5 copies on section 1 and 1 on section 3. Section 3 averages a few hundred frames per episode, and even random play clears 63% of it. The main run resumed this way from update 1,830, on the rebuilt `native/build` (shared block version 22).

### Evaluation against the baselines

`tools/train/evaluate.py` scores a checkpoint against three baselines, on starting points training never sees.

**How it works:**
- For each seed (1001, 1002 and 1003; training copies use random seeds), it launches one copy per section. Each copy plays its own setup pass, so its snapshots are new to the network.
- Then it plays every policy in turn on that copy, 100 episodes each. Before each policy, a restart request makes the hook start the same sequence of episode starts again. **Verified:** all five policies got identical snapshot slots and bullet seeds, in the same order.
- Section 1 starts at the stage start with no warm-up, as a real run would.
- The checkpoint's weights go in their own shared block (`Local\TouhouAI14_weights_<tag>`), so training carries on beside it.

**Policies** (new hook setting `ai_policy`; shared block version 22):
- greedy: the network's most likely action;
- sample: the network as in training;
- random: uniform over the 18 actions;
- still: shooting, no movement;
- dodge: the action whose look-ahead input stays clear longest, with ties going to standing still.

**Gameplay unchanged:** a 13,000-frame trace with the new hook was identical to the reference.

**Building while copies run:** `native/build.bat` takes an output folder (for example `build-next`), and the tools launch `native/$TH14_BUILD` or `--build`, because running copies keep `native/build` locked. **To do before training restarts:** rebuild into `native/build`, since the Python tools now expect version 22.

**Result, checkpoint update 809** (about 25 minutes of training). Means over 3 seeds × 100 episodes. "Clear" is reaching the section's end alive, or beating the boss in section 4.

| Section | greedy clear | greedy return | best baseline clear | best baseline return |
|---|---|---|---|---|
| 1. Opening enemies | **92%** | **129.0** | dodge 71% | dodge 99.2 |
| 2. Midboss | 96% | **173.5** | **dodge 100%** | dodge 32.6 |
| 3. Second stretch | 100% | **19.4** | dodge 100% | dodge 12.2 |
| 4. Boss | **97%** | **482.2** | dodge 16% | dodge 305.6 |

- Random and standing still never cleared sections 1, 2 or 4.
- The network's most likely action beats sampling everywhere (for example a 92% against 79% clear rate in section 1), as expected once exploration is off.
- **The dodger is a strong survivor.** It cleared the midboss every time and died in only 1% of boss episodes, but it deals little damage: the boss times out of its spell cards, and it beat the boss in only 16% of episodes. On the midboss it beats the network's clear rate (100% against 96%) while dealing a fifth of the damage.
- **Section 3 is too short to tell policies apart:** 283 frames on average. The network and the dodger both clear it every time, and even random clears 63%.

**Against the v1.0.0 bar** ("clearly beats all three baselines in every section"): the network beats every baseline on return in every section, and on clear rate in sections 1 and 4. It doesn't on clear rate in section 2 (96% against the dodger's 100%) or section 3 (tied at 100%). **Decided:** the bar is measured by **return**, the training objective, with deaths reported alongside. If the network keeps dying more than the dodger against bosses, that's a reason to adjust the rewards (for example a larger death cost against bosses), since deaths matter most for the final goal. A timed-out spell card still counts as passing it, so the dodger's style does get through a run. By this measure, checkpoint 809 meets the v1.0.0 bar.

### A lost graphics device paused every copy

**What happened:**
- Twice, all 12 training copies froze at the same moment, while a 13th copy (a viewer playing at normal speed) was open and the user clicked between windows.
- Read live, each copy's hook was still looping, but its game frame counter had stopped. Each step buffer was part-full on the current weights: the copies weren't waiting for weights, the games were paused.
- The model can't cause this: its 18 actions are directions with or without focus, with shot always held, and in AI mode the hook builds the input word itself.

**Cause (read in the decompile):**
- Each pass of the main loop (`0x4692e0`) checks the Direct3D device with `TestCooperativeLevel`. On `D3DERR_DEVICENOTRESET` (`0x88760869`), the game releases and recreates its graphics resources, resets the device, and sets bit `0x10` of `0x4d9684`.
- The pause menu's update (`0x448300`, state 0) opens the menu when that bit is set, as it does for the pause key (bit `0x100` of the input word `0x4d6884`).
- The bit is cleared after the next completed frame, but by then the game is paused, and nothing closes the menu.
- **Assumed, not verified:** Windows made every Direct3D 9 program lose its device at once. That fits all copies freezing together, but which window action caused the device loss is unknown.
- `WM_ACTIVATEAPP` only sets `0x4f5a28`/`0x4f5a2c`, which gate reading the keyboard; it doesn't open the pause menu.

**Fix:**
- In AI mode, the hook clears bit `0x10` before every frame, so a device reset never opens the menu.
- It also wraps the device's `TestCooperativeLevel`, a pass-through that counts resets (`device_resets`, `pause_blocked`). For testing, `test_device_reset` makes the next check report a reset, so the game runs its own full reset path.
- Shared block version 21.

**Verified** with `tools/train/check_device_reset.py`, one copy in the episode loop with a forced reset:
- **No drawing, as training runs:** in every section, the reset happened, the pause was blocked, and the copy kept playing and restoring for the rest of the test. That was 3,681, 520, 2,034 and 1,430 episodes in sections 1 to 4, over 30 s (20 s for section 2).
- **Drawing after restoring a snapshot saved before the reset crashes the copy** inside `d3d9.dll`. A drawing copy that never restores went through the same reset and kept playing. So the snapshots carry stale graphics pointers, which only matters to a copy that draws: the viewer. `tools/train/watch.py` now starts a new copy, with new snapshots, when its copy dies.
- **Gameplay unchanged:** a 13,000-frame trace with the new hook was identical to the reference.

**The training script now records stalls:** before dropping copies, `train.py` writes each copy's state (frame counters a second apart, weights update, step buffer) to `events.jsonl`. If every copy stalls at once, it keeps them and waits, recording their state every 5 minutes, since a shared cause isn't a broken copy. This recorded the second freeze.

### PPO training, first trial

`tools/train/train.py` is the PPO loop, built on the random-policy run. It has no time limit: it runs until a `stop` file appears in `runs/NAME/`, then saves a checkpoint and stops every copy it started. `--resume` carries on from `checkpoints/latest.pt` (networks, optimizer, update count). A checkpoint is saved every 5 minutes, and a kept copy every 30. A copy that dies or stalls for 120 s is dropped and recorded in `events.jsonl`, and the run carries on without it.

**Settings** (standard PPO values; design decisions are in `design.md`):
- discount 0.995 per decision, GAE λ 0.95;
- the critic learns returns divided by 100;
- advantages normalized per section;
- Adam, learning rate 3e-4;
- clip 0.2, 4 passes in batches of 8,192;
- entropy 0.01, value weight 0.5, gradients capped at 0.5.

Deaths and boss ends are terminal; a cut-off continues with the value of the state reached; the end of each buffer continues with the hook's tail value. The advantage function was checked by hand on a small made-up buffer.

**Verified, 4 minutes and 157 updates, 12 copies (3 per section):**
- **Timing:** a GPU update takes about 0.12 s and gathering the buffers about 0.16 s. A round takes about 1.2 s of play, so the copies wait about 0.3 s of every 1.5 s.
- **Health:** no problems in any buffer. Entropy fell from 2.88 (uniform over 18 actions) to 2.33. The critic's explained variance rose from 0.42 to 0.93. The policy moved a steady KL of about 0.004-0.006 per update, with about 5% of steps clipped.

**Training numbers, first 10 rounds vs. last 20** (exploration on; not yet an evaluation):

| Section | Return | Frames per episode | Damage | Ending in death |
|---|---|---|---|---|
| 1. Opening enemies | -18.6 → 37.2 | 162 → 1,192 | 13.8 → 55.8 | 100% → 90% |
| 2. Midboss | -87.5 → 123.4 | 371 → 1,557 | 12.5 → 138.7 | 100% → 29% |
| 3. Second stretch | -0.3 → 23.2 | 332 → 352 | 11.6 → 19.6 | 45% → 0% |
| 4. Boss | -77.2 → 446.8 | 306 → 3,552 | 22.8 → 400.4 | 100% → 12%; boss beaten in 123 of 139 |

**Unknown:** episodes start from only 3-4 snapshots per section with reseeded bullets, so this may partly be learning those starting situations rather than general dodging. Nobody has watched it play yet. Evaluation from unseen snapshots, and watching it, come next.

**Two bugs found by the resume test:**
- **Python created the step buffer.** Python's `mmap` with a tag name creates the mapping when it doesn't exist yet. When Python polled before the hook had made its buffer, the hook's own `CreateFileMapping` found Python's small mapping and failed to map the full buffer, so the copy never had one. The first trial got lucky with the timing. `Steps` now checks with `OpenFileMappingW`, which only opens, and retries until the hook has made it.
- **A resume reused the old jobs.** `desktop.ps1` refuses a job whose folder exists, and `launch()` then read the previous game's pid from the old log. Copy names now include the start time, and `launch()` refuses an existing folder.

**Resume verified:** stopped at update 157, resumed at 158 and ran to 196. Its first round was already at the trained level (entropy 2.35; section 1 at about 1,150 frames), and all copies were stopped afterwards.

### 12 copies, random policy, synchronous rollouts

`tools/train/run_random.py` is the training loop's skeleton without learning. Run as a `desktop.ps1` job, it launches 12 copies (3 per section), runs each one's setup pass, publishes weights, and then each round waits for every copy's buffer to fill, checks every step, and publishes the next update (slightly changed random weights standing in for learning). It writes `status.json`, `rounds.jsonl` and `copies.json` to `runs/NAME/`, and stops every copy it started at the end.

**Two bugs in the script, found by the trials:**

- **Copies reached the Game Over menu before the loop started.** Setup passes finish at different times (0.1 s for section 1, up to the boss for section 4), and the loop was switched on only once all 12 were ready. Meanwhile the early copies played on without invincibility and lost all their lives. The Game Over menu no longer crashes (see the pause fix), but the game's frame counter stops there and the loop only runs on frames where it moves, so 11 of 12 never started. Now the weights are published first and the loop is switched on together with the setup pass, so each copy goes straight from setup into episodes.
- **Old buffers read twice.** Right after a publish, a copy that hasn't noticed the new update still shows last round's full buffer, and the script counted it as full again. A buffer now counts only when its header names this round's update.

**Verified, 3 minutes, 12 copies:** 142 rounds, 6,979,584 steps, 63,910 episodes, **no problems** (everything finite, inputs within ±10, actions and log-probabilities in range, every rollout from the expected update), no crashes, all copies stopped afterwards.

**Speed with everything in place** (restores, warm-ups, rewards, synchronous waits; no learning yet): median **82,747 episode frames/s** across the 12 copies, against 103,302 in the earlier speed test without restores or waiting. Each round took a median of 1.19 s: the fastest copy filled its buffer at 0.70 s and the slowest at 1.19 s, so the faster copies wait about 40% of each round. The slowest are the midboss copies (section 2, about 8,200 frames/s alone against 12,000 to 14,500 for the others). Reading and checking the 12 buffers took 78 ms per round. **Open:** whether to even this out (for example by giving the midboss more copies or fewer steps per round) is for the PPO plan, once a GPU update's time is known.

### Step buffer and weights shared with PyTorch

Each copy's AI now stores its steps in shared memory, `Local\TouhouAI14_<pid>_steps`: a 64-byte header, then 4,096 steps, each a 32-byte record (action, log-probability, value, reward summed over the frames the action was held, end kind, value at a cut-off, section, episode) followed by its 589 inputs, about 9.8 MB per copy. Python makes one weights block for every copy, `Local\TouhouAI14_weights`, in the existing weight layout, writing the update number last. With `ai_sync` set, a copy whose buffer is full stores the value of its current state in the header (for learning to continue an episode the rollout cut), waits between frames for a newer update, loads it, and starts a new rollout. `tools/train/rollout.py` reads and writes both from Python; `tools/train/check_rollout.py` checks them. Layouts are in `native/shared.h`.

A frame's reward goes to the step whose action is being held. The reward is read at the start of a frame, so it reflects the game's previous update: each step's reward is shifted one frame later than its action, the same for every step.

**Verified, one copy per run, 5 or 6 rollouts of 4,096 steps:**

- **Weights arrive intact:** every stored value and action log-probability, recomputed in PyTorch from the stored inputs with the weights that collected it, matched within 2.1e-7 and 4.8e-7. Each rollout was collected with the update expected, and each new update was picked up at once.
- **Rewards:** summed per episode from the steps, they matched the hook's own episode totals within 2e-5 (104 and 103 episodes in section 3).
- **Every end kind:** deaths (random play), and with a test-only option keeping the player invincible in the loop, 113 cut-offs in section 3 (values finite) and 8 boss-done ends in section 4.
- Inputs finite and within ±2.7. A rollout fills in about 0.63 s (section 3) to 0.88 s (section 4) on one copy.

The episodes file is now flushed after every episode, so it's always current; before, only 1 of section 4's 8 episodes had reached it when the check read it.

### Pause menu fixed for no sound device

Any pause menu crashed with `nosound`, the continue screen at game over included (see the episode loop entry below). Read from the decompiled code, two functions use the music object at `0x4fd180`, which never exists with no sound device: `FUN_0044beb0` works out the music's position when the pause menu opens (the crash), and `FUN_00481ee0` resumes the music on leaving it (called with the same null pointer). Each is only ever used on the music object (all 5 call sites checked), so with `nosound` the hook patches them at launch: the position returns 0 (`xorps xmm0, xmm0; ret`), and the resume does nothing (`ret`). Only that game process is affected.

**Verified** with `tools/pc/check_pause.py`, playing without invincibility: Esc paused the game (its frame counter stopped for 120 frames) and Esc again resumed it; standing still until all lives were gone brought up the Game Over menu (screenshot), and the copy kept running on it. A 13,000-frame trace with the patches was identical to the plain trace.

**The NVIDIA driver crash** (one copy, once, in the menus): not investigated further. Windows' system log shows no driver or GPU reset all afternoon, only that one game process failing inside the driver's per-program part (`nvd3dum.dll`). Left to the planned watchdog, which will restart a copy that dies.

### The episode loop in the hook

With `ai_train` set after the setup pass, the hook plays its section's episodes without stopping: at each end it restores a random one of the 4 snapshots, sets the gameplay random number from its own random numbers, warms up (section 1 only, 0 to 60 frames of random movement, not recorded) and starts the next episode. No round trip to Python. One line per episode goes to `<log>.episodes`. Each copy's own random numbers are seeded from `ai_seed`, or from its process id and the time. `tools/pc/check_train.py` runs the setup pass and then the loop, and checks the episodes file.

**The game-over crash explained.** Section 1 crashed after 20,204 episodes at `0x44bec3`, the same address as the crash at game over earlier. Read from the decompiled code: 30 frames into dying, the player update (`FUN_0044dbd0`) checks lives; below 0 it opens the continue screen, which is the pause menu (`FUN_00449d30`). That saves the music's position through the music object at `0x4fd180`, which doesn't exist with no sound device, so it reads through a null pointer. **Any pause menu crashes with `nosound`**, so a copy must never reach game over or pause.

**Why section 1 got there: deaths during the warm-up.** Section 1's snapshots are at game frames 159-219 and the first enemies attack within a second or two, so the warm-up's random movement was sometimes hit. The warm-up doesn't run the episode logic, so the death went unnoticed and the episode started with the player already hit (415 times in a 30,785-episode run), dying (707) or respawning (76). Fixed: if the player is hit during the warm-up, or isn't alive and normal when the episode would start, the copy restores again with a new seed and warm-up. And as a safety net, any frame in an episode where the player is dying or has lost a life without the episode ending ends it as a death, and is counted and logged as missed.

**Verified, 4 minutes per section, one copy each, at full speed with no drawing:**

| Section | Episodes | Restore, median | Episode frames/s | Problems |
|---|---|---|---|---|
| 1 | 29,569 | 0.77 ms | 14,573 | none |
| 2 | 5,926 | 2.4 ms | 8,199 | none |
| 3 | 8,231 | 3.1 ms | 12,870 | none |
| 4 | 11,329 | 1.3 ms | 12,463 | none |

Across all 55,055: every episode started alive with 2 lives on its snapshot's frame, the 4 slots were used about equally, no missed deaths, no crashes, no full restores, memory flat (about 680 MB per copy). 1,121 section 1 warm-ups (about 4%) were hit and redone. Section 4 also failed once in an earlier run, but only because the check read a half-written last line (the hook writes the file in chunks); the check now skips incomplete rows.

### Reseeding after a restore, checked with traces

For the same snapshot not to replay the same bullets, each episode will set the gameplay random number (`0x4db510`, 16 bits) from the hook's own random numbers right after the restore. A trace option tests it: `--snap-reseed` sets the seed after each restore of the snapshot test, one value on odd replays and another on even ones. `tools/pc/check_reseed.py` checks the result.

**Verified,** 10 replays of 2,000 frames each, saved at trace frame 1,000 (opening enemies) and 10,500 (the boss): replays with the same seed were identical in every field; replays with different seeds had different bullets in 1,642 and 1,888 of 2,000 frames; both 33,000-frame traces ran with no crash.

### Setup pass, and restores made cheap

**Setup pass** (`ai_setup` in the hook, checked by `tools/pc/check_setup.py`): with invincibility on, the random AI plays Stage 1 in the play-through mode up to the copy's section, and saves 4 snapshots there, 20 frames apart (slots section × 4 + 0 to 3). Then invincibility and play-through switch off.

- **Only the copy's own section.** The first version saved all 16 slots and failed at the ninth with "no memory for 102,612,992 bytes": each snapshot is a full copy of the game's memory, about 103 MB, and a game copy is a 32-bit program with about 2 GB of address space. Since each copy plays one fixed section, it needs only that section's 4: about 410 MB per copy, about 8 GB for 12 copies (the PC has 32 GB).
- **Verified, all four sections, one copy each:** setup took 0.1 to 0.8 s at full speed; lives were kept; power at the snapshots was 100, 144, 154 and 217. After each restore the game's frame counter was 1 or 2 past the frame saved, a boss was present exactly in sections 2 and 4, and the player was alive.

**Restores were never cheap after the first full one.** A restore re-listed every page it wrote as changed, so after a full restore every later restore copied everything again (about 22 ms each). And switching to a different slot always did a full copy, which with 4 snapshots per section would be 3 restores in 4. Early in training, when the random AI dies within 100-300 frames, that could have cost a third to half of the speed. Fixed in `native/region.c`:

- After copying, the restore reads the changed-pages list again and keeps only pages that still differ from the snapshot (pages another thread wrote during the copy; none seen so far). The next restore copies those plus whatever the game writes from then on.
- Switching from one snapshot to another copies the changed pages plus the pages where the two snapshots differ. The difference between each pair is worked out once, the first time it's needed (one comparison of ~100 MB), and kept until either slot is saved again.
- `snapshot_verify` compares all game memory and `.data` with a snapshot; with `snap_verify` set, every restore is checked this way. For tests only.

**Verified:**

- **176 restores, 44 per section in random order with 60 frames of play between: every one exact** (memory identical to the snapshot).
- **Restore times:** 0.8 ms (section 1), 1.0 ms (2), 2.8 to 3.2 ms (3), 0.9 to 1.0 ms (4), against about 22 ms before. Snapshots 20 frames apart differ by 100-240 pages of 25,052, except section 3 (up to 2,787), which starts as the midboss leaves.
- **Trace:** the boss replay test (save at frame 10,500, replay 2,000 frames 20 times) was identical on every replay and as played across 13,000 frames, both with changed-page restores only (1,571 pages, about 2.4 ms each) and alternating with full restores (about 32 ms each, now including the check).

**One-off crash:** one of four copies launched 3 s apart crashed in the NVIDIA driver (`nvd3dum.dll`, on a driver thread) while still in the menus, before the AI started. Not seen before; the rerun was fine. Cause **unknown**. One more reason for the planned watchdog.

### Invincibility can be switched off again

Episode starts need invincibility for the setup pass and off for every recorded step, but the switch could only turn it on. The hook now remembers the hit function's first byte (`0x44f7a0`, measured `0x55`) and puts it back when `invincible` goes to 0. Code isn't in a snapshot, so a restore doesn't change it. **Verified** with `tools/pc/check_invincible.py` (random AI, full speed): lives held at 2 for 3,000 frames while on, a death followed once off, and lives held at 1 for 3,000 frames once back on.

### Decisions every 2 frames, rewards and episode ends

`native/episode.c` works out each frame's reward and whether the episode has ended, reading game memory only, with the agreed starting sizes (`docs/notes/design.md`). The hook now decides every `ai_decide_every` game frames (default 2) and holds the action in between. A test mode, `ai_playthrough`, plays Stage 1 straight through: it starts section 1's episode at the start, each next section's episode when it's ready, and a new episode in the same section after a death. Between sections (the boss's entrance and dialogue) it taps Z, since holding Z doesn't advance the dialogue. Every frame's reward goes to `<log>.rewards`, one row per frame. `tools/pc/check_episodes.py` runs it and summarises the file. Shared block version 14.

**Checked, all verified on real runs:**

- **A whole stage, invincible, random weights** (`episodes-check-1`): four episodes, ending where they should. Section 1 ended when the midboss appeared (frame 2,421), section 2 when it left (4,853), section 3 at the 5,400 cut-off, and the boss section when the boss left (12,402), with +20 for beating it. The random player beat every phase, since it was invincible.
- **Damage adds up to the bosses' HP.** Midboss: counters summed to 16,106, and its phases take 7,000 + 1,300 × 7 = 16,100. Boss: 43,040 rewarded against 43,100 from its four phases (9,800 + 1,500 × 7 + 9,500 + 1,900 × 7); the 2,472 left out fell while the boss was invulnerable or between phases.
- **Phase bonuses:** working each phase's start back from its bonus lands on the frame the previous phase ended, for all six phases.
- **Timeouts** (seen in the trace run below): the midboss's first phase timed out at exactly 1,440 frames, gave no bonus (a non-spell), and the midboss left without its spell card, ending the section. The boss's first phase timed out at exactly 2,100 frames.
- **Deaths** (`episodes-check-2`, invincibility off): three deaths, each ending its episode on the frame of the hit with -34 (section 1), each followed by a new episode.
- **Decisions every 2 frames:** half the frames are decisions, and the action never changes between them.
- **Gameplay unchanged:** a full-stage trace (13,000 frames) with the AI, the inputs and the episodes all running was identical to one without. The trace replaces the AI's keys with its own, so this checks that the new code only reads. A first attempt differed from frame 0 because the AI was on before the trace started recording and moved the player; the fixed check turns the AI on once recording starts.

**Speed with the real inputs** (12 copies, `mute nosound`, no drawing, random weights, 20 s each, one run per setting, `tools/pc/speed_switches.ps1`):

| Setting | Total real frames/s (median) | Per copy |
|---|---|---|
| No AI | 119,699 | 11,210 |
| Everything on, a decision every 2 frames | 103,302 | 8,310 |
| Everything on, a decision every frame | 66,285 | 5,222 |
| No look-ahead | 109,954 | 9,071 |
| No count of every bullet | 100,796 | 7,967 |

The inputs are built only on decision frames, so deciding every 2 frames instead of every frame is worth about half again in speed. Everything on costs about 14% against no AI. Look-ahead costs about 6%; the count of every bullet costs nothing measurable (the difference is within one run's noise). A first attempt at these runs was invalid: the speed test's cleanup stopped only the launcher, which had already exited, so copies 3-12 of each run kept running into the next. `speedtest.ps1` now also stops each game by its own pid, and every run after the fix ended with no copies left.

**Found, not fixed:** after the third death, at game over, the game crashed in its own code (`0x44bec3`, reading address `0xc`) while the AI kept pressing random keys. Training never reaches game over, since a death ends the episode and the next starts from a snapshot. Cause **unknown**.

### Built what the AI sees, checked against screenshots

`native/observe.c` builds the agreed input vector, 589 numbers with the defaults: player (6), section (5), the 64 most threatening bullets (6 each), a count of every bullet by direction and distance band (24), look-ahead (18), the 8 nearest lasers (7 each), the 16 nearest enemies (4 each), the boss (8), and the 8 nearest items (3 each). Bullet count, look-ahead, the summary, ranking by distance and the old density grid are settings (`ai_bullets`, `ai_flags`), so the planned comparison round needs no new code. `ai.c` now only decides; the shared block is at version 13.

**How it was checked:** `tools/pc/check_inputs.py` plays Stage 1 in drawing mode with the AI deciding (random weights, player invincible) and, at chosen frames, has the hook write its inputs to a file and hold the game while a screenshot is taken. `tools/pc/draw_inputs.py` draws the numbers back onto the screenshot. Six frames per run, across the opening enemies, the midboss, the second stretch and the boss's arrival.

- **Verified by eye:** bullets in the list sit on bullet sprites (rings slightly smaller, since hitboxes are smaller than sprites), enemy boxes on every fairy, the boss box on the midboss and on the boss as it arrives, item boxes on items. The boss's "time left" (0.80) matched the game's own timer (19.36 of 24 s).
- **Movement limits verified:** holding each direction stops the player at x -184 and 184, y 32 and 432, the limits look-ahead assumes.
- **Look-ahead verified by recomputing it in Python** from the listed bullets: identical in 10 of 12 frames. In the other 2, the hook found a hit from a bullet outside the list of 64, which is expected, since the hook checks every bullet.
- **A ranking bug, found and fixed through the drawings:** ranking bullets by the time of their closest approach put distant bullets moving away ahead of nearer ones coming in. With the player in a corner, the list missed the wave heading at it. Bullets are now ranked by effective distance: the closest a bullet comes over the next 60 frames, counting each frame of waiting as 4.5 units, the distance the player could move in it. After the fix the list held the front of the wave.
- **Not checked yet:** lasers (none appeared in Stage 1 in these runs), the section inputs (the episode logic that sets them isn't built), and boss phase inputs during a fight (the random player can't get through the dialogue, since it holds Z).

### Measured what the inputs and rewards need: speeds, damage, power

`tools/pc/measure_play.py` plays Stage 1 at normal speed with the player invincible (setup only), first holding each of the 16 moves briefly, then playing the stage with a scripted player, recording memory every game frame. Two runs: **track** (moves under the boss, or under the nearest enemy) and **stay** (holds one spot near the bottom middle). Summarized by `tools/pc/measure_report.py`. One run each.

**Player speed: 4.5 units a frame unfocused, 2.0 focused,** in every direction; diagonals are the same length (4.497). The same in both runs. **Live.**

**Every boss phase was beaten by damage in both runs,** which the random player never managed. **The midboss has two phases,** not one: a non-spell from 8,300 to 1,300 HP (1,440-frame limit), then a spell card from 1,300 to 0 (1,500-frame limit). In the earlier probe it timed out the first phase and left without its spell card. The boss phases matched the probe: 11,300 to 1,500 (2,100), spell 1,500 to 0 (2,400), 11,400 to 1,900 (2,100), spell 1,900 to 0 (2,400).

**The damage counters work as read, with one catch.** Per phase, the counters' sum matched the boss's own damage total within 0-3%. In spell cards the counters were 6.7 to 7.4 times the HP lost, so **they count before the 1/7 reduction** and spell cards aren't undervalued. **The catch: they also count damage that removes no HP:**

- while the boss is invulnerable at the start of a phase: 1,428 damage in 118 frames in one phase of the track run, about 13% of that phase;
- after the boss's last phase, while it has HP 0 and no phase: 770 (track) and 224 (stay) in 251 frames.

So the reward should ignore the counters on those frames. No phase timed out, so the counters on a timeout frame are still unchecked.

**Damage rates and section totals (track run, stay run):**

| Section | Frames | Counter damage | Per frame |
|---|---|---|---|
| 1. Opening enemies (from frame ~657, after the speed test) | 1,764 / 1,763 | 6,630 / 6,504 | 3.8 / 3.7 |
| 2. Midboss | 1,467 / 2,089 | 15,904 / 15,372 | 10.8 / 7.4 |
| 3. Second stretch | 2,275 / 2,203 | 9,702 / 9,184 | 4.3 / 4.2 |
| 4. Boss (including a short entry) | 3,908 / 5,339 | 45,248 / 43,834 | 11.6 / 8.2 |

- **Standing under the boss deals about 20-40% more damage** (non-spells 10.6-11.1 HP a frame tracking against 8.3-9.4 staying still; spell cards 1.6-1.8 against 1.0-1.3 HP a frame). So Reimu A's shots partly follow targets: holding one spot still deals about three quarters of the damage. Positioning matters, but the trade-off between damage and safety is mild.
- **Fight lengths when beaten:** the midboss took 1,467 frames tracking and 2,089 staying; the boss about 3,700 (62 s) and 5,150 (86 s), against the 9,000-frame time limit.
- In the enemy sections, tracking barely helped (3.8 against 3.7 a frame).

**Power at the section starts:** 1.27 early in the stage; 1.36 (track) / 1.70 (stay) at the midboss; 1.55 / 1.93 after it; 1.93 / 2.38 at the boss; 2.53 / 3.01 at the stage end. Full power isn't reached in Stage 1. Staying near the bottom collected more items.

**The invincibility timer, explained from the code:** player `+0x182c4` is the whole-number half of a timer whose float half (`+0x182c8`) the game counts and copies back each frame, so the earlier test that held only `+0x182c4` high was overwritten every frame. Every kill path checks `+0x182c4 < 1`. **Read**, and consistent with the earlier result.

### Reward design revised after review

The rewards in [`docs/notes/design.md`](notes/design.md) changed after discussion and an independent review:

- **No per-frame survival reward in the midboss and boss sections.** The damage needed is fixed, so survival pay would reward finishing each phase as slowly as possible. Replaced by a phase bonus that grows with time left, and a small bonus for surviving a spell card to its timeout, never more than beating it.
- **Recklessness** (trading lives for damage) is handled by the death penalty, starting at 10-20 seconds' worth of damage, and a discount of 0.995 per decision, so lost future rewards are visible about 7 seconds ahead.
- **A small reward for power increases,** because section training removes power's indirect value. Randomizing starting power in snapshots was suggested in the review as an alternative; kept as a fallback only, since it's a memory edit. Varying power wouldn't confuse training, since power is an input, but nothing calls for it.
- **Mistake found by the review:** the draft treated section ends as the end of the game. Now they're cut-offs, and learning uses the value estimate there instead of zero. That also made the section-clear bonus pointless for sections 1-3 (about 40 seconds away, far past what the AI looks ahead), so it was dropped; only beating the boss keeps a bonus.
- **Per-section scaling** of the learning signal, so the boss sections don't drown out the enemy sections.
- **Extra damage-signal checks before training:** counted before the 1/7 reduction, counted or not while the boss is invulnerable, and behavior at phase thresholds, cross-checked against the boss's HP drop.

### Installed PyTorch, and checked the hook's network matches it

- **Python environment:** `.venv` inside the project, gitignored. PyTorch 2.14.1 with CUDA 13.0 (this GPU generation needs CUDA 12.8 or newer). It sees the RTX 5070 Ti with 16 GB, and a test calculation on it worked. Nothing was installed system-wide.
- **Activation: tanh, with ReLU as a setting on both sides** (decided). A large study of PPO choices (*What Matters in On-Policy Reinforcement Learning?*, 2021) found tanh somewhat better than ReLU for small networks reading lists of numbers, though on physics control tasks, not games, and by a modest margin. Tanh vs ReLU can join the later comparison round.
- **The network moved to `native/net.c`,** shared by the hook and a test program (`native/build/net_test.exe`) built with the same flags (`/arch:AVX2 /fp:fast`), so the test checks the code that runs in the game. `tools/train/net.py` has the same networks in PyTorch, and writes weights in the block layout defined in `native/net.h`, which is also the layout the shared memory will use.
- **Verified:** `tools/train/check_net.py` ran 5 cases (both activations, PyTorch's starting weights and larger ones, normal and large inputs, half the inputs zeroed like empty bullet slots), 20,000 input vectors each, against PyTorch on the CPU and on the GPU. In every case the sampled action and the most likely action were the same for all vectors. The largest output difference was 0.000017 on outputs as large as 39, and the largest log-probability difference 0.000014, which changes PPO's probability ratio by 0.0014%, against its 20% clip. Bit-for-bit equality isn't expected: the additions happen in a different order on each side.
- **Not tested yet:** inputs recorded from the real game. The input vector is being redesigned, so that check comes when the new inputs are built.
- **The C library's `tanhf` halved the speed:** 61,370 frames/s with 12 copies, `nosound` and the 128-unit network, against 119,220 with the old stand-in. The hook now uses tanh as a rational function (the coefficients the Eigen library uses), measured at most 0.0000004 from true tanh across all inputs, in a separate loop the compiler can do 8 at a time. **Speed back to 119,658 frames/s,** and the C/PyTorch check gave the same results as with `tanhf`.
- **A job runner race,** seen once: one control job's runner started twice, and the second marked the job failed with "file already exists", while the first finished normally and wrote its results. To look into before a watchdog relies on job status.

### Agreed the environment and training design

Written up in [`docs/notes/design.md`](notes/design.md): what the AI sees, rewards, episodes and starts, how data and weights move, evaluation. Decisions made in discussion:

- **The AI decides every 2 frames.** A death is easier to trace back to the moves that caused it, and the network costs half as much per frame.
- **Bullets are seen three ways:** look-ahead values computed from every bullet, the 64 most threatening bullets (ranked by how soon each comes closest), and a count of every bullet by direction and distance. Seeing every bullet as its own input was rejected: about 12,000 inputs, mostly zeros, and harder to learn from. Note: the network runs on the CPU in every copy, so input size costs frames per second, not just GPU time.
- **Section snapshots come from an invincible scripted setup pass,** with invincibility off for every step the AI trains on. Fallback, if snapshots from the AI's own play don't work out later: set power to a realistic range per section.
- **Synchronous updates first:** copies pause while the GPU learns. Switch if the idle time turns out large.
- **Baseline only in v1.0.0.** A round comparing input choices (look-ahead, danger grid, decision rate, bullet count, and others) was considered, and moved to a later version: how long a run needs before learning shows isn't known (an hour or more is plausible), so about 30 runs could take days. v1.0.0's runs record learning curves to size it, and the choices are built as settings so it needs no new code.
- **Damage reward from the enemy manager's per-frame counters** (`+0x24` and `+0x28`), which the game zeroes at the start of each enemy update and adds every hit to (**read** from `FUN_00422970` and `FUN_004238b0`, not yet checked live). They count damage before the spell-card 1/7 reduction.

### Correction: the Stage 1 "midboss" in the plan is the stage boss, and the boss fight is now mapped

**Correction.** The dialogue found earlier (from about game frame 5,700 to 6,350 onward) is the one before Stage 1's **boss**, not before the midboss. The real midboss appears at **game frame 2,490 and leaves at 3,865**, with no dialogue, inside what the plan calls section 1 (frames 0 to about 5,000). So:

- "Section 2, the midboss fight, right after its dialogue" in `PLAN.md` is actually the Stage 1 boss fight.
- The snapshot test described in the previous entry as "at the Stage 1 midboss, frame 10,500" ran during the **boss's first non-spell phase**. The results stand; only the label was wrong. The commit message for that work repeats the wrong label.
- Section 1 already contains the real midboss.

**How this was found:** a probe read the enemy manager's boss slot from outside the game, every few milliseconds, during a 16,000-frame trace (the same seeded input as the snapshot tests; trace frame N is game frame N+1). The probe kept running after the trace ended, until the stage was cleared.

**What the probe saw in Stage 1 (random input, invincible player):**

| Game frames | What | Max HP | Phase ends at HP | Time limit | How it ended |
|---|---|---|---|---|---|
| 2,490 to 3,865 | Midboss | 8,300 | 1,300 | 1,440 frames | Time ran out, then it left (HP still about 6,800) |
| 6,195 to 9,927 | Boss arrives, dialogue | 40 | none | none | Dialogue ended. No damage counted |
| 9,927 to 12,043 | Boss non-spell 1 | 11,300 | 1,500 | 2,100 | Time ran out |
| 12,043 to 14,429 | Boss spell card 1 | (the last 1,500) | 0 | 2,400 | Time ran out |
| 14,429 to 16,527 | Boss non-spell 2 | 11,400 | 1,900 | 2,100 | Time ran out |
| 16,528 to 18,928 | Boss spell card 2 | (the last 1,900) | 0 | 2,400 | Time ran out, then Stage 2 started |

**How boss phases work** (read from `FUN_004238b0`, `FUN_00421480` and `FUN_0042bf70`, and checked live):

- **One enemy for the whole fight,** at the same address throughout; the enemy manager's `+0x5c` points to it, and is 0 when there's no boss. **Live.**
- **Each life bar holds a non-spell and a spell card.** A table of up to 8 phase ends at enemy `+0x525c` (16 bytes each: HP threshold, time limit, script to run, script to run) says where the current phase ends. When HP falls to the threshold, the game sets HP to exactly the threshold and starts the next phase. **Live.**
- **Phases also end on time,** when the phase timer (enemy `+0x14b0`) reaches the limit. The game sets HP to the threshold, as if it had been reached, and sets flag `0x1000000` at enemy `+0x5244`, so **a timeout can be told apart from a real clear.** **Read**, and the flag was set after each timeout in the probe. Every phase in this run ended on time, so **a real clear hasn't been seen yet.**
- **Spell cards take 1/7 of the damage.** In spell-card mode (enemy `+0x517c` bit 1) damage goes into a pool, and HP is set from the pool divided by 7. **Live:** 3,738 damage removed 534 HP during spell card 1 (ratio 7.0), while the non-spells and the midboss lost exactly 1 HP per point of damage (ratios 0.99 to 1.0). A reward based on HP lost would value a spell card's damage at 1/7; a reward based on damage dealt wouldn't.
- **No damage while the boss is invulnerable:** for the first 60 to 120 frames of a phase, enemy `+0x51e0` counts down, and damage is added to the running total (`+0x5178`) but not taken off HP. **Live.**
- **Damage is divided by 5 while the player is dying or respawning** (player state 0 or 2). **Read**, not seen live (the player was invincible).
- Damage is also divided by 30 when two spell-card flags are both set (`0x4db534 +0x7c` bits 1 and `0x20`). **Read**; what turns on bit `0x20` isn't mapped.

### Decision: Stage 1 in four sections, all in v1.0.0

After the correction above, Stage 1 is split the way the stage itself is laid out: opening enemies, midboss, second stretch of enemies, boss. All four are in v1.0.0. Sections 1, 2 and 4 end on the boss pointer (enemy manager `+0x5c`) turning on or off, which comes straight from memory. Section 3 ends at a fixed frame before the dialogue, since there's no known dialogue flag. Every section after the first starts from its own snapshots. Reasons: the parts need different skills and rewards, practice goes to the hard parts instead of replaying easy ones, and most stages are likely laid out the same way (not checked beyond Stage 1). Table in `PLAN.md`.

### 12-copy speed with the new allocator

Rerun of the 12-copy speed test (15 seconds, invincible player, no drawing, sound effects skipped), now with the region allocator, through a new PowerShell version of the test (`tools/pc/speedtest.ps1`, summarized by `tools/pc/speed_report.py`). One run each, so noise is unknown.

| | Total real frames/s (median) | Per copy | Before (2026-12-06) |
|---|---|---|---|
| No AI, sound on | 136,080 | 11,034 | 123,563 |
| No AI, `nosound` | 138,401 | 11,538 | |
| 128-unit AI, sound on | 109,031 | 8,742 | 103,707 |
| 128-unit AI, `nosound` | 119,220 | 8,982 | |

- **The region allocator didn't slow anything down;** both comparable figures came out 5-10% higher than before, possibly noise.
- **`nosound` helps much less with 12 copies** than with one (2% with no AI, 9% with AI, against 20% for one copy). With 12 copies the CPU is shared, so a saving in one place matters less. Training will use it anyway, since snapshots need it.
- **All 48 launches started normally;** none froze, against 1 of 20 in the earlier 20-copy test. That doesn't rule out the freeze, since the cause is still unknown.
- **The first attempt failed in every copy:** the menu script picked Extra instead of Lunatic. The new script starts the menu script about 30 frames after launch, before the title menu accepts keys, so the first Z was missed and the Down presses moved the title cursor to Extra Start. Every earlier run that worked had started at frame 165 or later. `start_game` now waits until frame 300. Earlier runs weren't affected.

### Built the heap region and snapshot/restore, verified exact at the midboss

**What was built:**

- `native/region.c`: a 256 MB region, reserved with write-watch at launch, before the game allocates anything. The game's `HeapAlloc`, `HeapFree`, `HeapReAlloc` and `HeapSize` imports now allocate from it (the C runtime uses `HeapSize` for `_msize`). Blocks have 16-byte headers and are kept in address order; free blocks merge with free neighbours and sit in size lists (exact sizes below 2 KB, powers of two above). The allocator's state lives at the start of the region, so a restore rolls it back too. If the region fills up, the hook logs the details and stops the game, as agreed.
- Snapshots, 16 slots: a save copies the region up to its highest-ever use, plus `.data`. A restore copies `.data` back, and either the pages written since (from `GetWriteWatch`) or, when switching snapshots, the whole region. Pages above the snapshot's length are zeroed, since they were never written at save time.
- **Left out of restores:** the game's 13 locks at `0x4f56d0` (`0x18` bytes each) and the 13 bytes after them that count how deeply each is held. The game's loader and sound threads take these locks, and restoring a held lock's bytes could leave it marked as held by the wrong thread.
- A trace option to test it: save at trace frame A, and after N frames restore and replay, R times, alternating restores of changed pages and full restores. `tools/pc/check_snapshot.py` checks every replay against the first pass in every field (both random number states included), and the run as played against a trace made without snapshots.
- A crash logger (vectored exception handler) that logs the exception, address, module, thread, registers and game addresses on the stack.

**First test, Stage 1 frame 2,000, 4 replays:** the game, the player, bullets, enemies, lasers, score and both random number states all matched. The only difference was the trace's own item fields for 40 frames: the trace scans items every 60th frame and caches the result in a hook variable, which the snapshot didn't cover. The test now saves that cache with the snapshot. After that, all identical.

**Stage 4, frame 110,000: crashed.** The first attempt crashed during the first replay. With the crash logger on, a rerun crashed at trace frame 111,344 on a later replay, after all 4 restores had worked: a call through a null function pointer inside `FUN_0046e5e0`, the game's per-frame sound function, just after a DirectSound call returned `E_INVALIDARG`. That function works through the game's sound command queue (`0x4f9f00`) and calls DirectSound methods directly on sound-effect buffers.

- **Tried first: turning the game's own BGM setting off** (`0x4d9151`, cleared each frame). The music object then never existed, but the crash was the same, at the same trace frame. So it wasn't the music stream.
- **Then: no sound device.** The hook makes `DirectSoundCreate8` (imported by ordinal 11) report no driver, so the game frees its device holder and every sound function returns early. **This hung on Now Loading** (seen with a screenshot): stage loading queues music commands and then waits for the queue to empty (`FUN_00435ab0`), and with no device nothing empties it. **Correction:** this had been described as the game's built-in no-sound path before it was tested; it isn't complete. Fixed by having the hook empty the queue each frame, under the game's own lock for it (`0x4f57d8`), dropping the commands, which is what the real consumer does apart from acting on them.
- **Verified:** a full-game trace with `nosound` is identical to the normal full-game trace across all 220,000 frames, and took 20.1 s against 25-26 s, about 20% faster. The Stage 4 test then passed: all 4 replays identical, and the run as played identical across the full game.
- **Why it crashed, inferred, not proven:** the game reloads a sound-effect buffer mid-stage, releasing the old DirectSound buffer, and a restore rolled `.data` back to the released one. Snapshots now refuse to run without `nosound`, with a log line saying why. `nosound` and `mute` only change that one game process.

**Stage 1 midboss, frame 10,500, 2,000 frames, 100 replays:** all 100 identical to the first pass, and the run as played identical to the base trace. Run again with only changed-page restores, as training would use them: also all identical.

**Measured costs:**

| | Pages | Time |
|---|---|---|
| Save | 25,052 (98 MB) | 17-21 ms |
| Restore the same snapshot again, midboss, 2,000-frame episodes | 1,570 (6.1 MB), every time | 1.5 ms on average (1.3 to 2.4) |
| Full restore (switching snapshots) | 25,052 | 20-25 ms |

**300 engine restarts on the region:** all worked, averaging 32.9 ms. The region's use was 70.1 MB afterwards, the same as at the start of a stage, so freed space is being reused; the highest it ever reached was 102.6 MB. Process memory went from 218.3 to 219.8 MB over the 300 restarts.

**Not tested yet:** take/restore triggered from Python (built, but training will drive snapshots from C), snapshots in draw mode, and the speed of 12 copies on the region with `nosound`. Switching between snapshots always costs a full copy, which matters if each episode picks a random snapshot; that's worth measuring once episode lengths are known.

### Measured the game's heap through a full-game run

Added a heap measurement to the hook before building the whole-heap snapshot region. The hook now replaces the game's `HeapAlloc`, `HeapFree` and `HeapReAlloc` imports with wrappers that pass every call through unchanged and keep live and peak byte counts for each heap. When a trace runs with `--heap`, it also records per-frame counts and totals allocations by (stage, size, game caller). Small assembly stubs count calls to the D3DX texture imports, `CreateFileA/W`, `ReadFile` and `CreateThread`, then jump on to the real function. Details are in [Hook design](notes/hook.md).

**Run:** the existing invincible full-game trace, 220,000 frames, no-draw speed, the same settings as the earlier full-game probe. **Verified to leave gameplay unchanged:** `compare_traces.py` found both heap runs identical to the earlier probe across all 220,000 frames. Speed was 24.9 s and 26.3 s, against 26.1 s before.

**Results, measured:**

- **The game uses exactly one heap.** No calls on any other heap, and no `VirtualAlloc` import, so this one heap is all of the game's dynamic memory.
- **Heap size:** 62 to 82 MB live during play, by stage:

    | Stage | Live during play | Allocations | Per frame, mean | Most in one frame |
    |---|---|---|---|---|
    | 1 | 61.7 to 62.2 MB | 861 | 0.04 | 26 |
    | 2 | 61.8 to 65.2 MB | 7,092 | 0.24 | 117 |
    | 3 | 63.7 to 67.8 MB | 2,160 | 0.06 | 110 |
    | 4 | 67.2 to 82.3 MB | 18,369 | 0.41 | 4,754 |
    | 5 | 67.8 to 71.3 MB | 1,221 | 0.03 | 112 |
    | 6 | 68.2 to 74.5 MB | 1,575 | 0.04 | 132 |

    The peak since launch is 97.2 MB, reached before play starts, during startup or the first load.
- **Allocation is rare during play,** so a custom allocator's speed won't matter. The one burst, in Stage 4, is mostly 0x5cc blocks from `FUN_0047fcb0` (animation objects, inferred) and laser parts (`FUN_0043a0d0` and `FUN_004401d0`, 0x3c, 0xf00 and 0x1a40 bytes).
- **Created and freed in every stage:** enemies (`FUN_00421ef0`, 0x530c), a 0x11c4 + 0x10 pair from `FUN_004844d0` (script contexts, inferred from the size and where it's called), lasers (`FUN_0043a750` and `FUN_0043c500`, 0x1a78), and 0x1b001-byte blocks from `FUN_00466eb0`, purpose unknown. The by-address snapshot plan would have had to handle every one of these.
- **Outside activity happens only at stage starts:** 26 to 38 texture loads, 2 file opens, 11 to 14 reads and 1 new thread (the loading thread) in each stage's first 6 frames. **Within a stage, none of these happen** except one `ReadFile` every few thousand frames on an already-open file, with no matching open. Probably the music streaming from `thbgm.dat` (**assumed**, not checked).

**What this means for the snapshot design:** a snapshot taken and restored within one stage never spans a texture load or a new thread, at least for what the import table can see. **Not visible to this measurement:** textures created through the D3D device itself (COM calls, not imports) and DirectSound buffers. Region size can come from the measured 97 MB peak. The amount actually written per episode, which sets restore speed, hasn't been measured yet.

**Other notes:**

- The first heap run recorded no callers, because the hook is built with `/O2`, which leaves out frame pointers, so Windows' stack walk stopped inside the hook. Frame pointers are now kept on in just the heap code.
- One launch failed to reach Lunatic: the menu script started 2 seconds after launch and the difficulty screen's two "down" taps were missed (it ended on difficulty 1). Starting 8 seconds after launch worked, as in the earlier runs. Menu timing is still fragile, and a watchdog or menu check will need to handle it.

### Found the by-address snapshot plan broken, and replaced it with a whole-heap region

Before writing the snapshot/restore code, checked the one assumption it rested on: that writing a snapshotted object's bytes back to its old address is safe because the hook runs before the game frees anything each frame. That holds within one frame, but an episode lasts thousands.

**Verified in the decompiled code that enemies are freed mid-episode.** The enemy manager's per-frame update, `FUN_00422970`, walks the enemy list (manager `+0xd0`) and deletes any enemy flagged as killed (`+0x5244` bit `0x2000000`) or whose script has finished (`FUN_00424710` returns nonzero). It deletes through entry `+0x14` of the enemy's function table (`EnemyInf::vftable`). Reading that table from the exe gives `0x421850`, which runs the destructor and then `free(this)`. So a snapshotted enemy that dies or leaves the screen is returned to the heap, and a new object can take its address. Writing the old bytes back would corrupt that object and leave the enemy list pointing at freed memory.

**It would also have missed other objects.** Listing every allocation call in the decompiled code (about 130 sites) found that lasers are allocated one at a time too (`0x43a750`: `0x14d0`, `0x14f0`, `0x1a78` or `0x1ee4` bytes by type, deleted in `0x43a570`), now confirmed rather than assumed. There are also what look like script contexts (`0x11e0` at `0x484940`, `0x11c4` at `0x4844d0`), animation objects (`0x5cc`) and 34 sites allocating 0x28-byte list nodes in one function (`0x47a780`). The purpose of these is inferred from their sizes and neighbours, not confirmed.

**Replacement, agreed: route every game allocation into one hook-owned region.** The game's allocator, `FUN_004854af`, is a thin wrapper over the statically linked C runtime's `_malloc` (`0x485540`), and every runtime path (`malloc`, `calloc`, `realloc`, `free`, the runtime's own allocations) ends in kernel32's `HeapAlloc`, `HeapFree`, `HeapReAlloc` and `HeapSize`. `th14.exe` imports all four, so the hook can replace them in the import table, like `CreateMutexA`. A snapshot is then the used part of the region plus the game's writable globals: `.data` at `0x4cf000`, `0x2fd6c` bytes, read from the exe's section table. A restore copies back only pages written since, using Windows write-watch. Restoring the region restores the allocator's own state too, so objects created after the snapshot vanish with nothing to free by hand.

**Not yet known, so measuring first:** how big the game's heap gets (which sets snapshot size and RAM use across 12 copies), and whether anything outside the game's memory changes mid-stage. Textures (`D3DXCreateTextureFromFileInMemoryEx`, `D3DXCreateTexture`), file reads and thread creation are all imported, so they can be counted the same way. DirectSound buffers are created through COM interfaces, not imports, so a measurement through the import table can't see them.

### Measured real max object counts with a full-game trace, instead of guessing

While sizing the snapshot/restore buffers, first guesses (1,024 bullets, 32 enemies, 256 items, lasers assumed irrelevant) turned out to be well under the real numbers — caught before they were built into any code, not after.

**Ran a full-game trace instead of guessing**, using the existing trace tooling with a much larger frame budget: invincible, the trace's own fixed shoot-and-turn input, no-draw speed. A first attempt at 400,000 frames got through all 6 stages but then hung at 235,961 real game frames with no active player/bullet manager — almost certainly an ending/credits screen the scripted input doesn't know how to advance past, not a crash. A second attempt at 220,000 frames (comfortably under where the first one got stuck) completed cleanly in 26.1 seconds and reached Stage 6.

**Measured maximums across the whole run:**

| | First guess | Measured max |
|---|---|---|
| Bullets | 1,024 | 1,317 (hard ceiling: 2,001, the pool size) |
| Enemies | 32 | 153 |
| Items | 256 | 823 (hard ceiling: 4,696, the array size) |
| Lasers | assumed irrelevant | 199 |

**Changed the design as a result:** rather than reserving worst-case-sized storage for every snapshot slot (which would reintroduce the memory blow-up from the original, rejected full-pool-copy idea), each snapshot's storage is sized to whatever was actually active at the moment it was taken — only a single reused scratch buffer needs sizing to the worst case. Lasers are back in scope for the snapshot mechanism itself, since they clearly matter well before v1.0.0's depth, not just in later stages.

**Also noticed, not yet chased down:** the per-frame `game_frame` counter looks like it resets at stage boundaries rather than counting continuously across a whole run — the trace's recorded stage-transition frames didn't stay monotonically increasing across stages. Not confirmed or acted on, just flagged for whoever next relies on this counter across a stage transition.

### Confirmed the snapshot/restore timing works, from the decompiled registration code

Followed up on the one open question from the snapshot plan: does the hook's existing per-frame interception point (where it already patches the input call, every frame) run early enough to beat the game's own logic to freeing a dead enemy?

Traced it through `runs/th14_re/functions.csv` and `decomp_all.c`: the input call site (`0x4448c8`) sits inside `FUN_00444890`. That function gets registered with `FUN_00401120(piVar1, 1)` — priority 1, in the same priority system already documented in `th14-map.md` for the object managers (Player 0x12, Enemy 0x15, Laser 0x16, Bullet 0x17, Item 0x18). Priority 1 runs before all of them. **So the hook's existing interception point already runs before any manager gets to act each frame, including whatever would free a dead enemy.** The snapshot/restore check can go exactly where input is already intercepted — no new, earlier hook point needed. This resolves the last open question from the snapshot/restore plan below.

Also checked, and ruled out as a red herring: `FUN_00446930`, which `th14-map.md` already identifies as the mode-transition dispatcher. It returns immediately if the current and next mode are equal, so during ordinary gameplay (no restart in flight) it does nothing — the actual per-object updates happen through the separate priority-registration system, not through this function.

### Checked what's actually fixed vs. dynamically allocated, and simplified the snapshot plan

Followed up on the snapshot/restore plan by reading the decompiled constructor code directly (`runs/th14_re/decomp_all.c`), rather than only sampling live addresses as before.

**Confirmed fixed, one allocation each — trivial to snapshot:**

- The bullet pool: one `FUN_004854af(0x9bf6d0)` call, holding exactly 2,001 slots of 5,108 bytes, matching the stride measured empirically earlier.
- The spell-card object: one 192-byte allocation (`FUN_004854af(0xc0)`), assigned to `DAT_004db534` once and reused for every card — its `+0x7c` active flag and `+0x80` bonus just toggle in place, the object itself is never recreated.
- The laser manager: one 1,536-byte singleton, same pattern as the other managers.

**Confirmed dynamically allocated, one call per object:** individual enemies, `FUN_004854af(0x530c)` once per spawn, freed when they die or leave. This is the one real complication for snapshotting — not bullets, items, or the spell-card state as first worried.

**Revised the plan, after reconsidering the first proposal.** The original idea was to patch the game's allocator so enemies came from our own fixed pool, matching how bullets already work. On reflection this is more machinery than needed: if the hook's reset always runs *before* the game's own logic would actually free a dead enemy, that memory is never really returned to the heap, so there's nothing to corrupt — snapshotting the live object's (address, bytes) directly and writing them back on reset should be enough, without touching the allocator at all. **Not yet verified:** whether the hook's existing per-frame interception point actually runs early enough in the frame to guarantee this, ahead of whatever call frees a dead enemy that frame. Checking the decompiled main loop's call order is the next concrete step.

**Considered and rejected, for v1.0.0 specifically:** replaying from true frame 0 every episode, with invincibility on during replay and off once AI control begins. Measured cost would only be about 0.6 seconds per episode at this depth (the first trace: 14,400 frames in 1.3s). That's cheap enough it would have worked for sections 1-2 — but it doesn't generalize to deeper sections, since replay cost grows with how far into the game a section starts, which defeats the purpose of section training. Decided to build the real mechanism now rather than a shortcut that would need replacing later.

### v1.0.0 now includes the midboss, and will use in-process memory snapshots

Decided to train the midboss fight as part of v1.0.0, not defer it — "section 2," after the Stage 1 corridor covered in "section 1". Starting section 2 means starting right after its dialogue (see below), which the simple restart-and-warm-up approach used for section 1 can't do on its own.

**Considered memory snapshots as the default episode reset:** copying a frozen snapshot of the entire game state, random numbers included, back over the live one, which is exact and almost instant, with a rarer engine-level restart (stage reload, new random numbers) alongside it. Decided on this two-tier design.

**Checked directly whether this is feasible here.** Read the player/bullet/enemy/laser/item manager pointers (`native/ai.c`'s `ADDR_*` constants) in a live hooked game: identical across 6,000 frames of real play within one process. After a mode-10 restart, every pointer except the enemy manager's had moved to a new heap address. **Conclusion:** a snapshot is only valid for the exact process it was taken from, and only for as long as that process never calls an engine restart afterward. The practical shape this gives: one long-lived game process per training "slot" (already true — 12 parallel copies) that, once set up, never restarts again; resets go through memory overwrite instead.

**Also surfaced, not yet solved:** Touhou bosses have multiple HP bars, one per spell card/phase, that refill between cards. A naive "HP reaches 0 means the fight is over" check would end section 2's episode after the first card, not the whole midboss fight. There's also a risk that some boss phases take much less effective damage than others (later measured: spell cards take exactly 1/7). Both need verifying against TH14's actual memory before the section-2 clear condition and reward can be built correctly — added to `PLAN.md`.

**What's not yet known, and is the next task:** the exact memory region(s) a complete snapshot needs to cover (player struct, bullet/enemy/laser/item pools, RNG, score/stage/supervisor state), so a restore doesn't miss or corrupt part of the game state.

### Found Stage 1's pre-midboss dialogue, and set the first section's boundary

While agreeing the training design for `PLAN.md`'s v1.0.0, training on "the first section of Stage 1" raised a question: does the section's end depend on input, since Touhou games usually have a dialogue before a midboss, and how fast a dialogue gets dismissed depends on how it's pressed through?

**Checked with a trace, then confirmed visually.** A 14,400-frame trace (`tools/pc/th14_control.py trace`) of early Stage 1 showed a stretch of about 4,289 frames (game_frame 5,717 to 10,005) where score stayed completely flat, bullets stayed at 0, and `enemy_count` stayed at a constant 3 — a strong signal of a non-gameplay state, since normal play never looks like that. A second run, with completely different input (a fixed direction held instead of the trace's cycling shoot-and-turn pattern), landed inside the same kind of frozen window by game_frame 6,354. Screenshotting that frame **confirmed it directly:** a dialogue scene, with character portraits and a text box ("あなたは！").

**What this means for training:** the dialogue's length is input-dependent (as expected — how it gets dismissed affects how long it takes), but its *trigger point* looks close to input-independent, since two different input patterns both entered it around the same game-frame count. So **the first section ends at a fixed game-frame count set safely before the dialogue starts**, not at or after it — sidesteps the input-dependent timing question entirely, rather than solving it. Candidate cutoff: around game_frame 5,000, to be set precisely when episode-end logic is actually built. This also means boss identification and spell-card timing aren't needed for v1.0.0 — the first section never reaches the midboss at all.

**Not confirmed:** whether the dialogue's trigger is purely time-scripted or conditional on something else (e.g. clearing a wave of enemies), and there's no known memory flag for "a conversation is active" — nobody had looked at this part of the game before. Noted as still-unmapped in `docs/notes/th14-map.md`.

### Dropped the Mac/PC split

The project moved from a Mac (code, git, Claude) plus PC (game, hook, training) split, connected over SSH, to coding directly on the PC. The split existed because SSH lands in session 0, which has no desktop, so the game had to be launched through a scheduled-task helper instead.

**Verified:** a plain PowerShell session on this PC, with no SSH involved, is already in session 1, the logged-in desktop session (`[System.Diagnostics.Process]::GetCurrentProcess().SessionId` returned `1`). Launching `th14.exe` directly from it opened a real window (confirmed by its `MainWindowHandle` and title) with no helper needed.

**What changed:**

- Removed `tools/pc/desktop`, the Mac-side bash script that SSHed over to run `desktop.ps1`.
- Kept `tools/pc/desktop.ps1`. It still starts jobs through a scheduled task, which is no longer about dodging SSH, but about a job surviving past the command that started it, or past this Claude Code session restarting. **Verified** by starting, checking the status and logs of, and listing a plain `cmd.exe` test job, called directly with `& tools\pc\desktop.ps1 ...` from this session.
- **Found while testing:** calling `desktop.ps1` through a second `powershell.exe -File ...` (as the old Mac wrapper effectively did) re-parses arguments and mangles quotes in `-ArgLine`. Calling it directly with the `&` operator and a single-quoted `-ArgLine`, from an existing PowerShell session, doesn't have this problem. **Verified** with a job whose arguments included nested quotes and spaces.
- Updated `CLAUDE.md`, `docs/notes/setup.md`, `docs/notes/plan.md`, `docs/notes/hook.md` and `docs/index.md` to describe a one-machine setup.
- Copied the game files into this repo's `game/` folder (gitignored), from the clean backup at `Desktop\Touhou Ai\TouhouAI14(backup)`. **Verified** by checksum: `th14.exe` and `th14.dat` match the values recorded in [TH14 reverse engineering](notes/th14-re.md).
- Dropped `temp/SESSION_NOTES.md`, which held the now-unneeded Mac-to-PC SSH connection details.

**Checked both open points from testing, same day:**

- **The quoting fix holds for realistic arguments.** Tried the exact three-quoted-path pattern the hook launcher uses (game exe, DLL, log path), called directly with `&` and a single-quoted `-ArgLine`. The job's log showed all three paths intact. **Verified.**
- **A job survives this session restarting, not just one command ending.** Compared process ancestry: this Claude Code session's chain runs `powershell.exe -> claude.exe -> ... -> Code.exe -> GitHubDesktop.exe`, while a started job's runner chain is `powershell.exe -> svchost.exe -> services.exe -> wininit.exe`, the Task Scheduler service tree. The job is never a descendant of the session that started it, so closing Claude Code, VS Code, or this terminal can't touch it. **Verified** by comparing both chains with `Get-CimInstance Win32_Process`, for a running test job.

## 2026-12-06

### Decision: when to add danger grids

Start without a grid at 128 units, try 256 units next, then add danger grids. Their speed needs measuring first.

### AI speed test

Added a small network to the hook, in C with AVX2. It decides on every real game frame: it builds inputs from live game data, runs separate action and value networks, picks a move with its own random numbers, and stores the step for learning. Its weights are random. Sound effects are off, and the player is invincible.

**Correction: earlier speed totals were too high.** The speed test used to count every update, including the empty frames the game spins through during loading. The 150,000 and 210,000 totals in earlier entries are inflated. This test counts only frames where the game really advanced. The 200,000-frame benchmarks counted real frames, so they weren't affected.

**One copy:**

| Network | Real frames/s | Compared with no AI |
|---|---|---|
| None | 14,244 | |
| 64 units | 12,999 | -9% |
| 128 units | 11,898 | -16% |
| 256 units | 9,431 | -34% |
| 512 units | 6,909 | -51% |
| 256 units and 24 by 24 grid | 8,750 | -39% |

**12 copies:**

| Network | Total real frames/s | Per copy | Compared with no AI |
|---|---|---|---|
| None | 123,563 | 10,574 | |
| 64 units | 122,130 | 9,811 | -1% |
| 128 units | 103,707 | 8,516 | -16% |
| 256 units | 79,340 | 6,468 | -36% |

**What this shows:**

- **At this network size, the game is still the bigger cost.** Running decisions in the hook is cheap, and the earlier worry that the AI would be the main limit didn't hold for small networks.
- **At 128 units, 200 million frames would take about 32 minutes,** before the costs below.
- Size starts to cost more than the game somewhere above 256 units.
- The 64-unit gain looks unusually small with 12 copies, so that figure may be noisy.

**Not included yet:**

- Learning on the GPU, and pausing for it.
- Copying data to and from the GPU.
- Rewards, and look-ahead values, which may cost a lot.
- Restarts.

**Other limits:** the network plays randomly, so the screens it faces won't match a skilled player's. Slower runs also covered fewer stages in the same time, and stages vary in cost, so the comparison between sizes is approximate.

### Decision: starting network

Start with a plain network with two hidden layers of 128 units, for practice. Move up to 256 if it doesn't look good. No grid at first.

### More copies

Speed test with sound effects off, for 20 seconds, with the player invincible and no AI. Only seconds with every copy in gameplay count.

| Copies | Total frames/s (median) | Per copy (median) |
|---|---|---|
| 12 | 210,174 | 16,396 |
| 16 | 226,427 | 12,066 |
| 20 (19 usable) | 240,494 | 11,151 |

- **Going past 12 copies isn't worth it for now.** 12 is the current choice. 16 gave about 8% more total, and 20 about 14% more, while also leaving less CPU for the AI.
- The CPU has 12 physical cores. Copies past that share a core.
- With sound off, 12 copies ran at about 210,000 compared with about 152,000 earlier, a bigger gain than sound's 20% on one copy. Part of that may be noise, so it needs repeating before relying on it.
- **One copy of 20 froze during startup,** at frame 195, while many copies were launching. This matters for unattended runs, which need to detect and restart a stuck copy. **Cause unknown.**
- The 24 copy test was stopped early, since it wouldn't have changed the decision.

### Decision: hybrid training

The GPU does the learning, and each game copy makes its own decisions in the hook, on the CPU, in C. Reasons: there's no trip to the GPU per decision, batches would be small with this few copies anyway, and no Python runs per frame. The cost is that decisions use the same CPU cores as the game, so the network has to stay small.

### Optimization round 1

Used a sampling profiler in the hook, then tested each change with a traced benchmark: the same 200,000 frames, seed and inputs, covering all six stages. Items and lasers are now in the trace.

**Profile, on real gameplay, before any changes:** sound effects 17%, item update 12%, animation roughly 20% or more.

**Sound is the only change kept so far:** about 20% faster, measured alone, from 21.9 s to 18.3 s, and gameplay matched.

**Run alone, measuring speed:**

| Change | Time | Gameplay |
|---|---|---|
| Sound off | 18.3 s | Same |
| Sound and graphics setup off | 18.3 s | Same. No gain, so not worth keeping |

**Run in parallel, 10 copies at once with sound off, so times are slower than above:**

| Change | Time | Gameplay |
|---|---|---|
| Baseline, 2 runs | 20.8 s, 21.4 s | Same as each other |
| Score popups off | 21.5 s | Same, no gain |
| Stage background off | 21.5 s | Same, no gain |
| Effects off | 21.5 s | Same, no gain |
| Screen effects off | 21.4 s | Same, no gain |
| HUD off | 5.0 s | **Broken.** Stuck on Stage 1, averaging 5 bullets, so this isn't a real speedup |
| Animation every 8 frames | 91.2 s | **Different from frame 2,460,** and much slower |
| Animation every 4 frames | Not finished in 120 s | Much slower. No trace |
| Animation every 2 frames | Not finished in 120 s | Much slower. No trace |
| Animation off entirely, run earlier | About 2 frames per second | Crawled on Stage 2. No trace |

**What this shows:**

- **Animation updates stay on at full rate.** Running them less often is much slower, probably because finished animations pile up (**assumed**), and it also changes gameplay: the gameplay random numbers and enemies diverged in the every-8 run.
- **The HUD update can't be removed.** Stage progress stopped without it. **Cause unknown.**
- The other visual systems cost so little that they aren't worth removing.

**Other things learned:**

- `0x4db510` (`rng_b`) drives gameplay. `0x4db508` (`rng_a`) differs between otherwise identical runs, because it advances during loading, and everything else stayed identical.
- The game is repeatable across all six stages. Two baseline runs matched on all 200,000 frames, for everything compared. Those runs use an invincible player and one input pattern.
- Traces have to count the game's own frames, because the game spins through empty frames during loads, and how many depends on timing.
- The item update isn't safe to skip using the game's active-item count, because that count doesn't cover all items.

### Restart speed and accuracy

**Restarts, through mode 10:**

| Speed | Restarts | Median | Slowest | Game state after |
|---|---|---|---|---|
| Normal | 20 | 149 ms | 167 ms | Correct every time |
| No frame limit, no drawing | 200 | 36.5 ms | 42 ms | Correct every time |

- "Correct" means stage 1, 2 lives, 3 bombs, power 100, and score 0.
- Memory went from 189 MB to 192 MB over the 200 restarts. A leak is possible but looks small, and needs a longer run to say for sure.
- The game replaces the old run within one frame, so the player pointer is never empty.
- While a restart loads, the game spins through empty frames: about 9,800 at full speed. The hook's frame counter runs during these, and the game's own counter at `[0x4db558] + 0x14` doesn't.

**Accuracy:** recorded 18,000 frames (5 minutes of game time) after a restart, with the same random seed and the same inputs on every run.

| Run | Took | Compared with the first normal-speed run |
|---|---|---|
| Normal speed, second run | 300 s | Identical on every frame |
| No limit, no drawing, first run | 1.6 s | Identical on every frame |
| No limit, no drawing, second run | 1.5 s | Identical on every frame |
| No limit, with drawing | 7.7 s | Identical on every frame |

Compared on each frame: both random number states, player position and state, score, power, lives, stage, and hashes of every bullet's position, velocity and state, and every enemy's position and HP.

**What this means:**

- **The game is deterministic,** given the same seed and inputs. Skipping drawing and the frame limit doesn't change gameplay. This holds for what was compared.
- A trace ran at about 11,000 frames per second, even with the hashing work.

**Limits of this check:**

- It only covers Stage 1, with the player invincible.
- It doesn't compare items or lasers.
- It only compares after setting the seed, 1 frame into a run.
- Runs were on the same PC, with up to 5 copies at once.

**Bugs found while testing this:**

- The restart wait looked for the player disappearing, which never happens. The hook now reports when a restart has finished.
- The first full-speed traces recorded empty loading frames, and took 0.1 s. Traces now wait until the game's own counter reaches 1.

### Varied starts: warm-up

Each attempt starts with a short warm-up: moving the player a little with normal game inputs, for a varying number of frames, before the AI takes over. This replaces the earlier idea of writing a start position into memory. We also won't measure how much stages vary on their own first.

### First speed measurements

Added frame modes to the hook that skip the game's frame limit, with or without drawing, plus audio muting and a test invincibility switch. Measured with `tools/pc/speedtest.sh`, on Lunatic Reimu A.

**The conditions:**

- The player is invincible, sits still and holds shoot. Nothing here measures normal play.
- **No AI is included,** so this is an upper limit on training speed.
- Only seconds with every copy in real gameplay count, which leaves out the time after a run ends. Those moments read as about 1,000,000 frames per second, and they aren't real.

**Results for 20 seconds, covering Stages 1 to 6:**

| Copies | Total frames/s (median) | Per copy (median) | Slowest second, total |
|---|---|---|---|
| 1 | 15,870 | 15,870 | 2,948 |
| 2 | 31,083 | 15,478 | 6,471 |
| 4 | 67,079 | 16,494 | 14,033 |
| 8 | 116,866 | 14,255 | 20,796 |
| 12 | 152,568 | 11,396 | 32,068 |

One copy with drawing on ran at about 2,300 frames per second, so drawing costs roughly 85% of the time.

**What this shows:**

- Copies scale well: 12 copies give about 9.6 times one copy. Each copy slows by about 28%.
- Speed varies a lot from moment to moment, with slow seconds about 5 to 6 times below the median. The cause is **unknown**, and it's a good target for profiling.
- More than 12 copies is untested. The CPU has 12 cores and 24 threads.

**Not checked yet:** whether game behavior at these speeds matches normal speed. The copies did keep playing and reach Stage 6.

**Problems found along the way:**

- The hit timer at player `+0x182c4` didn't stop the player dying, so the first run measured the game over screen. The switch now disables the hit function at `0x44f7a0` instead. Why the timer didn't work is **unknown**.
- With 8 or more copies, the first ones sat at the title screen for so long that a demo started, and menu keys went into it. A safety check caught this, and each copy now goes through the menus straight after launching, then all of them speed up together.

### Training starts added to the plan

Before the first training run, training should be able to start at different points, not just the start of Stage 1. Each section gets trained, and starts should vary slightly in position and time, including on Stage 1. Details in the [Plan](notes/plan.md#training-starts-and-sections).

### Hook steps 2.1 to 2.3

Built the launcher, DLL and Python control script. All of this ran with no one at the PC.

**Step 2.1, launch and inject:**

- The DLL's checks passed, and it replaced `CreateMutexA`, as the log shows.
- Two copies ran at once, using about 190 MB of memory each.
- `stop` closed the game and the launcher together. The plain game still launched without the hook.

**Step 2.2, command channel:**

- Python read 120 frames in 2.00 s, or 60.0 per second, and game speed was unchanged.
- 20 pings returned through the game's thread, in 5 to 18 ms. That's limited by waiting for the next frame, at about 17 ms per frame.

**Step 2.3, inputs:**

- Scripted key presses went from the title screen to a game. Memory showed difficulty 3, character 0, shot 0, stage 1, and the screenshot agreed.
- Each direction moved the player the right way. Speed was 4.45 units per frame normally, and about 2 when focused.
- `0x4d6a90`, the game input, matched what the hook sent.
- **A copy with no window focus kept running at 60 frames per second and followed inputs.** The foreground window was another program. This was the main risk for running many copies.

**Not tested:** handing control back to the keyboard, which needs someone at the PC.

**Also noted:**

- The rank screen went back to Normal on a new launch after a force-close, so menu scripts shouldn't assume it remembers Lunatic. Scripts could also skip the menus altogether later.
- The hook replaces one call (`0x4448c8`), and the game's original input function still runs in normal mode.

### Hook design proposed

Wrote up [steps 2.1 to 2.3](notes/hook.md), for review before coding. PPO is decided as the training algorithm.

### More decisions

- The ideal goal is now also no deaths, to look at properly later.
- Episodes end at the first death.
- No recordings of human play.
- 20,000 frames per second is only a floor. The target is as fast as we can get.

### Demo check: lasers and items

Left the game at the title screen and logged the demo runs, with no one playing: 3,103 samples over 311 seconds, plus 20 screenshots. The demos ran Stage 3, Stage 4 and Stage 1, with a different character in each, on Normal. All of them are demos, so nothing here says anything about Lunatic.

**Items pass.** With the corrected layout, values are sensible, with up to 148 items at once. Drawn over a Stage 1 screenshot, logged positions sat on nearly every visible item, with a small offset because they were moving.

- Type numbers seen: 1, 2, 4, 6, 9, 10. Type 1 and 2 are probably power and point items, based on what was on screen. **Inferred.**
- Items are only read about once per second, so they can look badly out of place when flying toward the player. That caused one confusing screenshot, not a bad reading.

**Line lasers pass.** Up to 37 at once. Drawn over a Stage 4 screenshot, logged lines ran along both real lasers, with the right position and angle. The length was close, but the timing isn't exact enough to check it precisely. Laser width was always 14.

**Only line lasers appeared:** every laser in the log had the vtable `0x4be434`, which is the line laser. Infinite, beam and curve lasers are **still unchecked**.

**Phase 1 is done** for what training needs first. Remaining gaps are listed in the [map](notes/th14-map.md), and can be filled when they're needed.

### Goal changed: no bombs

The goal is now a Lunatic one-credit clear with no bombs, as Reimu A. Losing lives is still allowed. The AI gets no bomb action, so it can't use one by accident, and logs will confirm bomb-free runs.

### Second live check

The user played Lunatic Reimu A and cleared Stage 1, using two continues. It took 2,463 samples over 247 seconds, plus 14 screenshots. Screenshots ran every 18 seconds or so.

**The log matched the run:** difficulty 3, continues 1 and 2, and stage 2 at 233 s. It also caught a death bomb: state 4 at 36.1 s went back to state 1 with a bomb used, and no life lost.

**Visual check:** drew logged positions over the screenshots.

- Reimu in the screenshot computes to (-53, 283.5). The log says (-53.5, 283.5).
- Score, lives, bombs and power on screen matched the log. Displayed score is the logged score times 10, plus a last digit equal to the continues used.
- Both bosses lined up with the logged position.
- Bullets matched once timing was right, as described below.

**A false alarm:** a set of large bullets seemed missing from the log. They weren't. The screenshot was being matched to the log by score, but the on-screen score rolls up toward the real one, and it lagged by about half a second. At the right moment, logged bullets fell within 2 to 13 units of all 7 large bullets measured. For future checks, use the player's position to line up a screenshot.

**Mistakes found:**

- The item array was read backwards: `_eh_vector_constructor_iterator_` takes the slot size first, then the count. It's 4,696 slots of `0xc18` bytes, not 3,096 of `0x1258`. Fixed in the logger and the map, but **items haven't been checked live with the right layout yet**.
- `+0x5150` to `+0x515c` on an enemy isn't the normal hitbox.

**Other results:**

- Player hit radius is 2.0, and the player's box is 2 by 2.
- Bullets reached 818 at once.
- No lasers appeared in Stage 1 in this run, so **lasers are still unchecked**. The first session's 19 lasers were during demo runs.
- Screenshot capture used `PrintWindow` throughout, and all 14 worked. Whether they disturbed play hasn't been confirmed.
- With the larger logger, reads took about 2 ms typically, and 32 ms at worst.

### Rest of the map, from reading the code

Added to the [map](notes/th14-map.md). All of this comes from the decompiled code, and still needs checking on the live game.

- **Restarting:** writing mode 10 to `0x4d964c` restarts the game. It's the same thing the pause menu's retry does. It goes through a loading step, so its speed needs measuring in phase 2.
- **Hit detection:** box, circle and rotated tests against the player, plus the invincibility timer.
- **Input:** the player code reads `0x4d6a90`, which is copied from the keyboard input once per frame, or filled from a replay.
- **Enemies, lasers, items and spell cards:** the main fields.

Extended `tools/pc/read_state.py` to log all of this. It hasn't been run yet.

Demo runs at the title screen shouldn't affect training, because training shouldn't go through the menus.

### Live check of the map

Ran `tools/pc/read_state.py`, a read-only logger, at 10 samples per second while the user played. It took 1,635 samples over 164 seconds, and each one took about 0.2 ms to read. The user described the run as: killed enemies, collected items, used bombs, died until game over, started another run, then quit to the title.

**The log matched that description.** In the Lunatic Reimu A run:

| What the log showed | Time |
|---|---|
| Difficulty 3, character 0, shot 0, stage 1, 2 lives, 3 bombs, power 100 | 61 s |
| Bombs 3 to 2, then 2 to 1. Input bit `0x02` was set each time | 70 s, 77 s |
| Score and power rising | Throughout |
| Three deaths. Each one: state 1, 4, 2, 0, 1, lives down by 1, power back to 100, bombs refilled to 3 | 88 s, 94 s, 100 s |
| Lives reached -1, then the player was gone | 100 to 113 s |
| A second run started, then quit to the title | 151 to 160 s |

- Movement bits matched the player's movement: `0x10` up, `0x20` down, `0x40` left, `0x80` right.
- The integer and float player positions agreed in all 920 samples.
- Bullets reached 549, and the two ways of counting them stayed close.

**Corrections to the map:**

- `0x4d6a9c` isn't general game input. It's only nonzero when a key was just pressed.
- Player state 4 is the moment right after being hit, before the dying state.

**Also learned:** the title screen plays demo runs that fill in these same values, which explains the stages 3 and 4 in the log.

**Limits of this check:**

- Bullet positions haven't been compared against a screenshot, only checked for plausible ranges.
- Nothing is confirmed for difficulties other than Lunatic.
- 10 samples per second can miss single-frame events.

### First map of the game

Read the decompiled code and wrote up the [memory and code map](notes/th14-map.md). None of it has been tested on the running game yet.

**Method:**

- Started from Windows API calls, like `GetKeyboardState`, to find the input code.
- Found each manager through its update priority, using a public table of update priorities: Player `0x12`, Enemy `0x15`, Laser `0x16`, Bullet `0x17`, Item `0x18`. These matched the code.
- Found game values by how the code uses them, such as the score's 999,999,999 cap, and a death subtracting a life.
- The text left in the program, like `src\game\bullet.cpp:573 BulletInf`, isn't referenced by any code, so it didn't lead to the managers. It's still useful for naming things.

**Problem found and fixed:** the first dump was missing 43 of the 56 update callbacks found at that point, including the bullet, enemy, item and player updates. Ghidra had left them as labels. The script now creates a function at every referenced code address, which added 223 functions, for 2,993 in total, all decompiled.

**Found:**

- Input, frame loop, game values, manager pointers, player position and state, bullet position and velocity, and the random number formula.
- The single instance check is a mutex named `"Touhou 12 App"`.
- Gameplay math does use some x87, in `fsincos` helpers. This doesn't matter when training on the real game.

**Not found yet:** restarting a run, hitboxes, and enemy, laser and item fields.

### Ghidra dump

- Ran Ghidra 12.1.3 headless on the PC with `tools/ghidra/th14_dump.java`, in about 2 minutes.
- **Verified:** 2,766 functions, all decompiled with no failures. It also found 2,385 referenced data addresses and 1,336 strings.
- Ghidra found no PDB, so function names are generic until we identify them.
- The output contains decompiled game code, so it stays in the gitignored `game/th14_re/` on the Mac and `runs/th14_re/` on the PC.

### Project plan

- **Goal:** Lunatic clear on one credit, as Reimu A.
- **Decision:** no simulator, and train on the real game. Full plan in [Plan](notes/plan.md).
- Checked floating point in `th14.exe`: about 95% SSE, but some x87 remains. Details in [TH14 reverse engineering](notes/th14-re.md).

### First game launch

**Verified:**

- `th14.exe` runs through the helper in session 1.
- `PrintWindow` captured the window correctly (185x195). This was a normal dialog, so it says nothing yet about capturing the game's D3D window.
- The game stops at a startup dialog and waits for a click. It uses about 13 MB of memory at that point.
- `stop` closed it and left no `th14.exe` process. The exit code was 1, from the forced close.
- `th14.cfg` got a new modified time, but its contents are unchanged.

The dialog's labels show as `?????` on this PC, most likely because the system isn't using a Japanese locale. Details in [TH14 reverse engineering](notes/th14-re.md).

The dialog then had to be removed so the game can run unattended:

1. **Tried:** unchecked "Always ask", clicked Start, then force-closed the game with `stop`. **Result:** the setting wasn't saved, and the dialog came back with the box still checked.
2. **Tried:** unchecked it again and used `Quit` in the game menu. **Result:** the setting was saved. The next launch went straight to the game.

**Verified:**

- The setting is byte `0x39` of `th14.cfg`, and it was the only byte to change (1 = ask, 0 = don't ask).
- The game saves settings on a normal exit, not when force-closed. Force-closing kept the existing setting.
- Screenshots work on the game's D3D window in windowed mode, using `PrintWindow`, at 1286x989. That size includes the window border, around the 1280x960 game area.
- The game uses about 190 MB of memory at the title screen.

**To keep in mind:** `stop` force-closes the game, so settings changed during that session are lost. High scores and replays may be too, but that wasn't tested.

### Desktop helper built

Added `tools/pc/desktop` (Mac) and `tools/pc/desktop.ps1` (PC). Usage is in [Setup](notes/setup.md).

**Verified with hidden `ping` and PowerShell jobs, not the game:**

| Test | Result |
|---|---|
| Runs in the desktop session | Session 1 |
| Keeps running after the SSH command ends | Yes |
| Second job started while the first runs | Both kept running |
| Program that doesn't exist | State `failed`, with the error message |
| Exit code and output, with quotes in the arguments | Exit code 7 and correct output |
| Job and runner killed without warning | State `lost` |
| `stop` | State `stopped`, in 5 of 5 tries after the fix, with no processes left |

**Bugs found in testing and fixed:**

- `stop` could mark a job `lost`. It read the old state, and by the time it checked, both processes had exited, so it overwrote the correct final state. It now reads the state again first.
- Errors came back over SSH as XML from PowerShell. The Mac wrapper now prints them as plain text.
- The exit code of the last tool run, like `taskkill`, could be reported as the helper's own. The script now exits explicitly.

**Not tested yet:** the game itself, screenshots of it, a real network drop, and a locked screen.

### Notes site started

- Set up this site with MkDocs Material, published through GitHub Pages.
- Decided on rough notes for now, because the project will change a lot. Structure and formatting come later.
- The menu is built from the files, so a new note appears without any configuration.

### Desktop session test

- **Question:** can a command started over SSH reach the PC's real desktop? The game needs one, even when not rendering.
- **Method:** a temporary scheduled task with an interactive logon, started over SSH. It was removed after the test.
- **Verified:**
    - Plain SSH runs in session 0, with `UserInteractive` false.
    - The scheduled task ran in session 1, with `UserInteractive` true. It could see the 2560x1440 screen and was not elevated.
- **Not tested yet:** launching the game this way, debugging through it, and behavior when the PC is locked.
- The real helper is not built yet.

### Game files

- Copied the game to the Mac for static analysis, and made a clean backup on the PC.
- Copies verified by file count and SHA-256. Details in [TH14 reverse engineering](notes/th14-re.md).

### Mac and PC setup

- Connected the Mac to the PC over SSH on the local network, with key-only login.
- Tested commit, push and pull across both machines.
- Decisions and rejected options are in [Setup](notes/setup.md).
