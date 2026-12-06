# Plan

Rough, and expected to change.

## Goal

- Clear the game on **Lunatic**, on one credit.
- Character: **Reimu A**, fixed for now.

## Main decisions

- **Train on the real game from the start, with no simulator.** A simulator score can keep rising while real performance stays flat, and even small errors in a copy of the engine can be exploited by the policy.
- Read state from game memory, not from pixels.
- Evaluate on the real game, and rank checkpoints by those results.
- Measure before optimizing. Start with Python stepping the game, and only move the rollout into C if measurements show Python is the bottleneck.
- A simulator only comes back if measured real-game speed turns out to be the blocker, and then only for cheap early training.

## Phases

| Phase | What we build | Done when | Status |
|---|---|---|---|
| 0. Connection | SSH, desktop helper, notes site | The Mac can launch, screenshot and close the game | Done |
| 1. Map the game | Ghidra dump. Find input, main loop, frame limiter, rendering, reset, and player, bullet, laser, enemy and item data | A script reads live values that match what's on screen | Next |
| 2. Hook | A 32-bit DLL that controls inputs, frame stepping, speed and resets | Inputs move the player correctly, multiple copies run for an hour without crashing, and frames per second is measured | |
| 3. Environment | Python interface, observations, rewards, and logs Claude can read | A random policy plays thousands of episodes with no crashes or bad data | |
| 4. First learning test | PPO and a separate evaluation game | A policy clearly beats a random one and one that stands still on a short Lunatic segment, across several seeds | |
| 5. Climb the game | Stage 1, then each later stage, starting from the last good policy | Each stage clears reliably, then a full one-credit clear | |

Phases 2 and 4 are the main checkpoints. If speed is too low in phase 2, fix that before building more. If nothing learns in phase 4, find out why before going further.

## Things to avoid

- Adding shooting as a small bonus on top of survival. The policy can learn to survive and ignore it, so damage has to be a main part of the reward.
- Spending training time replaying segments that are already solved. Start episodes as close as possible to the part being trained.
- Assuming normalized observations or other settings are safe without testing on the real game.

## Risks

- **Speed:** expected to be fast, but **unknown** until measured in phase 2. The CPU has 12 cores, which probably limits how many copies can run.
- **Learning on Lunatic only:** there is no easier difficulty to show early progress, so phase 4 needs measures that move before clears happen, such as survival time and damage dealt.
- **Lasers and items:** these may matter from the first stages, so the observation design should plan for them from the start. **Unknown** until phase 1.
- **Real-game training is unproven here:** phase 4 exists to test this before building on it.
