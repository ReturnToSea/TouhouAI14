# Plan

!!! note "A record of early decisions"
    Written between December 6 and 21, 2026, mostly before training started, and kept to show what was decided and why. Everything here was since built, changed or dropped. The network now has 950 inputs and trains on 27 sections of all six stages. For today's state see [Where it is now](../now.md), [How it works](../how-it-works.md), [What's next](../next.md) and the [log](../log/index.md).

Rough, and expected to change. The bars and numbers below are proposals, to be revised once we have measurements.

## Goal

- Clear the game on **Lunatic**, on one credit, **using no bombs**.
- Character: **Reimu A**, fixed for now.
- **Main goal:** a no-bomb one-credit clear, where losing lives is allowed.
- **Ideal goal:** also with no deaths. We'll look at this properly later.

## Main decisions

- **Train on the real game from the start, with no simulator.** A simulator score can keep rising while real performance stays flat, and even small errors in a copy of the engine can be exploited by the policy.
- Read state from game memory, not from pixels.
- Evaluate on the real game, and rank checkpoints by those results.
- Measure before optimizing. Start simple, and only add complexity when a measurement calls for it.
- A simulator would only be used if real-game speed turned out to be the blocker, and then only for cheap early training.
- Everything runs on one PC. Claude must be able to read everything that happens, as files.
- Before writing code for a new step, discuss the plan and agree on it.

## Overview

| Phase | What we build | Done when | Status |
|---|---|---|---|
| 0. Connection | SSH, desktop helper, notes site | The Mac can launch, screenshot and close the game | Done |
| 1. Map the game | Addresses and data layouts | Main values match the live game | Done |
| 2. Hook | Injected DLL: inputs, speed, restarts, cheats for testing, many copies | Runs unattended at a measured speed, without crashing | In progress: inputs, speed and restarts measured. Long unattended runs still to do |
| 3. Environment | Python interface, observations, rewards, logs | A random policy plays thousands of episodes with no crashes or bad data | |
| 4. First learning test | PPO and an evaluation game | A policy clearly beats simple baselines, across several seeds | |
| 5. Climb the game | Stage by stage training | Each stage clears reliably, then a full one-credit clear | |

Phases 2 and 4 are the main checkpoints. If speed is too low in phase 2, fix that before building more. If nothing learns in phase 4, find out why before going further.

## Phase 1: map the game

Done. Player, bullets, enemies, line lasers, items and game values all matched the live game.

**Can wait until needed:** other laser types, curved laser points, item type meanings, boss phases, and the enemy hitbox for player shots. The hook's test cheats should make these much easier to check.

## Phase 2: the hook

A 32-bit DLL injected into `th14.exe`. Each step has its own test, and we stop to review after any surprise. See [Hook design](hook.md). The order of the remaining steps can change, since speed is the biggest unknown.

| Step | What it adds | Test |
|---|---|---|
| 2.1 Launch and inject | A launcher that starts the game suspended, bypasses the single instance check, and loads the DLL. The DLL writes a log file | The game runs normally, and the log shows the DLL loaded |
| 2.2 Control channel | A way for Python to send commands and get replies | Python can read a value through the DLL, and the game keeps running |
| 2.3 Inputs | Replace the input function at `0x401cd0`, so the DLL decides the keys | Scripted inputs start a Lunatic Reimu A game from the title screen, and move the player as expected |
| 2.4 Test cheats | Set lives and bombs, hold the invincibility timer, jump to a chosen stage, restart | Each one is seen working in the log. **Only for testing, never in training or evaluation runs** |
| 2.5 State from inside | Read state in the DLL, once per frame, instead of 10 times per second | Matches the external logger, and misses no frames |
| 2.6 Frame stepping | Python asks for one frame, and the game runs exactly one | Frame count matches requests over a long run |
| 2.7 Speed | Remove the frame limit, stop rendering, and silence audio | **Measure frames per second** with and without drawing |
| 2.8 Restarts | Restart through mode 10, and then look for anything faster | **Measure restart time**. Restart thousands of times without a crash or a memory leak |
| 2.9 Many copies | Run several games at once | **Measure total frames per second** at different copy counts, then run for an hour unattended |
| 2.10 Repeatability | Same random seed and same inputs | Check that two runs match exactly, frame by frame |

**Where these steps stand:**

