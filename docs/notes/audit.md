# Look-ahead audit

A permanent test that the look-ahead (what the network is told about where bullets will be and
whether they touch the player) matches the real game. It runs the main game (stages 1 to 6) and
checks every bullet on every frame. Run it when a new stage is mapped, and after any change to the
look-ahead. The goal is zero disagreements in every stage.

Code: `native/audit.c` (in the hook), `tools/train/audit.py` (driver and report). Shared block
version 25 adds `audit`, `audit_seed` and `audit_frames`.

## What it checks

Upgraded 2026-12-19 (report version 2) after the second review. "Exact" means within 0.01 px.
Each frame, for each bullet in state 1 or 2 that can hit, the look-ahead's own prediction
(`observe_audit_path`, which uses the same `bullet_path`, `bullet_offset` and spawn rules as the
network's inputs) is stored for every frame 1 to 30 ahead, with the action the player holds from
then on. When each of those frames comes, it is checked:

- **Paths.** The bullet's real position, at every frame ahead (per attack), and grouped by every
  movement effect flag (`+0xc04`) the bullet carried in between at 1, 2, 4, 8, 16 and 30 ahead.
- **Hitbox size.** The radius the game's circle test uses (the width, times the scale only with
  flag `0x40`) against the predicted one.
- **Test timing.** How many times the game tested the bullet against the player in that frame's
  update (counted by the hit-test wrapper) against the predicted number (0, 1, or 2 on the frame a
  spawning bullet switches to flying). Also whether the game tested it after moving it (its place
  at the test is where it is seen next frame) or before.
- **Removal.** A bullet that disappears (leaves the list, can't hit any more, or its slot holds a
  new bullet) against the predictions made before it, with what it became (state 0 removed, 3 hit
  the player, 4 cancelled, ...). Bullets removed by a hit on the player are counted apart. Also
  checks of bullets still there that a prediction said would be gone.
- Predictions made in an earlier attack aren't checked (the game clears bullets between attacks),
  and predictions that depend on the action held aren't checked once the action changes.
- **Hits.** The game's own verdict. The game tests each bullet against the player with `0x416d70`,
  which returns 1 for a hit and 2 for a graze. The audit replaces its three calls with a wrapper
  that first asks the look-ahead's geometry (`observe_audit_touch`: the same radius and touch
  distance) whether the bullet touches, then calls the game's test and compares. The third call
  passes 1, a graze-only test that never returns a hit, so it isn't counted. Tests during a
  dialogue, or while the player isn't in state 1, are left out, because the game says no hit then.
  Invincibility only stops the kill function (`0x44f7a0`), so the test still runs and still
  returns 1. Disagreements within 0.01 px of the touching distance are counted apart.
- **The player.** The look-ahead's movement for the action actually held against where the player
  really is, every frame 1 to 30 ahead, while the same action is held.
- **Path pool.** Times a bullet that needed a path was left flying straight because the pool was
  full (also written to the hook log in training and evaluation).
- **Survey, per attack.** Movement effects seen, hitbox shapes (circle or box, scaled or not, width,
  height, scale), lasers by type, the player's radius and box, its step sizes and speed factor, and
  whether its hitbox has grown (`+0x182d4` bit `0x10`).

An attack starts when the stage, the boss, its phase entry or its spell flag changes, or the boss
timer goes back. A boss that appears before the stage's first dialogue counts as a midboss.

## How it plays

The player is invincible and wanders, seeded by `audit_seed`: a new target every 40 to 100 frames
(a quarter of the moves focused). Half the targets are random spots in the lower part of the
screen, a quarter lie past an edge or corner so the player presses into the wall (checking the
walls, and holding one action for long), an eighth are where it already is (standing still), and
the rest random spots anywhere. It shoots only during a midboss's non-spell attack: a midboss that
isn't beaten leaves without its spell card (seen in Stage 1), and every other attack times out and
so plays in full. Copies run with drawing off.

    python tools/train/audit.py run --name audit-1 --copies 3 --last-stage 6
    python tools/train/audit.py report --name audit-1

Each copy's hook writes `runs/<copy job>/hook.log.audit` (JSON, every 3,600 frames and at the end),
and the driver writes `runs/<name>/report.txt`, with problems first.

## What the game's hit tests do (read from the code)

- `0x416d70`, per bullet: flag `0x2` must be set (can hit). With `0x10` set it uses the circle test
  `0x44efa0` with radius = width, times the scale `+0x13bc` only if `0x40` is also set. Without
  `0x10` it uses the box test `0x44ee80` with the width and height, scaled only if `0x40` is set.
  A hit sets the bullet to state 3, unless `+0x24` is set.
- `0x44efa0`, circle: hit when distance² < player radius² + radius². The player radius is the
  float at `+4` in the block at player `+0x688`; when the player's hitbox has grown it is
  multiplied by `+0x18308` and by 3.6 (the constant at `0x4c1ab8`). A hit returns 0 during a dialogue, 2 for a graze-only test, 0 while
  the player is in state 2, 3 or 4, and otherwise calls the kill function `0x44f7a0` (unless the
  player is in its invincible time at `+0x182c4`) and returns 1.
