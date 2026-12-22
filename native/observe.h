// Builds what the AI sees, from game memory. See docs/notes/design.md, section 2.

#ifndef OBSERVE_H
#define OBSERVE_H

#include "shared.h"

// Settings that change what's built. Zero values give the agreed baseline.
#define OBS_NO_LOOKAHEAD 0x1    // look-ahead values all left at 1 (no hit seen)
#define OBS_NO_SUMMARY 0x2      // the count of every bullet left at 0
#define OBS_RANK_BY_DISTANCE 0x4 // pick the nearest bullets instead of the most threatening
#define OBS_GRID 0x8            // add the old 24 x 24 bullet density grid at the end
#define OBS_LEGACY 0x10         // the inputs before 2026-12-18 (589 with 64 bullets), for older networks
#define OBS_NO_DANGER 0x20      // no danger flags: the inputs of 2026-12-18 to 2026-12-20 (623), run 6 and earlier
#define OBS_OLD_SECTION 0x40    // the 5 Stage 1 section inputs instead of the 21 whole-game ones (677 with danger flags)
#define OBS_NO_EXTRA 0x80       // nothing after the danger flags: the inputs of 2026-12-21 (693), whole-run1 to about update 14,000
#define OBS_NO_HITBOX 0x100     // no hitbox size: the inputs of later on 2026-12-21 (949), whole-run1 to about update 16,500
#define OBS_SECTION_INPUTS 21   // stage (6), kind of section (4), boss or midboss phase (10), frames into it (1)
#define OBS_PHASES 10

#define OBS_DEFAULT_BULLETS 64
#define OBS_MAX_BULLETS 128
#define OBS_LASERS 8
#define OBS_ENEMIES 16
// Added at the end on 2026-12-21, so an older network can be carried on (net.py, grow_inputs): more lasers,
// by their real shape, and when each enemy given can hurt.
#define OBS_LASERS_NEAR 24
#define OBS_LASER_NEAR_INPUTS 10
#define OBS_ITEMS 8
// The player's hitbox size, added last (2026-12-21): how much its radius is over the usual, in 20 px. 0 except in
// Stage 6's fourth boss spell, which grows it from 2 px to 21.6.
#define OBS_HITBOX_SCALE 20.0f
#define OBS_LOOKAHEAD_FRAMES 30
// Danger flags (2026-12-20), 3 per move: 1 if the look-ahead shows holding it hits within this many frames.
// 2 is before the next decision (one every 2 frames) can change anything.
#define OBS_DANGER_LEVELS 3
static const int OBS_DANGER_FRAMES[OBS_DANGER_LEVELS] = {2, 4, 8};

// Where each group starts in the vector, in floats, and how many entries it has.
typedef struct {
    int player, section, bullets, summary, lookahead, lasers, enemies, boss, items, danger, lasers_near, contact, hitbox, grid, total;
    int bullet_count;
} ObsLayout;

// What the hook knows that isn't in game memory.
typedef struct {
    int section;          // 0 to 26: the whole game's sections in play order (episode.h SECTIONS)
    long section_frames;  // game frames since the section started
    int focused;          // the AI's last action had focus on
} ObsContext;

// Read back alongside a dump, for checking the vector against a screenshot.
typedef struct {
    float player_x, player_y, player_radius;
    long game_frame;
} ObsInfo;

void observe_layout(int bullets, unsigned flags, ObsLayout *layout);

// Fills `out` (layout->total floats).
void observe_build(const ObsLayout *layout, unsigned flags, const ObsContext *context, float *out,
                   ObsInfo *info);

// Forgets what earlier frames left behind (the item scan's timing, the boss phase's starting HP),
// so the inputs from here on depend only on the game from here on.
void observe_reset(void);

// For the death log: the `max` bullets, lasers and enemies nearest the player's hitbox, read from
// game memory now, nearest first. Returns how many were filled. NearObject is in shared.h.
int observe_near(int bullet_count, unsigned flags, NearObject *out, int max);

