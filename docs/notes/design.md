# Environment and training design (v1.0.0)

!!! note "A record of early decisions"
    Written between December 6 and 21, 2026, mostly before training started, and kept to show what was decided and why. Everything here was since built, changed or dropped. The network now has 950 inputs and trains on 27 sections of all six stages. For today's state see [Where it is now](../now.md), [How it works](../how-it-works.md), [What's next](../next.md) and the [log](../log/index.md).

Agreed on 2026-12-16. Choices marked **Decided** were agreed in discussion; numbers such as reward sizes and buffer lengths are starting values, to tune once training runs.

## What's already decided

- PPO, in PyTorch on the GPU. Each game copy runs the network itself, in C inside the hook, and collects its own training data. New weights go out to the copies after each update.
- One network for all sections, two hidden layers of 128 units, with separate action and value networks (the layout already speed-tested).
- Actions: 8 directions or stay, focus on or off: 18 actions. Shooting is always held. There is no bomb action.
- Stage 1 Lunatic Reimu A, in four sections (opening enemies, midboss, second stretch of enemies, boss). Every episode ends at the first death.
- Damage is a main part of the reward, not a small bonus. No recordings of human play.
- No cheats during training episodes or evaluation. Invincibility is only for setup passes, never while the AI's steps are recorded.

## 1. When the AI decides

**Decided: every 2 frames, with the action held for both.** The alternatives considered:

- Every frame: the most precise dodging, and it's what the speed test measured (119,000 frames/s with 12 copies and `nosound`). But the AI has to connect a death to moves made 30 to 60 decisions earlier.
- Every 2 frames (chosen): half as many decisions per second of play, so deaths are connected to moves half as many decisions back, and the network costs half as much per frame. The player moves only a few units a frame (exact speeds not measured yet), so holding an action for 2 frames should lose little precision. Deciding every 2 frames is common in this kind of training.
- Either way it's one setting in the hook, so it can be changed later. The discount ended up at 0.995 per decision.

## 2. What the AI sees

All positions relative to the player, scaled to about -1 to 1. One input vector, about 600 numbers, built in C each decision.

| Group | Contents | Size |
|---|---|---|
| Player | position in the play area, focus, invincibility frames left, state, power | about 8 |
| Section | which of the 4 sections, one-hot; frames since the section started | 5 |
| Bullets | the 64 most threatening: position, velocity, hitbox radius, and a present/absent flag; ranked by how soon each comes closest to the player, empty slots zeroed | 64 × 6 |
| Bullet summary | every bullet, counted by direction (8) and distance band (3) | 24 |
| Lasers | the nearest 8: position, angle, length, width, and a present flag | 8 × 6 |
| Enemies | the nearest 16: position, HP as a fraction of max, a present flag, and velocity (added 2026-12-18; a velocity over 16 pixels a frame counts as 0, see the map) | 16 × 6 |
| Boss | present, position, HP left in this phase as a fraction, phase time left, spell card or not, invulnerable or not, a phase-active flag, and velocity (added 2026-12-18) | 10 |
| Items | the nearest 8: position and a present flag | 8 × 3 |
| Look-ahead | see below | 18 |
| Danger flags (2026-12-20) | per move, 1 if its look-ahead shows a hit within 2, 4 or 8 frames; after the items | 54 |

**Decided: bullets are seen three ways, together the baseline.**

- **Look-ahead values, from every bullet and every enemy body:** for each of the 18 actions, how many frames (up to about 30) the player could keep making that move before touching a bullet, an enemy or a laser, if bullets and enemies kept going straight. Enemy bodies were added on 2026-12-18, after about half of the trained network's deaths turned out to be contact with an enemy or the boss. At the same time the touch test became the game's own: distance² < player radius² + radius², with circle bullets' radius scaled by `+0x13bc`. It had used distance < player radius + radius, which is larger. The older inputs stay available as the setting `OBS_LEGACY` (589 inputs), for evaluating networks trained on them. Expected to help learning the most, because they hand the network the answer to "which moves are safe" instead of making it work that out from deaths.
  - **Bullet paths follow the game's own movement rules (2026-12-18, later that day):** the spawn phase (half speed, harmless until timer 8, 1.5 × on the frame it switches, tested at both points that frame), the burst (effect `0x1`) and the turn (effect `0x8`); see the [map](th14-map.md#bullet-states-and-spawning). Bullets that are spawning, or hit the player, or fading are handled as the game does: only states 1 and 2 count. Every other bullet still goes straight. All 17 replayable look-ahead misses of the 3,001-update network were then flagged, each with a fully safe move available at the last decision. That is, they became wrong choices. The bullet list's velocity is how far it moves next frame (half while spawning).
  - **Danger flags (2026-12-20):** 3 more inputs per move, 1 if holding it hits within 2, 4 or 8
    frames, worked out from the look-ahead values. The look-ahead's frames / 30 put "hit in 2 frames"
    (0.067) close to "hit in 6" (0.2), and every death left in Stage 1 run 6's final evaluation was a
    move shown hitting within 2 frames (before the next decision can change anything) while other
    moves were clear. Information only. 677 inputs; networks from 2026-12-18 to 2026-12-20 (623,
    run 6 and earlier) get theirs back with the setting `OBS_NO_DANGER`, chosen by `evaluate.py`
    from the network's input count.
  - **Limits:** bullets fired during the 30 frames can't be seen (true of any look-ahead); effects other than `0x1` and `0x8` (about 3% of Stage 1's velocity changes) and lasers' movement are not modelled; rate pointers are assumed normal.
  - **Cost:** the first version cost 35% of training speed, almost all from fetching each bullet's position once per action and frame in the midboss section (profiled). Working each bullet's positions out once, then testing the 18 actions against them, brought it to within noise of the version without paths (125 rounds in 2.5 minutes with 8 copies, against 125).