- `0x44ee80`, box: an axis-aligned box of half the width and height around the bullet, against the
  player's own box at player `+0x630` (left), `+0x634` (top), `+0x63c` (right), `+0x640` (bottom).
  Not rotated, and not a circle. The same dialogue and player-state rules apply. A graze is the
  same test with the bullet's box 24 pixels larger on each side.

## Effect 0x10: stop and turn (read from `0x419ae0`, confirmed live)

Until its count (`+0x1054`) reaches its limit (`+0x1050`), the bullet slows evenly from its speed to
0 over `+0x104c` frames, then takes a new angle and the speed at `+0x102c`. The new angle depends on
the mode at `+0x1058`: 0 and 5 add the offset `+0x1030` to its angle; 1 and 6 aim at the player
then add the offset; 3 uses a stored angle `+0x12b8` plus the offset; 4 uses the offset alone; 2
calls `0x44ee00` (not read yet). Checked against the Stage 1 midboss: a Python copy of these rules
predicted every 0x10 bullet with 0.00 px error up to 30 frames ahead.

## Bullet movement, as read from the code (step 1 of the fixes, done)

**Status: checked against the game (2026-12-19)** by a Python copy of these rules
(`tools/train/bullet_rules.py`) on recorded bullets; see "The Python copy, checked" below. Where
this section and that one differ, that one has the measured answer.

**The frame update (`0x4166d0` onwards), for a bullet in state 1:**
1. Unless flag `0x4000000` is set, run the bullet's effect queue (`0x418140`, below).
2. Apply the movement effects that are set, in this order: `0x1` burst (`0x419490`), `0x4`
   acceleration (`0x419560`), `0x200000` second acceleration (`0x419780`), `0x8` turn
   (`0x419970`), `0x10` stop and turn (`0x419ae0`), `0x40` (`0x41a1a0`), `0x20000` (`0x41a4f0`),
   `0x80000` (`0x41a750`), `0x100` (`0x41a830`). Each returns 1 on the frame it finishes (and
   clears its own flag).
3. Wait `0x80000000`: counts `+0x10ac` down by one a frame; when it is already at 0 or below,
   the flag is cleared (counts as finishing).
