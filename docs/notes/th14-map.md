# TH14 memory and code map

For `th14.exe` v1.00b only. Addresses are absolute, and the image base is `0x400000`.

**Nothing on this page has been tested on the running game yet.** Everything comes from reading the decompiled code:

- **Read:** the code directly shows this.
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
| `0x4d6878` | Current hardware input bits | Read |
| `0x4d687c` | Previous frame's hardware input bits | Read |
| `0x4d6884` | Newly pressed input, probably | Inferred |
| `0x4d6a9c` | Game input. Bit `2` triggers a bomb in the player code | Bit read, the rest inferred |

Hardware and game input are probably separate, with game input also coming from replays. The AI's inputs should probably go in at `0x401cd0` or where game input is set. **To decide in phase 2.**

## Game state

| Address | What | Status |
|---|---|---|
| `0x4f5828` | Character | Read: selects the `pl0X` files |
| `0x4f582c` | Shot type | Read: selects the `pl0Xa/b.sht` files |
| `0x4f5830` | Score, capped at 999,999,999 | Read |
| `0x4f5834` | Difficulty | Read for the range, the mapping is inferred (0 to 3, and 4 for Extra) |
| `0x4f5838` | Continues used, probably | Inferred |
| `0x4f5858` | Power | Read |
| `0x4f585c` | Maximum power | Inferred |
| `0x4f5860` | Power per level | Inferred |
| `0x4f5864` | Lives. A death subtracts one | Read |
| `0x4f5868` | Life pieces | Inferred, it's passed to the lives display |
| `0x4f5870` | Bombs. A bomb needs this above 0 | Read |
| `0x4f5874` | Bomb pieces | Inferred |
| `0x4f58a4` | Stage | Inferred |
| `0x4db508` | Random number state. Each step is `(x ^ 0x9630) - 0x6553` | Read |
| `0x4db510` | Second random number state, same formula | Read |

Reimu A should be character 0, shot 0, because the file table is indexed by `shot + character * 2` and starts with `pl00a.sht`. **Inferred.**

## Managers

Each manager has a global pointer. The priorities come from a public table of update priorities, and they matched the code here. **Read**, except where marked.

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
| `+0x5e0` | Position X, float | Read |
| `+0x5e4` | Position Y, float | Read |
| `+0x5ec` | Position X, integer in 1/128 pixels | Inferred from the Y equivalent |
| `+0x5f0` | Position Y, integer in 1/128 pixels | Read |
| `+0x684` | State: 0 is spawning, 1 is normal, 2 is dying. 4 also exists | Read for 0 to 2, 4 unknown |
| `+0x690` | Frames in the current state | Read |

`0x44f5e0` handles a death: it subtracts a life and sets the state to 2. `0x44dbd0` is the player update, and `0x44d330` is probably normal movement. **Hitbox: unknown.**

## Bullets

- **Array:** 2,001 bullets of `0x13f4` bytes each, at manager `+0x8c`. **Read.**
- **Active list:** a linked list starting at manager `+0x80`. Each node holds the bullet at `+0` and the next node at `+4`. **Read.**

| Offset | What | Status |
|---|---|---|
| `+0x20` | Flags | Read |
| `+0xbc0` | Position X | Read |
| `+0xbc4` | Position Y | Read |
| `+0xbc8` | Position Z | Read |
| `+0xbcc` | Velocity X | Read |
| `+0xbd0` | Velocity Y | Read |
| `+0xbd4` | Velocity Z | Read |
| `+0xc00` | Sprite or type, probably | Inferred |
| `+0xc04` | Movement effect flags | Read |
| `+0xc0e` | State (16-bit). 1 and 2 are both used | Read, the meanings are unknown |

The screen culling checks use half-widths of 192 and a height of 448, so X is probably centered, running from -192 to 192. **Inferred. Bullet hitbox: unknown.**

## Enemies

- **List:** starts at manager `+0xd0`. Each node holds the enemy at `+0` and the next node at `+4`. **Read.**
- **Size:** `0x530c` bytes each. **Read.**
- **`+0x5244`:** flags. **Read.**
- **Position, HP, hitbox and boss flag: unknown.**

## Lasers

- **List:** starts at manager `+0x18`. Each laser holds the next one at `+0x8`, and has a vtable, because there are several laser types. **Read.**
- **Types:** line, infinite, beam and curve, from text in the program. **Read.**
- **Count:** at manager `+0x5d4`. **Inferred.**
- **Position, angle, length and width: unknown.** Curved lasers will need extra care.

## Items

- **Array:** 3,096 slots of `0x1258` bytes each, at manager `+0x14`. **Read.**
- **State:** at item `+0xbf0`. 0 means empty. **Read.**
- **Position and type: unknown.**

## Still to find

- Restarting a run: pause menu retry, and how a run ends.
- Enemy, laser and item fields, and all hitboxes.
- Boss and spell card state.
- TH14's own systems, such as item cancels.