- **The 64 most threatening bullets,** for exact positions: threading tight gaps, and correcting where look-ahead is wrong. Ranking by threat instead of distance costs nothing extra, and keeps fast bullets that are still far away.
- **A count of every bullet** by direction and distance band, so a dense wall past the 64th bullet isn't invisible. Expected to matter least; cheap insurance.

**Why not every bullet as its own input:** a plain network needs a fixed number of inputs, and the game has room for 2,001 bullets (818 seen at once in Stage 1), so it would mean about 12,000 inputs, mostly zeros. The network would also have to learn the same rule separately for every slot. Running a small network on each bullet and pooling the results sees every bullet properly, but costs CPU per bullet on every decision; it stays an upgrade if the AI plateaus because it can't see enough.

**Where the cost lands:** the network runs on the CPU, inside every game copy, for every decision; the GPU only learns. So more inputs cost frames per second as well as training time. Measured so far, inputs are cheap: adding a 576-cell grid to the 406-input test network slowed one copy by about 5 more percentage points (-34% to -39%, at 256 units).

Look-ahead, the summary and the bullet count are all built as settings, so the comparison round planned for after v1.0.0 needs no new code.

Lives aren't an input, since every episode ends at the first death. The bomb count is logged to confirm no bombs are used, but isn't an input.

## 3. Rewards

**Decided 2026-12-16,** after discussion and an independent review. Sizes are set from step 1's measurements (damage available per section, a scripted player's damage rate) and shown before training.

| | Enemy sections (1, 3) | Midboss and boss (2, 4) |
|---|---|---|
| Damage dealt | yes, the main reward | yes, the main reward |
| Survival, per frame | yes | **no** |
| Phase beaten | — | a bonus, bigger the more of the phase's time limit is left |
| Phase survived to its timeout | — | small, **spell cards only**, and never more than beating the phase at its last moment |
| Death | a penalty, starting at about 10-20 seconds' worth of damage | the same |
| Power increase | small: full power worth about 10 seconds of survival | the same |
| Section clear | none: the episode is cut off, and the network's own value estimate stands in for the rest | a bonus for beating the boss, which really ends the stage |

**Starting sizes, agreed 2026-12-16** from the step 1 measurements (scripted player, see the log):

