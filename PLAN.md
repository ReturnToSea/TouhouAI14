# PLAN.md

**Status, 2026-12-22:** paused. The main goal, a Lunatic one-credit clear with no bombs, is done. What to do next is in [What's next](docs/next.md), and today's state in [Where it is now](docs/now.md). The rest of this file is the checklist as it was worked through.

A version checklist for this project. `docs/notes/plan.md` has the full reasoning, decisions, risks and history — this file just tracks progress toward specific versions.

**Versioning for now:** one big version, v1.0.0, covering everything needed to run the first training session — phase 4's "first learning test" in the plan. Smaller, incremental versions start after that.

Marks: `[x]` done, `[ ]` not started, `[~]` partly done.

## v1.0.0 — ready to run the first training session

**What this version is:** PPO, hybrid setup (the GPU learns; each game copy decides and collects its own data in the hook, on the CPU), a 128-unit network, training on **all of Stage 1, in four sections: the opening enemies, the midboss, the second stretch of enemies, and the boss**, Lunatic Reimu A. **Done when:** training clearly beats the baselines (random, standing still, a simple hand-written dodger) in every section, across several seeds, with no cheats. **Measured by return, with deaths reported** (decided 2026-12-16). **Met** by checkpoint 809 of the first training run; what remains is unattended running. The session itself happens after v1.0.0, not as part of it.

**Scope change, 2026-12-16:** v1.0.0 includes boss fights from the start, not deferred. This made in-process memory snapshot/restore a hard requirement, since sections that start mid-stage (after the midboss, after the boss dialogue) can't be reached by a restart alone.

**Sections, decided 2026-12-16** (after finding that the "midboss" the plan meant was the stage boss): Stage 1 splits into the same shape as the stages themselves.

| Section | Game frames (one probe run) | Starts from | Ends (clear) |
|---|---|---|---|
| 1. Opening enemies | 0 to about 2,400 | a restart, with varied start | the boss pointer (enemy manager `+0x5c`) becomes nonzero: the midboss arrived |
| 2. Midboss (non-spell, then a spell card) | about 2,420 to 3,900 | snapshots as the midboss arrives | the boss pointer returns to 0. Beaten and timed out are told apart by the timeout flag |
| 3. Second stretch of enemies | midboss leaves to the dialogue (about 5,700 to 6,350) | snapshots just after the midboss leaves | a set frame before the dialogue, since the dialogue has no known flag yet |
| 4. Boss | after the dialogue to the stage clear (about 9,900 to 19,000) | snapshots after the dialogue | the boss's last phase ends and the pointer returns to 0 |

Every section also ends at the first death. Reasons: enemy waves and boss patterns need different skills and rewards; each section gets practice in proportion to its difficulty instead of replaying the easy parts first; and the boss pointer gives exact boundaries from memory. Downsides accepted: four boundaries to build and evaluate, and sections 3 and 4 starting at times that depend on play, which the snapshots handle.

### Reliability and unattended running

- [x] Restart speed measured: about 36 ms at full speed, correct game state every time
- [x] 12-copy speed measured: about 124,000 real frames/s with no AI, about 104,000 with the 128-unit test network deciding every frame
- [~] **Copy freezing at startup** — four copies froze on 2026-12-18, all at game frame 194, right after the log's "mute result" line, while the game sets up its graphics. One logged a crash inside the graphics driver (`nvd3dum.dll`) on the driver's own thread, as did a setup check on 2026-12-16; the others logged nothing. Probably the driver failing now and then when many copies start at once; not fixed. The title-menu wait times out after 2 minutes, and every place that starts copies (training setups, refreshes and replacements through `setup_copy`, evaluation, replays) now relaunches the copy once, whether it froze or already exited (shared helper `start_copy_game` in `run_random.py`, since 7:15 PM on 2026-12-18; the training process running then keeps the older version, which covers only freezes). Tested with a forced freeze and with a copy stopped before connecting. Windows' own crash log shows the same driver module (`nvd3dum.dll` 32.0.16.1664) and no hardware errors.
- [x] **Job runner race:** once, a control job's runner started twice; the second hit "file already exists" and marked the job failed, while the first ran to the end. Results were unaffected. Look at `desktop.ps1`'s start path before relying on job status for a watchdog **Fixed 2026-12-19** with a lock in `desktop.ps1`.
- [x] **Watchdog** (2026-12-16): exited copies (checked every 2 s) and stalled ones (30 s) are replaced with a new copy for the same section, which joins once its setup pass is done; at most 3 per section an hour. Verified by killing and by stalling a copy
- [x] **Slow copies replaced as stalled** (2026-12-21): fixed in `train.py` (new copies start at the smallest step share; a copy still recording steps gets up to 2 minutes). Running in whole-game run 1 since update 21,150; the first switch to the Stage 4 boss went without a stall
- [ ] **Practice starts later than real play** (found 2026-12-22): in all five "second stretch" sections trained, the untrained setup pass lets the midboss time out, so practice skips the first enemies ([log](docs/log/index.md)). To fix before the next run
- [x] **Reminder: a short clip for the notes site** (asked for 2026-12-22): a 20-30 s highlight cut from a recorded run, well under GitHub's 100 MB file limit. The full video doesn't go in the repo **Done 2026-12-22:** whole fights instead, on the stage pages.
- [x] **Rebalanced copies** (2026-12-16): `--per-section 5,3,1,3`
- [x] **`native/build` rebuilt** with shared block version 22 (2026-12-16)
- [x] **One weights block per run** (2026-12-16): two runs at once used to overwrite each other's weights
- [x] **Stalls are recorded** (2026-12-16): `train.py` writes stalled copies' state to `events.jsonl`, and keeps them waiting if all stall at once
- [x] **Memory leak check** (2026-12-16, `tools/pc/memory_log.py`): flat in every training copy over an hour of restores (-0.1 to +0.2 MB). The viewer, which draws, grew 50 MB in the hour
- [x] **One-hour unattended run** (2026-12-16): 2,184 rounds, no problems, no replacements, no stalls
- [x] **PC idle sleep** — turned off in Windows settings (2026-12-16); a run of almost 3 hours afterwards was not interrupted

### Training infrastructure

- [x] **Python + PyTorch with GPU support** (2026-12-16): `.venv` in the project (gitignored), PyTorch 2.14.1 with CUDA 13.0, sees the RTX 5070 Ti
- [x] **Shared memory layout** for weights going out to each game copy, and training data coming back: see "Step buffer and weights shared with PyTorch" below
- [x] **The hook's own random number generators**: one for picking actions and one for episode starts (snapshot, reseed, warm-up), both separate from the game's. Traces with the AI running are identical to ones without
- [x] **Network in C matches PyTorch** (2026-12-16, `tools/train/check_net.py`): 5 cases × 20,000 inputs, against PyTorch on CPU and GPU. The same sampled and most likely action every time; output differences at most 0.00002 on outputs up to 39 (float rounding). tanh, with ReLU as a setting on both sides. The C library's `tanhf` halved the 12-copy frame rate (61,370 frames/s), so the hook uses a rational tanh accurate to 4e-7: 119,658 frames/s, the same as the old stand-in
- [x] A stand-in test network already runs in the hook (`native/ai.c`), in C with AVX2, with random weights, on every real game frame

### Environment (phase 3)

- [x] **Environment and training design agreed** (2026-12-16): [`docs/notes/design.md`](docs/notes/design.md). Decisions every 2 frames; bullets as look-ahead from every bullet + the 64 most threatening + a count of every bullet, all built as settings; an invincible scripted setup pass for section snapshots (fallback for later: set power to a realistic range per section); synchronous updates. The baseline only in v1.0.0; the comparison round of input choices comes in a later version, sized from v1.0.0's learning curves
- [x] **Observations in C** (2026-12-16, `native/observe.c`): 589 inputs, checked against screenshots and look-ahead recomputed in Python. Lasers, section inputs and boss inputs during a fight still to check
- [x] **Actions**: 18, the 8 directions plus staying still, each focused or not. Shooting always held. There is no bomb or pause action (`native/ai.c`)
- [x] **Rewards** (2026-12-16, `native/episode.c`): the agreed starting sizes; damage checked against the bosses' HP, phase bonuses, timeouts and deaths checked on full-stage runs
- [x] **Episode ends and decisions every 2 frames** (2026-12-16): ends checked on full-stage runs; a full-stage trace with everything running is identical to one without
- [x] **Setup pass and cheap restores** (2026-12-16): 4 snapshots of the copy's own section; restores ~1-3 ms, all checked exact against memory and with a replay trace
- [x] **Episode loop** (2026-12-16): restore, reseed, warm-up and start, all in the hook; 55,055 random-policy episodes across the four sections with no problems
- [x] **Pause menu with `nosound`** (2026-12-16): the two music functions it calls are patched to return at once; pausing, resuming and the Game Over menu checked, trace identical
- [ ] One copy crashed once inside the NVIDIA driver (`nvd3dum.dll`) in the menus; no driver reset logged. Not seen since. Left to the watchdog
- [x] **A lost graphics device paused every copy** (2026-12-16): the game opens its pause menu after a device reset. In AI mode the hook now blocks that, and copies without drawing play on (checked in every section with a forced reset). A drawing copy that restores a snapshot from before a reset crashes, so the viewer starts a new copy. See the log
- [x] **Boss phases mapped against real memory** (2026-12-16, a probe during a trace): one enemy for the whole fight, pointed to by enemy manager `+0x5c`; each life bar is a non-spell plus a spell card, split by an HP threshold in a phase table at enemy `+0x525c`; a phase also ends when its timer reaches its limit, which sets a flag (`0x1000000` at `+0x5244`) so timeouts can be told apart from clears; **spell cards take exactly 1/7 of the damage** (measured ratio 7.0), so a reward based on HP lost needs correcting, or should use damage dealt instead. Details in the log and `docs/notes/th14-map.md`
- [x] **Sections decided:** four for Stage 1 (see "Sections" above). The dialogue the old section 2 started after comes before the stage boss, not the midboss
- [x] **Phases cleared by damage seen** (2026-12-16, `tools/pc/measure_play.py`): a scripted player beat every phase of the midboss (which turned out to have a spell card too) and the boss. Damage counters checked live; player speeds measured (4.5 unfocused, 2.0 focused); damage per section and power at each section start measured. See the log
- [x] **Step buffer and weights shared with PyTorch** (2026-12-16): values and log-probabilities recomputed in PyTorch match within 5e-7; rewards per episode match the hook's totals; every end kind checked
- [x] **Tested with a random policy at full scale** (2026-12-16): 12 copies, 63,910 episodes, 7.0 million steps, no problems; 82,747 episode frames/s with synchronous rounds. The faster copies wait ~40% of each round for the midboss copies

### PPO training loop (phase 4)

- [x] **PPO implemented in PyTorch on the GPU** (2026-12-16): `tools/train/train.py`. No time limit, a stop file, checkpoints and resume, dropped copies recorded. A 4-minute trial improved every section (training numbers in the log); resume verified
- [x] **New weights copied out to every game copy after each update**: about 0.3 s of waiting per round
- [x] **Evaluation** (2026-12-16): `tools/train/evaluate.py`, no exploration, unseen snapshots, identical starts for every policy, 3 seeds
- [x] **Fixed evaluation starts** (2026-12-18): the same seed gives the same snapshots and the same episodes in every evaluation, so checkpoints can be compared exactly. Verified by two runs matching row for row
- [x] **Death logging, sorting and replays** (2026-12-18): `tools/train/deaths.py` and `tools/train/replay.py`. 8 of 8 replayed deaths reproduced exactly
- [x] **Enemies in the look-ahead, the game's own hit test, enemy and boss velocities** (2026-12-18): 623 inputs; the old 589 kept as `OBS_LEGACY` for older checkpoints. Trace identical; 18 of 18 replayed deaths reproduced, and the new look-ahead flags every contact death
- [x] **Fresh training run with the new inputs** (`stage1-run2-train`, 2026-12-18, stopped at update 3,031): at update 3,001, 55 deaths in 2,400 greedy evaluation episodes against 179 for the first run at 2,947, and no enemy contact deaths (first run: 38)
- [x] **Section 3 ends at the boss dialogue** (2026-12-18, `native/build-next`): the fixed end at frame 5,400 cut the stretch short by a different amount each time. Verified: section 3 episodes 1,500-1,660 frames wherever the midboss left
- [x] **Boss death cost -200** (2026-12-18, `native/build-next`; was -100)
- [x] **Fresh start points during training** (`train.py --refresh-updates`, 2026-12-18): tested with 4 copies, each refresh about 24 s, no copy stops training
- [x] **Automatic evaluation during training** (`train.py --eval-updates`, `tools/train/evals.py`, 2026-12-18)
- [x] **Evaluation seeds 1001-1005 and 1007** (2026-12-18): 1006 can't be evaluated on the old build (its section 3 setup can't finish)
- [x] **Decisiveness measured** (2026-12-18, `tools/train/decisiveness.py`): greedy play is barely decided when something threatens (see the log)
- [x] **Next run** with the dialogue end, -200, refreshes and automatic evaluation, copy counts rebalanced (2026-12-18: run 3, then run 4 from its update-2,500 checkpoint)
- [x] **Full Stage 1 runs in evaluation** (2026-12-18): found the midboss join gap (6% of full runs with no death)
- [x] **Full-stage training copies** (2026-12-18, `--full-copies`): full runs with no death 6% → 88% (update 3,001) → 92% (update 3,501)
- [x] **Train Stage 1 a bit longer** on run 4, then move on to Stage 2 (decided 2026-12-18) **Done:** run 4 went to update 20,925, then runs 5 and 6.
- [ ] **Evaluation starts made by a trained network** (decided 2026-12-18: not now): the random-player starts give the boss 183 power against about 242 in real runs, and keep the player low on the screen. Full runs already test real play, and changing starts breaks comparison with past evaluations, so do it when Stage 2's evaluation starts are made, for both stages at once
- [x] **Deaths the look-ahead misses** (2026-12-18): spawning bullets and movement effects 0x1 and 0x8; now followed exactly (17 of 17 replayed misses flagged)
- [ ] **Snapshots spread through each section** (parked 2026-12-18): a surviving episode plays the whole section anyway, and the network kills bosses fast in real runs too, so it would mostly add practice on situations a real run rarely reaches. Revisit if deaths show up late in long phases, for example after a death in a full run
- [x] **Baselines**: random, standing still, and a look-ahead dodger. At checkpoint 809 the network beats every baseline on return in every section; on clear rate, the dodger is ahead on the midboss (100% against 96%) and they tie on section 3. **Decided:** the bar uses return, with deaths reported, so checkpoint 809 meets it. Watch boss deaths against the dodger (network 3%, dodger 1%)