4. Wait `0x4000000`: counts `+0x12ec` down; while counting, sets `+0x20` bit `0x200` (the bullet
   doesn't move); at 0 clears both (counts as finishing).
5. **If anything finished, go back to step 1 in the same frame**, so the queue can start the next
   effect at once.
6. Unless `+0x20` bit `0x200` is set, move: position += velocity (`+0xbcc`) × game speed
   (`0x4d8f58`, 1.0).
7. Then `0x1000` (`0x41a380`, after the move, probably the screen edge); `0x100` keeps the bullet
   from being removed off screen. Not read yet.

`0x400000` (`0x416781`, before all of this): interpolates the hitbox scale `+0x13bc`. Not a
movement: the bullet's hitbox grows or shrinks over time.

**`0x4` and `0x200000`, acceleration:** until the count (`+0xf8c`, `+0x1214`) reaches its limit
(`+0xfbc`, `+0x1244`): speed += a number (`+0xf9c`, `+0x1224`); velocity += a vector (`+0xfb0`,
`+0x1238`); if either velocity part is above 0.0001 in size, the angle becomes atan2(vy, vx) (kept
within ±π); count += 1. **Only `0x4` then sets the speed to the velocity's length; `0x200000`
keeps speed + its step** (`0x419780` has no square root; measured: the game's speed goes up by
exactly the step). The two are otherwise the same.

**`0x40`, bounce (`0x41a1a0`):** when the bullet reaches an edge of its box (the play area by
default), reflects its angle for each side allowed by `+0x10a0` (bits 1, 2, 4, 8: four small
functions at `0x41a000`, `0x41a0d0`, `0x419ed0`, `0x419d90`, not read yet), sets the speed to
`+0x1074` unless that is ≤ −990, and rebuilds the velocity; after `+0x1098` bounces the flag
clears. Not seen in the whole-game audit.

**`0x1000`, wrap (`0x41a380`, after the move):** when the bullet is fully past an edge allowed by
`+0x112c` (bits 1 top, 2 bottom, 4 left, 8 right), it is moved to the opposite edge (by the screen
size plus its sprite size); after `+0x1128` wraps the flag clears. This is where the 632 px errors
come from.

**`0x20000`, move to a point (`0x41a4f0`):** each frame the velocity is the step to the next
point of an eased path (`0x409bd0`) from the start to the target; at the end the bullet is put
exactly on the target. Not seen in the whole-game audit.

**`0x80000` (`0x41a750`):** adds a fixed vector to the position each frame for `+0x11fc` frames
(on top of the normal move). On finishing it clears flags `0x1` and `0x8`, not its own (as read;
odd). Not seen in the whole-game audit.

**`0x100` (`0x41a830`):** a countdown only; while set, the bullet isn't removed off screen. Not a
movement.

**`0x8`, turn:** until `+0xfd4` reaches `+0x1004`: angle += `+0xfe8` (kept within ±π); speed +=
`+0xfe4`; velocity = (cos angle, sin angle) × speed. The look-ahead already does this.

**The queue (`0x418140`):** each bullet holds up to 18 entries of 44 bytes from `+0xc28`; the next
one to run is `+0xc20`. An entry's effect is its flag value at entry `+0x20`. It runs only if
that effect isn't already active, and only if no effect other than `0x100` is active unless
entry `+0x24` is set. Running an entry sets the effect's flag and fields from the entry, then moves
on to the next entry in the same pass. So the whole future of a bullet is in the bullet itself.
Entry `0x4`: acceleration = entry `+0`; angle = the bullet's own if entry `+4` ≤ −990, aimed at the
player plus entry `+8` if ≥ 990, else entry `+4`; duration = entry `+0x10`; the vector =
(cos, sin)(angle) × acceleration. Entry fields: floats at `+0`, `+4`, `+8`, `+0xc`; ints at `+0x10`, `+0x14`, `+0x18`, `+0x1c`. An
angle of −990 or less means "keep the bullet's own", 990 or more means "aimed at the player"
(`0x44ee00`, from the bullet's position) plus an offset.

| Entry | What it does | Matters for the look-ahead |
|---|---|---|
| `0x1` | Starts the burst (flag `0x1`) | Movement: modelled |
| `0x2` | Back into the spawn state (state 2), stepped back by its velocity times a constant | Movement and harmless time |
| `0x4` | Acceleration (flag `0x4`), as above | Movement |
| `0x8` | Turn (flag `0x8`): speed change `+0`, turn rate `+4`, frames `+0x10` | Movement: modelled once started |
| `0x10` | Stop and turn (flag `0x10`): new speed `+4` (or the current one), wait `+0x10`, times `+0x14`, mode `+0x18`. Some modes use the game's random numbers (`0x4034b0`) | Movement; random modes can't be predicted exactly |
| `0x20` | Nothing | |
| `0x40` | Flag `0x40` with a count `+0`, a box (`+4`, `+8` if `+0x14` has `0x20`, else 384 × 448, the play area), `+0x10`, `+0x14`. Probably bouncing off the edges; handler not read yet | Movement |
| `0x80` | `+0x24` = `+0x10`: frames in which a hit doesn't remove the bullet | No |
| `0x100` | Flag `0x100` with a timer: kept when off screen | No |
| `0x200` | Changes the bullet's type, **including its hitbox size** | Hitbox |
| `0x400` | Removes the bullet | Danger ends |
| `0x800` | Plays a sound | No |
| `0x1000` | Flag `0x1000` with `+0x10`, `+0x14`; handler (after the move) not read yet | Movement |
| `0x2000` | Splits: takes the next entry (always `0x4000` in the game) as its settings, fires new bullets from this one (copying the rest of its queue), then removes this one (`0x41ac70`) | New bullets; danger ends |
| `0x4000` | Settings for the `0x2000` before it; does nothing alone | |
| `0x8000` | Sets `+0xbe8` = `+0x10` (unknown) | Unknown |
| `0x10000` | Jumps to entry `+0x10`: **the queue can loop** | Order |
| `0x20000` | Flag `0x20000`: moves to a point (`+0`, `+4`, relative if `+0x14` has `0x100`) over `+0x10` frames, with an easing mode; handler not read yet | Movement |
| `0x40000` | Once: new angle (kept, fixed, or aimed) and speed `+4` (unless ≤ −990), velocity from them | Movement (no flag left behind) |
| `0x80000` | Flag `0x80000`: a vector from angle `+0` and length `+4`, for `+0x10` frames; handler not read yet | Movement |
| `0x100000` | Drawing flags | No |
| `0x200000` | Second acceleration (flag `0x200000`): reaches speed `+0` over `+0x10` frames along an angle (kept, fixed or aimed) | Movement |
| `0x400000` | Hitbox scale from `+0` to `+4` over `+0x10` frames (mode `+0x14`), and sets the scaled-hitbox flag | Hitbox |
| `0x800000` | Stores the bullet's position, angle and speed (used by `0x10` mode 3) | Movement, later |
| `0x1000000` | Creates something else (`0x421ef0`, probably an enemy or effect) | Unknown |
| `0x2000000` | Sets `+0xc24` = `+0x10` | Unknown |
| `0x4000000` | Waits `+0x10` frames, frozen in place | Movement (stands still) |
| `0x80000000` | Waits `+0x10` frames, moving as it was | Order |

## The Python copy, checked against recorded bullets (2026-12-19)

**How.** `audit.py run --record` sets `audit` to 2: the hook audits as usual and also, every 300
frames, picks up to 32 live bullets at random, writes each one whole (`0x13f4` bytes, and 128 bytes
of its sprite), then a few fields of each (position, velocity, state, effects, queue position,
scale, sprite size, ...) for the next 30 frames, and the player's place each frame
(`runs/<copy job>/hook.log.record`, about 100 MB for the whole game). `bullet_rules.py check` runs
its own copy of the bullet update (single precision like the game) on each recorded bullet and
compares every frame 1 to 30 ahead. Run on one whole game (seed 4): 472 recordings, 14,726 bullets,
all six stages.

**Result: every movement rule the main game uses is copied exactly.** Of 389,474 position checks,
19 are more than 0.01 px off (all one bullet, below), and every other check is within 0.0001 px.
Removal: 2,735 predicted on the right frame, 3 wrong (below). Hitbox scale: right in every check.
427 bullets cleared by the game (state 4: a bomb, the end of an attack) are left out, as decided.

**What the check found or confirmed:**
- **Aiming uses the player's place after the player has moved in that frame** (the player updates
  before the bullets). With the place from before the move, aimed bullets were up to 7 px off by
  30 frames; with this rule they are exact. The look-ahead must aim from the player's place
  after the move the action makes in that same frame.
- **`0x200000` doesn't set the speed from the velocity** (above). This was the 0.01 to 1 px error
  of Stage 6's bullets that accelerate and turn at once.
- **When anything finishes in a frame, the whole update runs again from the queue**, and effects
  still active run a second time in that frame.
- **`0x10` (stop and turn):** after a turn that isn't the last, the frame count is already 1 at the
  end of that frame (it steps right after being reset).
- **Spawning ends on the update that starts with the timer (`+0x13c4`) at 14**, for every new
  bullet seen (the game's own switch is a flag its sprite sets, `+0x4d4`). That update moves half
  the velocity, then runs the whole flying update too (queue, effects, a full move).
- **Sent back to spawning by the queue (`0x2`) in flight** (Stage 3): that update moves the bullet
  back 4 × its velocity, then on through the effects and a full move; the next update is a spawning
  one (half the velocity) that switches back to flying at once (48 of 48 seen). Its timer doesn't
  go back, so the game keeps testing it against the player.
- **Removal off screen** (`0x416c40`, after the move and the wrap; not while `0x100` is active or
  while `+0xbfc` is 1 or more, which counts down each frame): removed when x ± half the sprite's
  `+0x38` × the hitbox scale is past ±192, or y ± half its `+0x34` × the scale is past −64 or 448
  (touching counts). The sprite (`+0x54`) is the one from before this frame's animation step.
  The bullet leaves the list in that same frame.
- **Wrap (`0x1000`)**: only when the bullet is out past x ±192 or y 0 and 448 by half its sprite
  (not scaled); it moves by 384 + the sprite's `+0x38` across, or 448 + its `+0x34` down or up.
- **Hitbox scale (`0x400000`)**: at the start of the update, linear from start to end over its
  frames (mode 0, the only one the game uses); at the end the effect clears, and the scaled-hitbox
  flag `0x40` too if the scale ends at 1.
- **The sprite's size changes only with a type change (queue `0x200`)**, at once or a few frames
  later; never when spawning ends, and never otherwise in flight. All 3 wrong removals and the 19
  off checks (a type change, then a wrap that used the new, smaller sprite in the same update) are
  this. The copy here takes each frame's sprite size from the recording; with only the size at the
  start of the prediction, 68 removals and 61 checks (Stage 5 wraps) would be wrong. **Open:** the
  sprite size after a type change. The new type's hitbox size is in a table the hook can read
  (`0x4d1e90` + type × `0x114`, width at `+0x104`), but the sprite size comes from the animation.
- Not in the copy: the bullets a split (`0x2000`) creates (the parent's removal is), and lasers.
- The recorder found that the audit counted bullet slots with `0x13c8` bytes per bullet; the real
  size is `0x13f4` (th14-map.md). Slot numbers stayed unique, so no result changed; fixed.

    python tools/train/audit.py run --name record-1 --copies 1 --last-stage 6 --build build-audit2 --record
    python tools/train/bullet_rules.py check --record runs/record-1-copy0/hook.log.record
    python tools/train/bullet_rules.py show --record ... --stage 6 --frame 4500 --bullet 1

## Which queue steps the game uses (survey, 2026-12-19)

A one-off survey (a scratch script, not committed) played the whole main game like the audit and
read the queue of every bullet it saw: 964,420 bullets, sampled about once every 58 frames, so an
attack made only of bullets living under a second could be missed (the audit checks every frame,
so anything missed still shows up there).

- Used: `0x2` (every bullet), `0x200000`, `0x800`, `0x80000000`, `0x100000`, `0x200` (stages 5,
  6), `0x8`, `0x400` (2, 4), `0x1`, `0x2000000` (2, 6), `0x2000` + `0x4000` (3, 4), `0x10` (1, 4,
  6), `0x80` (5, 6), `0x4`, `0x4000000` (3, 4), `0x10000` loops (4, 6), `0x1000` (5), `0x400000`
  (6), `0x8000` (4, 6), `0x100` (4).
- Never seen: `0x40`, `0x20000`, `0x40000`, `0x80000`, `0x800000`, `0x1000000`.
- `0x10` modes: 0 (stages 1, 4, 6), 4 (stage 4), 1 (aimed, stage 6). **The random modes 5 and 6
  and the unread mode 2 never appear, so every bullet movement in the main game can be predicted
  exactly.**
- Aimed at the player: `0x200000` when it starts (54,220 bullets, stages 4 and 6), `0x4` (2,951,
  stage 6), `0x10` mode 1 (6,050, stage 6). None in stages 1, 2, 3 and 5.

## Decisions for the fix (agreed 2026-12-19)

1. Aimed effects are predicted per move: for each of the 18 moves, the bullet aims where the
   player would be under that move at the aim frame. Exact while a move is held, which every
   look-ahead answer assumes anyway. An independent review reached the same choice.
2. Random turns need no handling (none in the main game).
3. Hitbox size changes (`0x400000`, `0x200`) are modelled over the prediction, checked against the
   game's own hit test to zero mismatches.
4. Speed: correct first, then measure with a trace, optimise without losing exactness, report.
5. Each bullet's own inputs and the ranking of bullets use one path: for an aimed bullet, aimed as
   if the player stands still (exact once it has aimed). The 18-move look-ahead keeps the per-move
   paths.
6. "Exact" means at most 0.01 px; anything larger is a bug to trace. Hits: zero mismatches, except
   bullets within 0.01 px of the touching distance, which are counted separately. The largest
   rounding error seen is reported.
7. Old networks stay testable on the current build (`native/build-fix`), which is left as it is;
   the new look-ahead goes into a new build folder.

A second independent review agreed with the plan and these decisions, and added: upgrade the
audit first (every frame 1 to 30 ahead, predicted hitbox size per frame, bullets removed or split
when predicted, path pool overflow counted, bullet clears left out, more seeds, focused play and
walls, aim compared only while a move is held); check the player model (walls, speeds, item 12)
and hit timing (item 15) before the aim work; model removal off screen; count any random `0x10`
mode or mode 2 if one ever appears.

**Order of work:** upgrade the audit; check the player model and hit timing; Python copy of the
rules against live bullets; the C changes one at a time with the audit after each; trace, the
observation check and speed.

## Player movement and hit timing, from the code and the upgraded audit (2026-12-19)

- **The player's position is a whole number of 1/128 px steps** (`+0x5ec`, `+0x5f0`; read in
  `0x44d5f2`), moved each frame by a whole number of steps per axis: 576 straight and 407 diagonal
  at full speed, 256 and 181 focused (`+0x5f4`, `+0x5fc`, `+0x5f8`, `+0x600`; `+0x680` of 5 or more
  picks the diagonal ones), times the direction, less a term from `+0xd6e0`/`+0xd6e4`, times the
  factor `+0xd6dc`, rounded towards 0. **Measured in all six stages:** the same four sizes, the
  factor always 1 and the term always 0 (the code sets the factor to 0.2 or 0.33 in places, never
  seen). The clamp is -0x5c00 to 0x5c00 and 0x1000 to 0xd800 steps: x -184 to 184, y 32 to 432,
  exactly the look-ahead's limits (now confirmed). The look-ahead used 4.5 / sqrt 2 = 3.182 px per
  axis for diagonals instead of 3.1797, 0.097 px off after 30 frames; it now uses the steps, and
  the audit finds the movement exact (0.000 px) everywhere except the position jumps of item 12.
- **Focus only counts while the enemy manager's `+0xd8` is nonzero and the player's `+0x6a4` is 4 or
  more** (`0x44d3ec`); otherwise the player moves at full speed whatever the focus key. `+0xd8` is 0
  for about the first 30 frames of every stage after the first (measured: focused moves went at full
  speed then). The look-ahead now reads both: with `+0xd8` at 0 a focused action is predicted at
  full speed for the whole look-ahead (when it turns on isn't known in advance; it happens once per
  stage, before any bullets). **Result: player movement exact (0.000 px) in stages 1 to 5.**
- **Stage 6 moves the player twice by script,** at stage frames 59,565 (1.13 px extra on one frame)
  and 59,777 (put at the bottom of the screen), the same frames on every seed. Not predictable from
  the player's state; once per run each.
- **A spawning bullet is first tested 9 − timer frames ahead, not 8 − timer.** In state 2 the game
  tests only if the timer at `+0x13c4` is already 8 at the start of the update (`0x41684f`); the
  timer goes up after. The look-ahead started one frame early (harmless: a warning one frame
  early). Fixed; test timing is now exact in stages 1, 2 and 5; the rest in stages 3, 4 and 6 comes
  from queue steps not modelled yet.
- **The game tests a bullet after moving it** in all but a few cases: 7,609 in Stage 5 (screen
  wrap, `0x1000`, moves it after the test) and 3 in Stage 3, to look at with the queue work.

## The C copy in the look-ahead, made exact (2026-12-19)

The look-ahead (`native/observe.c`) runs a C copy of the bullet update for every bullet that isn't
simply flying straight. What it needed beyond the Python copy above, all read from the code and
checked by whole-game audits (3 copies each, about 240,000 frames per copy):

- **The bullet's animation script** (animation player at bullet `+0x28`, interpreter `0x46fe50`):
  a copy of the 18 instruction types bullet scripts use. It decides when a spawn ends (the bullet
  flies once the script sets `I0`, `+0x4d4`), the sprite (used by the off-screen test and the wrap),
  deletion (instruction type 1 or −1), and restarts after a type change (`0x418645`: the new type's
  script loads with one immediate step, interrupt 2 if the colour has bit `0x8000`; the new sprite
  applies within the same update) or a respawn (interrupt `7 + entry int0`). Falls back to a guess
  only if a bullet has animation callbacks other than the bullet sprite one (none seen).
- **The player-distance rule, Stage 6** (special enemy-script function 4, `0x42cb00`, table
  `0x4d4cf0`): each frame it runs, a bullet with `+0xbe8` = 1 within the enemy's `+0x29c` of the
  player gets `+0xbe8` = 2, queue entry 5 and its effects cleared; one with `+0xbe8` = 2 at least
  `+0x2a0` away gets `+0xbe8` = 1, entry 14. Enemies update after the player and before the bullets,
  so it sees the player after its move and the bullet before its update. The hook replaces the
  table entry with a wrapper that calls the game's function unchanged and notes the frame and the
  two distances (seen: 64 and 128, 10,800 calls per game); the copy applies the rule while it ran
  in the last frame, and gives such bullets a path per move once some move could change the outcome.
- **Where the test happens:** a flying update tests after the move and before the wrap (`0x1000`),
  so the copy keeps the place of each update's last test apart from where the bullet ends up.
- **The grown player hitbox, Stage 6 fourth boss spell:** the look-ahead uses the player's radius
  for each frame ahead: × `+0x18308` × 3.6 while bit `0x10` of `+0x182d4` is set, with the growth's
  interpolator (`0x414140`, mode 0: start + (end − start) × time / frames, time stepping by 1 a
  frame, then the end value) stepped once per frame. Hits in that spell: before, 715 game-only
  hits; after, 0.
- **A hit ends the bullet's update:** when the test returns a hit, the bullet update stops there
  (`0x416864`, `0x416e0e`); a bullet with `+0x24` set stays in play. Its spawn doesn't end and it
  doesn't move on that frame. The look-ahead ends a path at its first hit anyway, so the audit
  leaves out predictions across such hits.

**Fixes in the audit itself:** a game test is counted only for the bullet with the same age
(`+0x13d8`, counted up at the start of each update), because a bullet removed in a frame can have
its slot taken by a new bullet in that same frame (this was the "game tested more" in Stage 4,
25,576 checks); the predicted test place is compared with where the game tested (replacing the
"tested before its move" count, which came from the wrap); each test's call site is recorded for
the timing examples.

**Result (`audit-v3-full9`):** in stages 1 to 6, bullet paths, hitbox sizes, test timing, test
places and removals all **exact** (within 0.01 px), apart from:
- Stage 6, after the final boss is beaten (attack "phase −1 spell #6"): the ending's slowdown. It
  doesn't matter for play.
- The player's grown radius in the 30 frames before the enemy script starts the growth or puts it
  back (up to 19.6 px: 3 × 3.6 × 2 against 2). The script's timing isn't something the look-ahead
  can know.
- A few bullets per run deleted by the game's clear at the end of an attack (state 0 off screen,
  not state 4 like the others): clears are left out by decision, and these are part of one.
- ~~Once in one copy of one run (`audit-v3-full9`, Stage 4 frame 3949): 9 flying bullets tested twice
  in one update.~~ Explained later the same day: a new bullet took a removed bullet's slot in the
  same frame *with the same age* (it happens about 10,000 times a copy). The audit now counts a
  second test in a frame for the same slot only when it is the flight test following the spawn
  test (`_ReturnAddress()` gives the call site); otherwise the count starts again.
- Player movement: a scripted move in Stage 6 (166 px in one frame), and up to 0.3 px in the
  final spell's slowdown.

Also fixed later the same day: 17 removal checks in Stage 6's fifth boss attack, where the audit
compared removals for a predicted move the player didn't make (aimed predictions are now left out
of the removal check when the move differs).

