# TouhouAI14

An AI that plays Touhou 14. Follows an earlier Touhou 7 project: https://returntosea.github.io/touhouAI/ (source: https://github.com/ReturnToSea/touhouAI).

## Setup
- The Mac is home: source code, git history, Claude, static reverse engineering, quick tests, and copies of logs and chosen checkpoints.
- The Windows PC is a worker: runs the game, hook, live debugging and GPU training. Never edit code there. It should hold nothing that can't be recreated, apart from run output not yet copied back.
- The training loop stays entirely on the PC. The Mac sends commands and reads results; it is never in the per-frame loop.
- Claude reaches the PC over SSH on the home network, using the key `~/.ssh/touhou_pc`. SSH setup is in progress.

## Rules
- Keep PC work inside the project folder. Ask before doing anything outside it or anything destructive.
- Never commit game files. Local copies go in `game/`, which is gitignored.
- SSH sessions can't reliably launch the game or take screenshots. Those need a helper that runs commands in the logged-in desktop session (not built yet).
- Runs must keep going if SSH disconnects, and must save logs, metrics and status to files Claude can read.
