# Hook design

**Status: launching, commands, inputs, speed modes, restarts, traces, profiling and a test network are built and tested.** Results are in the [log](../log/index.md). What's left is listed in the [Plan](plan.md).

## How to use it

Run from a PowerShell session on the PC, in the repo folder:

```
native\build.bat
& tools\pc\desktop.ps1 -Action start -Job NAME -Exe <repo>\native\build\launch.exe -Cwd <repo> -ArgLine '"<game>\th14.exe" "<repo>\native\build\th14hook.dll" "<repo>\runs\NAME\hook.log"'
& tools\pc\desktop.ps1 -Action logs -Job NAME
```

After the log path, `-ArgLine` can add `mute` (silence this copy's audio) and `nosound` (no sound device, which snapshots need). Training copies use both. Neither affects anything outside that game process.

Wait about 8 seconds after launching before running the menu script. One run that started it after 2 seconds missed the difficulty screen's inputs.

Use the call operator (`&`) and a single-quoted `-ArgLine`, not `powershell -File`: going through a second `powershell.exe` re-parses the arguments and mangles embedded quotes. **Verified** directly, without the game, by starting a job with quoted arguments and reading them back from its log.

The launcher's output gives the game's process ID. Pass that to the control script, run through the helper:

```
python tools\pc\th14_control.py --pid PID ping
python tools\pc\th14_control.py --pid PID run "tap z; wait 90; tap down; tap down; wait 30; tap z; wait 120; tap z; wait 90; tap z"
```

That second command is the script for starting Lunatic Reimu A from the rank screen's default of Normal, after one `tap z` at the title.

## What we checked first

- `th14.exe` has a fixed load address (`0x400000`, no ASLR), so addresses are the same every run. **Verified from the file.**
- The input function `0x401cd0` is called from exactly one place in normal play, `0x4448c8`. **Verified from the disassembly.**
- Its first bytes are `55 8b ec 81 ec 04 01 00 00`, with room for a 5-byte jump. **Verified from the file.**
- Visual Studio 2022 is on the PC, with the 32-bit compiler (MSVC 14.37) and Windows SDK 10.0.22621. CMake isn't, and we don't need it. **Verified on the PC.**
- `CreateMutexA` is called indirectly, through the import table, so it can be replaced there. **Verified:** two copies ran at once.

## Files

| File | Purpose |
|---|---|
| `native/launch.c` | Starts the game suspended and loads the DLL |
| `native/hook.c` | The DLL |
| `native/shared.h` | The layout of memory shared with Python |
| `native/build.bat` | Builds both, using the 32-bit compiler |
| `tools/pc/th14_control.py` | The Python side |

Build output goes in `native/build/`, which git ignores. Everything is plain C, and nothing is added to the game folder.

## Step 2.1: launch and inject

1. `launch.exe` starts `th14.exe` with `CREATE_SUSPENDED`, from the game folder.
2. It loads the DLL using `CreateRemoteThread` and `LoadLibraryA`.
3. The DLL checks that the bytes at every patch point are what we expect. **If they aren't, it logs the problem and changes nothing,** so a different game version can't get patched by mistake.
4. The DLL replaces `CreateMutexA`, so that two copies can run at once.
5. The launcher resumes the game.

The launcher runs through the desktop helper, since the game needs a desktop.

**Test:**

- The game runs normally, and the log shows the DLL loaded with its checks passing.
- Two copies run at once.
- Closing the game cleanly works, and launching normally without the hook still works.

## Step 2.2: command channel

**A block of shared memory for each game copy, using a fixed binary layout.** A named pipe would be simpler at first, but later steps need to pass state every frame at high speed, and building this once saves replacing it.

- Each copy gets a block named `Local\TouhouAI14_<id>`.
- The block holds a version number, a frame counter, a command slot, and later, the game state.
- The DLL checks for commands once per frame, on the game's main thread, so reading and writing game data is safe.

**Limit:** `Local\` names are per session, so Python has to run on the desktop too, through the helper. It can't run directly over SSH. That's fine, since it writes its results to files that Claude can read.

**Test:** Python reads a frame counter that rises at about 60 per second, and sends a ping that comes back. The game's speed doesn't change.

## Step 2.3: inputs

**Change the one call at `0x4448c8` to call our function instead of `0x401cd0`.** Our function:

- **In normal mode,** calls the original function, so the keyboard works as usual.
- **In AI mode,** skips the keyboard, and sets the input the same way the original does: it moves current input to previous, writes the new value to `0x4d6878`, and calls the same helper, `0x407540`, so that held and newly pressed keys keep working.

This keeps the rest of the game unchanged, so game input and replay recording should still work as normal.

**Test, with no one at the PC:**

1. Send timed key presses to go from the title screen to a Lunatic Reimu A game. Confirm with memory and a screenshot.
2. Hold each direction. Confirm that the player moves the right way, and that focus slows it down.
3. Check that the game accepts input while it doesn't have window focus. **Verified:** a copy with no focus ran at 60 frames per second and followed inputs.
4. Switch back to normal mode, and confirm that the keyboard works. **Not tested yet,** because it needs someone at the PC.

## Safety

- **The game's files aren't changed.** Patches only exist in the memory of that one running copy.
- **Saved data:** the game keeps scores and settings in `%APPDATA%\ShanghaiAlice\th14\`. Automated play can change them. The user is fine with this, since these saves don't matter for the project.
- **Defender** may flag the launcher, because it injects code. If it does, we'd add an exclusion for those folders.
- **Crashes:** hook bugs will crash the game. The log gets flushed on every line, so we can see what happened last. If that isn't enough, we'd install `cdb`.

## Added since

All of these go through the same shared memory block.

| Feature | How it works |
|---|---|
| **Speed modes** | The hook replaces the calls to the game's three frame functions, at `0x469a27`, `0x469a45` and `0x469a51`. It can run with no frame limit, with or without drawing |
| **Muting** | Passing `mute` to the launcher mutes that game's audio session only |
| **Invincibility, for setup and tests only** | Makes the player hit function at `0x44f7a0` return at once; setting `invincible` back to 0 restores the game's own first byte (`0x55`). Never on for recorded steps. Checked by `tools/pc/check_invincible.py` |
| **Restarts** | Writes mode 10 to `0x4d964c`, and reports when the new player can move |
| **Traces** | After a restart, sets the random number states, plays fixed inputs, and records each real game frame to a file |
| **Profiler** | Samples the main thread about 500 times a second, and writes where it was running to a file |
| **Optimizations** | Switched on with the `skip` field. Only sound effects are worth using |
| **Test network** | `native/ai.c`. Builds inputs, runs action and value networks, picks a move and stores the step. Its weights are random |
| **Heap region** | `native/region.c`. All the game's heap memory comes from one 256 MB region the hook reserves at launch: the `HeapAlloc`, `HeapFree`, `HeapReAlloc` and `HeapSize` imports are replaced. Blocks have 16-byte headers, free neighbours merge, and the allocator's state sits at the start of the region. If the region fills up, the hook logs it and stops the game. Verified not to change gameplay with full-game traces |
| **Snapshots** | 16 slots. A save copies the region up to its highest-ever use, plus `.data` (`0x4cf000`, `0x2fd6c` bytes). A restore copies `.data` back, except the game's 13 locks and their hold counts (`0x4f56d0` to `0x4f5814`), and copies back the region pages written since (Windows' write-watch), plus any page another thread changed during the last restore, plus, when switching snapshots, the pages where the two differ (worked out once per pair, kept until either is saved again). Only the first restore copies everything. About 103 MB each, so a 32-bit game copy fits 8 at most; training uses 4, the copy's own section. Runs between frames, in the input hook, after the previous input is stored. **Needs `nosound`, and refuses without it.** Python triggers them with `snap_op`, `snap_slot` and `snap_request` (tested by `check_setup.py`); `snap_verify` checks every restore against memory; a trace can test them with `--snap-at`, `--snap-len` and `--snap-repeats` |
| **No sound device** | Launcher option `nosound`. Also patches the two music functions the pause menu calls (`0x44beb0`, position, returns 0; `0x481ee0`, resume, returns at once), which would otherwise read through the missing music object. `DirectSoundCreate8` (imported by ordinal 11) reports no driver, so the game never creates sound objects. The hook empties the game's sound command queue (`0x4f9f00`) each frame, under its lock (`0x4f57d8`), because stage loading waits for it to empty. Verified identical with a full-game trace, and 20% faster. Affects only that game process |
| **Crash log** | A vectored exception handler logs access violations and similar exceptions: address and module, thread, registers, and game addresses on the stack |
| **Heap measurement** | The game's `HeapAlloc`, `HeapFree` and `HeapReAlloc` imports are always replaced with pass-through wrappers that keep live and peak bytes per heap. With `heap_stats` set, a trace also writes `hook.log.heap` (one `HeapRow` per frame) and `hook.log.heapcallers` (allocations by stage, size and return addresses). Stubs count texture loads, file opens and reads, and new threads. Verified not to change gameplay with a full-game trace |

## Tools

| Tool | Purpose |
|---|---|
| `tools/pc/desktop.ps1` | Runs and manages jobs on the PC's desktop ([Setup](setup.md#desktop-helper)) |
| `tools/pc/th14_control.py` | Talks to the hook. Commands: `ping`, `run`, `speedtest`, `restarts`, `trace` (add `--heap` to measure the heap), `profile` |
| `tools/pc/hook_run.sh`, `speedtest.sh`, `bench.sh`, `bench_parallel.sh` | From the early two-machine setup. They no longer run as they are |
| `tools/pc/compare_traces.py` | Compares traces frame by frame. Ignores `rng_a`, which doesn't affect gameplay |
| `tools/pc/profile_report.py` | Summarizes a profile, using the Ghidra function list |
| `tools/train/sections.py`, `choose.py` | The 27 sections, and which one a copy practises next |
| `tools/train/audit.py`, `bullet_rules.py` | Checks the look-ahead against the game ([audit](audit.md)), and the bullet rules in Python |
| `tools/train/check_game_inputs.py` | Checks the network's inputs against game memory in all six stages |
| `tools/train/lookahead_test.py` | Tests a smarter look-ahead on recorded play, with `native/reach.c` |
| `tools/site_media.py` | Cuts this site's clips and pictures from a recorded run |
| `tools/pc/heap_report.py` | Summarizes a heap measurement: size by stage, outside activity, and which game functions allocate during play |
| `tools/pc/speedtest.ps1`, `tools/pc/speed_report.py` | Multi-copy speed test: launches N muted copies, takes each to Stage 1, speeds them up together, then summarizes real frames per second over the seconds when every copy was playing |
| `native/net.c`, `native/net_test.exe` | The policy and value networks, shared by the hook and a test program built with the same flags. The test program runs them on inputs from a file |
| `tools/train/net.py`, `tools/train/check_net.py` | The same networks in PyTorch, the weight block writer (layout in `native/net.h`), and the check that C and PyTorch agree. Run with `.venv\Scripts\python` |
| `native/observe.c` | Builds what the AI sees (layout in `observe.h`); settings through `ai_bullets` and `ai_flags` |
| `native/episode.c` | Rewards and episode ends, read from game memory. Test mode `ai_playthrough` plays the stage through and writes `<log>.rewards`; `ai_decide_every` sets game frames per decision (default 2) |
| `tools/pc/check_episodes.py` | Runs the episode test mode and summarises the rewards file |
| `tools/pc/check_inputs.py`, `tools/pc/draw_inputs.py` | Dump the AI's inputs at chosen frames with screenshots, then draw the inputs onto them for checking |
| `tools/pc/measure_play.py`, `tools/pc/measure_report.py` | Scripted-player measurements: player speeds, damage counters, damage per section, power |
| `tools/train/train.py` | PPO training: 12 copies, no time limit (stop with `runs/NAME/stop`), `--resume` from `checkpoints/latest.pt`. Writes `status.json`, `rounds.jsonl` (losses, timings, per-section episode stats), `events.jsonl`, `checkpoints/`. `--refresh-updates N`: each copy gets fresh start points every N updates, staggered (a new copy for the same section plays its own setup pass and joins, then the old one stops). `--eval-updates N`: keeps every Nth update's checkpoint and evaluates it as its own job, one at a time |
| `tools/pc/memory_log.py` | Logs every game copy's working set and private memory every N seconds to a CSV, to check for leaks in long runs |
| `tools/train/watch.py` | One extra copy that plays a training run's current policy at normal speed, to watch; screenshots every N seconds; starts a new copy if its copy dies |
| `tools/train/view.py` | Plays full runs of a saved network at normal speed, to watch (`--sound`) or record (`--record`: every drawn picture and the game's own sound, to an .mp4). `--no-death` keeps the first run without a death. Needs `build-v16` or later for sound |
| `tools/train/evaluate.py` | Scores a checkpoint against the baselines. Fixed starts by default (`ai_fixed_start`: the copy restarts the stage and seeds both random numbers from the seed on its first frame, so a seed always gives the same snapshots), and every death logged (`ai_death_log`). A copy that freezes or crashes at startup is replaced once. `--full-runs N` adds one more copy per seed that plays N full Stage 1 runs (`ai_eval` 2): from the stage start to the boss beaten, playing on after deaths with lives put back, Z pulsed only during dialogue. Each run is one line in `hook.log.fullruns` |
| `tools/train/evals.py` | One table of every evaluation of the named runs, by checkpoint, merging evaluations of the same checkpoint on different seeds. `--seeds` keeps rows comparable |
| `tools/train/decisiveness.py` | How decided a checkpoint's greedy play is: reads its decisions from the step buffer, recomputes the full action probabilities in PyTorch, and splits them by danger (some move's look-ahead below fully safe, or fewer than 6 moves fully safe) |
| `tools/train/deaths.py` | Sorts an evaluation's deaths by type from the copies' `hook.log.deaths` (`DeathHeader` in `shared.h`: the last 90 decisions with their inputs, the 24 objects nearest the player at the death, and every action of the episode). Writes `deaths.json` and `deaths.md` |
| `tools/train/replay.py` | Plays chosen deaths again in a drawing copy (`ai_replay`, from the recorded actions, slot and gameplay seed) and screenshots their last frames (`ai_hold_frame` holds the game for each). Writes `replays/` in the evaluation's folder, with a contact sheet per death. `--log-deaths` writes the replayed deaths to the replay copy's own death log, with the current inputs; `--legacy-inputs` gives it the old 589 |
| `tools/train/check_device_reset.py` | Forces a device reset in a copy in the episode loop, and checks that the pause is blocked and play goes on |
| `tools/train/run_random.py` | 12 copies with the random policy and synchronous rounds, without learning: the training loop's skeleton. Writes `status.json`, `rounds.jsonl`, `copies.json` |
| `tools/train/rollout.py` | Python side of the step buffers and the weights block |
| `tools/train/check_rollout.py` | Checks synchronous rollouts with PyTorch: recomputes stored values and log-probabilities, rewards per episode, end kinds |
| `tools/pc/check_train.py` | Runs the setup pass and then the episode loop (`ai_train`) for one section, and checks `<log>.episodes`: starts, seeds, warm-ups, ends, restore times, speed and memory |
| `tools/pc/check_setup.py` | Runs the setup pass for one section, then restores its 4 snapshots in random order, checking each against memory (`snap_verify`), where it lands, and how long it took |
| `tools/pc/check_pause.py` | Checks pausing, resuming and the Game Over menu with no sound device |
| `tools/pc/check_invincible.py` | Checks invincibility switching on and off |
| `tools/pc/check_snapshot.py` | Checks a snapshot test trace: every replay against the first pass, and the run as played against a trace without snapshots |
| `tools/pc/read_state.py` | Read-only logger, for checking the memory map against the live game |

## Things to remember when testing

- **Count real frames.** The game spins through empty frames during loading, so count the game's own counter at `[0x4db558] + 0x14`, or `game_frames` in shared memory. Plain frame counts inflated our earlier totals.
- **Start menus right after launching.** A title screen left alone starts a demo, which swallows menu keys.
- **Check gameplay with a trace after any optimization.** Several changes looked fast but broke the game.
- **Look at copies that fail.** One of 20 copies froze during startup, so long runs need a watchdog.
