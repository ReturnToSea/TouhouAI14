# TH14 memory and code map

For `th14.exe` v1.00b only. Addresses are absolute, and the image base is `0x400000`.

Status labels:

- **Live:** checked against the running game, using `tools/pc/read_state.py` during a played session. See the [log](../log/index.md).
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
| `0x4d6878` | Keyboard and gamepad input, current. Previous is at `+4`, newly pressed at `+0xc` | Live |
| `0x4d6a90` | Game input, current. This is what the player code reads. Newly pressed is at `+0xc` (`0x4d6a9c`), and bit `2` there triggers a bomb | Live: matched keyboard input in 2,412 of 2,463 samples. The other samples are probably timing between the two reads |
| `0x455040` | Copies keyboard input into game input each frame during normal play, and records it for replays | Read |
| `0x455180` | Fills game input from the replay during replay playback | Read |
| `0x444890` | Calls the keyboard function once per frame | Read |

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

**Where the AI's inputs could go** (decided since: see [Hook and tools](hook.md)):

- **Replace `0x401cd0`,** so the rest of the game sees normal input, and replays get recorded. This is what we'd probably pick.
- **Overwrite `0x4d6a90`,** which is simpler, but runs later and skips replay recording.

## Restarting a run

The Supervisor object is at `0x4d8f60`. Its mode is `0x4d9648`, and writing a different value to the next mode, `0x4d964c`, makes `0x446930` switch to it.

| Mode | What it does | Status |
|---|---|---|
| 4 | Menu or title | Live |
| 7 | In a game | Live |
| 10 | **Restart.** Destroys the game, sets the stage from `0x4f58a8`, and starts a new one. This is what the pause menu's retry writes, as option 4 in `0x44a320` | Live: 36.5 ms at full speed |
| 11 | Same as 10, with a different flag for the new game (replay, probably) | Read for the steps, flag inferred |
| 12 | Next stage, keeping the run going | Inferred |
| 14 | Destroys and restarts without resetting the stage | Read |
| 15 | Ending | Inferred |
| 17 | Quit | Inferred |

`0x436560` creates a new game, and `0x435ab0` sets it up on a loading thread. The game's own frame counter is at `[0x4db558] + 0x14`, and it doesn't advance while loading. **Live.**

Setting `0x4f58a8`, the start stage, might let training start at any stage. **Not tested.**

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
| `0x4db508` | Random number state that doesn't affect the gameplay compared. It advances during loading. Each step is `(x ^ 0x9630) - 0x6553` | Live |
| `0x4db510` | **Gameplay random number state,** same formula | Live |

The title screen plays demo runs, with real game values in these addresses. The log showed stages 3 and 4, another character, 9 lives and full power before the player started. **Inferred** from the values. Training shouldn't reach the title screen, so demos shouldn't come up there, but they could affect logs taken around the menus.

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

- **Total struct size: `0x184c0` bytes (100,544), one single allocation.** **Read from the decompiled constructor** (`FUN_004854af(0x184c0)`, then zeroed with a matching-size fill). Consistent with the known offsets below, including `+0x182c4`, which fits inside it with room to spare.

| Offset | What | Status |
|---|---|---|
| `+0x5e0` | Position X, float. Ranged from -184 to 148 in the log, with 0 at the center | Live |
| `+0x5e4` | Position Y, float. Larger is lower on screen, and the player appears at 400 | Live |
| `+0x5ec` | Position X, integer in 1/128 pixels. Matched the float in all 920 samples | Live |
| `+0x5f0` | Position Y, integer in 1/128 pixels. Matched the float in all 920 samples | Live |
| `+0x684` | State: 0 spawning, 1 normal, 4 just hit, 2 dying | Live. Each death ran 1, 4, 2, 0, 1 |
| `+0x690` | Frames in the current state | Read |

| `+0x630`, `+0x634` | Hit box, top left | Live: 2 by 2, centered on the player |
| `+0x63c`, `+0x640` | Hit box, bottom right | Live |
| `+0x688` | Pointer to shot data. The hit radius for round bullets is the float at `+4` in it | Live: 2.0 for Reimu A |
| `+0x182c4` | Invincibility frames left: every kill path only kills when it's below 1. It's the whole-number half of a timer; the float half at `+0x182c8` is what the game counts, and it copies the float back each frame, which is why holding only `+0x182c4` high didn't stop deaths. Set to 120 on respawn | Read; the earlier live test fits |
| Speed | 4.5 units a frame unfocused, 2.0 focused, the same in all 8 directions (diagonals normalized) | Live |

