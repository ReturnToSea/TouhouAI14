# TouhouAI14

An AI that plays Touhou 14. Follows an earlier Touhou 7 project: https://returntosea.github.io/touhouAI/ (source: https://github.com/ReturnToSea/touhouAI).

## Setup
- The Mac is home: source code, git history, Claude, static reverse engineering, quick tests, and copies of logs and chosen checkpoints.
- The Windows PC is a worker: runs the game, hook, live debugging and GPU training. Its clone of this repo is at `Documents\GitHub\TouhouAI14`. Never edit code there. It should hold nothing that can't be recreated, apart from run output not yet copied back.
- The training loop stays entirely on the PC. The Mac sends commands and reads results; it is never in the per-frame loop.
- Claude reaches the PC with `ssh pc`. The connection details and key are in `~/.ssh/config` on the Mac, not in this repo, because the repo is public.

## Rules
- Before writing any code, discuss the plan with the user and get their agreement.
- Keep PC work inside the project folder. Ask before doing anything outside it or anything destructive.
- Never commit game files. Local copies go in `game/`, which is gitignored.
- On the PC, `Desktop\Touhou Ai\Touhou 14 - Double-Dealing Character` is the working copy of the game and may be modified. `Desktop\Touhou Ai\TouhouAI14(backup)` is the clean backup: never modify it.
- SSH sessions can't reliably launch the game or take screenshots. Those need a helper that runs commands in the logged-in desktop session (not built yet).
- Runs must keep going if SSH disconnects, and must save logs, metrics and status to files Claude can read.

## Notes site
- `docs/` publishes to a public GitHub Pages site. Add to `docs/log.md` as part of each piece of work, and give long-lived topics a file in `docs/notes/`.
- Favor information over formatting: what was done and why, exact details, failures, and whether each claim is verified, assumed or unknown.
- This project stands alone, so don't mention earlier projects in the docs.
- Keep out IPs, usernames, connection and login details, router details, game files and extracted game data.
