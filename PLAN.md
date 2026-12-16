# PLAN.md

A version checklist for this project. `docs/notes/plan.md` has the full reasoning, decisions, risks and history — this file just tracks progress toward specific versions.

**Versioning for now:** one big version, v1.0.0, covering everything needed to run the first training session — phase 4's "first learning test" in the plan. Smaller, incremental versions start after that.

Marks: `[x]` done, `[ ]` not started, `[~]` partly done.

## v1.0.0 — ready to run the first training session

**What this version is:** PPO, hybrid setup (the GPU learns; each game copy decides and collects its own data in the hook, on the CPU), a 128-unit network, training on Stage 1's first two sections — the normal enemy corridor, then the midboss fight — Lunatic Reimu A. **Done when:** training clearly beats the baselines (random, standing still, a simple hand-written dodger) across several seeds, with no cheats. The session itself happens after v1.0.0, not as part of it.

**Scope change, 2026-12-16:** v1.0.0 now includes the midboss fight, not just the stage corridor before it — boss training is wanted from the start, not deferred. This pulled in-process memory snapshot/restore forward from a deferred "hardest, most useful" item into a hard requirement, since starting the midboss section means starting *after* its dialogue, which section 1's simple restart-and-warm-up approach can't do.

### Reliability and unattended running

- [x] Restart speed measured: about 36 ms at full speed, correct game state every time
- [x] 12-copy speed measured: about 124,000 real frames/s with no AI, about 104,000 with the 128-unit test network deciding every frame
- [ ] **Copy freezing at startup** — one of 20 copies froze at frame 195 once, cause unknown. Launch 12 copies repeatedly and read the log of any that freeze
- [ ] **Watchdog** — detect a crashed or frozen copy by its frame counter, and restart it
- [ ] **Memory leak check** — memory rose about 3 MB over 200 restarts. Run many thousands and track it over time
- [ ] **One-hour unattended run** — 12 copies, with restarts, no one at the PC
- [ ] **PC idle sleep** — confirmed at exactly 4 hours (14400s) on AC power as of 2026-12-16. Needs changing before any run longer than that (ask first)

### Training infrastructure

- [ ] **Python + PyTorch with GPU support** — not installed yet (confirmed 2026-12-16, checked 3.12/3.11/3.9)
- [ ] **Shared memory layout** for weights going out to each game copy, and training data coming back
- [ ] **The hook's own random number generator** for picking actions — must not touch the game's RNG, or it changes gameplay
- [ ] **Network in C verified to match PyTorch exactly** — same input gives the same output, tested directly. The test network's placeholder activation needs replacing first
- [x] A stand-in test network already runs in the hook (`native/ai.c`), in C with AVX2, with random weights, on every real game frame

### Environment (phase 3)

- [ ] **Environment and training design, written up and agreed** — observations, rewards, warm-up starts, and exactly how weights and training data move between the GPU and the hook. Needed before the items below get built, not after
- [ ] Observations in C: player (position, focus, invincibility, state), resources (lives, power — bomb count logged only, not used), the nearest ~64 bullets (position, velocity, radius — count to be tuned), lasers (fixed-size list), enemies/boss (position, HP, spell state), nearest items
- [ ] Actions: 8 directions plus stay, focus on/off. Shooting always held. No bomb action exists at all
- [ ] Rewards: damage dealt (a main component, not a small bonus), a death penalty, a smaller survival reward, stage progress
- [ ] Episode logic: start at the chosen section with a varied start (see "Starting points" below), end at the first death or on clearing the segment
- [ ] Section-2 (midboss) clear condition verified against real memory, not assumed: bosses have multiple HP bars, one per spell card/phase, that refill between cards — a single "HP reaches 0" check would end the episode after the first card, not the whole fight. Also check whether damage scales differently per phase (seen in the earlier Touhou 7 project: some phases took roughly 1/10th the effective damage of others), since that would need correcting for in the reward, not just the clear check
- [ ] Tested with a random policy for thousands of episodes: no crashes, observations checked against screenshots, nothing NaN or out of range