`0x44f5e0` handles a death: it subtracts a life and sets the state to 2. `0x44dbd0` is the player update, and `0x44d330` is probably normal movement.

### Hit tests

| Function | Against | Returns |
|---|---|---|
| `0x44ee80` | A box: center, plus width and height. Box against box, graze within 24 pixels of the player's box | 1 hit, 2 graze, 0 nothing |
| `0x44efa0` | A circle: center and radius, using the player's hit radius | Same |
| `0x44f0b0` | A rotated shape, used by lasers | Same |

A hit does nothing during states 2, 3 and 4, and only kills if the invincibility timer has run out. The return of 1 still applies during invincibility. **Read.**

## Bullets

- **Array:** 2,001 bullets of `0x13f4` bytes each, at manager `+0x8c`. **Read.**
- **One single allocation:** the whole manager and pool come from one `0x9bf6d0`-byte allocation, made once. **Read from the decompiled constructor.** This, the item array, and the spell-card object below are the only pieces of gameplay state that are fixed and whole in memory — a plain `memcpy` of each covers them completely, unlike enemies below.
- **Active list:** a linked list starting at manager `+0x80`. Each node holds the bullet at `+0` and the next node at `+4`. **Live:** reached 549 bullets, and usually matched a separate count from the array, one lower, up to 8 apart while bullets were changing.

| Offset | What | Status |
|---|---|---|
| `+0x20` | Flags: `0x2` can hit, `0x4` already grazed, `0x10` use the circle test, `0x40` scale the hitbox by `+0x13bc` | Read |
| `+0xbc0` | Position X. Stayed within about -200 to 200 | Live, plausible range |
| `+0xbc4` | Position Y. Stayed within about -71 to 456 | Live, plausible range |
| `+0xbc8` | Position Z | Read |
| `+0xbcc` | Velocity X. Top speed about 8.2 | Live, plausible range |
| `+0xbd0` | Velocity Y | Live, plausible range |
| `+0xbd4` | Velocity Z | Read |
| `+0xbe0`, `+0xbe4` | Hitbox width and height | Read |
| `+0xc00` | Sprite or type, probably | Inferred |
| `+0xbd8` | Speed, for the movement effects below | Read, live through the path check |
| `+0xbdc` | Angle in radians, for the movement effects below | Read, live through the path check |
| `+0xc04` | Movement effect flags (see below) | Read, live |
| `+0xc0e` | State (16-bit): 0 empty, 1 flying, 2 spawning, 3 hit the player, 4 fading | Read and live (below) |
| `+0x13c4` | Frames since the bullet appeared (int) | Live |

### Bullet states and spawning

The bullet update is `0x416700`. It dispatches on the state at `+0xc0e` (jump table at `0x416d5c`). **Read,** and checked live over 240,000 bullet frame pairs on Stage 1.