## Lasers and enemy bodies (2026-12-19)

**Lasers**, read from the code. The laser manager is at `0x4db664` (list at `+0x18`, next at
`+0x8`). Its loop (`0x43a570`) calls each laser's update (vtable slot 4); `+0xc & 6` is a deletion
countdown. The main game has two laser types:

- **Line laser** (vtable `0x4be434`, update `0x43be20`, hit test `0x43c250`): position `+0x54`,
  velocity `+0x60`, angle `+0x6c`, length `+0x70`, width `+0x74`, growth speed `+0x78`, travel
  `+0x7c`, maximum length `+0x5d0`, cut `+0x5d8`, grace `+0x5a4`. Each update it grows (length +=
  speed up to the maximum) or flies (travel += speed, position += velocity, cut at `+0x5d8`), counts
  down its grace or is removed when both ends are off screen by more than its width, then tests the
  player: only when length > 16 and width > 3, a rectangle starting at position + polar(angle,
  length / 10), length × 4/5 long, width argument w < 32 ? w / 2 : w − (w + 16) / 2.
- **Curved laser** (vtable `0x4be2fc`, update `0x440910`, hit test `0x440d80`): nodes at `+0x14ac`
  (count `+0x5e0`, 0x20 bytes each), node i placed at time `+0x48` − i along a list of pieces
  (`0x440f60` for the first node, `0x441430` for the rest; the copy calls the game's own two
  functions, which only read the laser), a rectangle per segment once the running length reaches
  16.
