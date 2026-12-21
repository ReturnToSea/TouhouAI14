// Look-ahead audit: checks, on every frame, what the AI is told about bullets against what the game
// actually does. Off unless the shared block's `audit` is set (tools/train/audit.py); never in training
// or evaluation. See docs/notes/audit.md.
//
// Checks, every frame, for every bullet that can hit, each against the look-ahead's prediction made
// 1 to 30 frames earlier (observe_audit_path, the same code the network's inputs use):
// - Paths: where the bullet really is, at every frame ahead.
// - Hitbox size: the radius the game's test uses, at every frame ahead.
// - Test timing: how many times the game tested the bullet against the player in each frame (from a
//   wrapper around its per-bullet hit test, 0x416d70), and whether it tested after moving it.
// - Removal: a bullet that disappears must have been predicted to, and the reverse.
// And:
// - Hits: the game's own verdict against whether the look-ahead counts the bullet as touching at
//   that moment (observe_audit_touch).
// - The player: the look-ahead's movement for the input actually held (observe_audit_player)
//   against where the player really is 1 to 30 frames later, while the same input is held.
// - A survey: movement effects, hitbox shapes, lasers and the player's hitbox, per attack.
// Everything is grouped by attack: a new attack starts when the stage, the boss, its phase entry or
// spell flag changes, or the boss timer goes back. A prediction made in one attack isn't checked
// in the next (the game clears bullets between attacks, which nothing can predict).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ai.h"
#include "audit.h"
#include "observe.h"
#include "shared.h"

#define ADDR_PLAYER_PTR 0x4DB67C
#define ADDR_BULLET_MANAGER_PTR 0x4DB530
#define ADDR_ENEMY_MANAGER_PTR 0x4DB544
#define ADDR_LASER_MANAGER_PTR 0x4DB664
#define ADDR_GUI_PTR 0x4DB550
#define GUI_DIALOGUE 0x194
#define ADDR_BULLET_HIT_TEST 0x416D70
// The three calls to it. The third passes 1, a graze-only test that never hits (0x44efa0 returns 2
// for an overlap then), so only calls passing 0 count as verdicts.
static const DWORD HIT_CALLS[3] = {0x41685C, 0x416B05, 0x41715C};

#define PLAYER_X 0x5E0
#define PLAYER_Y 0x5E4
#define PLAYER_BOX 0x630 // left, top, (+0x638 unused here), right at +0x63c, bottom at +0x640
#define PLAYER_STATE 0x684
#define PLAYER_GROWN 0x182D4 // bit 0x10: hitbox grown by an enemy script (th14-map.md)
#define PLAYER_GROW_FACTOR 0x18308
// Movement (0x44d5f2): the position is a whole number of 1/128 px steps at +0x5ec, +0x5f0. Steps per
// frame: +0x5f4 straight and +0x5f8 diagonal at full speed, +0x5fc and +0x600 focused; times the
// direction, less a term from +0xd6e0/+0xd6e4, times the factor +0xd6dc, rounded towards 0.
#define PLAYER_STEPS 0x5F4
#define PLAYER_SPEED_FACTOR 0xD6DC
#define PLAYER_SPEED_PUSH 0xD6E0
// Focus counts only while the enemy manager's +0xd8 is nonzero and the player's +0x6a4 is 4 or more
// (0x44d3ec); otherwise the player moves at full speed whatever the focus key.
#define PLAYER_FOCUS_COUNTER 0x6A4
#define ENEMY_MANAGER_FOCUS_GATE 0xD8

#define BULLET_LIST 0x80
#define BULLET_STRIDE 0x13F4 // 2,001 bullets from manager +0x8c (th14-map.md)
#define BULLET_FLAGS 0x20
#define BULLET_DATA 0xBC0
#define BULLET_SIZE 0xBE0
#define BULLET_SPEED 0xBD8
#define BULLET_ANGLE 0xBDC
#define BULLET_EFFECTS 0xC04
#define BULLET_STATE 0xC0E
#define BULLET_SCALE 0x13BC
#define PER_ATTACK_EXAMPLES 6
#define BULLET_AGE 0x13D8
#define BULLET_TIMER 0x13C4

#define MANAGER_BOSS 0x5C
#define ENEMY_X 0x1234
#define ENEMY_TIMER 0x14B0
#define ENEMY_SPELL_MODE 0x517C
#define ENEMY_PHASES 0x525C

#define LASER_LIST 0x18
#define LASER_NEXT 0x8

#define READ_INT(a) (*(volatile LONG *)(a))
#define READ_SHORT(a) (*(volatile SHORT *)(a))
#define READ_FLOAT(a) (*(volatile float *)(a))
#define READ_PTR(a) (*(BYTE *volatile *)(a))

#define H OBS_LOOKAHEAD_FRAMES
#define RING 32 // > H, a power of two
#define TOL 0.01f // "exact": at most this far off, in pixels (decided 2026-12-19)
// Effect groups are kept for these frames ahead; every frame ahead is counted per attack.
#define HORIZONS 6
static const int HORIZON[HORIZONS] = {1, 2, 4, 8, 16, 30};
#define MAX_SLOTS 2200 // bullets sit in an array in the manager, 0x13f4 apart: 2,001
#define MAX_ATTACKS 1024
#define MAX_GROUPS 16384
#define GROUP_TABLE 65536 // hash table of group indices, a power of two, under a quarter full
#define MAX_SHAPES 12
#define MAX_LASER_TYPES 6
#define MAX_EXAMPLES 200
#define MAX_GONE_EXAMPLES 200
#define SHAPE_KINDS 4 // circle, circle scaled (0x40), box, box scaled
#define GONE_KINDS 10 // what a disappeared bullet became: state 0 to 7, other state, or can't hit

typedef struct {
    LONG birth; // stage frame minus timer, or LONG_MIN when the slot is empty
    long stage;
    BYTE *ptr;  // the game's bullet
    long seen;  // the last frame it was seen in, or -1
    // One entry per frame the bullet was checked in: the prediction made then, and the bullet then.
    long frame[RING]; // the frame each ring entry was written in, or -1
    int attack[RING]; // the attack it was predicted in
    int action[RING]; // the action held from then on, which the prediction assumed
    unsigned char aimed[RING];
    float x[RING], y[RING];
    float px[RING][H + 1], py[RING][H + 1]; // predicted positions, absolute
    float pr[RING][H + 1];                  // predicted hitbox radius
    float ptx[RING][H + 1], pty[RING][H + 1]; // predicted place of its last test in each frame, absolute
    unsigned char ptests[RING][H + 1], palive[RING][H + 1];
    unsigned long effects[RING];
    float vx[RING], vy[RING], speed[RING], angle[RING];
    long timer[RING];
    short state[RING];
    // From the hit-test wrapper: tests in the game's update of each frame, the place of the last
    // test, and the last frame the game said hit.
    long test_frame[RING];
    long test_age[RING]; // the age of the bullet tested (a new bullet can take the slot in the same frame)
    unsigned char tests[RING];
    unsigned char test_sites[RING]; // which calls made them: 1 spawning (0x41685c), 2 flying (0x416b05), 4 other
    short test_state[RING];         // its state (+0xc0e) at the first of them
    long test_at;
    float test_x, test_y;
    long hit_frame;
} Slot;

typedef struct {
    long stage, start, end; // stage frames (the counter restarts at each stage)
    unsigned long frames;   // frames audited in it
    int boss;               // 0 none, 1 midboss (before the stage's first dialogue), 2 boss
    int phase, spell;
    unsigned long bullets;  // bullets that appeared in it
    unsigned long bullet_frames;
    unsigned long effect_frames[32];
    struct { unsigned long flags; float w, h, scale; unsigned long frames; } shape[MAX_SHAPES];
    int shapes;
    unsigned long other_shape_frames;
    unsigned long laser_frames, laser_max;
    struct { DWORD vtable; unsigned long frames; } laser_type[MAX_LASER_TYPES];
    int laser_types;
    unsigned long grown_frames;
    float grow_factor_max;
    float player_radius_min, player_radius_max, box_w_min, box_w_max, box_h_min, box_h_max;
    // Movement settings seen: the four step sizes, the speed factor, and frames with a push term or
    // a factor other than 1.
    long steps_min[4], steps_max[4];
    float factor_min, factor_max;
    unsigned long factor_frames, push_frames;
    // Frames in which focus can't be used, the stage frames of the first and last, and the values of
    // the two fields then (min and max).
    unsigned long unfocusable_frames;
    long unfocusable_first, unfocusable_last, gate_min, gate_max, counter_min, counter_max;
    // Hits, by shape kind: tests, both say hit, only the game, only the look-ahead, and how many of
    // the disagreements were within TOL of the touching distance.
    unsigned long tests[SHAPE_KINDS], both[SHAPE_KINDS], game_only[SHAPE_KINDS], ours_only[SHAPE_KINDS];
    unsigned long borderline;
    unsigned long excluded; // tests skipped: dialogue running or the player not in state 1
    unsigned long timer_resets; // frames on which a bullet's timer went back (the same bullet, by its age)
    int timing_examples, gone_examples; // examples kept from this attack (at most PER_ATTACK_EXAMPLES)
    unsigned long nonfinite;    // path checks with a non-finite error, left out
    // Paths at every frame ahead: checks, over TOL, sum, max.
    unsigned long path_n[H + 1], path_over[H + 1];
    double path_sum[H + 1];
    float path_max[H + 1];
    // Hitbox radius: checks, over TOL, max; bullets whose shape has no rule here (boxes).
    unsigned long radius_n, radius_over, radius_box;
    float radius_max;
    // Test timing: checks, frames the game tested more often than predicted, less often.
    unsigned long timing_n, timing_more, timing_less;
    // Whether the game tests a bullet after moving it that frame (its place at the test is where
    // it is seen next frame) or before.
    unsigned long tested_after_move, tested_before_move;
    unsigned long test_place_n, test_place_over; // where the game tested it, against the prediction
    unsigned long hit_kept;
    unsigned long pradius_n, pradius_over; // the player's predicted hitbox radius
    // Lasers: predicted hit rectangles against the game's, 1, 8 and 30 frames ahead
    unsigned long laser_checks, laser_over, laser_count_wrong, laser_gone_unpredicted, laser_alive_unpredicted;
    unsigned long laser_cancelled, laser_frozen_checks, laser_rect_checks;
    float laser_err_max;
    int laser_examples;
    unsigned long laser_skipped;
    unsigned long enemy_n[3], enemy_over[3], enemy_gone, enemy_contact_off, enemy_radius_wrong, enemy_box,
        enemy_custom, enemy_skipped;
    float enemy_max[3];
    // Whether each enemy can be touched, 1, 8 and 30 frames ahead: checks; said no but it could (a death
    // with no warning); said yes but it couldn't; and the same two if it's taken to stay as it is now.
    // Then the times one became touchable, and those of them every earlier prediction had right.
    unsigned long contact_n[3], contact_missed[3], contact_false[3], contact_old_missed[3], contact_old_false[3];
    unsigned long contact_on, contact_on_known;
    float pradius_max;                      // hits by bullets that stay (+0x24): predictions dropped
    float test_place_max;
    // Removal: bullets that disappeared (by what they became), of them after a hit on the player;
    // checks of predictions made before it, and how many said it would still be there; and checks
    // of bullets still there that a prediction said would be gone.
    unsigned long gone, gone_hit, gone_kind[GONE_KINDS];
    unsigned long cleared, cleared_checks; // cancelled by the game (state 4) when no prediction said so: left out
    unsigned long gone_checks, gone_unpredicted, alive_checks, alive_unpredicted;
    unsigned long max_gone_in_frame;
    // Checks left out: the prediction was made in an earlier attack, or depends on the action and
    // the action changed.
    unsigned long skip_attack, skip_action;
    // Player movement at every frame ahead: checks, mean error (as a sum), max, over TOL.
    unsigned long move_n[H + 1], move_over[H + 1];
    double move_sum[H + 1];
    float move_max[H + 1];
} Attack;

typedef struct {
    int attack;
    unsigned long mask; // every effect flag the bullet carried between prediction and check
    int horizon;        // index into HORIZON
    unsigned long n, over_tol, over_half, over_two;
    double sum;
    float max;
    // The worst case, as the bullet was when predicted.
    float w_err;
    long w_frame, w_timer;
    short w_state;
    unsigned long w_effects;
    float w_vx, w_vy, w_speed, w_angle;
} Group;

typedef struct {
    long stage, frame;
    int attack, kind, game, ours, grown;
    unsigned long flags, effects;
    float w, h, scale, dx, dy, radius, player_radius, box[4], grow_factor;
} Example;

typedef struct {
    long stage, frame;      // the frame checked
    int attack, back;       // predicted `back` frames before, that many frames ahead
    int predicted, actual;  // tests in the update of the frame before
    long timer;             // the bullet's timer and state when predicted
    short state;
    unsigned long effects, flags;
    float x, y;             // where it is now
    int player_state, dialogue;
    int sites, test_state;  // the game's tests in that update: call sites (see Slot) and state then
    long age;
} TimingExample;

typedef struct {
    long stage, frame, timer;
    int attack, kind, hit;
    short state;
    unsigned long flags, effects;
    float x, y;
} GoneExample;

