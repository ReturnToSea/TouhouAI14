# TH14 memory and code map

For `th14.exe` v1.00b only. Addresses are absolute, and the image base is `0x400000`.

Status labels:

- **Live:** checked against the running game, using `tools/pc/read_state.py` during a played session. See the [log](../log.md).
- **Read:** the decompiled code directly shows this, but it hasn't been tested live.
- **Inferred:** a best guess from how the value is used.
- **Unknown:** still to find.

The function names are ours, because the game ships without symbols.

## Program flow

| Address | What | Status |
|---|---|---|
| `0x4692e0` | Main function. Sets up the game, shows the startup dialog, runs the message and frame loop | Read |
| `0x46a360` | Frame function: no sleep, used when bit `0x40` of `0x4f7a54` is set | Read |
| `0x46a720` | Frame function: timed to 1/60 s, sleeps when early | Read |
| `0x46a950` | Third frame function, used when `0x4d9088 == 1` and `0x4d9154 == 0` | Read, details unknown |
| `0x401280` | Runs all game update callbacks for one frame (argument: chain at `0x4db51c`) | Read |
| `0x4013b0` | Runs all drawing callbacks | Inferred, from its place between `BeginScene` and `EndScene` |
| `0x401570` | Creates an update callback | Read |
| `0x401120` | Registers an update callback with a priority | Read |
| `0x4011d0` | Registers a second kind of callback with a priority, probably drawing | Inferred |
| `0x4d9154` | Frame skip: draws once every this + 1 updates | Read |
| `0x4f7a54` | Program flags | Read |

Each frame function runs one update and only draws when frame skip allows, which should make it possible to separate game logic from rendering. Whether bit `0x40` runs the game uncapped is **unknown**, since D3D presentation could still wait for vsync.

### Single instance check

`0x4692e0` calls `CreateMutexA` with the name `"Touhou 12 App"`, and stops if it already exists. This has to be bypassed to run multiple copies. **Read.**

## Input

| Address | What | Status |
|---|---|---|
| `0x401cd0` | Reads the keyboard (`GetKeyboardState` or DirectInput), combines gamepad input, and stores the result | Read |
| `0x4018b0` | Merges gamepad input into the value | Inferred |
| `0x4d6878` | Current input bits | Live |
| `0x4d687c` | Previous frame's input bits | Read |
| `0x4d6884` | Newly pressed input | Live: nonzero only for brief moments |
| `0x4d6a9c` | Also newly pressed input. The player code checks bit `2` here to trigger a bomb | Live: nonzero only for brief moments |

Input bits, from comparing `0x4d6878` with how the player moved:

| Bit | Key | Evidence |
|---|---|---|
| `0x01` | Shoot | Held for most of the run, with no consistent movement. **Inferred** |
| `0x02` | Bomb | Set when the bomb count dropped, both times. **Live** |
| `0x08` | Focus | Used with slower movement in the log's averages, but the speed check had too few samples. **Inferred** |
| `0x10` | Up | Y decreases. **Live** |
| `0x20` | Down | Y increases. **Live** |
| `0x40` | Left | X decreases. **Live** |
| `0x80` | Right | X increases. **Live** |

The input the game actually acts on, which replays would also feed, hasn't been separated from these yet. The AI's inputs should probably go in at `0x401cd0` or that later stage. **To decide in phase 2.**

## Game state

| Address | What | Status |
|---|---|---|
| `0x4f5828` | Character. 0 during the Reimu run | Live |
| `0x4f582c` | Shot type. 0 during the Reimu A run | Live |
| `0x4f5830` | Score, capped at 999,999,999 | Live |
| `0x4f5834` | Difficulty. 3 is Lunatic. Other values are inferred (0 to 3, and 4 for Extra) | Live for 3 |
| `0x4f5838` | Continues used, probably | Inferred |
| `0x4f5858` | Power. Starts at 100, rises with items, drops back to 100 on death | Live |
| `0x4f585c` | Maximum power, 400 | Live |
| `0x4f5860` | Power per level, 100 | Live |
| `0x4f5864` | Lives. Starts at 2 on Lunatic, -1 means game over | Live |
| `0x4f5868` | Life pieces | Inferred, it's passed to the lives display |
| `0x4f5870` | Bombs. Starts at 3, refills to 3 after a death | Live |
| `0x4f5874` | Bomb pieces | Live: rises one at a time, resets for a new run |
| `0x4f58a4` | Stage. 1 during the Stage 1 run | Live for 1 |
| `0x4db508` | Random number state. Each step is `(x ^ 0x9630) - 0x6553` | Read for the formula. Live: the value changes |
| `0x4db510` | Second random number state, same formula | Read |