### PPO training loop (phase 4)

- [ ] PPO implemented in PyTorch on the GPU, reading data the hook collected
- [ ] New weights copied out to every game copy after each update
- [ ] Evaluation: a separate game, no exploration, on checkpoints saved regularly
- [ ] Baselines built to compare against: random, standing still, a simple hand-written dodger

### Supporting reverse engineering

- [ ] Trace coverage extended to everything the AI will read (bullet hitbox sizes, boss state, etc.), with other input patterns and deaths allowed
- [ ] Normal speed compared against full speed across all six stages (only Stage 1 checked so far)
- [ ] Speed measured with the real inputs in place: look-ahead values, then rewards and learning, added to the current ~104,000 frames/s baseline
- [ ] Enemy hitbox for player shots found — only needed if damage or look-ahead inputs depend on it
- [ ] **Boss identification, phases, spell-card timing, and the multi-HP-bar/damage-scaling question above** — needed now that the midboss fight is in scope. See the section-2 clear-condition note above
- [ ] Other laser types (infinite, beam, curved) and item type meanings checked — not confirmed either way yet for what appears in sections 1-2; check during trace coverage

**Section boundary, resolved 2026-12-16:** there's a dialogue scene before Stage 1's midboss (confirmed visually with a screenshot — portraits and a text box, not just a quiet patch of gameplay). How long it takes to get through it depends on input (tapping vs. holding), so the section cutoff has to land safely *before* it starts, not try to include or skip past it. Two traces with different input patterns both entered the frozen dialogue window by game_frame ~5700–6350, so **the first section ends at a fixed game-frame count safely before that, with margin** — candidate around game_frame 5000, to be set precisely when the episode-end logic is actually built. This keeps the first section as pure, deterministic enemy-dodging content.

### Starting points: in-process memory snapshot/restore

Decided 2026-12-16, after checking the earlier Touhou 7 project (`github.com/ReturnToSea/touhouAI`): it uses exactly this approach as its default reset, alongside a separate engine-level "hard reset" for full stage replays. We're adopting the same two-tier design.

- [x] **Pointer stability checked directly.** Read the player/bullet/enemy/laser/item manager pointers in a live hooked game: identical addresses after 6,000 frames of real play within one process. After a mode-10 restart, every pointer except the enemy manager changed. **Conclusion: a snapshot is only valid for the exact process it was taken from, and only as long as that process never calls an engine restart afterward.** This matches the earlier project's split between its two reset types, and shapes the design below.
- [ ] **Memory region bounds for a complete snapshot** — not yet known. Needs figuring out what to copy (player struct, bullet/enemy/laser/item pools, RNG state, score/stage/supervisor state) and where each region starts and ends, so a restore doesn't miss or corrupt part of the game state. **Next task, decided 2026-12-16.**
- [ ] **Snapshot-restore mechanism in the hook**, once the bounds are known: capture bytes at setup time, write them back over the same live addresses to reset, no engine restart involved
- [ ] **Multiple snapshots per start point, for variety** — during a one-time setup pass per section, play through a short window (candidate: 5-10 seconds) with some varied movement, and save several snapshots along the way. Each episode picks one at random, giving both position and stage-timing variety from one mechanism, replacing the simpler single warm-up idea. Exact window length and snapshot count still to tune
- [ ] Section 1's start (stage opening) and section 2's start (right after the midboss dialogue) both get their own set of snapshots, taken this way
- [x] The default start (a fresh launch, or a mode-10 restart) still goes to the start of Stage 1 — used once per process, to set up section 1's snapshots in the first place
- Stage-jump address (`0x4f58a8`) — no longer the plan for starting mid-stage sections; memory snapshot covers that instead. Keep in mind only if some other use for it comes up (e.g. quickly testing a specific later stage)

## Not part of v1.0.0

Deferred on purpose, from the plan:

- 256-unit network test, and danger grids after it
- Section training beyond the midboss — the stage boss, and Stages 2-6 entirely
- The no-death ideal goal
- Anything in "If it doesn't learn" — only relevant once v1.0.0 has actually run