static Slot *g_slots = NULL;
static Attack *g_attacks = NULL;
static Group *g_groups = NULL;
static int *g_group_table = NULL; // index + 1, or 0
static int g_attack_count = 0, g_group_count = 0, g_group_overflow = 0;
static Example g_examples[MAX_EXAMPLES];
static int g_example_count = 0;
static GoneExample g_gone_examples[MAX_GONE_EXAMPLES];
static int g_gone_example_count = 0;
static TimingExample g_timing_examples[MAX_EXAMPLES];
static int g_timing_example_count = 0;
// Player moves more than 1 px off one frame ahead: stage, frame, attack, action, from, to, state.
static struct { long stage, frame; int attack, action, dialogue; float x0, y0, x1, y1; long gate, counter, game_frame; } g_move_examples[MAX_EXAMPLES];
static int g_move_example_count = 0;
static unsigned long g_untracked = 0, g_path_skips = 0, g_overflows_at_start = 0;
static int g_installed = 0;

// Recorder (audit 2), for checking a copy of the bullet rules outside the game
// (tools/train/bullet_rules.py): every RECORD_EVERY frames it picks up to RECORD_BULLETS bullets at
// random (those with movement effects first), writes each one whole, and then a few fields of each
// for the next RECORD_AHEAD frames.
// <log>.record, little-endian, one block per recording:
//   'SNAP' stage frame count  player_x player_y game_speed action
//   count x (pointer, the bullet's 0x13f4 bytes, 0x80 bytes of its sprite at +0x54 or zeros, the
//            look-ahead's own prediction for it as an ObsAuditPath for the action held from now)
//   then for t = 1..RECORD_AHEAD: 'FRAM' t player_x player_y game_speed action
//     count x RecordRow
#define RECORD_EVERY 150
#define RECORD_BULLETS 32
#define RECORD_AHEAD 30
#define RECORD_SPRITE 0x80
#define GAME_SPEED 0x4D8F58
typedef struct {
    LONG present; // in the bullet list this frame
    LONG state, flags, effects, timer, age, queue_next;
    float x, y, z, vx, vy, vz, speed, angle, scale, width;
    DWORD sprite;                // the sprite pointer at +0x54
    float sprite_w, sprite_h;    // its +0x34 and +0x38 (the off-screen test's sizes), or 0
    LONG grace;                  // +0xbfc, frames left in which it isn't removed off screen
} RecordRow;
static FILE *g_record = NULL;
// With the recording, <log>.anm holds the game's animation data the recorded bullets use, for checking
// a copy of their animation offline (game data: runs/ only, never committed):
//   'TYPE' addr len bytes: the bullet type table (0x4d1e90, 0x114 bytes a type)
//   'SCRP' addr len bytes: an animation script, from its start (+0x38 in an animation player) to its
//                          end instruction (type -1) or the first instruction of length 0
//   'SPRT' file base len bytes: an animation file's sprite table (+0x11c), 0x48 bytes a sprite, as
//                          far as the highest sprite number the type table names
//   'SCPT' file base len pointers: its script table (+0x120), as far as the highest script number the
//                          type table names (each type's +0 and +0x110), and then a 'SCRP' for each of
//                          those scripts
static FILE *g_anm = NULL;
#define ANM_SEEN 512
static DWORD g_anm_seen[ANM_SEEN];
static int g_anm_seen_count = 0;
static BYTE *g_record_ptr[RECORD_BULLETS];
static int g_record_count = 0, g_record_t = -1;
static long g_listed[MAX_SLOTS];
static long g_stage_recorded = -1;
static unsigned long g_record_rng = 1; // the frame each slot was last seen in the bullet list
static char g_path[MAX_PATH] = "";
static long g_frame = -1, g_stage = -1;
static unsigned long g_frames = 0, g_reports = 0;

// The player, for the movement check: position at the start of each frame and the action held in it.
static struct { long frame; float x, y; int action; int attack; int slow_from; float radius[H + 1]; } g_player[RING];
// The action held in each frame, whatever the player's state, for checks that depend on it.
static struct { long frame; int action; } g_actions[RING];

// The current attack.
static BYTE *g_boss = NULL;
static int g_phase = -2, g_spell = -1, g_dialogue_seen = 0;
static long g_boss_timer = 0;
static int g_attack = -1;
static int g_speed = 0, g_speed_ai = 0; // speed mode: see "Speed mode" below

// Input.
static unsigned long g_rng = 1;
static float g_target_x = 0.0f, g_target_y = 380.0f;
static int g_focus = 0;
static long g_target_until = 0;
static int g_action = 0; // the action chosen for this frame, set by choose_input

static unsigned long next_random(void)
{
    g_rng = g_rng * 1103515245u + 12345u;
    return g_rng >> 8;
}

static int dialogue_running(void)
{
    BYTE *gui = READ_PTR(ADDR_GUI_PTR);
    return gui && READ_PTR(gui + GUI_DIALOGUE) != NULL;
}

static BYTE *current_boss(void)
{
    BYTE *manager = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    return manager ? READ_PTR(manager + MANAGER_BOSS) : NULL;
}

static int shape_kind(unsigned long flags)
{
    return ((flags & 0x10) ? 0 : 2) + ((flags & 0x40) ? 1 : 0);
}

// The radius the game's circle test uses (0x416d70): the width, times the scale only with flag
// 0x40. Boxes have no radius (none in the main game): returns -1.
static float game_radius(BYTE *b)
{
    unsigned long flags = (unsigned long)READ_INT(b + BULLET_FLAGS);
    if (!(flags & 0x10)) return -1.0f;
    float w = READ_FLOAT(b + BULLET_SIZE);
    return (flags & 0x40) ? w * READ_FLOAT(b + BULLET_SCALE) : w;
}

static Slot *slot_of(BYTE *b)
{
    BYTE *manager = READ_PTR(ADDR_BULLET_MANAGER_PTR);
    if (!manager || b < manager) return NULL;
    long index = (long)((b - manager) / BULLET_STRIDE);
    return index < MAX_SLOTS ? &g_slots[index] : NULL;
}

// The game's per-bullet hit test, wrapped. `test_only` is its stack argument (ret 4, as __fastcall
// with ecx and edx). The look-ahead's verdict is taken first, from the same positions the game tests.
typedef int(__fastcall *HitTest)(BYTE *bullet, void *edx, int test_only);

static long g_player_hit_frame = -1000; // the last frame the player was hit (left play state 1)
static unsigned long a_slot_reused = 0; // tests that showed another bullet in the slot in the same frame

static int __fastcall audited_hit_test(BYTE *b, void *edx, int test_only)
{
    DWORD site = (DWORD)(size_t)_ReturnAddress() - 5;
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    int counted = !g_speed && !test_only && player && g_attack >= 0 && (READ_INT(b + BULLET_FLAGS) & 0x2);
    float dx = 0, dy = 0, radius = 0, player_radius = 0;
    int ours = 0;
    if (counted) {
        dx = READ_FLOAT(b + BULLET_DATA) - READ_FLOAT(player + PLAYER_X);
        dy = READ_FLOAT(b + BULLET_DATA + 4) - READ_FLOAT(player + PLAYER_Y);
        ours = observe_audit_touch(b, dx, dy, &radius, &player_radius);
    }
    // The game says no hit during a dialogue or while the player is dying or reappearing.
    int excluded = counted && (dialogue_running() || READ_INT(player + PLAYER_STATE) != 1);
    int result = ((HitTest)ADDR_BULLET_HIT_TEST)(b, edx, test_only);
    if (!g_speed && !test_only && g_attack >= 0) {
        // Every real test, for the timing check.
        Slot *s = slot_of(b);
        if (s) {
            int r = g_frame & (RING - 1);
            long age = READ_INT(b + BULLET_AGE);
            int this_site = site == HIT_CALLS[0] ? 1 : site == HIT_CALLS[1] ? 2 : 4;
            // One update tests at most once spawning and then once flying (the update spawning ends):
            // any other repeat in the same frame is another bullet that took the slot (a copied bullet
            // keeps its age).
            int same_update = s->test_frame[r] == g_frame && s->test_age[r] == age && s->test_sites[r] == 1 &&
                              this_site == 2;
            if (!same_update && s->test_frame[r] == g_frame && s->test_age[r] == age) a_slot_reused++;
            if (!same_update) {
                s->test_frame[r] = g_frame;
                s->test_age[r] = age;
                s->tests[r] = 0;
                s->test_sites[r] = 0;
                s->test_state[r] = READ_SHORT(b + BULLET_STATE);
            }
            if (s->tests[r] < 255) s->tests[r]++;
            s->test_sites[r] |= this_site;
            s->test_at = g_frame;
            s->test_x = READ_FLOAT(b + BULLET_DATA);
            s->test_y = READ_FLOAT(b + BULLET_DATA + 4);
            if (result == 1) s->hit_frame = g_frame;
        }
    }
    if (!counted) return result;
    Attack *a = &g_attacks[g_attack];
    if (excluded) {
        a->excluded++;
        return result;
    }
    unsigned long flags = (unsigned long)READ_INT(b + BULLET_FLAGS);
    int kind = shape_kind(flags), game = result == 1;
    a->tests[kind]++;
    if (game && ours) a->both[kind]++;
    if (game && !ours) a->game_only[kind]++;
    if (!game && ours) a->ours_only[kind]++;
    if (game != ours) {
        float touch = sqrtf(radius * radius + player_radius * player_radius);
        if (fabsf(sqrtf(dx * dx + dy * dy) - touch) <= TOL) a->borderline++;
    }
    if (game != ours && g_example_count < MAX_EXAMPLES) {
        Example *e = &g_examples[g_example_count++];
        e->stage = g_stage;
        e->frame = g_frame;
        e->attack = g_attack;
        e->kind = kind;
        e->game = result;
        e->ours = ours;
        e->flags = flags;
        e->effects = (unsigned long)READ_INT(b + BULLET_EFFECTS);
        e->w = READ_FLOAT(b + BULLET_SIZE);
        e->h = READ_FLOAT(b + BULLET_SIZE + 4);
        e->scale = READ_FLOAT(b + BULLET_SCALE);
        e->dx = dx;
        e->dy = dy;
        e->radius = radius;
        e->player_radius = player_radius;
        e->box[0] = READ_FLOAT(player + PLAYER_BOX) - READ_FLOAT(player + PLAYER_X);
        e->box[1] = READ_FLOAT(player + PLAYER_BOX + 4) - READ_FLOAT(player + PLAYER_Y);
        e->box[2] = READ_FLOAT(player + PLAYER_BOX + 0xC) - READ_FLOAT(player + PLAYER_X);
        e->box[3] = READ_FLOAT(player + PLAYER_BOX + 0x10) - READ_FLOAT(player + PLAYER_Y);
        e->grown = (READ_INT(player + PLAYER_GROWN) & 0x10) != 0;
        e->grow_factor = READ_FLOAT(player + PLAYER_GROW_FACTOR);
    }
    return result;
}

// Lasers cut by the game (vtable slot 8: 0x43c500 line, 0x442a00 curved). The game cuts a laser
// around the player when it touches them (0x43c36e, 0x440e85: in the audit the player can't die),
// and with a bomb or the death sequence. The audit leaves out predictions across a cut.
#define LASER_CUT_RING 1024
static struct {
    BYTE *ptr;
    long frame;
} g_lcut[LASER_CUT_RING];
static unsigned long g_lcut_n = 0, a_laser_cuts = 0;
typedef int(__fastcall *LaserCut)(BYTE *laser, void *edx, void *a, void *b, void *c, void *d, void *e);
static LaserCut g_line_cut, g_curve_cut;
static int __fastcall line_cut(BYTE *laser, void *edx, void *a, void *b, void *c, void *d, void *e)
{
    (void)edx;
    g_lcut[g_lcut_n % LASER_CUT_RING].ptr = laser;
    g_lcut[g_lcut_n % LASER_CUT_RING].frame = g_frame + 1; // the frame whose state shows it
    g_lcut_n++;
    a_laser_cuts++;
    return g_line_cut(laser, NULL, a, b, c, d, e);
}
static int __fastcall curve_cut(BYTE *laser, void *edx, void *a, void *b, void *c, void *d, void *e)
{
    (void)edx;
    g_lcut[g_lcut_n % LASER_CUT_RING].ptr = laser;
    g_lcut[g_lcut_n % LASER_CUT_RING].frame = g_frame + 1;
    g_lcut_n++;
    a_laser_cuts++;
    return g_curve_cut(laser, NULL, a, b, c, d, e);
}
// Slot 9 (cut by area, from 0x43ab80) and slot 10 (cancel, from 0x43aaf0, 0x43ac00, and the laser's
// own queue: those from the queue are script behaviour and are not left out).
typedef int(__fastcall *LaserCut4)(BYTE *laser, void *edx, void *a, void *b, void *c, void *d);
typedef int(__fastcall *LaserCut2)(BYTE *laser, void *edx, void *a, void *b);
static LaserCut4 g_line_cut9, g_curve_cut9;
static LaserCut2 g_line_cut10, g_curve_cut10;
static unsigned long a_laser_queue_cancels = 0;
static void note_cut(BYTE *laser)
{
    g_lcut[g_lcut_n % LASER_CUT_RING].ptr = laser;
    g_lcut[g_lcut_n % LASER_CUT_RING].frame = g_frame + 1;
    g_lcut_n++;
    a_laser_cuts++;
}
static int __fastcall line_cut9(BYTE *laser, void *edx, void *a, void *b, void *c, void *d)
{
    (void)edx;
    note_cut(laser);
    return g_line_cut9(laser, NULL, a, b, c, d);
}
static int __fastcall curve_cut9(BYTE *laser, void *edx, void *a, void *b, void *c, void *d)
{
    (void)edx;
    note_cut(laser);
    return g_curve_cut9(laser, NULL, a, b, c, d);
}
static int __fastcall line_cut10(BYTE *laser, void *edx, void *a, void *b)
{
    (void)edx;
    if ((DWORD)_ReturnAddress() == 0x43B5C9) a_laser_queue_cancels++;
    else note_cut(laser);
    return g_line_cut10(laser, NULL, a, b);
}
static int __fastcall curve_cut10(BYTE *laser, void *edx, void *a, void *b)
{
    (void)edx;
    if ((DWORD)_ReturnAddress() == 0x4423D5) a_laser_queue_cancels++;
    else note_cut(laser);
    return g_curve_cut10(laser, NULL, a, b);
}

