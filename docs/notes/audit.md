# Look-ahead audit

A permanent test that the look-ahead (what the network is told about where bullets will be and
whether they touch the player) matches the real game. It runs the main game (stages 1 to 6) and
checks every bullet on every frame. Run it when a new stage is mapped, and after any change to the
look-ahead. The goal is zero disagreements in every stage.

Code: `native/audit.c` (in the hook), `tools/train/audit.py` (driver and report). Shared block
version 25 adds `audit`, `audit_seed` and `audit_frames`.

## What it checks

- **Paths.** Each frame, for each bullet in state 1 or 2 that can hit, the look-ahead's own
  prediction (`observe_audit_path`, which calls the same `bullet_path` and `bullet_offset` as the
  network's inputs) is stored for 1, 2, 4, 8, 16 and 30 frames ahead. When those frames come, the
  bullet's real position is compared with it. Errors are grouped by attack, by every movement
  effect flag (`+0xc04`) the bullet carried in between, and by how far ahead.
- **Hits.** The game's own verdict. The game tests each bullet against the player with `0x416d70`,
  which returns 1 for a hit and 2 for a graze. The audit replaces its three calls with a wrapper
  that first asks the look-ahead's geometry (`observe_audit_touch`: the same radius and touch
  distance) whether the bullet touches, then calls the game's test and compares. The third call
  passes 1, a graze-only test that never returns a hit, so it isn't counted. Tests during a
  dialogue, or while the player isn't in state 1, are left out, because the game says no hit then.
  Invincibility only stops the kill function (`0x44f7a0`), so the test still runs and still
  returns 1.
- **Survey, per attack.** Movement effects seen, hitbox shapes (circle or box, scaled or not, width,
  height, scale), lasers by type, the player's radius and box, and whether the player's hitbox has
  grown (`+0x182d4` bit `0x10`).

An attack starts when the stage, the boss, its phase entry or its spell flag changes, or the boss
timer goes back. A boss that appears before the stage's first dialogue counts as a midboss.

## How it plays

The player is invincible and wanders: a random spot in the lower part of the screen every 40 to 100
frames, at full speed, seeded by `audit_seed`. It shoots only during a midboss's non-spell attack:
a midboss that isn't beaten leaves without its spell card (seen in Stage 1), and every other attack
times out and so plays in full. Copies run with drawing off.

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

## Results

The first whole-game run (2026-12-19) is in the [log](../log.md): hits exact except where the
player's hitbox grows (Stage 6, fourth boss spell card), no box bullets in the main game, movement
exact except at a few stage starts, and bullet paths wrong wherever unmodelled movement effects
act (`0x200000`, `0x80000000` with a following effect, `0x4`, `0x10`, `0x1000`, `0x400000`,
`0x4000000`, `0x100`).

## Not covered yet

- Laser hits and enemy-body contact (both are in the look-ahead, but only counted here).
- The look-ahead's timing rules: harmless until timer 8, and the double test when spawning ends.