The title screen plays demo runs, with real game values in these addresses. The log showed stages 3 and 4, another character, 9 lives and full power before the player started. **Inferred** from the values. Anything reading these values has to be able to tell a demo from a real run.

## Managers

Each manager has a global pointer, which is zero when no game is running. **Live** for player, bullets, enemies and lasers. The priorities come from a public table of update priorities, and they matched the code.

| Pointer | What | Size | Priority |
|---|---|---|---|
| `0x4db67c` | Player | `0x184c0` | `0x12` |
| `0x4db544` | Enemy manager | | `0x15` |
| `0x4db664` | Laser manager | `0x600` | `0x16` |
| `0x4db530` | Bullet manager | `0x9bf6d0` | `0x17` |
| `0x4db660` | Item manager | `0xddd888` | `0x18` |
| `0x4db558` | Game state object. Flags at `+0x80` pause updates | | Inferred |
| `0x4db550` | Displayed stats and score, probably | | Inferred |

## Player (`[0x4db67c]`)

| Offset | What | Status |
|---|---|---|
| `+0x5e0` | Position X, float. Ranged from -184 to 148 in the log, with 0 at the center | Live |
| `+0x5e4` | Position Y, float. Larger is lower on screen, and the player appears at 400 | Live |
| `+0x5ec` | Position X, integer in 1/128 pixels. Matched the float in all 920 samples | Live |
| `+0x5f0` | Position Y, integer in 1/128 pixels. Matched the float in all 920 samples | Live |
| `+0x684` | State: 0 spawning, 1 normal, 4 just hit, 2 dying | Live. Each death ran 1, 4, 2, 0, 1 |
| `+0x690` | Frames in the current state | Read |

`0x44f5e0` handles a death: it subtracts a life and sets the state to 2. `0x44dbd0` is the player update, and `0x44d330` is probably normal movement. **Hitbox: unknown.**

## Bullets

- **Array:** 2,001 bullets of `0x13f4` bytes each, at manager `+0x8c`. **Read.**
- **Active list:** a linked list starting at manager `+0x80`. Each node holds the bullet at `+0` and the next node at `+4`. **Live:** reached 549 bullets, and usually matched a separate count from the array, one lower, up to 8 apart while bullets were changing.

| Offset | What | Status |
|---|---|---|
| `+0x20` | Flags | Read |
| `+0xbc0` | Position X. Stayed within about -200 to 200 | Live, plausible range |
| `+0xbc4` | Position Y. Stayed within about -71 to 456 | Live, plausible range |
| `+0xbc8` | Position Z | Read |
| `+0xbcc` | Velocity X. Top speed about 8.2 | Live, plausible range |
| `+0xbd0` | Velocity Y | Live, plausible range |
| `+0xbd4` | Velocity Z | Read |
| `+0xc00` | Sprite or type, probably | Inferred |
| `+0xc04` | Movement effect flags | Read |
| `+0xc0e` | State (16-bit). 0 is empty. Values 1 to 4 appeared, and 1 was by far the most common | Live, the meanings are unknown |

The play area appears to be X from -192 to 192 and Y from 0 to 448, based on the culling checks and on the logged player positions. **Inferred.** Bullet positions haven't been compared with a screenshot yet. **Bullet hitbox: unknown.**

## Enemies

- **List:** starts at manager `+0xd0`. Each node holds the enemy at `+0` and the next node at `+4`. **Live:** reached 16 enemies.
- **Size:** `0x530c` bytes each. **Read.**
- **`+0x5244`:** flags. **Read.**
- **Position, HP, hitbox and boss flag: unknown.**

## Lasers

- **List:** starts at manager `+0x18`. Each laser holds the next one at `+0x8`, and has a vtable, because there are several laser types. **Read.**
- **Types:** line, infinite, beam and curve, from text in the program. **Read.**
- **Count:** at manager `+0x5d4`. **Live:** reached 19, so lasers do appear this early, but the demo runs are included in that figure.
- **Position, angle, length and width: unknown.** Curved lasers will need extra care.

## Items

- **Array:** 3,096 slots of `0x1258` bytes each, at manager `+0x14`. **Live:** up to 38 slots in use.
- **State:** at item `+0xbf0`. 0 means empty. **Read.**
- **Position and type: unknown.**

## Still to find

- Restarting a run: pause menu retry, and how a run ends.
- Enemy, laser and item fields, and all hitboxes.
- Boss and spell card state.
- TH14's own systems, such as item cancels.