static int laser_cut_between(BYTE *laser, long after, long upto)
{
    unsigned long n = g_lcut_n < LASER_CUT_RING ? g_lcut_n : LASER_CUT_RING;
    for (unsigned long k = 0; k < n; k++) {
        unsigned long i = (g_lcut_n - 1 - k) % LASER_CUT_RING;
        if (g_lcut[i].frame <= after) break;
        if (g_lcut[i].ptr == laser && g_lcut[i].frame <= upto) return 1;
    }
    return 0;
}
static int patch_vtable(DWORD slot_address, void *target, DWORD expected, void **original)
{
    void **slot = (void **)slot_address;
    if ((DWORD)*slot != expected) return 0;
    DWORD old;
    if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) return 0;
    *original = *slot;
    *slot = target;
    VirtualProtect(slot, sizeof(*slot), old, &old);
    return 1;
}

static int patch_call(DWORD address, void *target, void *expected)
{
    BYTE *call = (BYTE *)address;
    if (call[0] != 0xE8 || (BYTE *)(call + 5) + *(LONG *)(call + 1) != (BYTE *)expected) return 0;
    DWORD old;
    if (!VirtualProtect(call, 5, PAGE_EXECUTE_READWRITE, &old)) return 0;
    *(LONG *)(call + 1) = (LONG)((BYTE *)target - (call + 5));
    VirtualProtect(call, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), call, 5);
    return 1;
}

static void clear_slot(Slot *s)
{
    s->birth = LONG_MIN;
    s->stage = -1;
    s->ptr = NULL;
    s->seen = -1;
    s->test_at = -1;
    s->hit_frame = -1;
    for (int r = 0; r < RING; r++) s->frame[r] = s->test_frame[r] = -1;
}

// Speed mode (audit 3, 4 or 5): the same wandering through the game, with no checks; times each frame
// and, every 2 frames, a decision as in training (inputs and network, sampling), per stage.
// 1: inputs with look-ahead; 2: without look-ahead; 3: no decisions.
static struct {
    unsigned long frames, decisions;
    double wall, ai_us, ai_max, parts[OBS_TIMING_PARTS], laser[OBS_LASER_STATS];
} g_speed_stage[8];
static LARGE_INTEGER g_speed_qpf, g_speed_last;
static void write_speed_report(void);

