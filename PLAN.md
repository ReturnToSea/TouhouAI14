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
- [x] **Boss phases mapped against real memory** (2026-12-16, a probe during a trace): one enemy for the whole fight, pointed to by enemy manager `+0x5c`; each life bar is a non-spell plus a spell card, split by an HP threshold in a phase table at enemy `+0x525c`; a phase also ends when its timer reaches its limit, which sets a flag (`0x1000000` at `+0x5244`) so timeouts can be told apart from clears; **spell cards take exactly 1/7 of the damage** (measured ratio 7.0), so a reward based on HP lost needs correcting, or should use damage dealt instead. Details in the log and `docs/notes/th14-map.md`
- [ ] **Which fight is "section 2" — needs a decision.** The real Stage 1 midboss is at game frames 2,490 to 3,865, inside section 1, with no dialogue. The dialogue that section 2 starts after comes before the **stage boss** (two life bars, four phases), so the plan's "midboss" section is actually the boss fight
- [ ] A phase cleared by damage (not by time) hasn't been seen yet; the probe's random player timed out every phase. Check that the threshold path behaves as read before relying on it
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
- [x] **Boss identification, phases and spell-card timing** — see the boss phases item above
- [ ] Other laser types (infinite, beam, curved) and item type meanings checked — not confirmed either way yet for what appears in sections 1-2; check during trace coverage

**Section boundary, resolved 2026-12-16:** there's a dialogue scene before Stage 1's midboss (confirmed visually with a screenshot — portraits and a text box, not just a quiet patch of gameplay). How long it takes to get through it depends on input (tapping vs. holding), so the section cutoff has to land safely *before* it starts, not try to include or skip past it. Two traces with different input patterns both entered the frozen dialogue window by game_frame ~5700–6350, so **the first section ends at a fixed game-frame count safely before that, with margin** — candidate around game_frame 5000, to be set precisely when the episode-end logic is actually built. This keeps the first section as pure, deterministic enemy-dodging content.

### Starting points: in-process memory snapshot/restore

Decided 2026-12-16, after checking the earlier Touhou 7 project (`github.com/ReturnToSea/touhouAI`): it uses exactly this approach as its default reset, alongside a separate engine-level "hard reset" for full stage replays. We're adopting the same two-tier design, since this needs to work at any depth in the game, not just Stage 1 — replaying from scratch every episode gets more expensive the deeper a section starts, which defeats the point of section training.

- [x] **Pointer stability checked directly.** Read the player/bullet/enemy/laser/item manager pointers in a live hooked game: identical addresses after 6,000 frames of real play within one process. After a mode-10 restart, every pointer except the enemy manager changed. **Conclusion: a snapshot is only valid for the exact process it was taken from, and only as long as that process never calls an engine restart afterward.** This matches the earlier project's split between its two reset types.
- [x] **Checked which parts of game state are fixed vs. dynamically allocated, by reading the decompiled constructor code directly** (`runs/th14_re/decomp_all.c`), not just sampling live addresses:
    - **Fixed, one allocation each — trivial to snapshot with a plain `memcpy`:** the bullet pool (one `0x9bf6d0`-byte allocation, 2,001 slots of 5,108 bytes each), the item array (4,696 slots, already known), the spell-card object (192 bytes, one persistent singleton reused across every card — its `0x7c` active flag and bonus just toggle in place), and every manager singleton (player, bullet/enemy/laser/item managers are all small, created once).
    - **Dynamically allocated, one call per object — the real complication:** individual enemies (`0x530c` bytes each, allocated and freed one at a time as they spawn and die). **Lasers too, now confirmed:** `0x43a750` allocates each one separately (`0x14d0`, `0x14f0`, `0x1a78` or `0x1ee4` bytes by type), and `0x43a570` deletes them. There are about 130 allocation sites in all, including what look like script contexts (`0x11e0`, `0x11c4`), animation objects (`0x5cc`) and many 0x28-byte list nodes.