| Step | Status |
|---|---|
| 2.1 to 2.3 | Done |
| 2.4 Test cheats | Partly done: invincibility works. Setting lives and bombs, and jumping to a stage, aren't built |
| 2.5 State from inside | Partly done: traces and the test network read state in the hook every frame |
| 2.6 Frame stepping | Not started, and may not be needed, because decisions now run inside the hook |
| 2.7 Speed | Done: no frame limit and no drawing, with sound effects skipped |
| 2.8 Restarts | Speed measured, at about 36 ms. A longer test for a memory leak is still to do |
| 2.9 Many copies | Speed measured, and 12 copies chosen. The one-hour unattended run is still to do |
| 2.10 Repeatability | Done for Stages 1 to 6, with an invincible player and one input pattern |

**What's next:** design the environment and first training run, including the inputs, rewards, warm-up starts, moving weights between the GPU and the hook, and a watchdog for frozen copies.

**How we'll know the speed is good enough:** a rough guess is that training needs hundreds of millions of frames per stage.

| Total frames per second | 200 million frames takes |
|---|---|
| 5,000 | About 11 hours |
| 20,000 | About 3 hours |
| 60,000 | About 1 hour |

**Target:** as fast as we can get. 20,000 is only a floor. **Current measurement, counting real game frames with 12 copies and sound effects off: about 124,000 per second with no AI, and about 104,000 with the 128-unit network deciding every frame.** See the [log](../log/index.md). Learning and some inputs aren't included yet, so the true training speed comes from phase 4.

**Copies:** 12 for now. Going past that adds little, and the AI needs CPU too.

| Total frames per second | 200 million frames takes |
|---|---|
| 100,000 | About 33 minutes |
| 200,000 | About 17 minutes |

**Other checks in this phase:**

- Does a locked PC stop the game?
- Does rendering need a visible window at all?
- Does anything depend on real time instead of frames? Audio and loading might.

**Decided:**

- Build the DLL on the PC with Visual Studio 2022, which is already installed. Building on the Mac can come later if it's worth it.
- Keep dependencies out of the hook where possible, and write small patches ourselves.

## Training starts and sections

**To sort out before the first training run.** Training shouldn't always begin at the start of Stage 1.

**Restarts:** a death restarts straight away, with no menus, in about 36 ms at full speed. **Measured.** That's fast enough that saved states aren't needed for speed, only for starting in the middle of a stage.

**Starting points to get working, easiest first:**

| Start | How | Status |
|---|---|---|
| Start of any stage | Set `0x4f58a8`, then restart | Looks easy, not tested |
| Midboss or boss | Jump the stage script forward, or restore a saved state | Needs more reverse engineering |
| Any moment | Save and restore the full game state in memory | Hardest, and the most useful |

**Sections:** split the game into stage portions, midbosses and bosses, and train on each.

- **One model across all sections,** at least at first, since it has to play one continuous run in the end. Separate models are a fallback for the hardest spell cards.
- **Keep mixing in old sections,** weighted toward the weakest, so the model doesn't forget them.
- **Start from realistic conditions,** ideally using saved states from the AI's own play, because a boss at low power is a different fight.
- **Check full runs regularly,** because clearing each section alone doesn't guarantee a clear. 99% on each of 30 sections gives only about 74% for a full run.

**Variety in starts, including Stage 1:**

- **A short warm-up before each attempt:** the player gets moved a little using normal game inputs, for a varying number of frames, and only then does the AI take over. This varies both the start position and the start time, so the AI can't memorize one opening. Memory doesn't get edited, and warm-up frames aren't used for training.
- **Different random numbers** on saved states, because restoring one would otherwise replay the same thing every time.

The warm-up should be kept short and safe, so it doesn't cause deaths the AI had no control over.

Warm-ups are for training only. **Evaluation and the final run start exactly as the normal game does.** Evaluation may also use warm-ups as a second measure, to check that the AI hasn't only learned one opening.

## Phase 3: the environment

A standard reset and step interface in Python.

**Observations**, a first design to test and revise:

- **Player:** position, focus state, invincibility, and state.
- **Resources:** lives and power. Bomb count has no use for the AI, but gets logged to confirm runs are bomb-free.
- **Bullets:** the nearest N, with position, velocity and radius. N is to be decided from measurements.
- **Lasers:** position, angle, length and width, in a fixed-size list. Curved lasers come when a stage needs them.
- **Enemies and boss:** position, HP, spell card state.
- **Items:** the nearest few.

