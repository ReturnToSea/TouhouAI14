# Log

A dated journal of the work, newest first: what was done and why, what was measured, and what went wrong. It's written for whoever works on this next, so it's much more technical than the rest of the site.

## [December 22, 2026](2026-12-22.md)

- The site rebuilt, and every main network retested the same way
- A smarter look-ahead, tested on recordings: not worth building now
- Watching and recording full runs with sound (`build-v16`, `tools/train/view.py`)
- Sharper choices: random play can match top-choice play without training
- Two independent reviews of the deaths
- Backup
- Where and why the best network still dies
- Whole-game run 1 finished; its result is an average of 10 saved networks
- Practice in the "second stretch" sections starts later than real runs do
- Update 26,000: the newest 10-checkpoint average is worse, at one spot in Stage 5
- Averages of saved networks to update 23,691: the best is 0.64 deaths per run
- Update 22,072: 2.25 deaths per run alone, 0.70 averaged
- Whole-game run 1 restarted with the stall fix

## [December 21, 2026](2026-12-21.md)

- Whole-game plan, and step a: sections for all six stages
- Step b: snapshots for any section
- The game's exe made "large address aware"; step c: stage, section and phase inputs
- Steps d, e and g: whole-game episodes, section choice, step quotas; checks
- Whole-game run 1 started
- Whole-game run 1 overnight, the whole-game copies' crash, and the resume
- Curved lasers carried on between decisions
- Whole-game evaluation
- Stage 3 deaths with no warning: a bullet's last test
- Enemies that turn solid: contact timing in the look-ahead
- The first whole-game runs in a copy don't repeat exactly
- Whole-game run 1 moved to `build-v11`
- Hard sections were going without practice; new rule for choosing them
- The network's inputs checked in all six stages; more lasers added, section time fixed
- Movement orders in enemy scripts followed by the look-ahead
- Update 14,050: 2.03 deaths per whole-game run, and the first runs with none
- Update 16,128: 2.10 deaths per run; what kills in Stages 4 and 6; the hitbox size input (`build-v15`)
- Slow copies no longer replaced as stalled: new copies start at the smallest step share
- Update 18,034: 1.10 deaths per run, 21 of 60 runs without a death
- The hitbox-growing spell: every death could still be avoided just before it happened
- Review of the spell analysis, and greedy against sampled play
- Enemy contact deaths while the look-ahead showed clear moves
- Update 20,020: 1.88 deaths per run, worse than 18,034
- Averaging saved networks: 0.84 deaths per run

## [December 20, 2026](2026-12-20.md)

- Look-ahead danger flags
- Stage 1 run 6 finished: the best Stage 1 network so far

## [December 19, 2026](2026-12-19.md)

- Stage 1 run 6 started: from scratch, exact look-ahead, planned length 10,000
- Speed of the exact look-ahead, and two exact speed-ups
- Lasers and enemy bodies in the look-ahead, exact one frame ahead
- Look-ahead bullets exact in the whole game, apart from the ending and script timing
- C copy of the bullet rules in the look-ahead; the bullet animation decides spawns and sprites
- Python copy of the bullet rules: exact on recorded bullets
- Audit upgraded; player movement and first hit test made exact
- Run 5 wasn't worse than run 4: training never settles
- Look-ahead audit: the whole game checked against the look-ahead
- What makes the player's hitbox grow
- Code reviews of the whole codebase, and fixes
- Run 4 overnight, and fixes from a code review

## [December 18, 2026](2026-12-18.md)

- Run 4's first evaluation: the midboss gap is closed
- Full-stage training copies, and run 4
- Full runs find a gap between sections
- Full Stage 1 runs in evaluation
- Startup crashes: relaunch also when the copy exits
- Baseline on the new build, and run 3 started
- Exact bullet paths in the look-ahead, enemy velocity glitch, startup freezes
- New inputs against old, section 3's end, the boss death cost, and tools for the next run
- Enemies in the look-ahead, the game's own hit test, and a new baseline for 8,040
- Deaths of checkpoint 8,040, sorted, and the enemy contact test mapped
- Fixed evaluation starts, death logging and replays
- Evaluation of the final checkpoint (update 8,040)

## [December 16, 2026](2026-12-16.md)

- Stopped for now, and where to pick up
- One unattended hour
- Watchdog, rebalanced copies, and one weights block per run
- Evaluation against the baselines
- A lost graphics device paused every copy
- PPO training, first trial
- 12 copies, random policy, synchronous rollouts
- Step buffer and weights shared with PyTorch
- Pause menu fixed for no sound device
- The episode loop in the hook
- Reseeding after a restore, checked with traces
- Setup pass, and restores made cheap
- Invincibility can be switched off again
- Decisions every 2 frames, rewards and episode ends
- Built what the AI sees, checked against screenshots
- Measured what the inputs and rewards need: speeds, damage, power
- Reward design revised after review
- Installed PyTorch, and checked the hook's network matches it
- Agreed the environment and training design
- Correction: the Stage 1 "midboss" in the plan is the stage boss, and the boss fight is now mapped
- Decision: Stage 1 in four sections, all in v1.0.0
- 12-copy speed with the new allocator
- Built the heap region and snapshot/restore, verified exact at the midboss
- Measured the game's heap through a full-game run
- Found the by-address snapshot plan broken, and replaced it with a whole-heap region
- Measured real max object counts with a full-game trace, instead of guessing
- Confirmed the snapshot/restore timing works, from the decompiled registration code
- Checked what's actually fixed vs. dynamically allocated, and simplified the snapshot plan
- v1.0.0 now includes the midboss, and will use in-process memory snapshots
- Found Stage 1's pre-midboss dialogue, and set the first section's boundary
- Dropped the Mac/PC split

## [December 6, 2026](2026-12-06.md)

- Decision: when to add danger grids
- AI speed test
- Decision: starting network
- More copies
- Decision: hybrid training
- Optimization round 1
- Restart speed and accuracy
- Varied starts: warm-up
- First speed measurements
- Training starts added to the plan
- Hook steps 2.1 to 2.3
- Hook design proposed
- More decisions
- Demo check: lasers and items
- Goal changed: no bombs
- Second live check
- Rest of the map, from reading the code
- Live check of the map
- First map of the game
- Ghidra dump
- Project plan
- First game launch
- Desktop helper built
- Notes site started
- Desktop session test
- Game files
- Mac and PC setup
