# PLAN.md

A version checklist for this project. `docs/notes/plan.md` has the full reasoning, decisions, risks and history — this file just tracks progress toward specific versions.

**Versioning for now:** one big version, v1.0.0, covering everything needed to run the first training session — phase 4's "first learning test" in the plan. Smaller, incremental versions start after that.

Marks: `[x]` done, `[ ]` not started, `[~]` partly done.

## v1.0.0 — ready to run the first training session

**What this version is:** PPO, hybrid setup (the GPU learns; each game copy decides and collects its own data in the hook, on the CPU), a 128-unit network, training on the first section of Stage 1, Lunatic Reimu A. **Done when:** training clearly beats the baselines (random, standing still, a simple hand-written dodger) across several seeds, with no cheats. The session itself happens after v1.0.0, not as part of it.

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
- [ ] Episode logic: start at the chosen section with a varied start, end at the first death or on clearing the segment
- [ ] Warm-up starts implemented: a short, varying, safe random movement before the AI takes over; not used for training; frames excluded from it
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
- [ ] Boss identification, phases and spell-card timing found — not needed for v1.0.0, now that the section ends before the midboss (see below)
- [ ] Other laser types (infinite, beam, curved) and item type meanings checked — not confirmed either way yet for what appears before the cutoff; check during trace coverage

**Section boundary, resolved 2026-12-16:** there's a dialogue scene before Stage 1's midboss (confirmed visually with a screenshot — portraits and a text box, not just a quiet patch of gameplay). How long it takes to get through it depends on input (tapping vs. holding), so the section cutoff has to land safely *before* it starts, not try to include or skip past it. Two traces with different input patterns both entered the frozen dialogue window by game_frame ~5700–6350, so **the first section ends at a fixed game-frame count safely before that, with margin** — candidate around game_frame 5000, to be set precisely when the episode-end logic is actually built. This keeps the first section as pure, deterministic enemy-dodging content.

### Starting points

- [x] The default start (a fresh launch, or a mode-10 restart) already goes to the start of Stage 1 — enough for training only its first section
- [ ] Stage-jump address (`0x4f58a8`) and other start points — likely only needed once training moves past the first section. Candidate to defer past v1.0.0, to confirm

## Not part of v1.0.0

Deferred on purpose, from the plan:

- 256-unit network test, and danger grids after it
- Section training across the rest of Stage 1, or any other stage
- Midboss/boss saved-state starts, and full in-memory save/restore
- The no-death ideal goal
- Anything in "If it doesn't learn" — only relevant once v1.0.0 has actually run