int audit_start(const char *log_path, unsigned long seed, int mode)
{
    int record = mode == 2;
    g_speed = mode >= 3 ? mode - 2 : 0;
    memset(g_speed_stage, 0, sizeof(g_speed_stage));
    g_speed_last.QuadPart = 0;
    QueryPerformanceFrequency(&g_speed_qpf);
    if (!g_slots) {
        Slot *slots = (Slot *)VirtualAlloc(NULL, sizeof(Slot) * MAX_SLOTS, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        Attack *attacks = (Attack *)VirtualAlloc(NULL, sizeof(Attack) * MAX_ATTACKS, MEM_COMMIT | MEM_RESERVE,
                                                 PAGE_READWRITE);
        Group *groups = (Group *)VirtualAlloc(NULL, sizeof(Group) * MAX_GROUPS, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        int *table = (int *)VirtualAlloc(NULL, sizeof(int) * GROUP_TABLE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!slots || !attacks || !groups || !table) {
            if (slots) VirtualFree(slots, 0, MEM_RELEASE);
            if (attacks) VirtualFree(attacks, 0, MEM_RELEASE);
            if (groups) VirtualFree(groups, 0, MEM_RELEASE);
            if (table) VirtualFree(table, 0, MEM_RELEASE);
            return 0;
        }
        g_slots = slots;
        g_attacks = attacks;
        g_groups = groups;
        g_group_table = table;
    }
    if (!g_installed) {
        // All three calls must be as expected before any is changed.
        for (int i = 0; i < 3; i++) {
            BYTE *call = (BYTE *)HIT_CALLS[i];
            if (call[0] != 0xE8 || call + 5 + *(LONG *)(call + 1) != (BYTE *)ADDR_BULLET_HIT_TEST) return 0;
        }
    }
    for (int i = 0; i < MAX_SLOTS; i++) clear_slot(&g_slots[i]);
    memset(g_group_table, 0, sizeof(int) * GROUP_TABLE);
    for (int r = 0; r < RING; r++) g_player[r].frame = g_actions[r].frame = -1;
    g_attack_count = g_group_count = g_group_overflow = g_example_count = g_gone_example_count = 0;
    g_timing_example_count = g_move_example_count = 0;
    g_reports = 0;
    g_untracked = g_path_skips = 0;
    g_overflows_at_start = observe_path_overflows();
    g_frame = g_stage = -1;
    g_frames = 0;
    g_boss = NULL;
    g_phase = -2;
    g_spell = -1;
    g_dialogue_seen = 0;
    g_attack = -1;
    g_rng = seed * 2654435761u + 1;
    g_target_until = 0;
    _snprintf(g_path, sizeof(g_path) - 1, "%s.audit", log_path);
    g_path[sizeof(g_path) - 1] = 0;
    if (g_record) fclose(g_record);
    g_record = NULL;
    g_record_t = -1;
    if (record) {
        char path[MAX_PATH + 16];
        _snprintf(path, sizeof(path) - 1, "%s.record", log_path);
        path[sizeof(path) - 1] = 0;
        g_record = fopen(path, "wb");
        _snprintf(path, sizeof(path) - 1, "%s.anm", log_path);
        path[sizeof(path) - 1] = 0;
        if (g_anm) fclose(g_anm);
        g_anm = fopen(path, "wb");
        g_anm_seen_count = 0;
    }
    if (!g_installed) {
        for (int i = 0; i < 3; i++) {
            if (!patch_call(HIT_CALLS[i], (void *)audited_hit_test, (void *)ADDR_BULLET_HIT_TEST)) return 0;
        }
        if (!patch_vtable(0x4BE434 + 8 * 4, (void *)line_cut, 0x43C500, (void **)&g_line_cut)) return 0;
        if (!patch_vtable(0x4BE2FC + 8 * 4, (void *)curve_cut, 0x442A00, (void **)&g_curve_cut)) return 0;
        if (!patch_vtable(0x4BE434 + 9 * 4, (void *)line_cut9, 0x43D300, (void **)&g_line_cut9)) return 0;
        if (!patch_vtable(0x4BE2FC + 9 * 4, (void *)curve_cut9, 0x4433D0, (void **)&g_curve_cut9)) return 0;
        if (!patch_vtable(0x4BE434 + 10 * 4, (void *)line_cut10, 0x43DA10, (void **)&g_line_cut10)) return 0;
        if (!patch_vtable(0x4BE2FC + 10 * 4, (void *)curve_cut10, 0x4436D0, (void **)&g_curve_cut10)) return 0;
        g_installed = 1;
    }
    return 1;
}

static void new_attack(long stage, long frame, BYTE *boss, int phase, int spell)
{
    if (g_attack_count >= MAX_ATTACKS) return; // stays on the last one
    g_attack = g_attack_count++;
    Attack *a = &g_attacks[g_attack];
    memset(a, 0, sizeof(*a));
    a->stage = stage;
    a->start = a->end = frame;
    a->boss = boss ? (g_dialogue_seen ? 2 : 1) : 0;
    a->phase = phase;
    a->spell = spell;
    a->player_radius_min = a->box_w_min = a->box_h_min = 1e9f;
    a->unfocusable_first = a->unfocusable_last = -1;
    a->gate_min = a->counter_min = LONG_MAX;
    a->gate_max = a->counter_max = LONG_MIN;
    a->factor_min = 1e9f;
    a->factor_max = -1e9f;
    for (int k = 0; k < 4; k++) {
        a->steps_min[k] = LONG_MAX;
        a->steps_max[k] = LONG_MIN;
    }
}

static void track_attack(long stage, long frame)
{
    if (stage != g_stage) g_dialogue_seen = 0;
    if (dialogue_running()) g_dialogue_seen = 1;
    BYTE *boss = current_boss();
    int phase = -1, spell = 0;
    long timer = 0;
    if (boss) {
        for (int i = 0; i < 8; i++) {
            if (READ_INT(boss + ENEMY_PHASES + i * 16) >= 0) {
                phase = i;
                break;
            }
        }
        spell = READ_INT(boss + ENEMY_SPELL_MODE) & 1;
        timer = READ_INT(boss + ENEMY_TIMER);
    }
    if (g_attack < 0 || stage != g_stage || boss != g_boss || (boss && (phase != g_phase || spell != g_spell ||
                                                                        timer < g_boss_timer))) {
        new_attack(stage, frame, boss, phase, spell);
    }
    g_boss = boss;
    g_phase = phase;
    g_spell = spell;
    g_boss_timer = timer;
    g_attacks[g_attack].end = frame;
    g_attacks[g_attack].frames++;
}

static Group *find_group(int attack, unsigned long mask, int horizon)
{
    unsigned long h = ((unsigned long)attack * 2654435761u) ^ (mask * 40503u) ^ ((unsigned long)horizon * 97u);
    h = (h ^ (h >> 15)) & (GROUP_TABLE - 1);
    for (;;) {
        int i = g_group_table[h] - 1;
        if (i < 0) break;
        Group *g = &g_groups[i];
        if (g->attack == attack && g->mask == mask && g->horizon == horizon) return g;
        h = (h + 1) & (GROUP_TABLE - 1);
    }
    if (g_group_count >= MAX_GROUPS) {
        g_group_overflow++;
        return NULL;
    }
    int i = g_group_count++;
    g_group_table[h] = i + 1;
    Group *g = &g_groups[i];
    memset(g, 0, sizeof(*g));
    g->attack = attack;
    g->mask = mask;
    g->horizon = horizon;
    g->w_err = -1.0f;
    return g;
}

static void survey_bullet(Attack *a, BYTE *b, unsigned long effects)
{
    a->bullet_frames++;
    for (int bit = 0; bit < 32; bit++) {
        if (effects & (1ul << bit)) a->effect_frames[bit]++;
    }
    unsigned long flags = (unsigned long)READ_INT(b + BULLET_FLAGS) & 0x50;
    float w = READ_FLOAT(b + BULLET_SIZE), h = READ_FLOAT(b + BULLET_SIZE + 4), s = READ_FLOAT(b + BULLET_SCALE);
    for (int i = 0; i < a->shapes; i++) {
        if (a->shape[i].flags == flags && a->shape[i].w == w && a->shape[i].h == h && a->shape[i].scale == s) {
            a->shape[i].frames++;
            return;
        }
    }
    if (a->shapes < MAX_SHAPES) {
        int i = a->shapes++;
        a->shape[i].flags = flags;
        a->shape[i].w = w;
        a->shape[i].h = h;
        a->shape[i].scale = s;
        a->shape[i].frames = 1;
    } else {
        a->other_shape_frames++;
    }
}

// Whether the action predicted with in frame `from` was held in every frame up to `to`.
static int action_held(int action, long from, long to)
{
    for (long f = from; f <= to; f++) {
        int r = f & (RING - 1);
        if (g_actions[r].frame != f || g_actions[r].action != action) return 0;
    }
    return 1;
}

// A bullet seen last frame is gone (no longer in the list in a state that can hit, or its slot
// holds a new bullet): checks the predictions made before it.
static void bullet_gone(Slot *s, long frame)
{
    Attack *a = &g_attacks[g_attack];
    BYTE *b = s->ptr;
    SHORT state = READ_SHORT(b + BULLET_STATE);
    unsigned long flags = (unsigned long)READ_INT(b + BULLET_FLAGS);
    int kind = (state == 1 || state == 2) && !(flags & 0x2) ? GONE_KINDS - 1 : state >= 0 && state < 8 ? state : 8;
    int hit = s->hit_frame == frame - 1; // the game said hit in its last update: hits remove bullets
    a->gone++;
    a->gone_kind[kind]++;
    if (hit) a->gone_hit++;
    // Cancelled by the game (state 4: a bomb or the end of an attack) without the queue: a bullet
    // clear, left out (decided 2026-12-19). One the copy predicted (queue 0x400) counts as right.
    int cleared = 0;
    if (!hit && state == 4) {
        int r = (frame - 1) & (RING - 1);
        cleared = s->frame[r] == frame - 1 && s->palive[r][1];
    }
    if (cleared) {
        a->cleared++;
        for (int back = 1; back <= H; back++) {
            int r = (frame - back) & (RING - 1);
            if (s->frame[r] != frame - back) break;
            g_attacks[s->attack[r]].cleared_checks++;
        }
        return;
    }
    // Examples of removals the look-ahead got wrong, from its prediction 1 frame earlier.
    int r1 = (frame - 1) & (RING - 1);
    int wrong = s->frame[r1] == frame - 1 && s->palive[r1][1];
    if (g_gone_example_count < MAX_GONE_EXAMPLES && !hit && wrong && a->gone_examples < PER_ATTACK_EXAMPLES) {
        a->gone_examples++;
        int r = (frame - 1) & (RING - 1);
        GoneExample *e = &g_gone_examples[g_gone_example_count++];
        e->stage = g_stage;
        e->frame = frame;
        e->attack = g_attack;
        e->kind = kind;
        e->hit = hit;
        e->state = state;
        e->flags = flags;
        e->effects = s->frame[r] == frame - 1 ? s->effects[r] : 0;
        e->timer = s->frame[r] == frame - 1 ? s->timer[r] : -1;
        e->x = s->frame[r] == frame - 1 ? s->x[r] : 0.0f;
        e->y = s->frame[r] == frame - 1 ? s->y[r] : 0.0f;
    }
    if (hit) return;
    for (int back = 1; back <= H; back++) {
        int r = (frame - back) & (RING - 1);
        if (s->frame[r] != frame - back) break;
        if (s->attack[r] != g_attack) {
            g_attacks[s->attack[r]].skip_attack++;
            break;
        }
        Attack *pa = &g_attacks[s->attack[r]];
        // A path that depends on the move holds only while that move was held (as for places).
        if (s->aimed[r] && !action_held(s->action[r], frame - back, frame - 1)) {
            pa->skip_action++;
            continue;
        }
        pa->gone_checks++;
        if (s->palive[r][back]) pa->gone_unpredicted++;
    }
}

static void check_bullets(long stage, long frame)
{
    BYTE *manager = READ_PTR(ADDR_BULLET_MANAGER_PTR);
    BYTE *node = manager ? READ_PTR(manager + BULLET_LIST) : NULL;
    Attack *a = &g_attacks[g_attack];
    static ObsAuditPath path;
    int seen_count = 0;
    while (node && seen_count < 5000) {
        BYTE *b = READ_PTR(node);
        node = READ_PTR(node + 4);
        seen_count++;
        if (!b) continue;
        SHORT state = READ_SHORT(b + BULLET_STATE);
        if (state != 1 && state != 2) continue;
        if (!(READ_INT(b + BULLET_FLAGS) & 0x2)) continue;
        long index = (long)((b - manager) / BULLET_STRIDE);
        if (b < manager || index >= MAX_SLOTS) {
            g_untracked++;
            continue;
        }
        Slot *s = &g_slots[index];
        long timer = READ_INT(b + BULLET_TIMER);
        // Its age (+0x13d8) counts its updates from 0 and, unlike its timer, nothing sets it back, so
        // the frame it was made in tells bullets in the same slot apart.
        LONG birth = frame - READ_INT(b + BULLET_AGE);
        unsigned long effects = (unsigned long)READ_INT(b + BULLET_EFFECTS);
        const float *v = (const float *)(b + BULLET_DATA);
        float x = v[0], y = v[1];
        if (s->birth != birth || s->stage != stage) {
            // A new bullet in the slot: the old one, if seen last frame, has gone.
            if (s->ptr && s->seen == frame - 1 && s->stage == stage) bullet_gone(s, frame);
            for (int r = 0; r < RING; r++) s->frame[r] = -1;
            s->hit_frame = -1;
            a->bullets++;
            s->birth = birth;
            s->stage = stage;
        } else if (s->frame[(frame - 1) & (RING - 1)] == frame - 1 && timer < s->timer[(frame - 1) & (RING - 1)]) {
            a->timer_resets++;
        }
        s->ptr = b;
        s->seen = frame;
        survey_bullet(a, b, effects);
        if (s->hit_frame == frame - 1) {
            // It hit the player in its last update and stayed (+0x24 set): the game ends the bullet's
            // update at that test (0x416e0e), so it neither finishes a spawn nor moves on as predicted.
            // The look-ahead ends a path at its first hit, so predictions across it are left out.
            for (int r = 0; r < RING; r++) s->frame[r] = -1;
            a->hit_kept++;
        }
        // Tested in last frame's update after or before its move there: compare where it was tested
        // with where it is now.
        long age_now = READ_INT(b + BULLET_AGE);
        int tested_last = s->test_frame[(frame - 1) & (RING - 1)] == frame - 1 &&
                          s->test_age[(frame - 1) & (RING - 1)] == age_now;
        if (s->test_at == frame - 1 && tested_last && s->frame[(frame - 1) & (RING - 1)] == frame - 1) {
            if (fabsf(s->test_x - x) < 1e-4f && fabsf(s->test_y - y) < 1e-4f) {
                a->tested_after_move++;
            } else {
                a->tested_before_move++;
            }
        }
        float radius = game_radius(b);
        int tr = (frame - 1) & (RING - 1);
        // In last frame's update, by this bullet (its age doesn't change between updates).
        int tests_now = s->test_frame[tr] == frame - 1 && s->test_age[tr] == age_now ? s->tests[tr] : 0;
        // Check the predictions made 1 to 30 frames ago. Prediction k frames ago, k frames ahead: its
        // place is now, and its tests are those in the update of the frame before this one.
        unsigned long mask = effects;
        int next_h = 0;
        for (int back = 1; back <= H; back++) {
            int r = (frame - back) & (RING - 1);
            if (s->frame[r] != frame - back) break; // the bullet wasn't checked then
            mask |= s->effects[r];
            Attack *pa = &g_attacks[s->attack[r]];
            if (s->attack[r] != g_attack) {
                pa->skip_attack++;
                break;
            }
            int group_horizon = back == HORIZON[next_h];
            if (group_horizon) next_h++;
            if (s->aimed[r] && !action_held(s->action[r], frame - back, frame - 1)) {
                pa->skip_action++;
                continue;
            }
            pa->alive_checks++;
            if (!s->palive[r][back]) {
                pa->alive_unpredicted++; // predicted gone but still here: counted only as that
                continue;
            }
            float ex = x - s->px[r][back], ey = y - s->py[r][back];
            float err = sqrtf(ex * ex + ey * ey);
            if (!_finite(err)) {
                pa->nonfinite++;
                continue;
            }
            pa->path_n[back]++;
            pa->path_sum[back] += err;
            if (err > pa->path_max[back]) pa->path_max[back] = err;
            if (err > TOL) pa->path_over[back]++;
            if (radius >= 0.0f) {
                float re = fabsf(radius - s->pr[r][back]);
                pa->radius_n++;
                if (re > TOL || !_finite(re)) pa->radius_over++;
                if (re > pa->radius_max) pa->radius_max = re;
            } else {
                pa->radius_box++;
            }
            if (tests_now && s->ptests[r][back] && s->test_at == frame - 1) {
                float qx = s->test_x - s->ptx[r][back], qy = s->test_y - s->pty[r][back];
                float qe = sqrtf(qx * qx + qy * qy);
                pa->test_place_n++;
                if (qe > TOL || !_finite(qe)) pa->test_place_over++;
                if (qe > pa->test_place_max) pa->test_place_max = qe;
            }
            pa->timing_n++;
            if (tests_now > s->ptests[r][back]) pa->timing_more++;
            if (tests_now < s->ptests[r][back]) pa->timing_less++;
            if (tests_now != s->ptests[r][back] && g_timing_example_count < MAX_EXAMPLES &&
                pa->timing_examples < PER_ATTACK_EXAMPLES) {
                pa->timing_examples++;
                TimingExample *e = &g_timing_examples[g_timing_example_count++];
                BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
                e->stage = stage;
                e->frame = frame;
                e->attack = s->attack[r];
                e->back = back;
                e->predicted = s->ptests[r][back];
                e->actual = tests_now;
                e->timer = s->timer[r];
                e->state = s->state[r];
                e->effects = effects;
                e->flags = (unsigned long)READ_INT(b + BULLET_FLAGS);
                e->x = x;
                e->y = y;
                e->player_state = player ? READ_INT(player + PLAYER_STATE) : -1;
                e->dialogue = dialogue_running();
                e->sites = tests_now ? s->test_sites[tr] : 0;
                e->test_state = tests_now ? s->test_state[tr] : -1;
                e->age = age_now;
            }
            if (!group_horizon) continue;
            // Filed under the attack the prediction was made in.
            Group *g = find_group(s->attack[r], mask, next_h - 1);
            if (g) {
                g->n++;
                g->sum += err;
                if (err > g->max) g->max = err;
                if (err > TOL) g->over_tol++;
                if (err > 0.5f) g->over_half++;
                if (err > 2.0f) g->over_two++;
                if (err > g->w_err) {
                    g->w_err = err;
                    g->w_frame = s->frame[r];
                    g->w_timer = s->timer[r];
                    g->w_state = s->state[r];
                    g->w_effects = s->effects[r];
                    g->w_vx = s->vx[r];
                    g->w_vy = s->vy[r];
                    g->w_speed = s->speed[r];
                    g->w_angle = s->angle[r];
                }
            }
        }
        // This frame's prediction, for the action held from this frame on.
        int r = frame & (RING - 1);
        if (!observe_audit_path(b, g_action, &path)) {
            g_path_skips++;
            s->frame[r] = -1;
            continue;
        }
        s->frame[r] = frame;
        s->attack[r] = g_attack;
        s->action[r] = g_action;
        s->aimed[r] = (unsigned char)path.aimed;
        s->x[r] = x;
        s->y[r] = y;
        for (int t = 0; t <= H; t++) {
            s->px[r][t] = x + path.dx[t];
            s->py[r][t] = y + path.dy[t];
            s->pr[r][t] = path.radius[t];
            s->ptx[r][t] = x + path.tx[t];
            s->pty[r][t] = y + path.ty[t];
            s->ptests[r][t] = path.tests[t];
            s->palive[r][t] = path.alive[t];
        }
        s->effects[r] = effects;
        s->vx[r] = v[3];
        s->vy[r] = v[4];
        s->speed[r] = READ_FLOAT(b + BULLET_SPEED);
        s->angle[r] = READ_FLOAT(b + BULLET_ANGLE);
        s->timer[r] = timer;
        s->state[r] = state;
    }
    // Bullets seen last frame and not now have gone.
    unsigned long gone_before = a->gone;
    for (int i = 0; i < MAX_SLOTS; i++) {
        Slot *s = &g_slots[i];
        if (s->seen == frame - 1 && s->ptr && s->stage == stage) {
            bullet_gone(s, frame);
            s->seen = -1;
        }
    }
    if (a->gone - gone_before > a->max_gone_in_frame) a->max_gone_in_frame = a->gone - gone_before;
}

// The look-ahead's player movement for the input actually held, against where the player went.
static void check_player(long frame)
{
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    if (!player || READ_INT(player + PLAYER_STATE) != 1) return;
    float x = READ_FLOAT(player + PLAYER_X), y = READ_FLOAT(player + PLAYER_Y);
    // Its hitbox radius (it grows in a Stage 6 spell), whatever was held.
    float radius = observe_player_radius_now();
    for (int back = 1; back <= H; back++) {
        int r = (frame - back) & (RING - 1);
        if (g_player[r].frame != frame - back) break;
        Attack *a = &g_attacks[g_player[r].attack];
        float e = fabsf(radius - g_player[r].radius[back]);
        a->pradius_n++;
        if (e > TOL || !_finite(e)) a->pradius_over++;
        if (e > a->pradius_max) a->pradius_max = e;
    }
    for (int back = 1; back <= H; back++) {
        int r = (frame - back) & (RING - 1);
        if (g_player[r].frame != frame - back) break;
        // The same action must have been held from then until now.
        int r_next = (frame - back + 1) & (RING - 1);
        if (back > 1 && g_player[r_next].action != g_player[r].action) break;
        float dx, dy;
        observe_audit_player(g_player[r].action, g_player[r].x, g_player[r].y, back, g_player[r].slow_from, &dx, &dy);
        float ex = x - (g_player[r].x + dx), ey = y - (g_player[r].y + dy);
        float err = sqrtf(ex * ex + ey * ey);
        Attack *a = &g_attacks[g_player[r].attack];
        if (_finite(err)) {
            a->move_n[back]++;
            a->move_sum[back] += err;
            if (err > a->move_max[back]) a->move_max[back] = err;
            if (err > TOL) a->move_over[back]++;
            if (back == 1 && err > 1.0f && g_move_example_count < MAX_EXAMPLES) {
                int i = g_move_example_count++;
                g_move_examples[i].stage = g_stage;
                g_move_examples[i].frame = frame;
                g_move_examples[i].attack = g_player[r].attack;
                g_move_examples[i].action = g_player[r].action;
                g_move_examples[i].dialogue = dialogue_running();
                g_move_examples[i].x0 = g_player[r].x;
                g_move_examples[i].y0 = g_player[r].y;
                g_move_examples[i].x1 = x;
                g_move_examples[i].y1 = y;
                BYTE *enemies = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
                g_move_examples[i].gate = enemies ? READ_INT(enemies + ENEMY_MANAGER_FOCUS_GATE) : -1;
                g_move_examples[i].counter = READ_INT(player + PLAYER_FOCUS_COUNTER);
                g_move_examples[i].game_frame = (long)g_frames;
            }
        }
    }
}

static void record_player(long frame)
{
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    int r = frame & (RING - 1);
    g_actions[r].frame = frame;
    g_actions[r].action = g_action;
    if (!player || READ_INT(player + PLAYER_STATE) != 1) {
        g_player[r].frame = -1;
        return;
    }
    g_player[r].frame = frame;
    g_player[r].x = READ_FLOAT(player + PLAYER_X);
    g_player[r].y = READ_FLOAT(player + PLAYER_Y);
    g_player[r].action = g_action;
    g_player[r].attack = g_attack;
    g_player[r].slow_from = observe_focus_from();
    observe_audit_player_radius(g_player[r].radius);
}

static void survey_frame(void)
{
    Attack *a = &g_attacks[g_attack];
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    if (player) {
        if (READ_INT(player + PLAYER_GROWN) & 0x10) {
            a->grown_frames++;
            float f = READ_FLOAT(player + PLAYER_GROW_FACTOR);
            if (f > a->grow_factor_max) a->grow_factor_max = f;
        }
        BYTE *shot = READ_PTR(player + 0x688);
        float r = shot ? READ_FLOAT(shot + 4) : -1.0f;
        float w = READ_FLOAT(player + PLAYER_BOX + 0xC) - READ_FLOAT(player + PLAYER_BOX);
        float h = READ_FLOAT(player + PLAYER_BOX + 0x10) - READ_FLOAT(player + PLAYER_BOX + 4);
        if (r < a->player_radius_min) a->player_radius_min = r;
        if (r > a->player_radius_max) a->player_radius_max = r;
        if (w < a->box_w_min) a->box_w_min = w;
        if (w > a->box_w_max) a->box_w_max = w;
        if (h < a->box_h_min) a->box_h_min = h;
        if (h > a->box_h_max) a->box_h_max = h;
        for (int k = 0; k < 4; k++) {
            long steps = READ_INT(player + PLAYER_STEPS + 4 * k);
            if (steps < a->steps_min[k]) a->steps_min[k] = steps;
            if (steps > a->steps_max[k]) a->steps_max[k] = steps;
        }
        float factor = READ_FLOAT(player + PLAYER_SPEED_FACTOR);
        if (factor < a->factor_min) a->factor_min = factor;
        if (factor > a->factor_max) a->factor_max = factor;
        if (factor != 1.0f) a->factor_frames++;
        if (READ_FLOAT(player + PLAYER_SPEED_PUSH) != 0.0f || READ_FLOAT(player + PLAYER_SPEED_PUSH + 4) != 0.0f) {
            a->push_frames++;
        }
        BYTE *enemies = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
        long gate = enemies ? READ_INT(enemies + ENEMY_MANAGER_FOCUS_GATE) : -1;
        long counter = READ_INT(player + PLAYER_FOCUS_COUNTER);
        if (gate == 0 || gate == -1 || counter < 4) {
            a->unfocusable_frames++;
            if (a->unfocusable_first < 0) a->unfocusable_first = g_frame;
            a->unfocusable_last = g_frame;
            if (gate < a->gate_min) a->gate_min = gate;
            if (gate > a->gate_max) a->gate_max = gate;
            if (counter < a->counter_min) a->counter_min = counter;
            if (counter > a->counter_max) a->counter_max = counter;
        }
    }
    BYTE *manager = READ_PTR(ADDR_LASER_MANAGER_PTR);
    BYTE *laser = manager ? READ_PTR(manager + LASER_LIST) : NULL;
    unsigned long n = 0;
    while (laser && n < 1000) {
        DWORD vtable = (DWORD)READ_INT(laser);
        int i;
        for (i = 0; i < a->laser_types && a->laser_type[i].vtable != vtable; i++) {
        }
        if (i < a->laser_types) {
            a->laser_type[i].frames++;
        } else if (a->laser_types < MAX_LASER_TYPES) {
            a->laser_type[a->laser_types].vtable = vtable;
            a->laser_type[a->laser_types++].frames = 1;
        }
        n++;
        laser = READ_PTR(laser + LASER_NEXT);
    }
    a->laser_frames += n;
    if (n > a->laser_max) a->laser_max = n;
}

// Wanders: a new target every 40 to 100 frames, moving towards it (a quarter of the moves
// focused). Half the targets are random spots in the lower part of the screen; a quarter lie past
// an edge or corner, so the player presses into the wall (checks the walls, and holds one action
// for long); an eighth are where the player already is (standing still); the rest random spots
// anywhere. In a midboss's non-spell attack it instead stays under the midboss and shoots
// unfocused, so the midboss moves on to its spell card, which then times out (shooting while
// wandering didn't beat the Stage 1 midboss in time). Every other attack times out too and so
// plays in full.
static unsigned long choose_input(void)
{
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    g_action = 0;
    if (!player) return 0;
    float x = READ_FLOAT(player + PLAYER_X), y = READ_FLOAT(player + PLAYER_Y);
    if (g_frame >= g_target_until || g_frame < g_target_until - 200) {
        unsigned long kind = next_random() % 8;
        if (kind < 4) {
            g_target_x = (float)((long)(next_random() % 341) - 170);
            g_target_y = 220.0f + (float)(next_random() % 211);
        } else if (kind < 6) {
            static const float WALL_X[3] = {-260.0f, 0.0f, 260.0f}, WALL_Y[3] = {0.0f, 0.0f, 480.0f};
            int wx, wy;
            do {
                wx = (int)(next_random() % 3);
                wy = (int)(next_random() % 3);
            } while (wx == 1 && wy == 1);
            g_target_x = wx == 1 ? x : WALL_X[wx];
            g_target_y = wy == 1 ? y : WALL_Y[wy];
        } else if (kind == 6) {
            g_target_x = x;
            g_target_y = y;
        } else {
            g_target_x = (float)((long)(next_random() % 341) - 170);
            g_target_y = 40.0f + (float)(next_random() % 391);
        }
        g_target_until = g_frame + 40 + (long)(next_random() % 61);
        g_focus = next_random() % 4 == 0; // a quarter of the moves focused, to check that speed too
    }
    unsigned long input = 0;
    Attack *a = g_attack >= 0 ? &g_attacks[g_attack] : NULL;
    int shoot = a && a->boss == 1 && !a->spell && !dialogue_running() && g_boss;
    float target_x = g_target_x;
    int focus = g_focus;
    if (shoot) {
        target_x = READ_FLOAT(g_boss + ENEMY_X);
        focus = 0;
    }
    if (target_x < x - 3.0f) input |= 0x40;
    if (target_x > x + 3.0f) input |= 0x80;
    if (g_target_y < y - 3.0f) input |= 0x10;
    if (g_target_y > y + 3.0f) input |= 0x20;
    if (focus) input |= 0x8;
    // The look-ahead's action for these keys (observe_audit_player).
    int h = (input & 0x40) ? -1 : (input & 0x80) ? 1 : 0, v = (input & 0x10) ? -1 : (input & 0x20) ? 1 : 0;
    static const int ACTION[3][3] = {{5, 1, 6}, {3, 0, 4}, {7, 2, 8}}; // [v + 1][h + 1]
    g_action = ACTION[v + 1][h + 1] + (focus ? 9 : 0);
    if (shoot) input |= 0x1;
    return input;
}

static void write_report(void);

static unsigned long g_input = 0; // the input chosen for the current frame

// How many bytes from a are committed, readable memory, up to len.
static DWORD readable(const BYTE *a, DWORD len)
{
    DWORD done = 0;
    while (done < len) {
        MEMORY_BASIC_INFORMATION info;
        if (!VirtualQuery(a + done, &info, sizeof(info)) || info.State != MEM_COMMIT ||
            (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !info.Protect) {
            break;
        }
        DWORD left = (DWORD)((const BYTE *)info.BaseAddress + info.RegionSize - (a + done));
        done += left;
    }
    return done < len ? done : len;
}

static int anm_seen(DWORD key)
{
    for (int i = 0; i < g_anm_seen_count; i++) {
        if (g_anm_seen[i] == key) return 1;
    }
    if (g_anm_seen_count < ANM_SEEN) g_anm_seen[g_anm_seen_count++] = key;
    return 0;
}

static void anm_block(const char *tag, DWORD a, DWORD b, const BYTE *bytes, DWORD len)
{
    fwrite(tag, 4, 1, g_anm);
    fwrite(&a, 4, 1, g_anm);
    fwrite(&b, 4, 1, g_anm);
    fwrite(&len, 4, 1, g_anm);
    fwrite(bytes, len, 1, g_anm);
}

#define ANM_TYPE_TABLE 0x4D1E90
#define ANM_TYPES 64
static void dump_script(BYTE *start)
{
    if (!start || anm_seen((DWORD)(size_t)start)) return;
    DWORD room = readable(start, 0x10000), len = 0;
    while (len + 8 <= room) {
        SHORT type = *(SHORT *)(start + len);
        WORD size = *(WORD *)(start + len + 2);
        if (type == -1 || size == 0) {
            len += 8;
            break;
        }
        len += size;
    }
    if (len > room) len = room;
    anm_block("SCRP", (DWORD)(size_t)start, 0, start, len);
}

static void record_anm(BYTE *b)
{
    if (!g_anm) return;
    if (!anm_seen(1)) {
        DWORD len = readable((BYTE *)ANM_TYPE_TABLE, ANM_TYPES * 0x114);
        anm_block("TYPE", ANM_TYPE_TABLE, 0, (BYTE *)ANM_TYPE_TABLE, len);
    }
    static const DWORD VMS[2] = {0x28, 0x5F4};
    for (int v = 0; v < 2; v++) {
        BYTE *vm = b + VMS[v];
        dump_script(READ_PTR(vm + 0x38));
        BYTE *file = READ_PTR(vm + 0x30);
        if (file && !anm_seen((DWORD)(size_t)file | 1u)) {
            BYTE *base = READ_PTR(file + 0x11C);
            // The highest sprite number in the type table (0x45 numbers a type after its script number).
            long most = 0;
            DWORD tlen = readable((BYTE *)ANM_TYPE_TABLE, ANM_TYPES * 0x114) / 4;
            for (DWORD i = 0; i < tlen; i++) {
                long n = ((LONG *)ANM_TYPE_TABLE)[i];
                if (i % 0x45 != 0 && n > most && n < 4096) most = n;
            }
            if (base) {
                DWORD len = readable(base, (DWORD)(most + 1) * 0x48);
                anm_block("SPRT", (DWORD)(size_t)file, (DWORD)(size_t)base, base, len);
            }
            // Its scripts: those the type table names for the two animation players.
            BYTE **scripts = (BYTE **)READ_PTR(file + 0x120);
            long top = -1;
            for (DWORD t = 0; t < tlen / 0x45; t++) {
                long a = ((LONG *)ANM_TYPE_TABLE)[t * 0x45], c = ((LONG *)ANM_TYPE_TABLE)[t * 0x45 + 0x44];
                if (a > top && a < 4096) top = a;
                if (c > top && c < 4096) top = c;
            }
            if (scripts && top >= 0) {
                DWORD len = readable((BYTE *)scripts, (DWORD)(top + 1) * 4);
                anm_block("SCPT", (DWORD)(size_t)file, (DWORD)(size_t)scripts, (BYTE *)scripts, len);
                for (DWORD k = 0; k < len / 4; k++) {
                    if (readable(scripts[k], 8) == 8) dump_script(scripts[k]);
                }
            }
        }
    }
    fflush(g_anm);
}

static void record_header(const char *tag, long a, long b, long c)
{
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    LONG head[4] = {0, a, b, c};
    memcpy(head, tag, 4);
    float place[3] = {player ? READ_FLOAT(player + PLAYER_X) : 0.0f, player ? READ_FLOAT(player + PLAYER_Y) : 0.0f,
                      READ_FLOAT(GAME_SPEED)};
    LONG action = g_action;
    fwrite(head, sizeof(head), 1, g_record);
    fwrite(place, sizeof(place), 1, g_record);
    fwrite(&action, sizeof(action), 1, g_record);
}

static void record_frame(long stage, long frame)
{
    BYTE *manager = READ_PTR(ADDR_BULLET_MANAGER_PTR);
    if (!g_record || !manager) return;
    // Which slots are in the list now, and a random choice of up to RECORD_BULLETS live ones: bullets
    // with movement effects other than the spawn burst (0x1) first, the rest from the others.
    BYTE *pick[RECORD_BULLETS], *plain[RECORD_BULLETS];
    int picks = 0, live = 0, plains = 0, plain_live = 0;
    int start = g_record_t < 0 && frame % RECORD_EVERY == 0;
    BYTE *node = READ_PTR(manager + BULLET_LIST);
    for (int n = 0; node && n < 5000; n++) {
        BYTE *b = READ_PTR(node);
        node = READ_PTR(node + 4);
        if (!b || b < manager) continue;
        long index = (long)((b - manager) / BULLET_STRIDE);
        if (index >= MAX_SLOTS) continue;
        g_listed[index] = frame;
        if (!start) continue;
        SHORT state = READ_SHORT(b + BULLET_STATE);
        if ((state != 1 && state != 2) || !(READ_INT(b + BULLET_FLAGS) & 0x2)) continue;
        int moving = ((unsigned long)READ_INT(b + BULLET_EFFECTS) & ~0x1ul) != 0;
        BYTE **into = moving ? pick : plain;
        int *count = moving ? &picks : &plains, *seen = moving ? &live : &plain_live;
        (*seen)++;
        if (*count < RECORD_BULLETS) {
            into[(*count)++] = b;
        } else {
            // Its own random numbers, so recording doesn't change how the player wanders.
            g_record_rng = g_record_rng * 1103515245u + 12345u;
            unsigned long r = (g_record_rng >> 8) % (unsigned long)*seen;
            if (r < RECORD_BULLETS) into[r] = b;
        }
    }
    for (int i = 0; i < plains && picks < RECORD_BULLETS; i++) pick[picks++] = plain[i];
    if (start && picks > 0) {
        g_record_count = picks;
        g_record_t = 0;
        record_header("SNAP", stage, frame, picks);
        static BYTE zeros[RECORD_SPRITE];
        for (int i = 0; i < picks; i++) {
            BYTE *b = g_record_ptr[i] = pick[i];
            DWORD ptr = (DWORD)(size_t)b;
            BYTE *sprite = READ_PTR(b + 0x54);
            fwrite(&ptr, sizeof(ptr), 1, g_record);
            fwrite(b, BULLET_STRIDE, 1, g_record);
            fwrite(sprite ? sprite : zeros, RECORD_SPRITE, 1, g_record);
            record_anm(b);
            static ObsAuditPath path;
            memset(&path, 0, sizeof(path));
            observe_audit_path(b, g_action, &path);
            fwrite(&path, sizeof(path), 1, g_record);
        }
        return;
    }
    if (g_record_t < 0) return;
    g_record_t++;
    record_header("FRAM", g_record_t, frame, g_record_count);
    for (int i = 0; i < g_record_count; i++) {
        BYTE *b = g_record_ptr[i];
        const float *v = (const float *)(b + BULLET_DATA);
        RecordRow row;
        row.present = g_listed[(b - manager) / BULLET_STRIDE] == frame;
        row.state = READ_SHORT(b + BULLET_STATE);
        row.flags = READ_INT(b + BULLET_FLAGS);
        row.effects = READ_INT(b + BULLET_EFFECTS);
        row.timer = READ_INT(b + BULLET_TIMER);
        row.age = READ_INT(b + 0x13D8);
        row.queue_next = READ_INT(b + 0xC20);
        row.x = v[0];
        row.y = v[1];
        row.z = v[2];
        row.vx = v[3];
        row.vy = v[4];
        row.vz = v[5];
        row.speed = READ_FLOAT(b + BULLET_SPEED);
        row.angle = READ_FLOAT(b + BULLET_ANGLE);
        row.scale = READ_FLOAT(b + BULLET_SCALE);
        row.width = READ_FLOAT(b + BULLET_SIZE);
        BYTE *sprite = READ_PTR(b + 0x54);
        row.sprite = (DWORD)(size_t)sprite;
        row.sprite_w = sprite ? READ_FLOAT(sprite + 0x34) : 0.0f;
        row.sprite_h = sprite ? READ_FLOAT(sprite + 0x38) : 0.0f;
        row.grace = READ_INT(b + 0xBFC);
        fwrite(&row, sizeof(row), 1, g_record);
    }
    if (g_record_t >= RECORD_AHEAD) {
        g_record_t = -1;
        fflush(g_record);
    }
}

// --- Lasers: each frame, the look-ahead's copy predicts every laser's hit rectangles 1, 8 and 30
// updates ahead; when that frame comes, they are compared with the rectangles from the laser as the
// game has it (the same rule, from the code). A laser is told apart by its address and its frame of
// birth (frame - its update count at +0x44).
#define LASER_PENDING 12288
#define LASER_KEEP 120 // rectangles kept per prediction (the most seen in the main game: 119)
typedef struct {
    BYTE *ptr;
    long birth, target, made;
    int attack, alive, frozen, n;
    ObsLaserRect r[LASER_KEEP];
} LaserPending;
static LaserPending *g_lpend = NULL;
static unsigned long g_laser_pool_full = 0;
static int g_laser_max_rects = 0;
typedef struct {
    BYTE *ptr;
    long birth;
    unsigned long flags;
    long state;
    // for examples
    DWORD vtable;
    unsigned long effects;
    long grace, count;
    float x, y, angle, len, w, max_len, speed, travel, cut, time;
} LaserSeen;
static LaserSeen g_lprev[512], g_lnow[512];
static int g_lprev_n = 0, g_lnow_n = 0;
#define MAX_LASER_EXAMPLES 240
typedef struct {
    long stage, frame;
    int attack, kind;   // 0 rectangle off, 1 rectangle count, 2 gone when predicted there
    LaserSeen before, now;
    int pred_n, now_n;
    ObsLaserRect pred_r, now_r;
    float err;
} LaserExample;
static LaserExample g_laser_examples[MAX_LASER_EXAMPLES];
static int g_laser_example_count = 0;

static void laser_seen(LaserSeen *e, BYTE *laser, long frame)
{
    e->ptr = laser;
    e->birth = frame - READ_INT(laser + 0x44);
    e->flags = (unsigned long)READ_INT(laser + 0xC);
    e->state = READ_INT(laser + 0x10);
    e->vtable = (DWORD)READ_INT(laser);
    e->effects = (unsigned long)READ_INT(laser + 0x598);
    e->grace = READ_INT(laser + 0x5A4);
    e->count = READ_INT(laser + 0x5E0);
    e->x = READ_FLOAT(laser + 0x54);
    e->y = READ_FLOAT(laser + 0x58);
    e->angle = READ_FLOAT(laser + 0x6C);
    e->len = READ_FLOAT(laser + 0x70);
    e->w = READ_FLOAT(laser + 0x74);
    e->max_len = READ_FLOAT(laser + 0x5D0);
    e->speed = READ_FLOAT(laser + 0x78);
    e->travel = READ_FLOAT(laser + 0x7C);
    e->cut = READ_FLOAT(laser + 0x5D8);
    e->time = READ_FLOAT(laser + 0x48);
}

// An example of a wrong 1-frame prediction, with the laser as it was the frame before.
static void laser_example(int kind, const LaserPending *p, const LaserSeen *now, const ObsLaserPred *actual,
                          float err)
{
    Attack *pa = &g_attacks[p->attack];
    if (g_laser_example_count >= MAX_LASER_EXAMPLES || pa->laser_examples >= PER_ATTACK_EXAMPLES) return;
    const LaserSeen *before = NULL;
    for (int k = 0; k < g_lprev_n; k++) {
        if (g_lprev[k].ptr == p->ptr && g_lprev[k].birth == p->birth) before = &g_lprev[k];
    }
    if (!before) return;
    pa->laser_examples++;
    LaserExample *e = &g_laser_examples[g_laser_example_count++];
    memset(e, 0, sizeof(*e));
    e->stage = g_stage;
    e->frame = g_frame;
    e->attack = p->attack;
    e->kind = kind;
    e->before = *before;
    if (now) e->now = *now;
    e->pred_n = p->n;
    e->now_n = actual ? actual->n : -1;
    if (p->n > 0) e->pred_r = p->r[0];
    if (actual && actual->n > 0) e->now_r = actual->r[0];
    e->err = err;
}
static int g_lpend_h1(const LaserPending *p) { return p->target == p->made + 1; }

// Enemy bodies: the look-ahead's prediction (straight line at the current velocity) against where
// each enemy is 1, 8 and 30 frames later.
#define ENEMY_PENDING 16384
typedef struct {
    BYTE *e;
    long made, target;
    int attack, hi;
    float x, y, r;
} EnemyPending;
static EnemyPending *g_epend;
static unsigned long g_epend_next = 0, g_epend_full = 0;
// Whether each enemy can be touched: every frame's predictions for the next 30, against the game.
#define CONTACT_ENEMIES 1024
#define MAX_CONTACT_EXAMPLES 200
typedef struct {
    BYTE *e;
    long first, last;       // frames it was seen, without a gap
    unsigned long pred[31]; // by frame % 31: the prediction made then, bit h = after h updates
} ContactSeen;
typedef struct {
    long stage, frame;
    int attack, h, predicted, before;
    unsigned long flags;
    long left;
} ContactExample;
static ContactSeen *g_cseen;
static ContactExample g_contact_examples[MAX_CONTACT_EXAMPLES];
static int g_contact_example_count = 0;
static void check_contact(BYTE **list, int n, long stage, long frame)
{
    static const int HS[3] = {1, 8, 30};
    static long attack_since = 0;
    static int last_attack = -1;
    if (!g_cseen && !(g_cseen = (ContactSeen *)calloc(CONTACT_ENEMIES, sizeof(ContactSeen)))) return;
    if (g_attack != last_attack) {
        last_attack = g_attack;
        attack_since = frame;
    }
    if (g_attack < 0) return;
    Attack *a = &g_attacks[g_attack];
    for (int k = 0; k < n; k++) {
        ContactSeen *s = NULL, *spare = NULL;
        for (int i = 0; i < CONTACT_ENEMIES && !s; i++) {
            if (g_cseen[i].e == list[k]) s = &g_cseen[i];
            else if (!spare && (!g_cseen[i].e || g_cseen[i].last < frame - 1)) spare = &g_cseen[i];
        }
        if (!s && !(s = spare)) continue;
        if (s->e != list[k] || s->last != frame - 1) {
            s->e = list[k];
            s->first = frame;
        }
        s->last = frame;
        unsigned long pred = observe_audit_contact(list[k]);
        int now = pred & 1;
        // Left out: predictions made before this attack (its end changes scripts) or before the enemy.
        long from = s->first > attack_since ? s->first : attack_since;
        for (int i = 0; i < 3; i++) {
            if (frame - HS[i] < from) continue;
            unsigned long p = s->pred[(frame - HS[i]) % 31];
            int said = (p >> HS[i]) & 1, then = p & 1;
            a->contact_n[i]++;
            if (now && !said) a->contact_missed[i]++;
            if (!now && said) a->contact_false[i]++;
            if (now && !then) a->contact_old_missed[i]++;
            if (!now && then) a->contact_old_false[i]++;
        }
        if (now && frame > from && !(s->pred[(frame - 1) % 31] & 1)) {
            int right = 1;
            for (int h = 1; h <= 30 && frame - h >= from; h++) {
                unsigned long p = s->pred[(frame - h) % 31];
                if ((p >> h) & 1) continue;
                if (right && g_contact_example_count < MAX_CONTACT_EXAMPLES) {
                    ContactExample *x = &g_contact_examples[g_contact_example_count++];
                    x->stage = stage;
                    x->frame = frame;
                    x->attack = g_attack;
                    x->h = h;
                    x->predicted = (p >> h) & 1;
                    x->before = p & 1;
                    x->flags = (unsigned long)READ_INT(list[k] + 0x5244);
                    x->left = READ_INT(list[k] + 0x51F4);
                }
                right = 0;
            }
            a->contact_on++;
            a->contact_on_known += right;
        }
        s->pred[frame % 31] = pred;
    }
}

static void check_enemies(long stage, long frame)
{
    static const int HS[3] = {1, 8, 30};
    static long last_stage = -1;
    static BYTE *list[1024];
    int n = 0;
    if (!g_epend) {
        g_epend = (EnemyPending *)calloc(ENEMY_PENDING, sizeof(EnemyPending));
        if (!g_epend) return;
    }
    if (stage != last_stage) {
        for (int i = 0; i < ENEMY_PENDING; i++) g_epend[i].e = NULL;
        last_stage = stage;
    }
    BYTE *manager = READ_PTR(0x4DB544);
    BYTE *node = manager ? READ_PTR(manager + 0xD0) : NULL;
    while (node && n < 1024) {
        BYTE *e = READ_PTR(node);
        if (e) list[n++] = e;
        node = READ_PTR(node + 4);
    }
    check_contact(list, n, stage, frame);
    for (int i = 0; i < ENEMY_PENDING; i++) {
        EnemyPending *p = &g_epend[i];
        if (!p->e || p->target > frame) continue;
        if (p->target == frame) {
            Attack *pa = &g_attacks[p->attack];
            if (p->attack != g_attack || (g_player_hit_frame >= p->made && g_player_hit_frame <= frame)) {
                pa->enemy_skipped++;
            } else {
                int found = 0;
                for (int k = 0; k < n && !found; k++) found = list[k] == p->e;
                float x, y, r;
                int kind;
                if (!found) {
                    pa->enemy_gone++;
                } else if (!observe_audit_body(p->e, 0, &x, &y, &r, &kind)) {
                    pa->enemy_contact_off++;
                } else {
                    float err = sqrtf((x - p->x) * (x - p->x) + (y - p->y) * (y - p->y));
                    pa->enemy_n[p->hi]++;
                    if (err > TOL) pa->enemy_over[p->hi]++;
                    if (err > pa->enemy_max[p->hi]) pa->enemy_max[p->hi] = err;
                    if (fabsf(r - p->r) > TOL) pa->enemy_radius_wrong++;
                }
            }
        }
        p->e = NULL;
    }
    if (g_attack < 0) return;
    for (int k = 0; k < n; k++) {
        float x, y, r;
        int kind;
        if (!observe_audit_body(list[k], 0, &x, &y, &r, &kind)) continue;
        if (kind == 1) g_attacks[g_attack].enemy_box++;
        if (kind == 2) g_attacks[g_attack].enemy_custom++;
        for (int hi = 0; hi < 3; hi++) {
            EnemyPending *p = &g_epend[g_epend_next];
            if (p->e) {
                g_epend_full++;
                continue;
            }
            g_epend_next = (g_epend_next + 1) % ENEMY_PENDING;
            observe_audit_body(list[k], HS[hi], &p->x, &p->y, &p->r, &kind);
            p->e = list[k];
            p->made = frame;
            p->target = frame + HS[hi];
            p->attack = g_attack;
            p->hi = hi;
        }
    }
}

static void check_lasers(long stage, long frame)
{
    static const int HS[3] = {1, 8, 30};
    static ObsLaserPred pred[3], now[1];
    static long last_stage = -1;
    static const int ZERO[1] = {0};
    if (!g_lpend) {
        g_lpend = (LaserPending *)calloc(LASER_PENDING, sizeof(LaserPending));
        if (!g_lpend) return;
    }
    if (stage != last_stage) {
        for (int i = 0; i < LASER_PENDING; i++) g_lpend[i].ptr = NULL;
        g_lprev_n = 0;
        last_stage = stage;
    }
    // The lasers now.
    BYTE *manager = READ_PTR(ADDR_LASER_MANAGER_PTR);
    BYTE *laser = manager ? READ_PTR(manager + LASER_LIST) : NULL;
    g_lnow_n = 0;
    while (laser && g_lnow_n < 512) {
        laser_seen(&g_lnow[g_lnow_n], laser, frame);
        g_lnow_n++;
        laser = READ_PTR(laser + LASER_NEXT);
    }
    // Predictions for this frame.
    for (int i = 0; i < LASER_PENDING; i++) {
        LaserPending *p = &g_lpend[i];
        if (!p->ptr || p->target > frame) continue;
        if (p->target < frame) {
            p->ptr = NULL;
            continue;
        }
        Attack *pa = &g_attacks[p->attack];
        // Left out: across an attack change (the game clears lasers at the end of an attack) or a
        // frame the player was out of normal play (a laser that hits the player is cut around it,
        // 0x43c36e, and the death sequence cuts what is near).
        if (p->attack != g_attack || (g_player_hit_frame >= p->made && g_player_hit_frame <= frame) ||
            laser_cut_between(p->ptr, p->made, frame)) {
            pa->laser_skipped++;
            p->ptr = NULL;
            continue;
        }
        int found = -1;
        for (int k = 0; k < g_lnow_n; k++) {
            if (g_lnow[k].ptr == p->ptr && g_lnow[k].birth == p->birth) {
                found = k;
                break;
            }
        }
        pa->laser_checks++;
        if (p->frozen) pa->laser_frozen_checks++;
        if (found < 0) {
            if (p->alive) {
                // Cancelled by the game (a bomb, a clear, the end of an attack): left out, as for bullets.
                int cancelled = 0;
                for (int k = 0; k < g_lprev_n; k++) {
                    if (g_lprev[k].ptr == p->ptr && g_lprev[k].birth == p->birth) {
                        cancelled = (g_lprev[k].flags & 0xE) || g_lprev[k].state == 1;
                    }
                }
                if (cancelled) pa->laser_cancelled++;
                else {
                    pa->laser_gone_unpredicted++;
                    if (g_lpend_h1(p)) laser_example(2, p, NULL, NULL, 0.0f);
                }
            }
            p->ptr = NULL;
            continue;
        }
        if (!p->alive) {
            pa->laser_alive_unpredicted++;
            p->ptr = NULL;
            continue;
        }
        observe_audit_laser(p->ptr, 1, ZERO, now);
        int n = now[0].n < LASER_KEEP ? now[0].n : LASER_KEEP;
        int pn = p->n < LASER_KEEP ? p->n : LASER_KEEP;
        if (now[0].n != p->n) {
            pa->laser_count_wrong++;
            if (g_lpend_h1(p)) laser_example(1, p, &g_lnow[found], &now[0], 0.0f);
        }
        int m = n < pn ? n : pn;
        float worst = 0.0f;
        for (int k = 0; k < m; k++) {
            const ObsLaserRect *a = &p->r[k], *b = &now[0].r[k];
            float dx = a->x - b->x, dy = a->y - b->y;
            float e = sqrtf(dx * dx + dy * dy);
            float el = fabsf(a->len - b->len), ew = fabsf(a->w - b->w), ea = fabsf(a->angle - b->angle) * fabsf(b->len);
            if (el > e) e = el;
            if (ew > e) e = ew;
            if (ea > e) e = ea;
            pa->laser_rect_checks++;
            if (e > TOL || !_finite(e)) pa->laser_over++;
            if (e > pa->laser_err_max) pa->laser_err_max = e;
            if (e > worst) worst = e;
        }
        if (worst > TOL && now[0].n == p->n && g_lpend_h1(p)) laser_example(0, p, &g_lnow[found], &now[0], worst);
        p->ptr = NULL;
    }
    // New predictions.
    int slot = 0;
    for (int k = 0; k < g_lnow_n; k++) {
        observe_audit_laser(g_lnow[k].ptr, 3, HS, pred);
        for (int h = 0; h < 3; h++) {
            if (pred[h].n > g_laser_max_rects) g_laser_max_rects = pred[h].n;
            while (slot < LASER_PENDING && g_lpend[slot].ptr) slot++;
            if (slot >= LASER_PENDING) {
                g_laser_pool_full++;
                continue;
            }
            LaserPending *p = &g_lpend[slot];
            p->ptr = g_lnow[k].ptr;
            p->birth = g_lnow[k].birth;
            p->target = frame + HS[h];
            p->made = frame;
            p->attack = g_attack;
            p->alive = pred[h].alive;
            p->frozen = pred[h].frozen;
            p->n = pred[h].n;
            int keep = p->n < LASER_KEEP ? p->n : LASER_KEEP;
            memcpy(p->r, pred[h].r, (size_t)keep * sizeof(ObsLaserRect));
        }
    }
    memcpy(g_lprev, g_lnow, (size_t)g_lnow_n * sizeof(g_lnow[0]));
    g_lprev_n = g_lnow_n;
}

unsigned long audit_frame(long stage, long frame, unsigned long input)
{
    (void)input;
    if (!g_slots || frame <= 0) return 0;
    if (g_speed) {
        if (frame != g_frame || stage != g_stage) {
            LARGE_INTEGER now, t1;
            QueryPerformanceCounter(&now);
            int si = stage >= 1 && stage <= 7 ? (int)stage : 0;
            if (g_speed_last.QuadPart && stage == g_stage && frame == g_frame + 1) {
                g_speed_stage[si].wall += (double)(now.QuadPart - g_speed_last.QuadPart) / (double)g_speed_qpf.QuadPart;
                g_speed_stage[si].frames++;
            }
            g_speed_last = now;
            track_attack(stage, frame); // the wandering shoots under a midboss
            g_frame = frame;
            g_stage = stage;
            g_input = choose_input();
            if (g_speed < 3 && frame % 2 == 0) {
                if (!g_speed_ai) {
                    g_speed_ai = ai_init(128, OBS_DEFAULT_BULLETS, g_speed == 2 ? OBS_NO_LOOKAHEAD : 0) ? 1 : -1;
                }
                if (g_speed_ai == 1) {
                    double before[OBS_TIMING_PARTS], after[OBS_TIMING_PARTS];
                    double lbefore[OBS_LASER_STATS], lafter[OBS_LASER_STATS];
                    observe_laser_stats(lbefore);
                    observe_timing(before);
                    QueryPerformanceCounter(&now);
                    ai_step(0, frame, 0, POLICY_SAMPLE);
                    QueryPerformanceCounter(&t1);
                    observe_timing(after);
                    for (int k = 0; k < OBS_TIMING_PARTS; k++) g_speed_stage[si].parts[k] += after[k] - before[k];
                    observe_laser_stats(lafter);
                    for (int k = 0; k < OBS_LASER_STATS; k++) g_speed_stage[si].laser[k] += lafter[k] - lbefore[k];
                    double us = (double)(t1.QuadPart - now.QuadPart) * 1e6 / (double)g_speed_qpf.QuadPart;
                    g_speed_stage[si].ai_us += us;
                    if (us > g_speed_stage[si].ai_max) g_speed_stage[si].ai_max = us;
                    g_speed_stage[si].decisions++;
                }
            }
            g_frames++;
            if (g_frames % 3600 == 0) write_speed_report();
        }
        return g_input;
    }
    if (frame != g_frame || stage != g_stage) {
        if (stage != g_stage) {
            for (int r = 0; r < RING; r++) g_player[r].frame = g_actions[r].frame = -1;
        }
        track_attack(stage, frame);
        g_frame = frame;
        g_stage = stage;
        // The input first: this frame's predictions assume the action held from this frame on.
        g_input = choose_input();
        check_bullets(stage, frame);
        check_player(frame);
        {
            static long prev_state = 1;
            BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
            long st = player ? READ_INT(player + PLAYER_STATE) : -1;
            // Any frame out of normal play, and the frame it comes back (the death sequence cancels
            // and cuts what is near the player some frames after the hit).
            if (st != 1 || prev_state != 1) g_player_hit_frame = frame;
            prev_state = st;
        }
        check_lasers(stage, frame);
        check_enemies(stage, frame);
        survey_frame();
        record_player(frame);
        if (stage != g_stage_recorded) g_record_t = -1; // a recording doesn't cross stages
        g_stage_recorded = stage;
        record_frame(stage, frame);
        g_frames++;
        if (g_frames % 3600 == 0) write_report();
    }
    return g_input;
}

unsigned long audit_frames(void)
{
    return g_frames;
}

unsigned long audit_reports(void)
{
    return g_reports;
}

void audit_stop(void)
{
    if (g_speed) {
        write_speed_report();
        g_speed = 0;
        return;
    }
    if (g_slots && g_attack >= 0) write_report();
    if (g_record) fclose(g_record);
    g_record = NULL;
    if (g_anm) fclose(g_anm);
    g_anm = NULL;
    g_attack = -1; // the hit-test wrapper only calls through from now on
}

static void write_speed_report(void)
{
    char tmp[MAX_PATH + 8];
    _snprintf(tmp, sizeof(tmp) - 1, "%s.tmp", g_path);
    tmp[sizeof(tmp) - 1] = 0;
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    unsigned long ph, pm;
    observe_path_cache(&ph, &pm);
    fprintf(f, "{\"speed_mode\": %d, \"ai\": %d, \"frames\": %lu, \"path_cache\": [%lu, %lu], \"stages\": [", g_speed,
            g_speed_ai, g_frames, ph, pm);
    int first = 1;
    for (int s = 0; s < 8; s++) {
        if (!g_speed_stage[s].frames) continue;
        fprintf(f, "%s{\"stage\": %d, \"frames\": %lu, \"wall\": %.6f, \"decisions\": %lu, \"ai_us\": %.3f, "
                   "\"ai_max\": %.3f, \"parts\": [%.3f, %.3f, %.3f, %.3f, %.3f, %.3f], \"laser\": [",
                first ? "" : ", ", s, g_speed_stage[s].frames, g_speed_stage[s].wall, g_speed_stage[s].decisions,
                g_speed_stage[s].ai_us, g_speed_stage[s].ai_max, g_speed_stage[s].parts[0], g_speed_stage[s].parts[1],
                g_speed_stage[s].parts[2], g_speed_stage[s].parts[3], g_speed_stage[s].parts[4],
                g_speed_stage[s].parts[5]);
        for (int k = 0; k < OBS_LASER_STATS; k++) fprintf(f, "%s%.0f", k ? ", " : "", g_speed_stage[s].laser[k]);
        fprintf(f, "]}");
        first = 0;
    }
    fprintf(f, "]}\n");
    fclose(f);
    MoveFileExA(tmp, g_path, MOVEFILE_REPLACE_EXISTING);
    g_reports++;
}

// Non-finite numbers would make the report invalid JSON: they are written as -1e30.
static double fin(double v)
{
    return _finite(v) ? v : -1e30;
}

static void write_list(FILE *f, const char *name, const unsigned long *n, const unsigned long *over, const double *sum,
                       const float *max)
{
    fprintf(f, "\"%s\": [", name);
    for (int t = 1; t <= H; t++) {
        fprintf(f, "%s[%lu, %lu, %.6g, %.6g]", t > 1 ? ", " : "", n[t], over[t], fin(sum[t]), fin(max[t]));
    }
    fprintf(f, "]");
}

static void write_report(void)
{
    char tmp[MAX_PATH + 8];
    _snprintf(tmp, sizeof(tmp) - 1, "%s.tmp", g_path);
    tmp[sizeof(tmp) - 1] = 0;
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "{\"version\": 2, \"tolerance\": %g, \"frames\": %lu, \"untracked\": %lu, \"path_skips\": %lu, "
               "\"group_overflow\": %d, \"path_overflows\": %lu,\n",
            TOL, g_frames, g_untracked, g_path_skips, g_group_overflow, observe_path_overflows() - g_overflows_at_start);
    unsigned long aim_overflows, unmodelled, sprite_guesses;
    observe_path_counts(&aim_overflows, &unmodelled, &sprite_guesses);
    fprintf(f, "\"aim_overflows\": %lu, \"unmodelled\": %lu, \"sprite_guesses\": %lu, \"anm_fallbacks\": %lu,\n",
            aim_overflows, unmodelled, sprite_guesses, observe_anm_fallbacks());
    unsigned long near_calls;
    float near_in, near_out;
    observe_near_rule(&near_calls, &near_in, &near_out);
    fprintf(f, "\"near_rule\": [%lu, %g, %g],\n", near_calls, near_in, near_out);
    fprintf(f, "\"grow_guesses\": %lu,\n", observe_grow_guesses());
    fprintf(f, "\"slot_reused_same_age\": %lu,\n", a_slot_reused);
    {
        unsigned long skipped = 0;
        for (int i = 0; i < g_attack_count; i++) skipped += g_attacks[i].laser_skipped;
        fprintf(f, "\"laser_cuts\": %lu, \"laser_queue_cancels\": %lu, \"laser_skipped\": %lu, \"enemy_pool_full\": %lu,\n",
                a_laser_cuts, a_laser_queue_cancels, skipped, g_epend_full);
        unsigned long ph, pm;
        observe_path_cache(&ph, &pm);
        fprintf(f, "\"path_cache\": [%lu, %lu],\n", ph, pm);
    }
    fprintf(f, "\"laser_pool_full\": %lu, \"laser_max_rects\": %d, \"laser_frozen\": %lu,\n", g_laser_pool_full,
            g_laser_max_rects, observe_laser_frozen());
    fprintf(f, "\"horizons\": [");
    for (int k = 0; k < HORIZONS; k++) fprintf(f, "%s%d", k ? ", " : "", HORIZON[k]);
    fprintf(f, "],\n\"attacks\": [\n");
    for (int i = 0; i < g_attack_count; i++) {
        const Attack *a = &g_attacks[i];
        fprintf(f, "{\"stage\": %ld, \"start\": %ld, \"end\": %ld, \"frames\": %lu, \"boss\": %d, \"phase\": %d, "
                   "\"spell\": %d, \"bullets\": %lu, \"bullet_frames\": %lu, \"timer_resets\": %lu, \"nonfinite\": %lu, ",
                a->stage, a->start, a->end, a->frames, a->boss, a->phase, a->spell, a->bullets, a->bullet_frames,
                a->timer_resets, a->nonfinite);
        write_list(f, "paths", a->path_n, a->path_over, a->path_sum, a->path_max);
        fprintf(f, ", ");
        write_list(f, "move", a->move_n, a->move_over, a->move_sum, a->move_max);
        fprintf(f, ", \"radius\": [%lu, %lu, %.6g, %lu], \"timing\": [%lu, %lu, %lu], \"tested\": [%lu, %lu], \"test_place\": [%lu, %lu, %.6g], \"hit_kept\": %lu, \"player_radius_pred\": [%lu, %lu, %.6g], "
                   "\"laser_pred\": [%lu, %lu, %lu, %lu, %lu, %lu, %lu, %lu, %.6g], "
                   "\"enemy_pred\": [%lu, %lu, %lu, %lu, %lu, %lu, %.6g, %.6g, %.6g, %lu, %lu, %lu, %lu, %lu, %lu], "
                   "\"gone\": [%lu, %lu, %lu, %lu, %lu, %lu, %lu], \"cleared\": [%lu, %lu], \"gone_kinds\": [",
                a->radius_n, a->radius_over, fin(a->radius_max), a->radius_box, a->timing_n, a->timing_more,
                a->timing_less, a->tested_after_move, a->tested_before_move, a->test_place_n, a->test_place_over,
                fin(a->test_place_max), a->hit_kept, a->pradius_n, a->pradius_over, fin(a->pradius_max),
                a->laser_checks, a->laser_rect_checks, a->laser_over, a->laser_count_wrong, a->laser_gone_unpredicted,
                a->laser_alive_unpredicted, a->laser_cancelled, a->laser_frozen_checks, fin(a->laser_err_max),
                a->enemy_n[0], a->enemy_n[1], a->enemy_n[2], a->enemy_over[0], a->enemy_over[1], a->enemy_over[2],
                fin(a->enemy_max[0]), fin(a->enemy_max[1]), fin(a->enemy_max[2]), a->enemy_gone, a->enemy_contact_off,
                a->enemy_radius_wrong, a->enemy_box, a->enemy_custom, a->enemy_skipped, a->gone, a->gone_hit, a->gone_checks,
                a->gone_unpredicted, a->alive_checks, a->alive_unpredicted, a->max_gone_in_frame, a->cleared,
                a->cleared_checks);
        for (int k = 0; k < GONE_KINDS; k++) fprintf(f, "%s%lu", k ? ", " : "", a->gone_kind[k]);
        fprintf(f, "], \"contact\": [");
        for (int k = 0; k < 3; k++) fprintf(f, "%lu, %lu, %lu, %lu, %lu, ", a->contact_n[k], a->contact_missed[k],
                                            a->contact_false[k], a->contact_old_missed[k], a->contact_old_false[k]);
        fprintf(f, "%lu, %lu", a->contact_on, a->contact_on_known);
        fprintf(f, "], \"skips\": [%lu, %lu], \"steps\": [", a->skip_attack, a->skip_action);
        for (int k = 0; k < 4; k++) fprintf(f, "%s[%ld, %ld]", k ? ", " : "", a->steps_min[k], a->steps_max[k]);
        fprintf(f, "], \"speed_factor\": [%g, %g, %lu], \"push_frames\": %lu, ", fin(a->factor_min),
                fin(a->factor_max), a->factor_frames, a->push_frames);
        fprintf(f, "\"unfocusable\": [%lu, %ld, %ld, %ld, %ld, %ld, %ld], \"effects\": {", a->unfocusable_frames,
                a->unfocusable_first, a->unfocusable_last, a->gate_min, a->gate_max, a->counter_min, a->counter_max);
        int first = 1;
        for (int bit = 0; bit < 32; bit++) {
            if (!a->effect_frames[bit]) continue;
            fprintf(f, "%s\"0x%lx\": %lu", first ? "" : ", ", 1ul << bit, a->effect_frames[bit]);
            first = 0;
        }
        fprintf(f, "}, \"shapes\": [");
        for (int s = 0; s < a->shapes; s++) {
            fprintf(f, "%s[%lu, %g, %g, %g, %lu]", s ? ", " : "", a->shape[s].flags, fin(a->shape[s].w), fin(a->shape[s].h),
                    fin(a->shape[s].scale), a->shape[s].frames);
        }
        fprintf(f, "], \"other_shape_frames\": %lu, \"laser_frames\": %lu, \"laser_max\": %lu, \"laser_types\": [",
                a->other_shape_frames, a->laser_frames, a->laser_max);
        for (int t = 0; t < a->laser_types; t++) {
            fprintf(f, "%s[%lu, %lu]", t ? ", " : "", (unsigned long)a->laser_type[t].vtable, a->laser_type[t].frames);
        }
        fprintf(f, "], \"grown_frames\": %lu, \"grow_factor_max\": %g, \"player_radius\": [%g, %g], "
                   "\"box_w\": [%g, %g], \"box_h\": [%g, %g], \"excluded\": %lu, \"borderline\": %lu, \"hits\": [",
                a->grown_frames, fin(a->grow_factor_max), fin(a->player_radius_min), fin(a->player_radius_max),
                fin(a->box_w_min), fin(a->box_w_max), fin(a->box_h_min), fin(a->box_h_max), a->excluded, a->borderline);
        for (int k = 0; k < SHAPE_KINDS; k++) {
            fprintf(f, "%s[%lu, %lu, %lu, %lu]", k ? ", " : "", a->tests[k], a->both[k], a->game_only[k],
                    a->ours_only[k]);
        }
        fprintf(f, "]}%s\n", i + 1 < g_attack_count ? "," : "");
    }
    fprintf(f, "],\n\"groups\": [\n");
    for (int i = 0; i < g_group_count; i++) {
        const Group *g = &g_groups[i];
        fprintf(f, "[%d, %lu, %d, %lu, %.6g, %.6g, %lu, %lu, %lu, [%.6g, %ld, %ld, %d, %lu, %.6g, %.6g, %.6g, %.6g]]%s\n",
                g->attack, g->mask, HORIZON[g->horizon], g->n, fin(g->sum), fin(g->max), g->over_tol, g->over_half,
                g->over_two, fin(g->w_err), g->w_frame, g->w_timer, g->w_state, g->w_effects, fin(g->w_vx),
                fin(g->w_vy), fin(g->w_speed), fin(g->w_angle), i + 1 < g_group_count ? "," : "");
    }
    fprintf(f, "],\n\"hit_examples\": [\n");
    for (int i = 0; i < g_example_count; i++) {
        const Example *e = &g_examples[i];
        fprintf(f, "{\"stage\": %ld, \"frame\": %ld, \"attack\": %d, \"kind\": %d, \"game\": %d, \"ours\": %d, "
                   "\"flags\": %lu, \"effects\": %lu, \"w\": %g, \"h\": %g, \"scale\": %g, \"dx\": %g, \"dy\": %g, \"radius\": %g, "
                   "\"player_radius\": %g, \"box\": [%g, %g, %g, %g], \"grown\": %d, \"grow_factor\": %g}%s\n",
                e->stage, e->frame, e->attack, e->kind, e->game, e->ours, e->flags, e->effects, fin(e->w), fin(e->h), fin(e->scale),
                fin(e->dx), fin(e->dy), fin(e->radius), fin(e->player_radius), fin(e->box[0]), fin(e->box[1]),
                fin(e->box[2]), fin(e->box[3]), e->grown, fin(e->grow_factor),
                i + 1 < g_example_count ? "," : "");
    }
    fprintf(f, "],\n\"gone_examples\": [\n");
    for (int i = 0; i < g_gone_example_count; i++) {
        const GoneExample *e = &g_gone_examples[i];
        fprintf(f, "{\"stage\": %ld, \"frame\": %ld, \"attack\": %d, \"kind\": %d, \"state\": %d, \"flags\": %lu, "
                   "\"effects\": %lu, \"timer\": %ld, \"x\": %g, \"y\": %g}%s\n",
                e->stage, e->frame, e->attack, e->kind, e->state, e->flags, e->effects, e->timer, fin(e->x), fin(e->y),
                i + 1 < g_gone_example_count ? "," : "");
    }
    fprintf(f, "],\n\"timing_examples\": [\n");
    for (int i = 0; i < g_timing_example_count; i++) {
        const TimingExample *e = &g_timing_examples[i];
        fprintf(f, "{\"stage\": %ld, \"frame\": %ld, \"attack\": %d, \"back\": %d, \"predicted\": %d, \"actual\": %d, "
                   "\"timer\": %ld, \"state\": %d, \"effects\": %lu, \"flags\": %lu, \"x\": %g, \"y\": %g, "
                   "\"player_state\": %d, \"dialogue\": %d, \"sites\": %d, \"test_state\": %d, \"age\": %ld}%s\n",
                e->stage, e->frame, e->attack, e->back, e->predicted, e->actual, e->timer, e->state, e->effects, e->flags,
                fin(e->x), fin(e->y), e->player_state, e->dialogue, e->sites, e->test_state, e->age,
                i + 1 < g_timing_example_count ? "," : "");
    }
    fprintf(f, "],\n\"contact_examples\": [\n");
    for (int i = 0; i < g_contact_example_count; i++) {
        const ContactExample *e = &g_contact_examples[i];
        fprintf(f, "{\"stage\": %ld, \"frame\": %ld, \"attack\": %d, \"h\": %d, \"before\": %d, \"flags\": %lu, "
                   "\"left\": %ld}%s\n",
                e->stage, e->frame, e->attack, e->h, e->before, e->flags, e->left,
                i + 1 < g_contact_example_count ? "," : "");
    }
    fprintf(f, "],\n\"laser_examples\": [\n");
    for (int i = 0; i < g_laser_example_count; i++) {
        const LaserExample *e = &g_laser_examples[i];
        const LaserSeen *b = &e->before, *n = &e->now;
        fprintf(f, "{\"stage\": %ld, \"frame\": %ld, \"attack\": %d, \"kind\": %d, \"err\": %g, \"vtable\": %lu, "
                   "\"before\": [%lu, %lu, %ld, %ld, %ld, %g, %g, %g, %g, %g, %g, %g, %g, %g, %g], "
                   "\"now\": [%lu, %lu, %ld, %ld, %ld, %g, %g, %g, %g, %g, %g, %g, %g, %g, %g], "
                   "\"pred_n\": %d, \"now_n\": %d, \"pred_r\": [%g, %g, %g, %g, %g], \"now_r\": [%g, %g, %g, %g, %g]}%s\n",
                e->stage, e->frame, e->attack, e->kind, fin(e->err), (unsigned long)b->vtable,
                b->effects, b->flags, b->state, b->grace, b->count, fin(b->x), fin(b->y), fin(b->angle), fin(b->len),
                fin(b->w), fin(b->max_len), fin(b->speed), fin(b->travel), fin(b->cut), fin(b->time),
                n->effects, n->flags, n->state, n->grace, n->count, fin(n->x), fin(n->y), fin(n->angle), fin(n->len),
                fin(n->w), fin(n->max_len), fin(n->speed), fin(n->travel), fin(n->cut), fin(n->time),
                e->pred_n, e->now_n, fin(e->pred_r.x), fin(e->pred_r.y), fin(e->pred_r.len), fin(e->pred_r.angle),
                fin(e->pred_r.w), fin(e->now_r.x), fin(e->now_r.y), fin(e->now_r.len), fin(e->now_r.angle),
                fin(e->now_r.w), i + 1 < g_laser_example_count ? "," : "");
    }
    fprintf(f, "],\n\"move_examples\": [\n");
    for (int i = 0; i < g_move_example_count; i++) {
        fprintf(f, "[%ld, %ld, %d, %d, %d, %g, %g, %g, %g, %ld, %ld, %ld]%s\n", g_move_examples[i].stage,
                g_move_examples[i].frame, g_move_examples[i].attack, g_move_examples[i].action, g_move_examples[i].dialogue,
                fin(g_move_examples[i].x0), fin(g_move_examples[i].y0), fin(g_move_examples[i].x1),
                fin(g_move_examples[i].y1), g_move_examples[i].gate, g_move_examples[i].counter,
                g_move_examples[i].game_frame, i + 1 < g_move_example_count ? "," : "");
    }
    fprintf(f, "]}\n");
    fclose(f);
    if (MoveFileExA(tmp, g_path, MOVEFILE_REPLACE_EXISTING)) g_reports++;
}
