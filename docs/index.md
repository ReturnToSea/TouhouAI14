# TouhouAI14 notes

Working notes for an AI that plays Touhou 14 (Double Dealing Character). These are rough and will change a lot. The focus is on recording information, and the formatting can come later.

## Status

- **Stage:** setting up. There is no hook or AI code yet.
- **Working:** the Mac can launch, screenshot and close the game on the training PC, with no clicks needed at the PC.
- **Goal:** Lunatic clear on one credit with no bombs, as Reimu A, training on the real game with no simulator. See the [Plan](notes/plan.md).
- **Working:** a hook that can run several copies, and start and control a game with no one at the PC, even with no window focus.
- **Speed so far, with 12 copies:** about 124,000 real frames per second with no AI, and about 104,000 with a 128-unit network deciding every frame. Learning isn't included.
- **Restarts:** about 36 ms at full speed.
- **Accuracy:** full-speed runs matched normal-speed runs exactly on Stage 1, for every frame compared.
- **Next:** design the environment and first training run. See the [Plan](notes/plan.md) and [Hook design](notes/hook.md).

## Where things are

- [Log](log.md): dated journal, newest first. Everything goes here first.
- [Plan](notes/plan.md): goal, decisions, phases and risks.
- [Hook design](notes/hook.md): how the game gets controlled.
- [Setup](notes/setup.md): how the Mac and PC work together, and why.
- [TH14 reverse engineering](notes/th14-re.md): what we know about the game files.
- [Memory and code map](notes/th14-map.md): addresses and data layouts found so far.

## How to read these notes

Claims are marked where it matters:

- **Verified:** tested or measured, with how.
- **Assumed:** believed but not tested.
- **Unknown:** still an open question.