- **The rectangle test** (`0x44f0b0`): the player's offset rotated by −angle in single precision
  from double sin/cos, against half the player's box (`+0x648`, `+0x64c`).
- **Effect `0x40`, reflect** (handler `0x43b730`, vtable slot 20): when the tip is past a screen edge
  it reflects at (`+0x1e0` bits 1 top, 2 bottom, 4 left, 8 right), it starts a new laser and clears
  itself, and the laser's update goes on in the same frame. Copied; afterwards the copy goes on
  plainly if nothing waits in the laser's queue (`0x43b060`: entries at `+0x5f4`, 0x2c bytes, type
  at `+0x20`, next at `+0x594`), and holds the laser still otherwise.
- **Cuts** (vtable slot 8 `0x43c500` / `0x442a00`: cut around a point; slot 9 `0x43d300` /
  `0x4433d0`: cut by area; slot 10 `0x43da10` / `0x4436d0`: cancel). The hit test cuts the laser
  around the player whenever it touches them (`0x43c36e`, `0x440e85`). In the audit the player
  can't die, so this happens thousands of times a run. The audit hooks these slots and leaves out
  predictions across a cut, as with bullet hits; a cancel called from the laser's own queue (return
  address `0x43b5c9` / `0x4423d5`) is script behaviour and isn't left out (none were seen).