- **State 1, flying:** applies the movement effects, moves by the full velocity, and calls the hit test `0x416d70`.
- **State 2, spawning:** moves by half the velocity (the constant at `0x4c19b0` is 0.5, times the game speed factor at `0x4d8f58`). It calls the hit test only once the timer at `+0x13c4` is 8 or more. When the timer reaches 15 (in Stage 1; elsewhere the bullet's animation decides, at 8, 15 or 25) it switches to state 1 **and jumps straight into the state 1 code in the same frame,** so that frame it moves 1.5 × its velocity and is hit-tested twice: after the half move and after the full one. **Read.** Live: 1,790 of 1,795 spawning bullets switched at timer 15, 5 at 16, and every plain bullet moved exactly 1.5 × its velocity on the switch frame.
- **State 3, hit the player:** moves at half speed and is never hit-tested again. **State 4, fading:** doesn't move and isn't hit-tested. **Read.**

All 17 deaths replayed on 2026-12-18 with the killer logged were bullets at timer 9 to 16: fresh bullets, most of them during their spawn phase.

### Movement effects

Each frame in state 1, before the move, `0x416883` runs a handler for each flag set in `+0xc04`. The velocity is always set as (cos angle, sin angle) × speed (`0x41bf40`). **Read.**

- **`0x1` (`0x419490`), a burst:** while the int at `+0xf44` is below 17, speed = `+0xbd8` + 5 − `+0xf48` × 5 / 16 along the angle `+0xbdc`, so the bullet starts 5 pixels a frame faster and slows to its base speed. Then it clears the flag. `+0xf4c` is an optional rate pointer. **Read.** On about 40% of bullets just out of their spawn phase in Stage 1. **Live.**
- **`0x8` (`0x419970`), a turn:** until the counter at `+0xfd4` reaches the limit at `+0x1004`, each frame adds `+0xfe8` to the angle and `+0xfe4` to the speed, then clears the flag. `+0xfdc` is an optional rate pointer. **Read.**
- **Others seen:** `0x4` (`0x419560`), `0x10` (`0x419ae0`), `0x40`, `0x100`, `0x20000`, `0x80000`, `0x200000`, `0x80000000`. Worked out later: see the [audit notes](audit.md).

Share of flying bullet frame pairs whose velocity changed in Stage 1: 12.5% overall (section 1 1.7%, midboss 13.1%, section 3 13.7%, boss 14.7%). Of those changes, `0x8` made 73% and `0x1` 23%, then `0x10` 2% and `0x80000000` 1%. **Live.**

**Path check (2026-12-18):** a Python copy of the look-ahead's rules predicted every Stage 1 bullet 2 to 30 frames ahead and compared with where it went: 0.00 pixels median and 95th-percentile error for spawning, bursting and turning bullets, against 1–113 pixels for a straight line. **Live.** Rate pointers are assumed to stay at normal speed.

**Live:** in a Stage 1 boss screenshot, logged bullets fell within 2 to 13 game units of all 7 large bullets measured. Bullets are moving and the timing isn't exact, so that's about as close as this method can get.

**The game's circle test (`0x44efa0`) hits when distance² < player radius² + radius²,** not when distance < player radius + radius. **Read from the disassembly.** For a circle bullet, the radius is `+0xbe0` × the scale at `+0x13bc` (`0x416de9`). **Read.** The player's radius is the float at `+4` in its shot data (`+0x688`), times `+0x18308` × 3.6 while bit `0x10` of `+0x182d4` is set. **Read.** **What sets that bit (read from the disassembly, 2026-12-19):** only `0x4504c0`, which takes a size: above 1.0 it sets bit `0x10`, puts `+0x18308` at 1.0 and starts a 120-frame timer at `+0x18300` during which `+0x18308` grows (`0x44e1b4`, which also scales the player sprite through `+0x74`/`+0x78` and flashes it every 3 frames); at 1.0 or below it clears the bit and puts `+0x18308` back to 1.0. Its only callers are entries 3 and 4 of a six-entry table of special functions at `0x4d4cf0` (entry 3 passes the size at enemy `+0x29c`, entry 4 passes 1.0), which the enemy script interpreter calls by number (`0x427665`). So the player grows only when a stage's enemy script asks for it: not from items, bombs, deaths or respawns. **Read.** Which stages' scripts call it is **unknown** (not checked in the script files, and not seen in play: not logged yet). Two other writes of the field (`0x4155f0`, an XOR merge, and setup code) weren't followed. The look-ahead input (`native/observe.c`) uses this test, with the scale, since 2026-12-18 (before that it used the sum of the radii, which marked some safe moves as hits).

**Hitbox sizes seen:** 2.4, 4, 7 and 8.5. Almost every bullet used the circle test, with `+0xbe0` as its radius (flag `0x10`). **Live** for the sizes, **Read** for the radius.

### Converting to screen position

At 1280x960: `screen x = (x + 224) * 2`, `screen y = (y + 16) * 2`. The window's border adds about 3 pixels left and 26 pixels at the top in a screenshot. **Live:** Reimu's position in a screenshot matched the logged position to within 1 unit.

The play area is X from -192 to 192 and Y from 0 to 448. **Live for the player and the screen edges.**

## Enemies

- **List:** starts at manager `+0xd0`. Each node holds the enemy at `+0` and the next node at `+4`. **Live:** reached 16 enemies.
- **Size:** `0x530c` bytes each. **Read.**
- **Individually allocated, one call per enemy** (`FUN_004854af(0x530c)`), not a fixed pool like bullets or items — each one is a separate allocation made as it spawns, and freed when it dies or leaves. **Read from the decompiled spawn code.** The free happens in the enemy manager's per-frame update, `FUN_00422970`, through entry `+0x14` of `EnemyInf::vftable` (`0x421850`, which ends in `free`). **Read.** Matters for memory snapshot/restore: unlike the bullet pool, an enemy's address isn't guaranteed to stay valid once it's gone, only for as long as it's still alive. See [the plan](https://github.com/ReturnToSea/TouhouAI14/blob/main/PLAN.md).
- **`+0x5244`:** flags. **Read.**
- **`+0x5164`, `+0x5168`:** HP and max HP. **Live:** bosses had max HP such as 8,300, 11,300 and 11,400, and most normal enemies had 10 to 800.
- **`+0x1234`, `+0x1238`:** position. **Live:** lined up with the boss in screenshots, and it's what the enemy contact code uses.
- **`+0x1278`, `+0x127c`:** the position set when spawning. **Read.**
- **Non-physical entries:** the list also contains entries with no real body, such as ones at (0, 0) with the flags `0x10020`. These look like script runners rather than enemies, and need filtering out. **Inferred.**
- **`+0x1300` to `+0x130c`:** four sizes, all 24 when an enemy is made (`0x422b96`). **Read.** Stage 1 fairies had 24, 24, 16, 16. **Live.**
- **Contact with the player: radius = `+0x1308` × 0.5.** The enemy update (`0x423d8d`) passes that, with the position at `+0x1234`, to the game's circle test `0x44efa0`, the same one circle bullets use. Skipped while the flags at `+0x5244` have `0x22` or `0x4000000`, or while the int at `+0x51f4` is above 0. With flag `0x1000`, a rotated box test of length `+0x130c` is used instead. **Read.** Stage 1 fairies: radius 8. **Live.** Deaths logged with no bullet near had an enemy's centre 3-12 pixels from the player's. **Live.**
- **`+0x1268`, `+0x126c`: velocity, in pixels per frame.** A newly appeared Stage 1 enemy shows (192, -16) or (224, …) for one frame, a value left from its setup rather than motion. Every other value seen was at most 8. **Live.** Matched the change in `+0x1234`, `+0x1238` from one frame to the next in 94% of 14,188 moving enemy frame pairs. The rest are probably enemies moved another way (the block at `+0x12bc` also has a velocity, at `+0x12ac`, `+0x12b0`). **Live.** `+0x1290` and `+0x1294` looked like speed and angle (0.5 and -3.08 for a fairy moving left). **Live, not checked further.**
- **`+0x5150` to `+0x515c`:** a box, but it isn't the normal hitbox. It was 0 by 0 for most enemies, and sizes like 280 by 64 for others. **Purpose unknown.**
- **Hitbox for player shots: unknown.**
- **Boss:** the enemy manager's `+0x5c` points to the boss enemy, and is 0 when there's no boss. One enemy for the whole fight. **Live:** set when Stage 1's midboss and boss appeared, cleared when they left. The game also uses it for the boss's position. Other slots after it were 0 in Stage 1; `+0xa0` onward are other manager fields, not bosses.
- **Boss phases** (enemy offsets; **read** from `FUN_004238b0`, `FUN_00421480`, `FUN_0042bf70`, and **live** unless marked):
  - `+0x525c`: up to 8 phase ends, 16 bytes each: HP threshold, time limit in frames, and two script pointers; -1 when unused. When HP falls to the threshold, HP is set to exactly it and the entry becomes -1.
  - `+0x14b0`: phase timer, reset at each phase. At the time limit the phase ends as if the threshold had been reached.
  - `+0x5244` flag `0x1000000`: set when a phase ended on time, cleared when one ends by HP. **Read**; set after every timeout seen.
  - `+0x5244` flag `0x200000`: set on a frame the enemy took damage.
  - `+0x517c` bit 1: spell-card damage mode. Damage goes into a pool at `+0x5170`, and HP is set from the pool divided by 7, so **spell cards take 1/7 of the damage** (measured 7.0).
  - `+0x5178`: running total of damage taken, including damage that didn't reduce HP.
  - `+0x51e0`: invulnerability countdown at the start of a phase. While above 0, damage doesn't reduce HP.
  - `+0x51c0`: damage queued for the next frame. `+0x5224`: a damage multiplier, 1.0 in all phases seen.
  - Damage is divided by 5 while the player state is 0 or 2 (respawning or dying). **Read.**
- **Damage counters:** enemy manager `+0x24` plus `+0x28` is the damage dealt to all enemies in the last enemy update. The game zeroes both at the start of each update (`FUN_00422970`). **Live:** matched the boss's damage total within 0-3% per phase, and counts damage before the spell-card 1/7 reduction (6.7-7.4 times the HP lost). It also counts damage that removes no HP, while the boss is invulnerable or after its last phase.
- **Stage 1 midboss:** two phases, a non-spell from 8,300 to 1,300 HP (1,440 frames) and a spell card from 1,300 to 0 (1,500 frames). If the first phase times out, it leaves without the spell card. **Live.**
- **Spell cards:** a separate object, with its pointer at `0x4db534`. `+0x7c` bit 1 means active, `+0x28` counts frames, and `+0x80` is the current bonus. **Live:** the flags changed during boss fights and frames counted up, reaching 1,346. The bonus can go negative after a failed card.
- **The spell-card object is one 192-byte (`0xc0`) allocation, made once and reused for every card** — its flags and bonus just toggle in place, the object itself is never recreated per card. **Read from the decompiled constructor.** Not yet confirmed: whether the same holds for a boss enemy's own HP-bar-per-phase across its spell cards, i.e. whether it's one persistent enemy-list entry for the whole fight or gets recreated between cards.

## Dialogue

**`[0x4db550] + 0x194` holds the running dialogue script, or 0.** `0x4db550` points to the GUI object (also the displayed stats). **Read:** `0x42eb30` loads the stage's `.msg` file (named in the stage table at `0x4d5988`, `0xcc` bytes per stage, the current entry pointed to by `0x4db69c`) into GUI `+0x198`. `0x432100` creates a `0x1b8`-byte script runner from it when a dialogue starts and stores it at `+0x194`; `0x430dda` and others free it and write 0 when it ends. The enemy update (`0x423ad7`) and several other places test it. **Live**, one Stage 1 play-through: 0 from the stage start through the midboss and the second stretch; nonzero from frame 6,273 (screenshot: the text box over an empty screen) to 10,676 (screenshot: the boss fight running), and again for the dialogue after the boss is beaten. The runner's first field was 0 for the dialogue before the boss and 1 for the one after.

**The stage clock waits for the midboss.** In 9 evaluation starts the boss section began 1,791 to 1,890 game frames after the midboss left, whether it left at frame 3,864 or 5,082. In the play-through, the dialogue started 1,561 frames after the midboss left. **Live.**

## Lasers

- **List:** starts at manager `+0x18`. Each laser holds the next one at `+0x8`, and has a vtable, because there are several laser types. **Read.**
- **The laser manager itself is a 1,536-byte (`0x600`) singleton**, same pattern as the other managers. **Read from the decompiled constructor.** Individual lasers are allocated one at a time, like enemies: `0x43a750` allocates `0x14d0`, `0x14f0`, `0x1a78` or `0x1ee4` bytes depending on type, and `0x43a570` deletes them through their function table. **Read.**
- **Types:** line, infinite, beam and curve. They're created by `0x43a750` from a type number, starting with 0 as line. There can be up to 256 at once. **Read.**
- **Vtables:** line `0x4be434`, then `0x4be3cc`, `0x4be364` and `0x4be2fc` for the other three. **Read.**
- **Line laser fields:** position at `+0x54`, `+0x58`, angle at `+0x6c`, length at `+0x70`, width at `+0x74`. **Live:** matched a screenshot, and width was always 14. Other types probably share these, but none has appeared yet.
- **Hit test:** several small rotated tests along the laser, using `0x44f0b0`. **Read.**
- **Count:** at manager `+0x5d4`. **Live:** reached 19, so lasers do appear this early, but the demo runs are included in that figure.
- **Curved lasers:** worked out later, with their point data, updates and hit test: see the [audit notes](audit.md).

## Items

- **Array:** 4,696 slots of `0xc18` bytes each, at manager `+0x14`. **Live.** An earlier version of this page and the logger had these two numbers swapped, so item readings from before the demo check can't be trusted.
- **State:** at item `+0xbf0`. 0 means empty. **Read.**
- **Position** at `+0xbac`, `+0xbb0`, **velocity** at `+0xbb8`, `+0xbbc`, and **type** at `+0xbf4`. **Live for position:** matched a screenshot, with up to 148 items at once. **Velocity looks right, type meanings are inferred:** 1 and 2 are probably power and point items.

## Heap

- **The game uses one heap for all its dynamic memory.** Every allocation goes through the statically linked C runtime (`_malloc` at `0x485540`, `free` at `0x4854fe`, `_realloc` at `0x494e68`; `FUN_004854af` is `operator new`) to kernel32's `HeapAlloc`, `HeapFree` and `HeapReAlloc`, through the import table. No `VirtualAlloc` is imported. **Live:** a full-game measurement saw calls on exactly one heap.
- **Size:** 62 to 82 MB live during play, 97.2 MB peak since launch. **Live.**
- **Allocated and freed during play,** by function and size. **Live** for the function and size. What each object is comes from earlier notes where it says so, and is otherwise inferred:

| Function | Size | What |
|---|---|---|
| `0x421ef0` | `0x530c` | Enemy. **Read** |
| `0x4844d0` | `0x11c4`, plus `0x10` | Script context, probably |
| `0x43a750`, `0x43c500` | `0x1a78`, `0x14f0` | Lasers, by type. **Read** |
| `0x43a0d0`, `0x4401d0` | `0x3c`, `0xf00`, `0x1a40` | Laser parts, probably |
| `0x47fcb0` | `0x5cc` | Animation object, probably |
| `0x466eb0` | `0x1b001` | Unknown |
| `0x4564e0`, `0x407900` | `0x18b4`, `0x193c` | Unknown |

- **Textures, file opens and new threads only at stage starts,** in the first 6 frames. **Live** for what goes through imports. D3D device calls and DirectSound aren't seen this way.

## Sound

| Address | What | Status |
|---|---|---|
| `0x4f56d0` | The game's 13 locks, `0x18` bytes each, set up in the main function. `0x4f5808` to `0x4f5814` count how deeply each is held, one byte each, and `0x4f5815` says they're set up | Read |
| `0x4f7b58` | Sound manager. `0x4f7b64` (its `+0xc`) points to a 4-byte holder for the DirectSound device, and is 0 when there's no device | Read |
| `0x4f9f00` | Sound command queue, 31 entries of `0x10c` bytes, first field the command (1 load, 2 play, 3 stop, ...), 0 for empty. `FUN_0046ef90` adds to it, dropping commands when full. `FUN_0046e5e0`, called each frame at `0x4448be`, works through it under the lock at `0x4f57d8` | Read |
| `0x4fd180` | Current music object. Released through its function table when music stops | Read |
| `0x4d9684` | Window and device flags. Bit `0x10` is set by the main loop after a device reset and opens the pause menu; cleared after the next completed frame | Read, and verified live |
| `0x448300` | Pause menu update. In state 0 it opens the menu on bit `0x100` of the input word `0x4d6884` (the pause key) or bit `0x10` of `0x4d9684` | Read |
| `0x469eb0` | Window procedure. `WM_ACTIVATEAPP` sets `0x4f5a28` (active) and `0x4f5a2c` (inactive), which gate keyboard reading | Read |
| `0x4f95dc` | Sound-effect DirectSound buffers, 6 dwords per entry | Read |
| `0x4d9151` | BGM setting. Music only starts when it's nonzero | Read |
| `0x46eb30` | Plays a sound effect; does nothing if the buffer is null | Read |

**Stage loading waits for the sound queue to empty** (`FUN_00435ab0`: `while (DAT_004f9f00 != 0) Sleep(16)`). With no sound device nothing empties it, so the game hangs on Now Loading. **Live:** seen with a screenshot. The `nosound` option empties it in the hook.

**Mid-stage sound loads:** with sound on, restoring a snapshot taken in Stage 4 crashed in `FUN_0046e5e0` after a few replays: a DirectSound call returned `E_INVALIDARG`, then a call through a null function pointer. **Inferred** that the game reloads a sound buffer mid-stage, and the restore pointed it back at the released one. Turning the BGM setting off didn't help; having no sound device did.

## Still to find

- Whether infinite and beam lasers are used at all: the main game was only seen using line and curved ones.
- The enemy hitbox for player shots.
- Item type meanings.
- TH14's own systems, such as item cancels.