**Actions:** 8 directions or stay, with focus on or off. Shooting is held all the time. The bomb key is never pressed, so the AI has no bomb action at all.

**Rewards**, a first design:

- Damage dealt, as a main part of the reward and not a small bonus.
- A penalty for dying.
- A smaller reward for surviving.
- Stage progress.

**Episodes:**

- Starts at a chosen section, with varied starts. See [Training starts and sections](#training-starts-and-sections).
- Ends at the first death, or on clearing the segment. **Decided for now.** This also suits the no-death goal, though playing through deaths may be worth revisiting if the AI needs to practice recovering.
- No recordings of human play will be used. **Decided.**

**Tests before moving on:**

- Random policy for thousands of episodes, with no crashes.
- Check observations against screenshots.
- Check that nothing is NaN or out of range.
- Don't assume normalizing observations helps. Test it.

## Hybrid setup: what it needs

- **Observations, actions and rewards all in C,** in the hook, so that no Python runs per frame.
- **The network in C,** matching PyTorch exactly. A test has to confirm that both give the same output for the same input.
- **Shared memory** for weights going to the games, and for training data coming back.
- **Its own random numbers** for picking actions. It must not use the game's, or it would change gameplay.
- **A small network,** because every extra calculation slows every copy. See the starting network under phase 4.

## Phase 4: first learning test

- **Algorithm:** PPO in PyTorch. **Decided.**
- **Where it runs: hybrid. Decided.** The GPU does the learning. Each game copy makes its own decisions in the hook, on the CPU, in C, and collects its own training data. New network weights get copied to the games after each update.
- **Network order. Decided:**
    1. Start with 128 units per layer, as a plain network with two hidden layers and no grid.
    2. If it doesn't look good, move up to 256 units.
    3. After the 256 test, add danger grids: cells around the player scored by time-to-impact and local density, as extra inputs to the plain network. Measure their speed first, because tracing bullet paths costs more than the simple grid already measured.
- **Inputs to start with:** player, power, enemies, lasers, items, boss state, the nearest bullets (about 64), and look-ahead values for how long each direction stays safe.
- **Segment:** the first section of Stage 1 on Lunatic.
- **Baselines to beat:** random, standing still, and a simple hand-written dodger.
- **Measures that should move before clears happen:** survival time, damage dealt, and how far it gets.
- **Evaluation:** a separate game, with no exploration, on checkpoints saved regularly.
- **Done when:** clearly better than the baselines, across several seeds, without cheats.
- **If it doesn't learn:** check the observations, rewards and speed first, before changing the design.

## Phase 5: climb the game

**Decided (2026-12-16): all stages at once, after one check per stage.** This replaces climbing stage by stage from the last policy, which was the earlier plan.

1. Finish Stage 1 (v1.0.0).
2. Map the sections of Stages 2 to 6, as was done for Stage 1: when the midboss and boss appear, where each dialogue starts, and the cut-offs before them. Check that the setup pass reaches each one.
3. **One run from scratch per stage**, about an hour each, with the same settings, each evaluated against the baselines. This shows whether each stage can be learned at all, isolates its problems (a missing input, a mechanic the inputs don't show, a reward that doesn't fit), and gives each stage a reference result.
4. Adjust whatever those runs show.
5. **One combined run over every section of the game**, with more copies on the weakest sections. It starts fresh if the network's size or inputs change, or from the best network so far if they don't. Later stages start with realistic power and lives, set at the section start (the agreed fallback), because a network that can't clear earlier stages yet can't supply its own snapshots for later ones.
6. **Full-run tests** go into evaluation: play from the start of Stage 1 with no restores, record where it dies and with how many lives it reaches each stage, and send more training to the sections that end runs.

**Why:** a combined run is simpler (nothing to forget, as every section stays in the mix) and its variety tends to give more general skills. Six stages will probably need the 256-unit network or new inputs anyway, which means a fresh start regardless. The per-stage runs keep the one advantage of climbing: problems show up in isolation.

**Inputs:** the section part of the inputs has 4 slots, one per Stage 1 section (`native/observe.c`). Going from the Stage 1 network to more stages means widening it: copy every existing weight and start the new slots' weights at zero, so the network starts out behaving exactly as before. Left as is for now, rather than laid out for the whole game, so the current run doesn't need restarting.

**Each copy holds at most 8 snapshots** (about 103 MB each in a 32-bit process). With 24 or more sections, copies take turns on sections in blocks, and a switch costs one full restore (about 30 ms).

The earlier climbing plan, kept for reference: each step started from the last good policy.

| Step | Segment | Bar |
|---|---|---|
| 1 | Stage 1, first section | Beats the baselines |
| 2 | All of Stage 1, including the midboss and boss | Clears 90% of runs, and defeats the boss rather than timing out |
| 3 | Stage 2 | Same |
| 4 to 7 | Stages 3 to 6 | Same |
| 8 | Full run, one credit | Clears with no continues, no bombs and no cheats, on Lunatic |
| 9 | Ideal: the same with no deaths | To plan later |

Some questions will come up along the way:

- Curved lasers, when they first matter.
- Managing lives, if deaths turn out to be needed for the main goal.
- Collecting items, because power affects damage.

## If it doesn't learn

**Try these in order:**

1. Check inputs and rewards, and test on an easy target, such as one simple pattern or Easy difficulty.
2. Try 256 units, then add danger grids and other better inputs.
3. Use section training, if it isn't already in place.
4. Try a BTR-style learning method.
5. Try a grid or attention network.
6. Add a search safety layer.

Most failures are likely to be setup problems rather than the wrong model, and those are the cheapest to check.

### Network size and layers

| Option | Value | Notes |
|---|---|---|
| 128, then 256, then 512 units | High, cheap to test | Already planned |
| 3 layers instead of 2 | Medium | Worth one test |
| Very large networks | Low at first | Too slow on the CPU, and rarely fix a setup problem |

### Network types

| Option | Value | Notes |
|---|---|---|
| Better inputs, such as look-ahead values and danger grids | High | First choice, since they build in useful knowledge cheaply. Danger grids come right after the 256 test |
| Grid and small CNN | Medium to high | Sees patterns and any bullet count, but costs more on the CPU |
| Attention over bullets | Medium to high | Handles many objects well, but it's expensive per frame |
| Memory (LSTM) | Medium | Could help with boss patterns over time, but it's slower and harder to train |
| Raw pixels | Low | Needs drawing, which loses most of the speed, and throws away exact positions |

### Learning methods

| Option | Value | Notes |
|---|---|---|
| BTR or Rainbow-style DQN | High | Top backup. Reuses data, so rare deaths get replayed, and it's proven on a desktop PC. Read the paper properly before adopting it |
| SAC or QR-SAC | Medium | Worked for GT Sophy, but BTR fits discrete moves better |
| Dreamer or MuZero | Low | A learned model acts like a simulator, which is what we're avoiding, and it's slow |
| Evolution | Low | Scales poorly |

### Other approaches

| Option | Value | Notes |
|---|---|---|
| Section training with saved states | High | Already planned |
| Search-based dodger | High, as a benchmark | The game is repeatable and every bullet can be read, so it could plan ahead. It won't handle aiming or overall strategy by itself. Worth building early, even if it's never part of the final AI |
| AI and search together | High, if pure AI stalls | A network picks a plan, and a search vetoes moves that lead to a hit. Probably the best chance of a no-death clear |
| Blocking certain-death moves ("shielding") | Last resort only | Considered 2026-12-20 after Stage 1 run 6, whose remaining deaths (22 in its final evaluation) were all moves the exact look-ahead showed would hit within 2 frames, before the next decision, while 1-9 other moves were clear for 30 frames. Rule: rule out any move predicted to hit within 2 frames whenever another move doesn't; if none is clear, block nothing. It only removes moves that are certain to kill, would have prevented all 22, and would be on in training too (a new run). Known as shielding in safe-RL research (Alshiekh et al., 2018); OpenAI Five and AlphaStar masked only impossible actions, not dangerous ones. **Not used, by decision:** it overrides the network instead of the network learning to survive, so it's kept only for the case where learning stops improving and nothing else works |
| One network per stage, handing over at each stage's end | Fallback, if one network for the whole game stalls | Suggested 2026-12-21, during whole-game run 1. Six networks (or one per section group), each trained only on its own stage's sections; the hook switches networks when the stage changes (it already knows the stage), so a whole-game run plays with all six in turn. For: no stage can crowd out or overwrite another's learning, each can be trained, checked and fixed alone, and a stage that's done can be frozen. Against: what's shared (dodging in general) is learned six times over unless each starts from a shared network's weights (the likely way: copy the whole-game network six times, then fine-tune each on its own stage); six sets of checkpoints and evaluations; the hook needs six weight blocks. Middle grounds first: a bigger network (256 units), or one shared body with a separate output per stage. **When to try it:** if run 1 shows interference (a stage's death rate rising while others are trained) or a plateau that more training doesn't move |
| Imitation from a search bot | Medium | Human recordings are ruled out, but a bot could supply examples |
| Easier difficulties first | Medium | Useful if Lunatic is too hard to start on, though patterns differ |
| Training in a simulator | Low | Ruled out |

### What others have done

We found no public project that clears Touhou on Lunatic with AI. The search wasn't exhaustive, and most of these come from summaries rather than full readings.

| Who | Approach | Result | What it means for us |
|---|---|---|---|
| [Student project](https://lemmy.world/post/16099991) | DQN, trained in a simple dodging environment | Poor in a real Touhou game | Training somewhere other than the real game didn't carry over |
| [ACM paper, 2024](https://unpaywall.org/10.1145/3650215.3650381) | DQN with ray-cast inputs | Learns in its own environment, with obstacles for commercial games | Similar to look-ahead inputs |
| [IPSJ paper, 2024](https://ipsj.ixsq.nii.ac.jp/records/240726/export/bibtex) | Pixels only, comparing DQN variants | Categorical DQN helped with avoidance | Predicting a range of outcomes may suit this genre |
| [A* and D* report](https://wonash.github.io/assets/coursework/report.pdf) | Pathfinding, no learning | Simple game only, and failed on some patterns | Search has to model where bullets are going |
| [Beyond The Rainbow](https://arxiv.org/abs/2411.03820v1) | Improved Rainbow DQN on a desktop PC | Beat humans on 52 of 60 Atari games, with 200M frames in under 12 hours | The closest match to our hardware |
| GT Sophy | Off-policy (QR-SAC), on 1,000+ consoles | Beat top racers | Off-policy works for fast reflex control |
| [OpenAI Five](https://arxiv.org/pdf/1912.06680) | Large-scale RL with an LSTM | Beat Dota 2 world champions | Acted only every 4th frame, but at huge scale |
| [AlphaStar](https://deepmind.google/blog/article/alphastar-mastering-real-time-strategy-game-starcraft-ii) | Transformer over units, plus an LSTM | Reached a very high level at StarCraft II | Attention works for many objects |
| [Go-Explore](https://arxiv.org/pdf/1901.10995.pdf) | Save states, return, and explore from there | Far beat earlier scores on Montezuma's Revenge | Supports section training |

## Ideas after run 6

From an independent review on 2026-12-20 (network size and how to test it) and the discussion after
it. Stage 1 can't show differences any more (run 6: 98% of full runs without a death), so these are
tested on the stage that struggles most in the short runs, and decided before full-game training.

| Idea | When | Why, and what's known |
|---|---|---|
| Look-ahead danger flags | Now (PLAN step 1) | The look-ahead's frames / 30 squeezes the deadly range (1-4 frames) near 0. Every death left in run 6's final evaluation was a move shown hitting within 2 frames while 1-9 other moves were clear for 30 frames. Extra inputs only. Likely helps; not proven |
| 256 units for both networks | Tested after the short runs, decided before full-game training | 128 was enough for Stage 1 alone; one network for six stages needs more room. Measured on 2026-12-16: about +22 µs a decision over 128 (both networks), about 7% slower in Stage 1 today, under 2% in Stage 4. Keep the learning rate; watch KL and the clip fraction |
| Value network computed on the GPU | With any size increase | The hook runs both networks every decision (`native/ai.c`), but the value is only used for learning. Training would compute it for the whole batch on the GPU (milliseconds per update, nothing per frame); the states at cut-offs, where the hook now asks for a value, would need their inputs stored. Saves about 10 µs a decision at 128, more at larger sizes, and makes a bigger value network free in the game. The value network is the one where size is known to help most |
| Per-move shared scoring | Only if the flags don't remove most "ignored the warning" deaths | One small head applied to each move with that move's own look-ahead, instead of 18 separate links through the hidden layer. The review's judgment; untested |
| Starts near where it dies | Candidate, tested like the rest | The remaining deaths cluster (most in the boss's opening); more practice there may beat any network change. The parked "snapshots spread through each section" item |
| 512 units, 3 layers, a shared network, attention, memory | Not yet | Attention over bullets is the first upgrade if later stages level off |

**Testing advice from the review:** judge a change by how many updates it takes to reach a level,
not one final score; evaluate with sampled moves as well as greedy; add a second run only when a
result is close (one run against another can't tell 98% from 99%).

## Snapshots and section choice for six stages (agreed 2026-12-20)

**The limit (measured):** a snapshot is the whole game memory, about 103 MB; a game copy is a 32-bit
program and holds 8 at most (the first section setup failed on a 9th). Snapshots only work in the
copy that took them, so they can't be shared or saved to disk. Each copy now holds its own section's
4. Six stages of about 4 sections each is about 24 sections and about 96 snapshots (more if the
Stage 5 and 6 bosses need splitting), against 48 held at once by 12 copies. Reaching any stage is
quick: an invincible play-through of all six stages takes about 20 seconds at full speed.

**Decided: copies switch section when they restart, chosen by need.**
1. Every copy already restarts every 300 updates. On a restart it picks a section, plays through
   invincibly to reach it, and takes that section's snapshots there.
2. **Start even:** every section gets practice in turn until each has enough recent episodes to
   measure (a few hundred).
3. **Then by need:** the next section is picked at random with chances in proportion to its death
   rate in training over the last 250 updates (already tracked per section), plus **a minimum share
   for every section**. Not "all copies on the worst 3": a section left out forgets (the same
   problem as training one stage at a time), and every update would learn from a narrow mix. Known
   approach: choosing tasks by how much they still need (teacher-student curriculum learning,
   Matiisen et al. 2017; prioritized level replay, Jiang et al. 2021).
4. **Full-game copies stay** alongside, from the start of Stage 1, for the joins between stages and
   power and lives carrying over.
5. **Evaluations still test every section**, so nothing slips unnoticed.

**To settle with measurements in step 3:** how each later stage splits into sections; the size of
the minimum share (a starting guess: a quarter of an even share); whether need should also count
learning progress (as prioritized level replay does); how many snapshots per section (3 would let a
copy hold 2 sections with room to spare; the random number is reseeded every episode, so fewer
starts may still give enough variety, not measured); whether a random play-through gives realistic
starts in late stages (starts from the network's own play are the alternative); and how the fixed
evaluation starts work for about 24 sections. Holding 2 sections per copy (8 snapshots, all 96 at
once) was considered and left out: no margin under the 8-snapshot ceiling. Can be tried on Stage 1's
4 sections first, though the effect would be small there.

## Whole-game training: the plan (agreed 2026-12-21)

Decided 2026-12-21 to build every stage's setup and train on the whole game before more Stage 1
refinement (the danger-flag test was put off), to see where training breaks down across all six.

**Stage shape (measured, `audit-v3-full20`: invincible whole-game run, 3 copies):** every stage is
enemies, midboss, enemies, boss, like Stage 1. Midboss phases: 2 in every stage. Boss phases:
Stage 1 4, Stage 2 5, Stage 3 6, Stage 4 6, Stage 5 7, Stage 6 10. The audit player doesn't shoot
bosses, so each phase ran to its time limit: boss fights of about 9, 12, 15, 15, 15 and 33 minutes at
most (real fights are much shorter).

**Plan:**
1. **Sections:** 4 per stage, found as in Stage 1 from the boss pointer (midboss arrives and leaves,
   boss after the dialogue). **Decided: the Stage 5 boss split into 2 sections and the Stage 6 boss
   into 3, by phase**, since one long section would give its later phases far less practice (most
   episodes would end at an early death). About 27 sections, about 108 snapshots. The third
   section of each stage ends when the boss dialogue starts: `[0x4db550] + 0x194` is nonzero while
   a dialogue runs (already mapped and checked live, [map](th14-map.md#dialogue)), replacing Stage 1's
   fixed frame.
2. **Copies switch section, chosen by need** with a minimum share each
   ([above](#snapshots-and-section-choice-for-six-stages-agreed-2026-12-20)). **Details decided
   2026-12-21:** 9 section copies and 3 full-game copies (run 6's split). A section copy switches
   every 150 updates, staggered, **through the existing refresh** (changed 2026-12-21 from a restart
   inside the same copy, which would hold up every other copy while it played through: a new copy
   sets up the new section beside the old one, then replaces it). Even
   rotation for the first 1,000 updates; then each switch picks the next section with half the
   chance spread evenly and half in proportion to each section's training death rate over the last
   250 updates. Half rather than a quarter: with about 27 sections, a quarter of an even share is
   about 3 visits in a 10,000-update run, half about 6 of 150 updates each. A judgment call, easy to
   change between runs; the per-section training death rate shows whether any section is neglected.
3. **Inputs (decided 2026-12-21):** the 5 section inputs become 21: which stage (6, one each),
   which kind of section (4: opening enemies, midboss, second enemies, boss; shared across stages so
   what's learned carries over), which phase of the current boss or midboss fight (10, one each:
   with the stage it names the exact attack, and covers the split Stage 5 and 6 boss sections), and
   frames since the section started (1). 693 inputs with the danger flags. Rejected: one input per
   section (nothing shared, and no attack named), the phase as one scaled number (nearby phases look
   alike), no phase input (the attack has to be recognised from bullets alone). Training from scratch.
   **Run 6 stays usable as it is:** its checkpoints, `build-v3` and `build-v4` untouched (the
   whole-game work goes in a new build folder), its 623 inputs picked from its input count, and
   Stage 1's current sections and starts kept selectable so it can be evaluated as before.
4. **Rewards (decided 2026-12-21):** Stage 1's scheme and sizes for every stage in the first run
   (damage / 100, survival 0.01 a frame in enemy sections, phase bonuses, +20 for a stage boss,
   power, death -34 in enemy sections and -200 in midboss and boss). Later stages probably pay more
   damage per second, which makes a fixed death cheaper there; measuring each section's damage rate
   first would need a scripted run per stage, so the first run measures it. Afterwards: if a section's
   deaths stay high while it pays much more per second than Stage 1, size its death to the same
   seconds of that section's pay (the independent review's rule). -100 for enemy sections stays the
   fallback.
5. **Full-game copies:** episodes that carry on through stage changes until a death or the end.
6. **Evaluation (decided 2026-12-21):** every 1,000 updates (not 500), 20 episodes × 3 seeds per
   section (about 1,600 episodes) and 60 full-game runs; then one big evaluation after training
   stops, run 6's size: 100 × 6 seeds per section and 600 full-game runs. Run 6's size during training
   would be about 16,000 section episodes, some in stages several times slower, so evaluations would
   fall behind and be skipped. 60 episodes per section is rough (a section clearing 80% reads about
   70-90%): enough to see where it struggles; the training death rate per section fills in between.
   Same reports as run 6's: clear rate and deaths per section, full runs (no death, deaths per run,
   where first deaths happen, how far runs get), death logs sorted by `deaths.py`, the last-4 average,
   the 250-update training death rate. Time the first evaluation and adjust.
7. **Checks:** full speed against normal speed in every stage, and traces.

All decided (2026-12-21). Build order: in [PLAN](https://github.com/ReturnToSea/TouhouAI14/blob/main/PLAN.md), step 3.

## Running and monitoring

- **Every run gets a folder** in `runs/`, with its settings, commit, status, logs, metrics and checkpoints.
- **Claude can read all of it** over SSH, including status, logs, metrics and screenshots.
- **Charts:** TensorBoard, reached from the Mac through an SSH tunnel.
- **Evaluation videos:** a short rendered clip of the latest checkpoint, once training works, to see how it's failing.
- **Crash recovery:** a watchdog restarts crashed or frozen games, and training resumes from its last checkpoint. A copy has already frozen once during startup, when launching 20 at once.
- **Results that matter** get copied back to the Mac.
- **Everything goes in the notes:** every run gets a log entry, with what changed, why, and what happened.

## PC setup still needed

| Item | When |
|---|---|
| Python environment with GPU PyTorch | Before phase 4, or phase 3 if we need it |
| Defender exclusion for the game and repo | If Defender flags the injector |
| `cdb` debugger | At the first hook crash we can't explain |
| Stop the PC sleeping | Before long runs |
| Watch disk space (83 GB free on C:) | Before long runs |

## Things to avoid

- Adding shooting as a small bonus on top of survival. The policy can learn to survive and ignore it.
- Spending training time replaying segments that are already solved. See [Training starts and sections](#training-starts-and-sections).
- Leaving cheats on in a run that's being measured.
- Trusting numbers from a run that hasn't been checked against the real game.

## Risks

- **Speed:** **unknown** until step 2.7. It's the biggest factor in how long this project takes.
- **Restart time:** about 36 ms at full speed, so this isn't a problem. A small memory leak is possible, and needs a longer test.
- **Learning on Lunatic only:** there's no easier difficulty to show early progress, so phase 4 relies on survival and damage.
- **No bombs:** this makes the goal much harder, because the AI has no escape from a pattern it can't dodge, and it must learn every pattern purely by dodging. It also makes training simpler, with fewer actions and no bomb timing to learn. Some spell cards may turn out to be the hardest part of the project.
- **Hook stability:** many hours of running at high speed may expose crashes that normal play never hits.
- **Repeatability:** confirmed on Stage 1. Runs with the same seed and inputs matched exactly, at every speed tested.
- **Real-game training is unproven here:** phase 4 exists to test this before building on it.

## Open items and what to do

Listed in the order to tackle them.

### Before the first training run

| Item | What to do | Done when |
|---|---|---|
| **Environment and training design** | Write it up for review before coding: inputs, rewards, warm-up starts, and moving weights and training data between the GPU and the hook | The design is agreed |
| **Copy freezing at startup** | One of 20 copies froze at frame 195 while launching; four more on 2026-12-18, all at frame 194 while the game sets up its graphics, one with a logged crash in the graphics driver. Copies are relaunched once. Launch 12 copies repeatedly, and read the log of any that freeze | Cause found, or the watchdog handles it reliably |
| **Watchdog** | Detect crashed or frozen copies by watching the frame counter, then restart them | A copy killed on purpose gets restarted, and training carries on |
| **Possible memory leak** | Memory rose about 3 MB over 200 restarts. Run many thousands, and track memory | Memory levels off, or a periodic relaunch is planned |
| **Long unattended run** | Run 12 copies for an hour, with restarts, and with no one at the PC | No crashes or freezes that the watchdog can't handle |
| **Stopping the PC sleeping** | It looks set to sleep after 4 hours idle. Change this before long runs, after asking | Long runs aren't interrupted |
| **Python and PyTorch on the PC** | Create an environment inside the project, with GPU support | PyTorch can see the GPU |
| **Starting points** | Test setting the start stage with `0x4f58a8`, then find a way to start at a midboss or boss, possibly with saved states | Training can start at any section it needs |
| **Trace coverage** | Add everything the AI reads, such as bullet hitbox sizes and boss state. Run other input patterns, and allow deaths | Traces cover all the AI's inputs |
| **Normal speed compared across all stages** | So far, normal and full speed are only compared on Stage 1. Run a long normal-speed trace in the background | Stages 1 to 6 match |
| **Speed with the real inputs** | Measure look-ahead values, then rewards and learning, added to the current 104,000 frames per second | We know the real training speed |
| **Network in C matches PyTorch** | Test that both give the same output for the same input. Replace the stand-in activation in the test network | Outputs match |
| **Boss data** | Find which enemy is the boss, plus phases and spell card timing | Boss inputs match the live game |
| **Enemy hitboxes** | Find the hitbox used for player shots, which isn't yet known | Damage can be predicted from it |
| **Other laser types and item types** | Check infinite, beam and curved lasers, and what item type numbers mean. Test cheats should make these easy to reach | Inputs match the live game |

### Questions to answer during training

| Question | How to answer it |
|---|---|
| Does real-game training learn at all? | First learning test: compare with random, standing still, and a simple dodger |
| Is 128 units enough? | Move up to 256, then add danger grids, as planned |
| How should danger grids be laid out? | Decide at that step, and measure speed first |
| How many bullets should the AI see? | Start with about 64, then test more and fewer |
| Should it act every frame, or every 2 or 3? | Test all three, comparing both speed and how well it plays |
| How long should warm-ups be? | Keep them short and safe, then check that the AI hasn't only learned one opening |
| Should episodes keep ending at the first death? | Start with yes. Revisit if it needs practice at recovering |
| Is a no-death clear realistic? | Look at this properly once it can clear stages reliably |

### Optional, only if speed becomes a problem

| Item | What to do |
|---|---|
| **Item scan** | Make it only check slots in use. Worth up to about 10%. The game's active-item count can't be relied on for this, so it has to catch every new item |
| **Game locks and the rest of the sound work** | Maybe a few percent each. Check with a trace |
| **Core pinning** | Keep each copy on its own core. Quick to test, and doesn't touch game logic |

### Unexplained, but not blocking

- Why stage progress stops without the HUD update.
- Why updating animations less often made the game slower. Pile-up is the likely cause, but it isn't confirmed.
- What exactly `rng_a` is used for.
- Whether the game runs correctly while the PC is locked.