What the copy doesn't follow: other effects and the rest of the laser queue (a laser with any other
effect, or being deleted, is held still and counted as such), and lasers of other types (none seen).

**Result (`audit-v3-full18`, 3 copies, whole game):** every laser rectangle predicted 1, 8 and 30
frames ahead **exact** (0 off by more than 0.01 px, out of about 100 million curved and 6 million
line rectangles) in stages 2, 3, 4 and 6, with the rectangle count exact too, apart from:
- tens to a few hundred per attack (out of hundreds of thousands) of lasers removed within 8 or 30
  frames when predicted to stay. Never at 1 frame, so the game marked them for deletion first:
  probably the laser queue (not copied);
- post-defeat endings (phase −1), as with bullets.

Before these fixes (`audit-v3-full12`): about 1–4% of line-laser rectangles off, up to 205 px, and
Stage 6's reflecting lasers 594,678 off.

**Enemy bodies.** The contact test is in the enemy update (`0x4238b0`, record at enemy + `0x11f0`):
none when flags (`+0x4054`) have `0x22` or `0x4000000` or `+0x4004` > 0; a custom function
(`+0x4118`) if set; a rotated box with flag `0x1000`; otherwise the same circle test as bullets
(`0x44efa0`: hit when distance² < r² + player r², radius × 3.6 × `+0x18308` while the player is
grown) with r = `+0x118` / 2. The audit found **no** enemy with a rotated box or its own test in the
whole game, so the look-ahead's circle is exact.

