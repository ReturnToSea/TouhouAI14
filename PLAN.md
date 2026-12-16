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

Decided 2026-12-16, after checking the earlier Touhou 7 project (`github.com/ReturnToSea/touhouAI`): it uses exactly this approach as its default reset, alongside a separate engine-level "hard reset" for full stage replays. We're adopting the same two-tier design, since this needs to work at any depth in the game, not just Stage 1 — replaying from scratch every episode gets more expensive the deeper a section starts, which defeats the point of section training.

- [x] **Pointer stability checked directly.** Read the player/bullet/enemy/laser/item manager pointers in a live hooked game: identical addresses after 6,000 frames of real play within one process. After a mode-10 restart, every pointer except the enemy manager changed. **Conclusion: a snapshot is only valid for the exact process it was taken from, and only as long as that process never calls an engine restart afterward.** This matches the earlier project's split between its two reset types.
- [x] **Checked which parts of game state are fixed vs. dynamically allocated, by reading the decompiled constructor code directly** (`runs/th14_re/decomp_all.c`), not just sampling live addresses:
    - **Fixed, one allocation each — trivial to snapshot with a plain `memcpy`:** the bullet pool (one `0x9bf6d0`-byte allocation, 2,001 slots of 5,108 bytes each), the item array (4,696 slots, already known), the spell-card object (192 bytes, one persistent singleton reused across every card — its `0x7c` active flag and bonus just toggle in place), and every manager singleton (player, bullet/enemy/laser/item managers are all small, created once).
    - **Dynamically allocated, one call per object — the real complication:** individual enemies (`0x530c` bytes each, allocated and freed one at a time as they spawn and die). Lasers are presumably the same, by the same code pattern, not yet directly confirmed.
- [x] **Revised plan for the dynamic case, simpler than first proposed:** rather than patching the game's allocator to force enemies into a custom fixed pool, snapshot/restore them directly by address: record (address, bytes) for whatever's alive at the snapshot moment, and write those bytes back to those same addresses on reset. This only stays valid if the hook's reset **always runs before the game's own per-frame logic would actually free that object** — if we beat the game to it every time, that memory is never really returned to the heap, so there's nothing to corrupt.
- [x] **Measured real max simultaneous counts with a full-game trace (220,000 frames, all 6 stages, invincible), instead of guessing.** First guesses were well under the real numbers:

    | | First guess | Measured max, one full-game run |
    |---|---|---|
    | Bullets | 1,024 | **1,317** (hard ceiling: 2,001, the pool size) |
    | Enemies | 32 | **153** |
    | Items | 256 | **823** (hard ceiling: 4,696, the array size) |
    | Lasers | assumed irrelevant | **199** — they matter well before v1.0.0's scope ends, not deferrable |

    **Sizing conclusion:** don't reserve worst-case-sized storage per snapshot slot (that reintroduces the memory blow-up from the original, wrong full-pool-copy idea). Size each individual snapshot's storage to however many objects were actually active *at the moment that particular snapshot was taken* — typically far below the peak. Only a single, reused scratch buffer (sized to the measured/hard-ceiling worst case) needs to exist, for use while a snapshot is being taken, not once per slot.
    **Lasers are back in scope** for the snapshot/restore mechanism itself (not just "check later") — confirmed they appear well within what v1.0.0-and-beyond will encounter.
- [x] **Hook timing confirmed, from the decompiled registration code, not just assumed.** The function containing the input call (which the hook already intercepts every frame, `FUN_00444890`) is registered with `FUN_00401120(piVar1, 1)` — priority 1, in the same priority system `th14-map.md` already documents for the object managers (Player 0x12, Enemy 0x15, Laser 0x16, Bullet 0x17, Item 0x18). Priority 1 runs before all of them. **So the hook's existing per-frame interception point already runs before any manager — including whatever destroys a dead enemy — gets to act that frame.** No need for an earlier hook point; the snapshot/restore check can go exactly where input is already intercepted.
- [x] **Player struct's full size found: `0x184c0` bytes (100,544), one allocation** (`FUN_004854af(0x184c0)`, zeroed with a matching-size fill right after). Completes the manager/object size table needed to implement snapshotting: player 100,544 B (whole struct), spell card 192 B (whole object), enemy manager 232 B (whole struct), laser manager 1,536 B (whole struct), bullet pool header ~140 B (`+0x8c`) + 5,108 B/active bullet, item array header ~20 B (`+0x14`) + 3,096 B/active item, enemy 21,260 B/active enemy.
- [x] **Three implementation decisions locked in, ready to code against:**
    1. **Orphan handling is mandatory, not deferred** — on restore, anything active now that wasn't part of the snapshot gets deactivated (bullets/items: clear the active flag) or properly freed (enemies: call the game's own free path), *before* writing the snapshot's bytes back. Skipping this leaks a little every episode that spawns anything beyond the snapshotted set.
    2. **Snapshots store full raw bytes per object**, not just the specific fields mapped so far — safer against fields not yet identified (animation counters, internal timers), and cheap now that snapshots are sized to active count, not pool capacity.
    3. **Snapshot data lives in private hook memory** (`VirtualAlloc`, same as the existing rollout buffer in `native/ai.c`), not the named shared-memory block — Python only needs to trigger take/restore via the existing command-field pattern (same idiom as restart and trace), never read snapshot bytes directly.
- [ ] Whether the same boss object persists across all of its own spell cards/phases, or gets destroyed and recreated between them — assumed persistent (matches how HP-bar-per-phase is described, and is the more natural implementation), not yet confirmed
- [ ] **Multiple snapshots per start point, for variety** — during a one-time setup pass per section, play through a short window (candidate: 5-10 seconds) with some varied movement, and save several snapshots along the way. Each episode picks one at random, giving both position and stage-timing variety from one mechanism. Exact window length and snapshot count still to tune
- [ ] Section 1's start (stage opening) and section 2's start (right after the midboss dialogue) both get their own set of snapshots, taken this way
- [x] The default start (a fresh launch, or a mode-10 restart) still goes to the start of Stage 1 — used once per process, to set up section 1's snapshots in the first place
- Stage-jump address (`0x4f58a8`) — no longer the plan for starting mid-stage sections; memory snapshot covers that instead. Keep in mind only if some other use for it comes up (e.g. quickly testing a specific later stage)
- **Considered and rejected for v1.0.0:** replaying from true frame 0 every episode, with invincibility on during the replay and off once AI control begins. Measured cost is only ~0.6s/episode at this depth (first trace: 14,400 frames in 1.3s), so it would work fine for sections 1-2 specifically — but it doesn't generalize, since replay cost grows with how deep a section starts. Building the real snapshot mechanism now, while the stakes of getting it wrong are low, is worth it over building a throwaway shortcut.

## Not part of v1.0.0

Deferred on purpose, from the plan:

- 256-unit network test, and danger grids after it
- Section training beyond the midboss — the stage boss, and Stages 2-6 entirely
- The no-death ideal goal
- Anything in "If it doesn't learn" — only relevant once v1.0.0 has actually run
