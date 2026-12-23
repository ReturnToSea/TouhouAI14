# TouhouAI14

An AI that plays Touhou 14. The goal is a Lunatic one-credit clear with no bombs, as Reimu A, training on the real game with no simulator. Ideally it's also a no-death clear. Follows an earlier Touhou 7 project: https://returntosea.github.io/touhouAI/ (source: https://github.com/ReturnToSea/touhouAI).

## Setup
- Everything happens on one PC: source code, git history, Claude Code, static reverse engineering, running the game, the hook, and GPU training. There's no second machine in the loop.
- This repo is cloned at `Documents\GitHub\TouhouAI14`.
- `Desktop\Touhou Ai\Touhou 14 - Double-Dealing Character` is the working copy of the game, and may be modified. `Desktop\Touhou Ai\TouhouAI14(backup)` is a clean backup: never modify it.

## Rules
- Before writing any code, discuss the plan with the user and get their agreement.
- Keep work inside the project folder. Ask before doing anything outside it or anything destructive.
- Never commit game files. Local copies go in `game/`, which is gitignored.
- Launch the game and take screenshots through `tools/pc/desktop.ps1`. It runs each job with its own status and log files in `runs/`, so a job survives past the command that started it, or past this session restarting.
- Never hard-code a username or private path in a committed file. Scripts get the home folder at run time.
- Check any game optimization with a trace (`tools/pc/compare_traces.py`), and count real game frames rather than updates. See `docs/notes/hook.md`.
- Runs must keep going even if this terminal session or Claude Code itself restarts, and must save logs, metrics and status to files Claude can read.

## Where to look
- Version checklist toward the next release: `PLAN.md`. Full reasoning, decisions and risks: `docs/notes/plan.md`. Latest work: `docs/log/`, one page per day.
- Hook and tools: `docs/notes/hook.md`. Game addresses: `docs/notes/th14-map.md`.

## Notes site
- `docs/` publishes to a public GitHub Pages site. Add to the log as part of each piece of work (`docs/log/YYYY-MM-DD.md`, newest entry first; a new day also goes in `docs/log/index.md` and the menu in `mkdocs.yml`), and give long-lived topics a file in `docs/notes/`.
- Favor information over formatting: what was done and why, exact details, failures, and whether each claim is verified, assumed or unknown.
- This project stands alone, so don't mention earlier projects in the docs.
- Keep out IPs, usernames, connection and login details, router details, game files and extracted game data.