Movement (`0x4230d0`, run before the enemy's script each update): an absolute (`+0x88`) and a
relative (`+0xcc`) motion, each with speed and angle interpolators (`0x414140`, angle wrapped into
±π), an orbit (`0x42d370`) and an eased move to a point (`0x42cd40`), else velocity from speed and
angle (`0x403cd0`); both move (`0x403df0`); then the position follows absolute + relative
(`0x423750`), kept in a box with flag `0x20000`. An enemy with its own slow-down (`+0x14d4` > 0)
runs at game speed × (1 − it), clamped to 0..1. The look-ahead now runs a copy of this on a copy of
the record's first 0x510 bytes, calling the game's own helpers (they touch only the record they're
given and read the game speed), and gives each body a full path instead of a straight line.

**Result (`audit-v3-full18`):** enemy positions 1 frame ahead **exact** in nearly all checks: about
400 off out of 2.3 million (up to 4 px), against 50–90% off with the straight line before. At 8 and
30 frames, what remains is the enemy's script changing its movement (the script runs every update
and isn't copied): for example 3,382 of 98,327 off at 8 frames in Stage 1's first section, and most
of the Stage 4 boss's second spell, whose familiars change course often.

## When an enemy can be touched (2026-12-21)

**Read** from the code, and **checked** by the audit on every frame of the whole game (0 wrong):

- Each update the game moves the enemy, runs its script, then tests contact, so a change in update t
  counts from update t.
- No contact while the flags (`+0x5244`) have `0x22` or `0x4000000`, or the countdown at `+0x51f4` is
  above 0. The countdown drops after the test.
- The script runner is at `+0x52dc`, with its list of threads at `+0x11d0`. A thread has its clock at
  `+0` (float), the next instruction at `+4` and its difficulty bits at `+0x101c`.
- An instruction has its time at `+0`, opcode at `+4`, size at `+6`, a bit per variable argument at
  `+8`, difficulty bits at `+0xa` and arguments from `+0x10`. It runs once the clock reaches its time;
  then the clock goes up by the game speed.
- Followed: 23 (wait: takes its argument off the clock), 12 (jump), 502 (set flags), 503 (clear
  flags), 541 (start the countdown). A thread is followed no further than a call, a conditional jump
  or a value held in a variable; the state it had there is kept.

Three instructions hold a thread where it is, its clock too: 519 while a dialogue runs, 520 while there
is a boss, and 566. Reading stops there. The audit's "Whether enemies can
be touched" part reports this check.

## Movement orders (2026-12-21)

**Read** from the script machine (`0x425270`). An order run in update t moves the enemy from update
t + 1, because the game moves an enemy before running its script. Followed, when every value is written
in the instruction: 401, 403 (move to a point in N frames, with an easing mode), 436, 437 (the same,
from where it is), 404, 406, 428, 430 (set direction and speed), 405, 407, 429, 431 (ease to them), 440
to 443 (direction only), 444 to 447 (speed only). The value -999999 means "leave as it is"; flag
`0x80000` mirrors left and right.

**Not followed:** orders with values held in variables, orbits (408 to 411), curves (425, 426), and 412
and 413, the bosses' usual wandering, which picks its direction from the game's random numbers: when it
starts can be read, where it goes can't.

## Speed of the exact look-ahead (2026-12-19)

**How it's measured:** `audit.py run --speed ai|nolook|noai` plays the same wandering, invincible
game as the audit through all six stages, with the checks off, and every 2 frames makes a decision
as in training (inputs, both networks with 128 hidden units, sampling) without using it, so play is
the same in every mode (the frame counts match exactly). The hook times each frame and each
decision per stage, and the parts of building the inputs. 12 copies at once (as in training),
`build-audit2`, seed 7, no-draw speed, PC otherwise idle (2–8% CPU before starting). One run each.

Real frames per second per copy (median over the 12):

| Stage | No AI | AI, no look-ahead | AI with look-ahead, as first built | + laser tests sped up | + bullet paths carried on |
|---|---|---|---|---|---|
| 1 | 17,146 | 8,274 | 6,631 | 6,550 | 6,749 |
| 2 | 11,447 | 3,583 | 3,017 | 3,160 | 3,398 |
| 3 | 15,788 | 8,736 | 7,110 | 7,116 | 7,497 |
| 4 | 7,717 | 2,056 | 594 | 929 | 992 |
| 5 | 13,818 | 2,499 | 2,338 | 2,306 | 4,432 |
| 6 | 11,400 | 3,516 | 3,086 | 3,080 | 4,382 |

Time per decision in the last version, in µs (mean): Stage 1 168 (bullets with their paths 78,
look-ahead tests 47, network and the step record 20, enemy paths 12); Stage 2 356 (bullets 231);
Stage 4 1,668 (look-ahead tests 1,105, nearly all the curved lasers' copy and rectangles; bullets
491); Stage 5 282; Stage 6 252. "AI, no look-ahead" still runs the bullet copy (the bullet inputs use
its next-frame movement and removal time), which is why it costs so much in stages 2, 4 and 5.

The earlier figure (2026-12-16: the AI cost 14%) was measured waiting at the very start of Stage 1,
with almost no bullets; these are whole stages.

**Two speed-ups, both exact:**
- **Laser tests:** each rectangle's sin and cos of −angle are worked out once instead of once per
  move (the same expressions, so the same values), and a rectangle is skipped for a point farther
  from its start than length + width / 2 + the box's half-sizes + 2 px, which can't be a hit (a hit
  needs along in [−bw, length + bw] and |across| ≤ width / 2 + bh).
- **Bullet paths carried on:** each bullet's copied state after every update of its last path is
  kept (a ring of 31 states per bullet slot, about 29 MB per game copy). At the next observation, 1
  or 2 frames later, if the state read from the bullet now is byte for byte the copy's state after
  that many updates (apart from the update count) and the bullet's queue bytes are unchanged, the
  path is carried on: the copy depends only on that state, the queue and fixed game data, so it's
  the same as running it again; positions are kept absolute, so the offsets round the same. Aimed
  bullets, bullets under Stage 6's distance rule and paths that used a guess are always worked out
  afresh. 95% of paths were carried on in the speed run (98% in the audit, which observes every
  frame). Checked by whole-game audits through the same code (`audit-v3-full19`, `-full20`): results
  unchanged.

## The first run, before the fixes

The first whole-game run (2026-12-19) is in the [log](../log/index.md): hits exact except where the
player's hitbox grows (Stage 6, fourth boss spell card), no box bullets in the main game, movement
exact except at a few stage starts, and bullet paths wrong wherever unmodelled movement effects
act (`0x200000`, `0x80000000` with a following effect, `0x4`, `0x10`, `0x1000`, `0x400000`,
`0x4000000`, `0x100`).

## Not covered yet

- Enemy scripts (bullets they fire, and movement orders with values worked out as they run; simpler orders are followed since 2026-12-21) and the laser queue beyond the first
  effect: both are scripts the look-ahead doesn't copy.