### Supporting reverse engineering

- [x] **Look-ahead audit** (`tools/train/audit.py`, 2026-12-19): checks the look-ahead against the game on every frame of stages 1 to 6. Run it for each new stage and after any look-ahead change; the goal is zero disagreements
- [ ] **Fix what the first audit found** (next step, decided 2026-12-19): all of the list below before any more training, then train from scratch on the corrected look-ahead and rewards. Each item is done when the audit shows 0 error for it on the whole game, a trace check shows nothing else changed, and it is in the docs and committed. Results behind it: [log](docs/log/index.md), 2026-12-19, "Look-ahead audit"
  - **Status 2026-12-19 (`audit-v3-full9`):** items 1 to 12, 15 and 16 done: bullet paths, hitbox sizes, test timing, test places and removals exact in all six stages, apart from the post-defeat ending, the frames before an enemy script grows or shrinks the player, end-of-attack clears (left out by decision) and one unexplained double test (9 bullets, once). Details: [audit notes](docs/notes/audit.md#the-c-copy-in-the-look-ahead-made-exact-2026-12-19). Still to do: the trace check, the observation check and the speed check (step 4), then items 13, 14 and 17 to 20
  - **A. Bullet movement effects the look-ahead doesn't model**, done as one block:
    - [x] Step 1: read the game's code for all of A and item 9 (the effect dispatcher, the `0x80000000` queue, each handler) and write it into [the audit notes](docs/notes/audit.md)
    - [x] Step 2: design the look-ahead changes for all of them, and agree them before coding
    - Step 3: add them one at a time, with the audit after each (items 1 to 8)
    - [x] Step 4: check the look-ahead's speed after all of them (2026-12-19: measured in all six stages, two exact speed-ups; trace identical with the AI on; see the log)
    - [x] 1. `0x10` stop and turn: Stage 1 0.5% of bullets, Stage 4 4%, Stage 6 2%; up to 195 px off 30 frames ahead. Decoded and checked (0.00 px on the Stage 1 midboss); mode 2 still to read
    - [x] 2. `0x200000`: Stage 2 11%, Stage 3 3%, Stage 4 27%, Stage 5 57%, Stage 6 19%; about 95% off by more than 2 px, up to 79 px
    - [x] 3. `0x80000000`, probably a queue of effects: Stage 1 23%, Stage 2 76%, Stage 3 8%, Stage 4 20%, Stage 5 5%, Stage 6 2%; exact until the next queued effect starts, then up to 47 px
    - [x] 4. `0x4`: Stage 2 4%, Stage 3 1%, Stage 5 5%, Stage 6 5%; about 98% off, up to 413 px
    - [x] 5. `0x1000`: Stage 5 5%; up to 632 px (wrapping or bouncing at the screen edge?)
    - [x] 6. `0x400000`: Stage 6 2%; up to 19 px
    - [x] 7. `0x4000000`: Stage 3 5%; up to 14 px
    - [x] 8. `0x100`: Stage 4 0.1%; up to 47 px
  - **B. Other look-ahead errors the audit found:**
    - [x] 9. Turning (`0x8`) bullets slightly wrong in the Stage 4 boss: mean 1.1 px, max 8.9 px (done with block A)
    - [x] 10. The player's hitbox grows in Stage 6's fourth boss spell card only (572 hits the look-ahead missed). Decoded: radius × `+0x18308` × 3.6 while `+0x182d4` bit `0x10` is set
    - [x] 11. A few bullets jump with no effect flag in the Stage 3 boss (75 of 656,190 checks): probably the enemy script moving them directly. Investigate; may not be predictable
    - [x] 12. Player movement off at the starts of stages 2 and 5 (2.5 px a frame less than predicted), and one 338 px jump in Stage 6. Cause unknown; investigate. **Partly done 2026-12-19:** diagonals now use the game's exact 1/128 px steps (was 0.097 px off at 30 frames), walls confirmed; the stage-start errors were focus being off while the enemy manager's +0xd8 is 0, now modelled: **movement exact (0.000 px) in stages 1 to 5**; left as unpredictable: two scripted moves in Stage 6 (frames 59,565 and 59,777), once per run
  - **C. Not checked by the audit yet** (add to the audit, then fix what it finds):
    - [x] 13. Laser hits: two laser types in stages 2, 4 and 6; the look-ahead treats lasers as solid lines the whole time, ignoring any harmless warning phase. **Done 2026-12-19:** a copy of both laser updates, their hit rectangles and the reflect effect; every rectangle exact 1, 8 and 30 frames ahead (`audit-v3-full18`), apart from a few hundred removals per million checks (the laser queue, not copied)
    - [x] 14. Enemy-body contact: the look-ahead treats enemies as moving circles, never checked against the game. **Done 2026-12-19:** the circle is exact (no box or custom-test enemies in the game); a copy of the enemy movement update makes positions exact 1 frame ahead (about 400 off of 2.3 million); further ahead, enemy scripts change course (not copied)
    - [x] 15. Hit timing: "harmless until timer 8" and the double test when spawning ends, against the frames the game actually tests. **Partly done 2026-12-19:** the audit now counts the game's tests per frame; first test fixed to 9 − timer; exact in stages 1, 2 and 5, the rest comes from queue steps
  - **D. Tiny:**
    - [x] 16. `bullet_radius` scales round bullets even without flag `0x40`, which the game doesn't. No bullet in the main game triggers it
  - **E. Training settles on a good network** (added 2026-12-19). Two independent reviews of run 5 against run 4 found the fixes didn't lower the score: run 4's update 14,500 (97%) was a peak, and run 4 itself fell back to about 93% within 500 updates on the old code. Every run drifts between about 86% and 97% from checkpoint to checkpoint, because the learning rate and exploration never drop. Decide the details one at a time before coding; build while the look-ahead work runs; tested by the from-scratch run, with a short trial first **Run 6 finished 2026-12-20** (`stage1-run6-train`, from scratch, 10,000 updates, `build-v3`): final network 98% of full Stage 1 runs without a death, last-4 average 97%; the decay settled it, so item 18 (averaged weights) isn't needed. Fallback if deaths in the enemy sections come back: death penalty -100 for Sections 1 and 3
    - [x] 17. (code written 2026-12-19, `--total-updates`) Learning-rate decay (decided 2026-12-19): straight line from 3e-4 to 0 over a planned length; 10,000 updates for the Stage 1 from-scratch run (run 3 reached its level at about 4,000 from scratch; with the decay it should get there while the rate is still above half). Entropy weight stays 0.01. Extend the run, stretching the decay, if evaluations are still rising around update 7,000
    - [ ] 18. Averaged copy of the weights: **only if the decay alone doesn't settle the run** (decided 2026-12-19: not standard for PPO; the decay does the same job)
    - [x] 19. (nothing to change: training already saves the final network) Use the final network (decided 2026-12-19, standard with a decay); change it only if the first from-scratch run shows the decay doesn't settle things
    - [x] 20. (code written 2026-12-19: `death_rate_last_250` in status, last-4 average and full-stage column in `evals.py`) Reports (decided 2026-12-19): the evaluation summary shows the average of the last 4 evaluations; training status shows the sampled play's full-stage death rate over the last 250 updates; a run's log entry gives the final network's score and the late-run average, not the best checkpoint. A retest of run 4's unselected checkpoints was skipped (its result wouldn't change the plan)
- [ ] Trace coverage extended to everything the AI will read (bullet hitbox sizes, boss state, etc.), with other input patterns and deaths allowed
- [ ] Normal speed compared against full speed across all six stages (only Stage 1 checked so far)
- [x] **Speed with the real inputs** (2026-12-16): 103,302 total real frames/s for 12 copies with everything on and a decision every 2 frames, against 119,699 with no AI; look-ahead costs ~6%, the bullet count nothing measurable. Learning's cost still to measure
- [ ] Enemy hitbox for player shots found — only needed if damage or look-ahead inputs depend on it
- [x] **Boss identification, phases and spell-card timing** — see the boss phases item above
- [ ] Other laser types (infinite, beam, curved) and item type meanings checked — not confirmed either way yet for what appears in Stage 1; check during trace coverage

**Dialogue boundary, 2026-12-16:** there's a dialogue scene before Stage 1's **boss** (first written as the midboss: see the log's correction), confirmed with a screenshot. How long it takes depends on input, so section 3 ends at a fixed game frame safely before it starts: **game frame 5,400** (two traces entered the dialogue by frames ~5,700-6,350). Because the midboss falls at different times in different setup passes, section 3 episodes are short and vary: about 200-630 frames on average across runs.

### Starting points: in-process memory snapshot/restore

Decided 2026-12-16: memory snapshots are the default episode reset, with an engine-level restart kept for full stage replays. This two-tier design was chosen because this needs to work at any depth in the game, not just Stage 1 — replaying from scratch every episode gets more expensive the deeper a section starts, which defeats the point of section training.

- [x] **Pointer stability checked directly.** Read the player/bullet/enemy/laser/item manager pointers in a live hooked game: identical addresses after 6,000 frames of real play within one process. After a mode-10 restart, every pointer except the enemy manager changed. **Conclusion: a snapshot is only valid for the exact process it was taken from, and only as long as that process never calls an engine restart afterward.**
- [x] **Checked which parts of game state are fixed vs. dynamically allocated, by reading the decompiled constructor code directly** (`runs/th14_re/decomp_all.c`), not just sampling live addresses:
    - **Fixed, one allocation each — trivial to snapshot with a plain `memcpy`:** the bullet pool (one `0x9bf6d0`-byte allocation, 2,001 slots of 5,108 bytes each), the item array (4,696 slots, already known), the spell-card object (192 bytes, one persistent singleton reused across every card — its `0x7c` active flag and bonus just toggle in place), and every manager singleton (player, bullet/enemy/laser/item managers are all small, created once).
    - **Dynamically allocated, one call per object — the real complication:** individual enemies (`0x530c` bytes each, allocated and freed one at a time as they spawn and die). **Lasers too, now confirmed:** `0x43a750` allocates each one separately (`0x14d0`, `0x14f0`, `0x1a78` or `0x1ee4` bytes by type), and `0x43a570` deletes them. There are about 130 allocation sites in all, including what look like script contexts (`0x11e0`, `0x11c4`), animation objects (`0x5cc`) and many 0x28-byte list nodes.
- [x] ~~Snapshot/restore dynamic objects by address~~ — **rejected 2026-12-16, found broken before any code was written.** The idea was to record (address, bytes) for whatever was alive at snapshot time and write them back on reset, on the grounds that the hook runs before the game frees anything each frame. That's true within one frame, not across an episode of thousands. **Verified in the decompiled code:** the enemy manager's per-frame update, `FUN_00422970`, walks the enemy list and deletes any enemy flagged as killed (`+0x5244` bit `0x2000000`) or whose script has finished, through entry `+0x14` of `EnemyInf::vftable` (read from the exe: `0x421850`), which ends in `free(this)`. A snapshotted enemy that dies mid-episode is freed, its memory can be reused by a new object, and writing its old bytes back would corrupt that object and the enemy list. It would also miss the lasers, script contexts and other per-object allocations above.
- [x] **Replacement design, agreed 2026-12-16: whole-heap region.** Route every allocation the game makes into one region the hook reserves at launch, before the game allocates anything. A snapshot is the used part of that region plus the game's writable globals (`.data`, `0x4cf000`, `0x2fd6c` bytes, about 196 KB). Every pointer stays valid because everything sits at the same address, and the allocator's own bookkeeping lives inside the region, so it rolls back too. A restore copies back only the pages written since (Windows write-watch on the region), not the whole thing.
    - **How to intercept, verified from the imports:** the game's allocator (`FUN_004854af`) is a thin wrapper over the statically linked C runtime's `_malloc` (`0x485540`), with `free` at `0x4854fe` and `_realloc` at `0x494e68`. Every runtime allocation path ends in kernel32's `HeapAlloc`, `HeapFree`, `HeapReAlloc` and `HeapSize`, which `th14.exe` imports, so they can be replaced in the import table the same way `CreateMutexA` already is, without patching game code.
    - **Known risk, not yet measured:** anything outside the game's own memory, such as textures (D3DX), sound buffers or open files, being created or freed between a snapshot and its restore. The game's struct would then point at an outside object that no longer exists, or the outside object would leak.
- [x] **Measured before building** (2026-12-16, full-game invincible trace, gameplay verified identical): **one heap**, 62 to 82 MB live during play, **97.2 MB peak** since launch. Allocations are rare (0.03 to 0.41 per frame on average, 4,754 at most in one frame). Texture loads, file opens and new threads happen **only in the first frames of each stage**. Within a stage there's only an occasional `ReadFile` on an already-open file, probably music. Not visible to the measurement: D3D device textures and DirectSound buffers. Full results are in `docs/log/index.md`
- [x] **Region allocator and snapshot/restore built and verified** (2026-12-16, `native/region.c`). 256 MB region; a snapshot copies the region up to its highest-ever use (25,052 pages, 98 MB) plus `.data`, leaving the game's 13 locks and their 13 hold-count bytes (`0x4f56d0` to `0x4f5814`) out of restores. Verified with traces: Stage 1 at frame 2,000 (4 replays), Stage 4 at frame 110,000 across a full-game run (4 replays), and the **Stage 1 boss's first non-spell at frame 10,500 (100 replays)** (earlier written as "midboss": see the correction below). Every replay identical to the first pass in every field, and every run as played identical to the no-snapshot full-game trace. 300 engine restarts on the region: all fine, region use back to 70.1 MB after them (no creep), highest ever 102.6 MB
- [x] **Measured restore cost:** save about 17-21 ms; restoring the same snapshot again copies only pages written since, **1,570 pages (6.1 MB) and 1.5 ms on average for a 2,000-frame boss episode**; a full restore (switching to a different snapshot) 20-25 ms
- [x] **Snapshots need the `nosound` launch option, and refuse to run without it.** With sound on, the Stage 4 test crashed (twice, deterministically at trace frame 111,344 on a later replay): the game reloads sound-effect DirectSound buffers mid-stage, and a restore points it back at a released one. `nosound` makes `DirectSoundCreate8` report no driver, so no sound object ever exists, and the hook empties the game's sound command queue each frame, because stage loading waits for it to empty. **Verified:** a full-game `nosound` trace is identical to the normal one, and 20% faster (20.1 s against 25-26 s). Turning only the music setting off was tried first and didn't fix it
- [x] **Switching between snapshots** (2026-12-16): the pages that differ between each pair of snapshots are worked out once and kept, so a switch within a section copies only those (about 200 pages); restores ~1-3 ms
- [x] Snapshot take/restore from Python (`snap_request`) is used by the setup check; training uses the C episode loop's path, which is tested
- [x] **Snapshots while drawing** (2026-12-16): the viewer plays the episode loop at normal speed, restoring every episode, with no problems. The exception is a graphics device reset between a snapshot and its restore, which crashes a drawing copy (see the lost-device item above)
- [x] **12-copy speed on the region allocator:** 136,080 frames/s with no AI and 109,031 with the 128-unit AI (sound on); 138,401 and 119,220 with `nosound`. Not slower than before. All 48 copies started normally
- [x] **Measured real max simultaneous counts with a full-game trace (220,000 frames, all 6 stages, invincible), instead of guessing.** First guesses were well under the real numbers:

    | | First guess | Measured max, one full-game run |
    |---|---|---|
    | Bullets | 1,024 | **1,317** (hard ceiling: 2,001, the pool size) |
    | Enemies | 32 | **153** |
    | Items | 256 | **823** (hard ceiling: 4,696, the array size) |
    | Lasers | assumed irrelevant | **199** — they matter well before v1.0.0's scope ends, not deferrable |

    These counts were for sizing the rejected by-address design. With the whole-heap region, snapshot size comes from the measured heap size instead. They still matter for observations (how many bullets and lasers the AI may need to see).
- [x] **Hook timing confirmed, from the decompiled registration code, not just assumed.** The function containing the input call (which the hook already intercepts every frame, `FUN_00444890`) is registered with `FUN_00401120(piVar1, 1)` — priority 1, in the same priority system `th14-map.md` already documents for the object managers (Player 0x12, Enemy 0x15, Laser 0x16, Bullet 0x17, Item 0x18). Priority 1 runs before all of them. **So the hook's existing per-frame interception point already runs before any manager — including whatever destroys a dead enemy — gets to act that frame.** No need for an earlier hook point; the snapshot/restore check can go exactly where input is already intercepted.
- [x] **Player struct's full size found: `0x184c0` bytes (100,544), one allocation** (`FUN_004854af(0x184c0)`, zeroed with a matching-size fill right after). Completes the manager/object size table needed to implement snapshotting: player 100,544 B (whole struct), spell card 192 B (whole object), enemy manager 232 B (whole struct), laser manager 1,536 B (whole struct), bullet pool header ~140 B (`+0x8c`) + 5,108 B/active bullet, item array header ~20 B (`+0x14`) + 3,096 B/active item, enemy 21,260 B/active enemy.
- [x] **Implementation decisions, revised for the whole-heap design:**
    1. ~~Orphan handling per object type~~ — no longer needed. Restoring the whole region also restores the allocator's state, so objects created after the snapshot simply stop existing, with nothing to free by hand.
    2. **Snapshots store full raw bytes**, not just the fields mapped so far. This now applies to the whole region and `.data`, not to individual objects.
    3. **Snapshot data lives in private hook memory** (`VirtualAlloc`), not the named shared-memory block. Python only triggers take/restore through the existing command-field pattern (same idiom as restart and trace), never reads snapshot bytes directly.
- [x] **The same boss object persists across all of its phases**: one enemy for the whole fight (see the boss phases item above)
- [x] **Multiple snapshots per start point**: the setup pass saves 4 per section, 0, 20, 40 and 60 frames after it starts; each episode picks one at random and reseeds the game's random number
- [x] **Each section has its own snapshots**: the stage start, the midboss's arrival, the moment it leaves, and the boss fight's start (after the dialogue)
- [x] The default start (a fresh launch, or a mode-10 restart) still goes to the start of Stage 1 — used once per process, to set up section 1's snapshots in the first place
- Stage-jump address (`0x4f58a8`) — no longer the plan for starting mid-stage sections; memory snapshot covers that instead. Keep in mind only if some other use for it comes up (e.g. quickly testing a specific later stage)
- **Considered and rejected for v1.0.0:** replaying from true frame 0 every episode, with invincibility on during the replay and off once AI control begins. Measured cost is only ~0.6s/episode at this depth (first trace: 14,400 frames in 1.3s), so it would work fine for Stage 1 specifically — but it doesn't generalize, since replay cost grows with how deep a section starts. Building the real snapshot mechanism now, while the stakes of getting it wrong are low, is worth it over building a throwaway shortcut.

## Next: toward full-game training (agreed 2026-12-20)

Run 6 (98% of full Stage 1 runs without a death) is the reference network. Stage 1 comparison runs
were dropped: at 98% there's no room left to see a difference. Order:

- [x] **1. Look-ahead danger flags** (done 2026-12-20, `build-v4`: 3 flags per move at 2, 4 and 8 frames; checks in the log). The look-ahead gives each move one number, frames until a hit
  / 30, so "hit in 2 frames" (0.067) and "hit in 6" (0.2) look alike next to "clear" (1.0). Every
  death left in run 6's final evaluation was a move shown hitting within 2 frames, with other moves
  clear. Add flags per move that make the deadly range stand out (information only, not a rule; the
  encoding to be agreed before coding). New input layout; older networks stay testable
- [~] **2. (skipped, 2026-12-21) Short Stage 1 test with the flags:** about 2,000 updates from scratch, compared with run 6's
  early evaluations (74% of full runs without a death at update 500, 90% at 1,000, 93% at 2,000)
- [x] **3. Everything the later stages need** (2026-12-21: steps 2 and 4 put off; going straight to whole-game training, plan in [plan](docs/notes/plan.md#whole-game-training-the-plan-agreed-2026-12-21); Stage 5 boss in 2 sections, Stage 6 boss in 3): for each of Stages 2-6, its sections and their
  boundaries, the setup pass and snapshots (copies switch section at restart, chosen by need with a
  minimum share each: [plan](docs/notes/plan.md#snapshots-and-section-choice-for-six-stages-agreed-2026-12-20)), fixed evaluation starts, and checks (full speed against
  normal speed, trace coverage); Stage 2 first, then the rest using what it teaches. Stage 4 needs
  the curved-laser speed-up
  Build order (each checked before the next):
  - [x] a. Stage and section detection for all six stages (2026-12-21, `build-v5`; Stage 6's second stretch is 180 frames, leave it out of section training) (boss pointer, dialogue flag, boss phases for
    the Stage 5 and 6 splits), checked on an invincible whole-game run
  - [x] b. Snapshots for any section (2026-12-21: switching through the existing refresh instead of in-process, so training never waits; checked on sections 6, 21 and 27)
  - [x] c. The 21 stage, section and phase inputs (693 in all); older layouts kept (2026-12-21; also the game exe made large address aware, so 4 snapshots fit in later stages)
  - [x] d. Rewards and episode ends in every section; full-game episodes across stage changes (2026-12-21)
  - [x] e. train.py: section choice (even for 1,000 updates, then half even and half by death rate,
    switching every 150 updates), per-section death rates for about 27 sections
  - [x] f. Evaluation for every section and full-game runs; evals.py and deaths.py reports for all stages (2026-12-21)
  - [x] g. Checks: trace, full speed against normal speed (60,000 frames, to Stage 3), short trials (2026-12-21); also per-copy step quotas, since rounds waited on Stage 4
  - [x] Curved lasers carried on from the last decision (2026-12-21: exact, Stage 4 44% faster)
  - [x] Deaths with no warning: a removed bullet's last test, and enemies that turn solid (2026-12-21, `build-v11`)
  - [x] Stage 6 boss phases 5-8: found (2026-12-21): too little practice, then the hitbox-growing spell; hitbox size added as an input (`build-v15`)
- [~] **4. (skipped, 2026-12-21) Possibly a short run on each stage** (about 1,500-2,000 updates) with the current network and
  the flags, to find setup problems and see where and why each stage dies before full-game training
- [x] **5. (stayed at 128 units) Decide the network for the full game** from what the short runs show: 256 units, the value
  network computed on the GPU, and the other ideas below; and the wider stage and section input
- [x] **6. Train on the full game** (whole-game run 1, 30,000 updates, finished 2026-12-22: 0.61 deaths per run averaged, see [Where it is now](docs/now.md))

Kept for after the short runs (reasons in [plan](docs/notes/plan.md#ideas-after-run-6)): 256 units,
the value network on the GPU, per-move shared scoring, starts near where it dies.

## Not part of v1.0.0

Deferred on purpose, from the plan:

- 256-unit network test, and danger grids after it
- Stages 2-6
- The no-death ideal goal
- Anything in "If it doesn't learn" — only relevant once v1.0.0 has actually run
- Blocking certain-death moves ("shielding"): a last resort only if learning stalls, decided 2026-12-20; it overrides the network instead of the network learning. Details: [plan](docs/notes/plan.md#other-approaches)