| Part | Enemy sections (1, 3) | Midboss (2) | Boss (4) |
|---|---|---|---|
| Damage | damage / 100: about 65-100 per section | about 160 | about 450 |
| Survival | 0.01 per frame, about 24 per section | — | — |
| Phase beaten | — | 5, plus up to 10 for the share of the time limit left | the same |
| Spell card survived to its timeout | — | 3 | the same |
| Death | -34 (15 s at this section's measured damage rate, 3.8 a frame) | -200 (was -100 until 2026-12-18) | -200 (was -100) |
| Power | 0.02 per unit (power 100 to 400): full power worth 6, Stage 1 gives about 2-3.5 | the same | the same |
| Beating the boss | — | — | +20 |

Resulting shares: damage about 80% of the reward in the enemy sections and 85-90% in the boss fights; survival about 20% in the enemy sections; bonuses about 10% in the boss fights; power 1-4%. All starting values, to tune from the death, damage and clear-rate curves.

**Why the boss sections differ:** the damage needed to beat a boss is the same however fast it's done (about 43,000 for the Stage 1 boss), so a per-frame survival reward there would pay the AI to deal damage slowly and finish each phase just before its time runs out. The enemy sections run on the stage's own clock, so they can't be stretched. The bonuses keep the order: beat a phase fast > beat it slowly > survive a spell card's timeout > die. A non-spell that times out isn't paid, since it means the AI didn't deal enough damage.

**Why death is enough to keep it alive in boss fights:** death ends the episode, so it costs the penalty plus every reward the AI would have earned within the time it looks ahead. A penalty too small invites trading lives for damage; too large, and early training can settle on hiding and letting phases time out. So it starts at 10-20 seconds of damage, and the damage and survival curves decide whether it moves.

**Raised to -200 for the midboss and the boss on 2026-12-18.** In the first run's training data, boss fights got shorter after update 1,500 (3,025 frames on average, down to about 2,650) while deaths per episode rose (0.10, up to 0.17), and the return stayed at about 440: risk paid for itself in speed. -200 makes that trade lose, while staying under half a fight's return, so letting phases time out still shouldn't pay. Watched: fight length and timeouts alongside deaths.

**Why power is rewarded:** in section training, power the AI collects in one section doesn't carry into the next (later sections start from snapshots), so the indirect value of power (more damage later) nearly disappears. In a real run, low power weakens every boss. The reward only counts increases, so it can't be farmed. Setting power to a realistic range per section stays a fallback only, not the default.

**The damage signal:** the enemy manager's per-frame counters `+0x24` plus `+0x28`. **Checked live** (see the log): they match the boss's own damage total within 0-3% and count before the spell-card 1/7 reduction. They also count damage that removes no HP, so **the reward ignores them while a boss is present and invulnerable (`+0x51e0` above 0) or has no active phase** (entry, dialogue, after its last phase). Still unchecked: a timeout frame.

**Not rewarded:** score, graze, point items, and life and bomb pieces.

**Training settings tied to the rewards:**
- **Section ends are cut-offs, not game over.** At the end of sections 1 to 3, learning uses the value network's estimate of what comes next, not zero. Only a death or beating the boss ends an episode for real. Treating a cut-off as the end would teach the AI that nothing comes after it.
- **Discount 0.995 per decision** (about 7 seconds ahead at 30 decisions a second; 0.997 is the next to try), with GAE λ about 0.95.
- **The learning signal is scaled per section,** so the boss sections' bigger, noisier rewards don't drown out the enemy sections. Rewards are never clipped, since that would destroy the ratios designed here.
- **Every reward part is logged per section,** so one part swamping the others shows up.

## 4. Episodes and sections

| Section | Ends (clear) | Time limit |
|---|---|---|
| 1. Opening enemies | boss pointer becomes nonzero | none needed |
| 2. Midboss | boss pointer back to 0 | none needed; the midboss leaves after its time limit |
| 3. Second stretch | the boss dialogue starts (`[0x4db550] + 0x194` nonzero; since 2026-12-18) | game frame 8,000 as a safety net, logged if reached |
| 4. Boss | boss pointer back to 0 after the last phase | none needed; every phase has a time limit |

Every section also ends at the first death (player state 4). The game itself guarantees each section ends, so no extra time limits are needed.

**Section 3 used to end at game frame 5,400,** set from the first probe runs. But the stage clock waits for the midboss, so the stretch is about the same length whenever the midboss leaves, and a fixed end cut it short by a different amount each time. Training's setup passes usually let the midboss time out, so its section 3 episodes lasted 130 to 680 frames (337 on average in the first run) of a stretch about 1,560 long. The rest was trained in no section. When the midboss left after about frame 5,340, the setup pass couldn't even save all its snapshots (seen in an evaluation with seed 1006). With the dialogue as the end, evaluated section 3 episodes lasted 1,500 to 1,660 frames whether the midboss left at frame 3,864 or 4,903.

**Built in `native/episode.c` (2026-12-16)** and checked with full-stage runs: see the log. Details settled while building:

- Damage is masked whenever a boss is present and either invulnerable or between phases. That includes its entrance, so damage to fairies on those frames is masked too (56 points once in a checked run). Small enough to leave.
- Section 3's cut-off makes it short when the midboss is beaten fast: 546 frames in one run, 1,537 when its first phase timed out.
- The boss section's episode starts once the dialogue is over and the first phase is running.
- The +20 for beating the boss is paid when the boss leaves, if its last phase ended by damage rather than by timeout.

**Starts:**

- **Section 1:** a restart, then a short warm-up of 0 to 60 frames of random safe movement, as the plan says. The warm-up isn't recorded.
- **Sections 2 to 4:** each from its own snapshots. **Decided: an invincible scripted setup pass.** At the start of each run, each copy plays Stage 1 once with invincibility on and simple scripted movement (varied by seed), and saves 4 snapshots per section start, a few seconds apart. Invincibility is switched off before any recorded step. Downside: the AI starts each later section with whatever power the scripted pass collected, not what it would have itself. Later, snapshots can be taken from the AI's own runs instead, as the plan says. **If that doesn't work out, the fallback is setting power to a realistic range for each section** before saving, a memory edit to the start state only (decided 2026-12-16).
- **Variety:** the game's random number state is reseeded from the hook's own random numbers after each restore, so the same snapshot doesn't replay the same bullets. **Checked with traces (2026-12-16):** the same seed replays identically, different seeds give different bullets in 82-94% of frames, and the game stays stable.
- **Snapshot slots:** 16 per copy, of which 12 are used (4 per section for sections 2 to 4).

**Decided 2026-12-16, for building:**

- **Section 1 also starts from snapshots** saved at the stage start during the setup pass, then the 0-60 frame warm-up. A restore takes about 1.5 ms against about 35 ms for a restart. Evaluation still starts section 1 from a true restart.
- **The setup pass is played by the random AI with invincibility on**, using the play-through test mode, which reached every section and beat every phase in its first run (power about 1.8 at the boss, against 1.9-2.4 for the scripted tracking player). Each copy uses its own seed. 4 snapshots per section, at 0, 20, 40 and 60 frames after the section starts: all 16 slots. Invincibility becomes reversible (the patch puts the original byte back) and is off for every recorded step.
- **3 copies per section, fixed**, for the first runs. Shifting copies toward the hardest section comes later, from clear rates. (Replaces the rotation below for now.)
- **The episode loop runs in the hook:** end, restore a random snapshot of the copy's section, reseed the gameplay random number (`0x4db510`), warm up (section 1 only), start. No round trip to Python.

**Which section a copy plays:** switching to a different snapshot costs a full 20-25 ms copy, while restoring the same one again costs about 1.5 ms. So each copy stays on one section for a block of about 50 episodes before switching, picking a random snapshot within its section each episode (only the pages that differ get copied, so this stays cheap; to measure). To start with, every section gets an equal share of copies. Later, weight toward the sections with the lowest clear rate.

## 5. Moving data between the hook and Python

- **Each copy writes its steps to its own shared-memory buffer:** input vector, action, the action's probability, the value estimate, reward, and whether the episode ended. About 2.5 KB per step.
- **Decided: synchronous updates first.** Each copy collects a fixed number of steps (about 4,096), then pauses between frames until new weights arrive. Python waits for all 12 copies, runs the PPO update on the GPU (about 50,000 steps per update), writes the new weights and a version number to shared memory, and every copy picks them up and continues. Simple and exactly on-policy. Downside: the copies sit idle during each GPU update. If that turns out to be large, switch to letting copies keep playing on the previous weights, which PPO's clipping tolerates for one update.
- **Weights:** one shared block, about 100 KB for a 128-unit network, with a version number written last, so a copy never reads half-written weights.
- **Action sampling** uses the hook's own random numbers, never the game's.
- **Python 3.12 with GPU PyTorch,** in a virtual environment inside the project folder. Not installed yet.

## 6. What every run records

Survival time, damage dealt and clear rate per section, over the whole run, plus how long each GPU update takes and how long the copies wait for it. The first runs set how long a training run needs before learning shows, which sizes the comparison round below.

## 7. Evaluation

- A separate game copy, playing the most likely action (no exploration), on checkpoints saved regularly.
- Section 1 from a true stage start with no warm-up, as the real run will be. Sections 2 to 4 from evaluation snapshots that are never used in training.
- Measured per section: clear rate, frames survived, damage dealt, deaths. The same tests run on the three baselines (random, standing still, a simple hand-written dodger).
- Done when the AI clearly beats all three baselines in every section, across several seeds.

## 8. Order of building

1. Install Python and PyTorch; check the C network matches PyTorch exactly.
2. Inputs and rewards in C. Check the damage counters live and the input vector against screenshots.
3. Section boundaries, setup passes and per-section snapshots; reseeding checked with a trace.
4. Shared-memory step buffers and weights; a random policy for thousands of episodes with no crashes and nothing out of range.
5. PPO in Python; the baselines; evaluation.
6. A short training run on section 1 alone, then all four.

## After v1.0.0: a comparison round

**Decided:** v1.0.0 trains the baseline only. Without knowing how long a run needs before learning shows (an hour or more is plausible), a round of about 30 runs could take days, and comparing variants only helps once the baseline learns at all. Planned for a later version, sized from v1.0.0's learning curves:

- One baseline and one change at a time, at least 3 seeds each, on section 1, with the top few also on the boss section. Then combine the winners and check them together.
- Candidates: look-ahead off, danger grid added, deciding every 1, 2 or 4 frames, 32, 64 or 128 bullets, ranking by threat or distance, summary off, 128 or 256 units, input scaling on or off.

**Risk accepted:** if the baseline doesn't learn, there's no comparison to say which part is at fault. The plan's rule covers it: check the inputs, rewards and speed first.

## Not in v1.0.0

Danger grids, bigger networks, playing on after a death, taking snapshots from the AI's own runs, and the comparison round above.