// For the look-ahead audit (audit.c), reading only. observe_audit_path gives the look-ahead's
// prediction for one bullet, frames 0 to OBS_LOOKAHEAD_FRAMES ahead, with the player holding
// `action` (see observe_audit_player): returns 0 if the bullet isn't in state 1 or 2.
// observe_audit_touch: whether the look-ahead counts it as touching at offset (dx, dy).
typedef struct {
    float dx[OBS_LOOKAHEAD_FRAMES + 1], dy[OBS_LOOKAHEAD_FRAMES + 1]; // offsets from where it is now
    float radius[OBS_LOOKAHEAD_FRAMES + 1];         // its hitbox radius, as the game's test uses it
    unsigned char tests[OBS_LOOKAHEAD_FRAMES + 1];  // times the game tests it against the player in frame t
    unsigned char alive[OBS_LOOKAHEAD_FRAMES + 1];  // 1 while it still exists and can hit
    int aimed;                                      // 1 if the path depends on the action held
    float tx[OBS_LOOKAHEAD_FRAMES + 1], ty[OBS_LOOKAHEAD_FRAMES + 1]; // offset of its last test in frame t
} ObsAuditPath;
int observe_audit_path(unsigned char *bullet, int action, ObsAuditPath *path);
// Times a bullet that needed a path was left flying straight because the path pool was full.
unsigned long observe_path_overflows(void);
// Bullets whose animation the look-ahead's copy couldn't follow (it then falls back to the measured
// spawn length and sprite sizes), since the game started.
unsigned long observe_anm_fallbacks(void);
// The Stage 6 player-distance rule (enemy-script function 4): times called since the game started,
// and its two distances at the last call.
void observe_near_rule(unsigned long *calls, float *in, float *out);
// Look-ahead observations made while the player grew in an interpolator mode it doesn't copy.
unsigned long observe_grow_guesses(void);
// For the audit: a laser's hit-test rectangles (the game's 0x44f0b0 arguments: start, length
// along, angle, width) after each of `count` numbers of updates (0 = as it is now).
#define OBS_LASER_RECTS 256
typedef struct { float x, y, len, angle, w; } ObsLaserRect;
typedef struct {
    int alive, frozen, n; // frozen: the copy assumed it stays as it is (effects or a state it doesn't follow)
    ObsLaserRect r[OBS_LASER_RECTS];
} ObsLaserPred;
// Microseconds spent in observe_build's parts, summed over calls: bullets (with their paths), the
// rest of the bullet inputs, lasers read, enemy paths, look-ahead tests (with the laser copy), the rest.
#define OBS_TIMING_PARTS 6
void observe_timing(double *out);
// Bullet paths carried on from an earlier observation (exact: see bullet_path) and worked out afresh.
void observe_path_cache(unsigned long *hits, unsigned long *misses);
void observe_audit_laser(unsigned char *laser, int count, const int *updates, ObsLaserPred *out);
// For the audit: an enemy's body as the look-ahead predicts it after h updates (the copy of its movement). Returns 0 when it has
// no contact test now; kind: 0 circle, 1 rotated box (approximated by a circle), 2 its own test.
int observe_audit_body(unsigned char *enemy, int h, float *x, float *y, float *r, int *kind);
unsigned long observe_audit_contact(unsigned char *enemy);
unsigned long observe_laser_frozen(void);
// Curved lasers carried on: hits, misses, not carried, checks, differences, timing ticks (5 parts),
// curved lasers seen, updates worked out (native/observe.c, curve_prediction).
#define OBS_LASER_STATS 12
void observe_laser_stats(double *out);

// For the audit: the player's predicted hitbox radius in the next updates (OBS_LOOKAHEAD_FRAMES + 1
// floats, 0 = now), and the one the game uses now.
void observe_audit_player_radius(float *out);
float observe_player_radius_now(void);
// Paths of aimed bullets that got the standing-still path for every move (pool full), paths cut short
// by something the copy of the bullet update doesn't do, and paths whose sprite size is a guess after
// a type change; all counted since the game started.
void observe_path_counts(unsigned long *aim_overflows, unsigned long *unmodelled, unsigned long *sprite_guesses);
int observe_audit_touch(unsigned char *bullet, float dx, float dy, float *radius, float *player_radius);
// observe_audit_player: where the look-ahead puts the player after t frames of action a (0 still,
// 1-8 up, down, left, right, up-left, up-right, down-left, down-right; +9 focused), as an offset.
// slow_from: the frame ahead from which a focused action moves slowly (observe_focus_from, taken
// when the prediction is made).
void observe_audit_player(int action, float px, float py, int t, int slow_from, float *dx, float *dy);
int observe_focus_from(void);

#endif