- [x] ~~Snapshot/restore dynamic objects by address~~ — **rejected 2026-12-16, found broken before any code was written.** The idea was to record (address, bytes) for whatever was alive at snapshot time and write them back on reset, on the grounds that the hook runs before the game frees anything each frame. That's true within one frame, not across an episode of thousands. **Verified in the decompiled code:** the enemy manager's per-frame update, `FUN_00422970`, walks the enemy list and deletes any enemy flagged as killed (`+0x5244` bit `0x2000000`) or whose script has finished, through entry `+0x14` of `EnemyInf::vftable` (read from the exe: `0x421850`), which ends in `free(this)`. A snapshotted enemy that dies mid-episode is freed, its memory can be reused by a new object, and writing its old bytes back would corrupt that object and the enemy list. It would also miss the lasers, script contexts and other per-object allocations above.
- [x] **Replacement design, agreed 2026-12-16: whole-heap region.** Route every allocation the game makes into one region the hook reserves at launch, before the game allocates anything. A snapshot is the used part of that region plus the game's writable globals (`.data`, `0x4cf000`, `0x2fd6c` bytes, about 196 KB). Every pointer stays valid because everything sits at the same address, and the allocator's own bookkeeping lives inside the region, so it rolls back too. A restore copies back only the pages written since (Windows write-watch on the region), not the whole thing.
    - **How to intercept, verified from the imports:** the game's allocator (`FUN_004854af`) is a thin wrapper over the statically linked C runtime's `_malloc` (`0x485540`), with `free` at `0x4854fe` and `_realloc` at `0x494e68`. Every runtime allocation path ends in kernel32's `HeapAlloc`, `HeapFree`, `HeapReAlloc` and `HeapSize`, which `th14.exe` imports, so they can be replaced in the import table the same way `CreateMutexA` already is, without patching game code.
    - **Known risk, not yet measured:** anything outside the game's own memory, such as textures (D3DX), sound buffers or open files, being created or freed between a snapshot and its restore. The game's struct would then point at an outside object that no longer exists, or the outside object would leak.
- [x] **Measured before building** (2026-12-16, full-game invincible trace, gameplay verified identical): **one heap**, 62 to 82 MB live during play, **97.2 MB peak** since launch. Allocations are rare (0.03 to 0.41 per frame on average, 4,754 at most in one frame). Texture loads, file opens and new threads happen **only in the first frames of each stage**. Within a stage there's only an occasional `ReadFile` on an already-open file, probably music. Not visible to the measurement: D3D device textures and DirectSound buffers. Full results are in `docs/log.md`
- [x] **Region allocator and snapshot/restore built and verified** (2026-12-16, `native/region.c`). 256 MB region; a snapshot copies the region up to its highest-ever use (25,052 pages, 98 MB) plus `.data`, leaving the game's 13 locks and their 13 hold-count bytes (`0x4f56d0` to `0x4f5814`) out of restores. Verified with traces: Stage 1 at frame 2,000 (4 replays), Stage 4 at frame 110,000 across a full-game run (4 replays), and the **Stage 1 boss's first non-spell at frame 10,500 (100 replays)** (earlier written as "midboss": see the correction below). Every replay identical to the first pass in every field, and every run as played identical to the no-snapshot full-game trace. 300 engine restarts on the region: all fine, region use back to 70.1 MB after them (no creep), highest ever 102.6 MB
- [x] **Measured restore cost:** save about 17-21 ms; restoring the same snapshot again copies only pages written since, **1,570 pages (6.1 MB) and 1.5 ms on average for a 2,000-frame boss episode**; a full restore (switching to a different snapshot) 20-25 ms
- [x] **Snapshots need the `nosound` launch option, and refuse to run without it.** With sound on, the Stage 4 test crashed (twice, deterministically at trace frame 111,344 on a later replay): the game reloads sound-effect DirectSound buffers mid-stage, and a restore points it back at a released one. `nosound` makes `DirectSoundCreate8` report no driver, so no sound object ever exists, and the hook empties the game's sound command queue each frame, because stage loading waits for it to empty. **Verified:** a full-game `nosound` trace is identical to the normal one, and 20% faster (20.1 s against 25-26 s). Turning only the music setting off was tried first and didn't fix it
- [ ] **Switching between snapshots is a full 20-25 ms copy.** With several snapshots per section picked at random, most episodes would pay that. Measure real episode lengths first, then decide whether to cache which pages differ between each pair of snapshots
- [ ] Python-triggered take/restore (`snap_request`) is built but untested. Training will call snapshots from the C episode logic instead, so test whichever path training uses
- [ ] Snapshots in draw mode are untested. All tests ran with no drawing, and D3D objects created through the device (not visible to the heap measurement) could behave like the sound buffers did. Evaluation videos should use a normal launch without snapshots until checked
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
