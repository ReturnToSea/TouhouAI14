// Builds what the AI sees, from game memory. See docs/notes/design.md, section 2, and
// docs/notes/th14-map.md for the addresses. Reads only: never writes game memory or touches the
// game's random numbers.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <string.h>

#include "observe.h"
#include "shared.h"
#include "episode.h"

// Game addresses, for th14.exe v1.00b.
#define ADDR_FRAME_OBJECT 0x4DB558
#define ADDR_PLAYER_PTR 0x4DB67C
#define ADDR_BULLET_MANAGER_PTR 0x4DB530
#define ADDR_ENEMY_MANAGER_PTR 0x4DB544
#define ADDR_LASER_MANAGER_PTR 0x4DB664
#define ADDR_ITEM_MANAGER_PTR 0x4DB660
#define ADDR_POWER 0x4F5858

#define PLAYER_X 0x5E0
#define PLAYER_Y 0x5E4
#define PLAYER_STATE 0x684
#define PLAYER_SHOT_DATA 0x688 // hit radius is the float at +4 in it
#define PLAYER_INVINCIBLE 0x182C4

#define BULLET_LIST 0x80
#define BULLET_FLAGS 0x20 // 0x2 can hit, 0x10 circle test
#define BULLET_DATA 0xBC0 // x, y, z, vx, vy, vz
#define BULLET_SIZE 0xBE0 // width (radius for circles), height
#define BULLET_STATE 0xC0E // 16-bit, 0 empty
#define BULLET_SCALE 0x13BC // hitbox scale: a circle's radius is width times this
#define BULLET_TIMER 0x13C4 // frames since the bullet appeared
// A new bullet spends its first frames in state 2: the game moves it at half its velocity
// (0x4167e4, measured 0.500 live) and only tests it against the player once its timer reaches 8
// (0x41684f). It switched to state 1, full speed, at timer 15 in 1,790 of 1,795 cases (Stage 1).
// States 3 (hit the player) and 4 (fading out) are never tested (th14-map.md, "Bullets").
#define SPAWN_STATE 2
#define SPAWN_FRAMES 15
#define SPAWN_HARMLESS 8 // the timer must already be 8 at the start of an update for a test in it
#define NEAR_ALL_STATES 0x80000000 // read_bullets for the death log only: keep bullets in every state
// Bullet movement: a copy of the game's update below ("A copy of the game's per-frame bullet update").
#define BULLET_EFFECTS 0xC04
#define BULLET_SPEED 0xBD8
#define BULLET_ANGLE 0xBDC
#define PATH_FRAMES OBS_LOOKAHEAD_FRAMES
#define MAX_PATHS MAX_BULLETS

#define ENEMY_LIST 0xD0
#define ENEMY_BOSS 0x5C
#define ENEMY_X 0x1234
#define ENEMY_Y 0x1238
#define ENEMY_VX 0x1268 // velocity, pixels per frame
#define ENEMY_VY 0x126C
#define ENEMY_CONTACT 0x1308 // contact with the player: radius is half of this
#define ENEMY_BOX_LENGTH 0x130C // with flag 0x1000 the game tests a rotated box this long instead
#define ENEMY_NO_CONTACT 0x51F4 // above 0: no contact test
#define ENEMY_TIMER 0x14B0
#define ENEMY_HP 0x5164
#define ENEMY_MAX_HP 0x5168
#define ENEMY_SPELL_MODE 0x517C
#define ENEMY_INVULNERABLE 0x51E0
#define ENEMY_FLAGS 0x5244
#define ENEMY_PHASES 0x525C // 8 entries of 16 bytes: HP threshold, time limit, two scripts

#define LASER_LIST 0x18
#define LASER_NEXT 0x8
#define LASER_X 0x54
#define LASER_Y 0x58
#define LASER_ANGLE 0x6C
#define LASER_LENGTH 0x70
#define LASER_WIDTH 0x74

#define ITEM_ARRAY 0x14
#define ITEM_SLOTS 4696
#define ITEM_SIZE 0xC18
#define ITEM_X 0xBAC
#define ITEM_Y 0xBB0
#define ITEM_STATE 0xBF0

#define MAX_BULLETS 2048
#define MAX_LIST 5000
#define POS_SCALE (1.0f / 200.0f)
#define SPEED_FAST 4.5f // straight, per frame; diagonals are slightly shorter (STEP below)
#define SPEED_FOCUSED 2.0f
// The player's position is a whole number of 1/128 px steps (+0x5ec, +0x5f0), moved each frame by a
// whole number of steps per axis (0x44d5f2): 576 straight and 407 diagonal at full speed, 256 and
// 181 focused (+0x5f4, +0x5fc, +0x5f8, +0x600; the same in all six stages, measured by the audit,
// with the speed factor +0xd6dc always 1). So a diagonal is 3.1796875 px per axis, not 4.5 / sqrt 2.
#define STEP_FAST (576.0f / 128.0f)
#define STEP_FAST_DIAGONAL (407.0f / 128.0f)
#define STEP_FOCUSED (256.0f / 128.0f)
#define STEP_FOCUSED_DIAGONAL (181.0f / 128.0f)
// Where the player can go: the game clamps the step position to -0x5c00..0x5c00 and 0x1000..0xd800
// (0x44d7a8), which is these, exactly.
#define AREA_LEFT -184.0f
#define AREA_RIGHT 184.0f
#define AREA_TOP 32.0f
#define AREA_BOTTOM 432.0f
#define GRID_SIZE 24
#define GRID_CELL 16.0f
#define ITEM_SCAN_INTERVAL 8

#define READ_INT(a) (*(volatile LONG *)(a))
#define READ_SHORT(a) (*(volatile SHORT *)(a))
#define READ_FLOAT(a) (*(volatile float *)(a))
#define READ_PTR(a) (*(BYTE *volatile *)(a))

// An enemy's velocity. A newly appeared enemy can show (192, -16) or (224, ...) for one frame,
// a value left from its setup rather than motion (every other value seen was at most 8 pixels a
// frame, until a Stage 3 boss dash at 22 and others up to 27 were found on 2026-12-21; the limit was 16
// before): anything over 32 counts as standing still.
#define ENEMY_SPEED_LIMIT 32.0f
static void enemy_velocity(BYTE *e, float *vx, float *vy)
{
    *vx = READ_FLOAT(e + ENEMY_VX);
    *vy = READ_FLOAT(e + ENEMY_VY);
    if (fabsf(*vx) > ENEMY_SPEED_LIMIT || fabsf(*vy) > ENEMY_SPEED_LIMIT) *vx = *vy = 0.0f;
}

static float clamp(float v, float lo, float hi);
static __forceinline void player_offset(int a, float px, float py, int t, int slow_from, float *dx, float *dy);

typedef struct {
    float x, y, vx, vy, radius, key;
    int path;  // index into g_paths when it doesn't simply fly straight, else -1
    int aim;   // index into g_aim_paths when its path depends on the player's move, else -1
    BYTE *ptr; // the game's bullet, for the death log
} Bullet;

// A bullet's future, update by update (index t = after t updates; 0 = now).
typedef struct {
    float x[PATH_FRAMES + 1], y[PATH_FRAMES + 1];   // offset from where it is now
    float mx[PATH_FRAMES + 1], my[PATH_FRAMES + 1]; // offset of the first test when an update has two
    float lx[PATH_FRAMES + 1], ly[PATH_FRAMES + 1]; // offset of its last (or only) test: before any wrap
    float radius[PATH_FRAMES + 1];                  // its hitbox radius in that update
    unsigned char tests[PATH_FRAMES + 1];           // the game's tests against the player in it: 0 to 2
    int gone_t;       // the update in which it's removed or stops being able to hit, else PATH_FRAMES + 1
    float vx, vy;     // velocity after the last update, to go on in a straight line
    float reach;      // the farthest it gets from where it is now
    float radius_max; // its largest radius over the path
} Path;

// Paths of bullets that don't simply fly straight; for those that aim at the player within the
// look-ahead, one path per move (the aim depends on where the move puts the player; decision 1 in
// docs/notes/audit.md). g_paths holds the path for standing still (move 0), which is also the one
// for the bullet's own inputs and its rank (decision 5).
#define MAX_AIMED 256
static Path g_paths[MAX_PATHS];
static Path g_aim_paths[MAX_AIMED][18];
static int g_path_count = 0, g_aim_count = 0;
static unsigned long g_path_overflows = 0; // bullets left flying straight: the pool was full
static unsigned long g_aim_overflows = 0;  // aimed bullets given the standing-still path for every move
static unsigned long g_unmodelled = 0;     // paths cut short by something the copy doesn't do
static unsigned long g_sprite_guesses = 0; // paths with a type change: the sprite size after it is a guess

// Where a bullet will be t frames from now, relative to where it is now (standing still).
static __forceinline void bullet_offset(const Bullet *b, float t, float *dx, float *dy)
{
    if (b->path < 0) {
        *dx = b->vx * t;
        *dy = b->vy * t;
        return;
    }
    const Path *p = &g_paths[b->path];
    int whole = (int)t;
    if (whole >= PATH_FRAMES) {
        *dx = p->x[PATH_FRAMES] + p->vx * (t - PATH_FRAMES);
        *dy = p->y[PATH_FRAMES] + p->vy * (t - PATH_FRAMES);
        return;
    }
    float f = t - (float)whole;
    *dx = p->x[whole] + (p->x[whole + 1] - p->x[whole]) * f;
    *dy = p->y[whole] + (p->y[whole + 1] - p->y[whole]) * f;
}

// ---- A copy of the game's per-frame bullet update (0x416700), checked against recorded bullets by
// tools/train/bullet_rules.py, which has the same rules; docs/notes/audit.md explains them. ----
// Single precision and the game's order of operations, so the result matches the game to rounding.
#pragma float_control(precise, on, push)
#pragma fp_contract(off)

#define QUEUE_NEXT 0xC20
#define QUEUE 0xC28
#define QUEUE_ENTRY 0x2C
#define BULLET_GRACE 0xBFC // frames left in which it isn't removed off screen
#define BULLET_SPRITE 0x54
#define BULLET_TYPE 0x13EC
#define BULLET_COLOR 0x13EE
#define BULLET_TYPES 0x4D1E90 // bullet type table, 0x114 per type; hitbox width at +0x104
#define BULLET_TYPE_SIZE 0x114
#define BULLET_TYPE_WIDTH 0x104
#define PI_F 3.14159274f
#define TWO_PI_F 6.28318548f
#define HALF_PI_F 1.57079637f

typedef struct {
    BYTE *b;
    float x, y, vx, vy, speed, angle, w, h, scale;
    unsigned long effects, flags;
    int state, timer, next, grace, respawned, gone, aimed, unmodelled, sprite_guess;
    int removed; // removed by its queue in this update: still moved and tested in it, gone after
    float sprite_w, sprite_h;
    int has_sprite;
    int burst_cur; float burst_f;
    int acc_cur, acc_limit; float acc_step, acc_vx, acc_vy;
    int acc2_cur, acc2_limit; float acc2_step, acc2_vx, acc2_vy;
    int turn_cur, turn_limit; float turn_step, turn_rate;
    int stop_cur, stop_wait, stop_max, stop_count, stop_mode; float stop_f, stop_speed, stop_offset;
    int near_mode, t;           // +0xbe8 for the player-distance rule (see near_rule); updates so far
    float stored_x, stored_y, stored_angle, stored_speed;
    int wait_cur; float wait_f;
    int freeze_cur; float freeze_f;
    int wrap_count, wrap_max, wrap_sides;
    int keep_cur, keep_mode; float keep_f;
    int scale_cur, scale_limit, scale_mode; float scale_f, scale_start, scale_end;
    // The bullet's animation (its animation player at +0x28): see anm_step.
    int anm;                    // followed (0: fall back to the measured spawn length and sprite sizes)
    BYTE *anm_ip, *anm_start, *anm_file;
    int anm_sprite, anm_cur, anm_ivars[4], anm_interrupt, anm_type, anm_color;
    unsigned long anm_flags;    // +0x18
    float anm_clock;
    DWORD anm_cb_sprite, anm_cb_interrupt;
} Sim;

// The game's angle wrap (0x407170 and its copies): into -pi..pi, a bounded number of steps.
static float wrap_angle(float a)
{
    int n = 0;
    while (a > PI_F && n++ <= 32) a -= TWO_PI_F;
    while (a < -PI_F && n++ <= 32) a += TWO_PI_F;
    return a;
}

// 0x41bf40: (cos, sin)(angle) x length, computed in x87 and stored as floats.
static __forceinline void polar(float angle, float length, float *x, float *y)
{
    double a = angle, s = length;
    *x = (float)(cos(a) * s);
    *y = (float)(sin(a) * s);
}

// 0x44ee00: the angle from (x, y) to the player at (ppx, ppy).
static float aim_from(float x, float y, float ppx, float ppy)
{
    float dy = ppy - y, dx = ppx - x;
    if (dy == 0.0f && dx == 0.0f) return HALF_PI_F;
    return (float)atan2((double)dy, (double)dx);
}

static float sim_radius(const Sim *s)
{
    float scale = (s->flags & 0x40) ? s->scale : 1.0f;
    if (s->flags & 0x10) return s->w * scale;
    return 0.5f * (s->w > s->h ? s->w : s->h) * scale; // a box, approximated by a circle
}

// --- The player-distance rule: special enemy-script function 4 (0x42cb00, table 0x4d4cf0), used by a
// Stage 6 spell. Each frame it is called, for every bullet with +0xbe8 = 1 within the enemy's +0x29c
// of the player: +0xbe8 = 2, queue at entry 5, effects cleared; with +0xbe8 = 2 and at least +0x2a0
// from the player: +0xbe8 = 1, queue at entry 14, effects cleared. Enemies update after the player and
// before the bullets (priorities 0x12, 0x15, 0x17), so it sees the player after its move and the
// bullet before its update. The hook wraps the table entry (the game's function runs unchanged) to
// learn when it was last called and its two distances; the look-ahead applies it while it was called
// in the last frame.
#define NEAR_RULE_SLOT 0x4D4D00 // entry 4 of the table at 0x4d4cf0
typedef int(__fastcall *EnemyFunction)(BYTE *enemy, void *edx);
static EnemyFunction g_near_original = NULL;
static long g_near_frame = -100;
static float g_near_in = 0.0f, g_near_out = 0.0f;
static int g_near_active = 0; // for this observation
static unsigned long g_near_calls = 0;

static long game_frame(void)
{
    BYTE *frame_object = READ_PTR(ADDR_FRAME_OBJECT);
    return frame_object ? READ_INT(frame_object + 0x14) : -1;
}

static int __fastcall near_rule_wrapper(BYTE *enemy, void *edx)
{
    g_near_frame = game_frame();
    g_near_in = READ_FLOAT(enemy + 0x29C);
    g_near_out = READ_FLOAT(enemy + 0x2A0);
    g_near_calls++;
    return g_near_original(enemy, edx);
}

static void near_rule_install(void)
{
    if (g_near_original) return;
    DWORD old;
    EnemyFunction *slot = (EnemyFunction *)NEAR_RULE_SLOT;
    if (*slot != (EnemyFunction)0x42CB00) return; // not the expected game: leave it alone
    if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) return;
    g_near_original = *slot;
    *slot = near_rule_wrapper;
    VirtualProtect(slot, sizeof(*slot), old, &old);
}

// Whether the rule runs in the frames ahead: it ran in the last game frame.
static void near_rule_update(void)
{
    near_rule_install();
    long now = game_frame();
    g_near_active = g_near_original && now - g_near_frame >= 0 && now - g_near_frame <= 1;
}

// --- A copy of the bullet's animation (the game's interpreter 0x46fe50, for the instructions bullet
// scripts use; checked offline against recorded bullets with tools/train/bullet_rules.py). The script
// decides when a spawn ends (it sets I0, +0x4ac in the player, bullet +0x4d4), the sprite (the size the
// off-screen test and wrapping use) and, at its end, deletes the bullet. Read from the code: an
// instruction is (s16 type, u16 size, s16 time, u16 variable mask, arguments); the player runs every
// instruction whose time has come, then steps its clock by one (game speed 1).
#define ANM_VM 0x28
static unsigned long g_anm_fallbacks = 0; // paths on which the copy couldn't follow the animation

static void anm_init(Sim *s, BYTE *b)
{
    BYTE *vm = b + ANM_VM;
    s->anm = 0;
    s->anm_ip = READ_PTR(vm + 0x28);
    s->anm_start = READ_PTR(vm + 0x38);
    s->anm_file = READ_PTR(vm + 0x30);
    s->anm_sprite = *(WORD *)(vm + 0x34);
    s->anm_flags = (unsigned long)READ_INT(vm + 0x18);
    s->anm_cur = READ_INT(vm + 0x54C);
    s->anm_clock = READ_FLOAT(vm + 0x550);
    for (int k = 0; k < 4; k++) s->anm_ivars[k] = READ_INT(vm + 0x4AC + 4 * k);
    s->anm_interrupt = READ_INT(vm + 0x4A0);
    s->anm_cb_sprite = (DWORD)READ_INT(vm + 0x5AC);
    s->anm_cb_interrupt = (DWORD)READ_INT(vm + 0x5C4);
    s->anm_type = READ_SHORT(b + BULLET_TYPE);
    s->anm_color = READ_SHORT(b + BULLET_COLOR);
    // Callbacks other than the bullet's sprite choice, or a slowdown, aren't in the copy.
    if (READ_INT(vm + 0x5B8) || READ_INT(vm + 0x5A8) || READ_INT(vm + 0x594) || READ_FLOAT(vm + 0x598) > 0.0f ||
        (s->anm_cb_sprite && s->anm_cb_sprite != 0x41BB70) || !s->anm_start || !s->anm_file) {
        g_anm_fallbacks++;
        return;
    }
    s->anm = 1;
}

static int anm_int_var(Sim *s, LONG n)
{
    if (n >= 10000 && n <= 10003) return (int)(n - 10000);
    s->anm = 0;
    return -1;
}

// The size of sprite number n of the bullet's animation file (+0x11c, 0x48 bytes a sprite).
static void anm_size(Sim *s)
{
    BYTE *table = READ_PTR(s->anm_file + 0x11C);
    if (!table) {
        s->anm = 0;
        return;
    }
    s->sprite_w = READ_FLOAT(table + s->anm_sprite * 0x48 + 0x34);
    s->sprite_h = READ_FLOAT(table + s->anm_sprite * 0x48 + 0x38);
}

// One step. Returns 1 if the script ended (the game deletes the bullet). Clears s->anm (and the
// caller falls back) on anything the copy doesn't follow.
static int anm_step(Sim *s)
{
    if (!s->anm_ip || (s->anm_flags & 0x100000)) return 0;
    if (s->anm_interrupt) {
        // 0x46ffe1: to the label (type 5) with its number, or else one numbered -1.
        BYTE *found = NULL, *fallback = NULL, *ip = s->anm_start;
        for (int n = 0; n < 1024; n++) {
            SHORT type = *(SHORT *)ip;
            if (type == -1) break;
            if (type == 5) {
                LONG label = *(LONG *)(ip + 8);
                if (label == s->anm_interrupt) {
                    found = ip;
                    break;
                }
                if (label == -1) fallback = ip;
            }
            ip += *(WORD *)(ip + 2);
        }
        s->anm_flags &= ~0x4000ul;
        s->anm_interrupt = 0;
        if (!found) found = fallback;
        if (!found) {
            s->anm = 0;
            return 0;
        }
        s->anm_cur = *(SHORT *)(found + 4);
        s->anm_clock = (float)s->anm_cur;
        s->anm_ip = found + *(WORD *)(found + 2);
        s->anm_flags |= 1;
    }
    for (int n = 0; n < 256; n++) {
        BYTE *ip = s->anm_ip;
        SHORT type = *(SHORT *)ip;
        WORD size = *(WORD *)(ip + 2), mask = *(WORD *)(ip + 6);
        if (*(SHORT *)(ip + 4) > s->anm_cur) break;
        const LONG *a = (const LONG *)(ip + 8);
        switch (type) {
        case -1:
        case 1: // the end: the bullet is deleted
            s->anm_ip = NULL;
            return 1;
        case 2: // stops, without stepping the clock
            s->anm_ip = NULL;
            return 0;
        case 3:
        case 4: // waits here for an interrupt: the clock is wound back a step, then stepped below
            s->anm_flags |= 0x4000;
            s->anm_cur--;
            s->anm_clock = s->anm_clock - 1.0f;
            goto stepped;
        case 100: { // an integer variable set
            int value = a[1];
            if (mask & 2) {
                int k = anm_int_var(s, a[1]);
                if (k < 0) return 0;
                value = s->anm_ivars[k];
            }
            if (mask & 1) {
                int k = anm_int_var(s, a[0]);
                if (k < 0) return 0;
                s->anm_ivars[k] = value;
            }
            break;
        }
        case 200: // a jump, setting the clock
            s->anm_cur = a[1];
            s->anm_clock = (float)a[1];
            s->anm_ip = s->anm_start + a[0];
            continue;
        case 300: { // the sprite; for a bullet chosen by its type and colour (0x41bb70)
            int number = a[0];
            if (mask & 1) {
                int k = anm_int_var(s, a[0]);
                if (k < 0) return 0;
                number = s->anm_ivars[k];
            }
            if (s->anm_cb_sprite && READ_INT(BULLET_TYPES + 4 + s->anm_type * BULLET_TYPE_SIZE) >= 0) {
                number = READ_INT(BULLET_TYPES + 4 + 4 * (s->anm_type * 0x45 + number + s->anm_color * 4));
            }
            if (number < 0) { // the game's default sprite: not in the copy
                s->anm = 0;
                return 0;
            }
            s->anm_sprite = number;
            break;
        }
        // Only how it is drawn (read from their handlers); 0 does nothing, 5 is a label.
        case 0: case 5: case 302: case 303: case 304: case 401: case 402: case 403: case 409: case 412:
        case 415: case 424: case 436:
            break;
        default:
            s->anm = 0;
            return 0;
        }
        s->anm_ip = ip + size;
    }
stepped:
    s->anm_cur++;
    s->anm_clock = s->anm_clock + 1.0f;
    return 0;
}

// A type change (0x4186ae): the player is cleared (0x40cc90), the bullet's sprite callback set again,
// the type's script loaded at clock 0 (0x46f520) and stepped once straight away; with bit 0x8000 of
// the colour it also gets interrupt 2 (0x41bd80). The new sprite counts from this update on.
static void anm_load(Sim *s, int type, int color, int jump)
{
    s->anm_type = type;
    s->anm_color = color;
    if (!s->anm) return;
    BYTE **scripts = (BYTE **)READ_PTR(s->anm_file + 0x120);
    LONG number = READ_INT(BULLET_TYPES + type * BULLET_TYPE_SIZE);
    if (!scripts || number < 0) {
        s->anm = 0;
        return;
    }
    s->anm_ip = s->anm_start = scripts[number];
    s->anm_flags = 0;
    for (int k = 0; k < 4; k++) s->anm_ivars[k] = 0;
    s->anm_interrupt = 0;
    s->anm_sprite = 0;
    s->anm_cb_sprite = 0x41BB70;
    s->anm_cb_interrupt = 0;
    s->anm_cur = 0;
    s->anm_clock = 0.0f;
    if (anm_step(s)) s->anm = 0; // ended at once: not in the copy
    if (jump) s->anm_interrupt = 2;
    if (s->anm) anm_size(s);
}

static void sim_init(Sim *s, BYTE *b, SHORT state)
{
    const float *v = (const float *)(b + BULLET_DATA);
    memset(s, 0, sizeof(*s));
    s->b = b;
    s->x = v[0];
    s->y = v[1];
    s->vx = v[3];
    s->vy = v[4];
    s->speed = READ_FLOAT(b + BULLET_SPEED);
    s->angle = READ_FLOAT(b + BULLET_ANGLE);
    s->w = READ_FLOAT(b + BULLET_SIZE);
    s->h = READ_FLOAT(b + BULLET_SIZE + 4);
    s->scale = READ_FLOAT(b + BULLET_SCALE);
    s->effects = (unsigned long)READ_INT(b + BULLET_EFFECTS);
    s->flags = (unsigned long)READ_INT(b + BULLET_FLAGS);
    s->state = state;
    s->timer = READ_INT(b + BULLET_TIMER);
    s->next = READ_INT(b + QUEUE_NEXT);
    s->grace = READ_INT(b + BULLET_GRACE);
    BYTE *sprite = READ_PTR(b + BULLET_SPRITE);
    s->has_sprite = sprite != NULL;
    if (sprite) {
        s->sprite_w = READ_FLOAT(sprite + 0x34);
        s->sprite_h = READ_FLOAT(sprite + 0x38);
    }
    anm_init(s, b);
    s->near_mode = READ_INT(b + 0xBE8);
    s->stored_speed = READ_FLOAT(b + 0x12B4);
    s->stored_angle = READ_FLOAT(b + 0x12B8);
    s->stored_x = READ_FLOAT(b + 0x12BC);
    s->stored_y = READ_FLOAT(b + 0x12C0);
    unsigned long e = s->effects;
    if (e & 0x1) {
        s->burst_cur = READ_INT(b + 0xF44);
        s->burst_f = READ_FLOAT(b + 0xF48);
    }
    if (e & 0x4) {
        s->acc_cur = READ_INT(b + 0xF8C);
        s->acc_limit = READ_INT(b + 0xFBC);
        s->acc_step = READ_FLOAT(b + 0xF9C);
        s->acc_vx = READ_FLOAT(b + 0xFB0);
        s->acc_vy = READ_FLOAT(b + 0xFB4);
    }
    if (e & 0x200000) {
        s->acc2_cur = READ_INT(b + 0x1214);
        s->acc2_limit = READ_INT(b + 0x1244);
        s->acc2_step = READ_FLOAT(b + 0x1224);
        s->acc2_vx = READ_FLOAT(b + 0x1238);
        s->acc2_vy = READ_FLOAT(b + 0x123C);
    }
    if (e & 0x8) {
        s->turn_cur = READ_INT(b + 0xFD4);
        s->turn_limit = READ_INT(b + 0x1004);
        s->turn_step = READ_FLOAT(b + 0xFE4);
        s->turn_rate = READ_FLOAT(b + 0xFE8);
    }
    if (e & 0x10) {
        s->stop_cur = READ_INT(b + 0x101C);
        s->stop_f = READ_FLOAT(b + 0x1020);
        s->stop_speed = READ_FLOAT(b + 0x102C);
        s->stop_offset = READ_FLOAT(b + 0x1030);
        s->stop_wait = READ_INT(b + 0x104C);
        s->stop_max = READ_INT(b + 0x1050);
        s->stop_count = READ_INT(b + 0x1054);
        s->stop_mode = READ_INT(b + 0x1058);
    }
    if (e & 0x80000000) {
        s->wait_cur = READ_INT(b + 0x10AC);
        s->wait_f = READ_FLOAT(b + 0x10B0);
    }
    if (e & 0x4000000) {
        s->freeze_cur = READ_INT(b + 0x12EC);
        s->freeze_f = READ_FLOAT(b + 0x12F0);
    }
    if (e & 0x1000) {
        s->wrap_count = READ_INT(b + 0x1124);
        s->wrap_max = READ_INT(b + 0x1128);
        s->wrap_sides = READ_INT(b + 0x112C);
    }
    if (e & 0x100) {
        s->keep_cur = READ_INT(b + 0x125C);
        s->keep_f = READ_FLOAT(b + 0x1260);
        s->keep_mode = READ_INT(b + 0x128C);
    }
    if (e & 0x400000) {
        s->scale_start = READ_FLOAT(b + 0x138C);
        s->scale_end = READ_FLOAT(b + 0x1390);
        s->scale_cur = READ_INT(b + 0x13A4);
        s->scale_f = READ_FLOAT(b + 0x13A8);
        s->scale_limit = READ_INT(b + 0x13B4);
        s->scale_mode = READ_INT(b + 0x13B8);
    }
}

// The sprite size of bullets of a type and colour (+0x13ec, +0x13ee), for a bullet whose queue changes
// it to that type: the game takes the new sprite from its animation, which this copy doesn't run, so
// it uses the commonest size among live flying bullets of that type now. Remembered for one
// observation (g_sprite_generation). Returns 0 if no live bullet has that type.
static unsigned long g_sprite_generation = 1;
static struct { unsigned long generation; long key; int found; float w, h; } g_sprite_memo[64];
static int sprite_of_type(int type, int color, float *w, float *h)
{
    long key = ((long)type << 16) | (color & 0xFFFF);
    int slot = (int)(((unsigned long)key * 2654435761u) >> 26);
    for (int probe = 0; probe < 64; probe++, slot = (slot + 1) & 63) {
        if (g_sprite_memo[slot].generation != g_sprite_generation) break;
        if (g_sprite_memo[slot].key == key) {
            *w = g_sprite_memo[slot].w;
            *h = g_sprite_memo[slot].h;
            return g_sprite_memo[slot].found;
        }
    }
    float sizes[4][2];
    int counts[4] = {0}, distinct = 0, seen = 0;
    BYTE *manager = READ_PTR(ADDR_BULLET_MANAGER_PTR);
    BYTE *node = manager ? READ_PTR(manager + BULLET_LIST) : NULL;
    while (node && seen++ < MAX_LIST) {
        BYTE *b = READ_PTR(node);
        node = READ_PTR(node + 4);
        if (!b || READ_SHORT(b + BULLET_STATE) != 1 || READ_SHORT(b + BULLET_TYPE) != type ||
            READ_SHORT(b + BULLET_COLOR) != color) {
            continue;
        }
        BYTE *sprite = READ_PTR(b + BULLET_SPRITE);
        if (!sprite) continue;
        float sw = READ_FLOAT(sprite + 0x34), sh = READ_FLOAT(sprite + 0x38);
        int k = 0;
        while (k < distinct && (sizes[k][0] != sw || sizes[k][1] != sh)) k++;
        if (k == distinct) {
            if (distinct == 4) continue;
            sizes[distinct][0] = sw;
            sizes[distinct][1] = sh;
            distinct++;
        }
        counts[k]++;
    }
    int best = -1;
    for (int k = 0; k < distinct; k++) {
        if (best < 0 || counts[k] > counts[best]) best = k;
    }
    for (int probe = 0; probe < 64; probe++, slot = (slot + 1) & 63) {
        if (g_sprite_memo[slot].generation != g_sprite_generation) {
            g_sprite_memo[slot].generation = g_sprite_generation;
            g_sprite_memo[slot].key = key;
            g_sprite_memo[slot].found = best >= 0;
            g_sprite_memo[slot].w = best >= 0 ? sizes[best][0] : 0.0f;
            g_sprite_memo[slot].h = best >= 0 ? sizes[best][1] : 0.0f;
            break;
        }
    }
    if (best < 0) return 0;
    *w = sizes[best][0];
    *h = sizes[best][1];
    return 1;
}

// A queue entry's angle: the bullet's own (<= -990), aimed at the player plus an offset (>= 990),
// else the angle given.
static float entry_angle(Sim *s, float angle, float offset, float ppx, float ppy)
{
    if (angle <= -990.0f) return s->angle;
    if (angle >= 990.0f) {
        s->aimed = 1;
        return wrap_angle(aim_from(s->x, s->y, ppx, ppy) + offset);
    }
    return wrap_angle(angle);
}

// 0x41ac70, the removal a queue entry starts (0x400 cancel, a 0x2000 split that removes it): state 4
// and half a frame's move. The game's update goes on after it (2026-12-21, from the code at 0x4167dd and
// Stage 3 deaths): the effects, the full move and one last test against the player in that same update;
// from the next update it fades and can't hit.
static void sim_remove(Sim *s)
{
    s->removed = 1;
    s->x = s->vx * 1.0f * 0.5f + s->x;
    s->y = s->vy * 1.0f * 0.5f + s->y;
}

// 0x418140: runs queue entries until one can't start yet.
static void sim_queue(Sim *s, float ppx, float ppy)
{
    while (s->next < 18) {
        const BYTE *e = s->b + QUEUE + s->next * QUEUE_ENTRY;
        unsigned long kind = (unsigned long)READ_INT(e + 0x20);
        if (!kind) return;
        if (!READ_INT(e + 0x24) && (s->effects & 0xFFFFFEFF)) return;
        if (s->effects & kind) return;
        float f0 = READ_FLOAT(e), f1 = READ_FLOAT(e + 4), f2 = READ_FLOAT(e + 8);
        LONG i0 = READ_INT(e + 0x10), i1 = READ_INT(e + 0x14);
        switch (kind) {
        case 0x1:
            s->effects |= 0x1;
            s->burst_cur = 0;
            s->burst_f = 0.0f;
            break;
        case 0x2: // back to spawning, stepped back 4 times its velocity
            s->state = SPAWN_STATE;
            s->x = s->x - s->vx * 4.0f;
            s->y = s->y - s->vy * 4.0f;
            s->respawned = 1;
            // 0x4113e0: its animation gets interrupt 7 + i0 (the spawn labels).
            if (s->anm_cb_interrupt) s->anm = 0;
            s->anm_interrupt = i0 + 7;
            break;
        case 0x4: {
            s->effects |= 0x4;
            s->acc_step = f0;
            float angle = entry_angle(s, f1, f2, ppx, ppy);
            s->acc_cur = 0;
            s->acc_limit = i0;
            polar(angle, s->acc_step, &s->acc_vx, &s->acc_vy);
            break;
        }
        case 0x8:
            s->effects |= 0x8;
            s->turn_step = f0;
            s->turn_rate = f1;
            s->turn_cur = 0;
            s->turn_limit = i0;
            break;
        case 0x10: {
            LONG mode = READ_INT(e + 0x18);
            float offset;
            if (mode == 0) {
                if (f0 <= -990.0f) {
                    offset = s->angle;
                } else if (f0 >= 990.0f) {
                    s->aimed = 1;
                    offset = wrap_angle(aim_from(s->x, s->y, ppx, ppy)); // 0x4183fb: no offset added
                } else {
                    offset = wrap_angle(f0);
                }
            } else if (mode == 1 || mode == 4) {
                offset = f0;
            } else if (mode == 2) {
                s->aimed = 1;
                offset = wrap_angle(aim_from(s->stored_x, s->stored_y, ppx, ppy) + f0);
            } else if (mode == 3) {
                offset = wrap_angle(s->stored_angle + f0);
            } else {
                s->unmodelled = 1; // modes 5 and 6 use the game's random numbers (never in the main game)
                return;
            }
            s->effects |= 0x10;
            s->stop_offset = offset;
            s->stop_speed = f1 > -999.0f ? f1 : s->speed;
            s->stop_cur = 0;
            s->stop_f = 0.0f;
            s->stop_wait = i0;
            s->stop_max = i1;
            s->stop_count = 0;
            s->stop_mode = mode;
            break;
        }
        case 0x100:
            s->effects |= 0x100;
            s->keep_cur = i0;
            s->keep_f = (float)i0;
            s->keep_mode = i1;
            break;
        case 0x200: { // a new type: its hitbox width from the type table, its sprite from live bullets
            int type = (int)(SHORT)(i0 & 0xFFFF), color = (int)(i1 & 0x7FFF);
            s->w = s->h = READ_FLOAT(BULLET_TYPES + (DWORD)type * BULLET_TYPE_SIZE + BULLET_TYPE_WIDTH);
            s->flags |= 0x10;
            anm_load(s, type, color, (i1 & 0x8000) != 0);
            if (!s->anm && !sprite_of_type(type, color, &s->sprite_w, &s->sprite_h)) s->sprite_guess = 1;
            break;
        }
        case 0x400: // cancelled (state 4): tested once more in this update, then can't hit
            sim_remove(s);
            break;
        case 0x1000:
            s->effects |= 0x1000;
            s->wrap_max = i0;
            s->wrap_count = 0;
            s->wrap_sides = i1;
            break;
        case 0x2000: { // splits into new bullets (not followed here) and, if its settings say so, goes
            const BYTE *settings = s->next + 1 < 18 ? e + QUEUE_ENTRY : NULL;
            s->next += 2;
            if (settings && READ_INT(settings + 0x18)) sim_remove(s);
            continue;
        }
        case 0x10000:
            s->next = i0;
            continue;
        case 0x40000: // once: a new angle and speed (never seen in the main game)
            if (f0 >= 990.0f) {
                s->aimed = 1;
                s->angle = wrap_angle(wrap_angle(aim_from(s->x, s->y, ppx, ppy) + (f0 - 999.0f)));
            } else if (f0 >= -990.0f) {
                s->angle = wrap_angle(f0);
            }
            if (f1 >= -990.0f) s->speed = f1;
            polar(s->angle, s->speed, &s->vx, &s->vy);
            break;
        case 0x200000: {
            s->effects |= 0x200000;
            s->acc2_step = (f0 - s->speed) / (float)i0;
            float angle = entry_angle(s, f1, f2, ppx, ppy);
            s->acc2_cur = 0;
            s->acc2_limit = i0;
            polar(angle, s->acc2_step, &s->acc2_vx, &s->acc2_vy);
            break;
        }
        case 0x400000:
            s->effects |= 0x400000;
            s->scale_start = f0;
            s->scale_end = f1;
            s->scale_limit = i0;
            s->scale_mode = i1;
            s->scale_cur = 0;
            s->scale_f = 0.0f;
            s->flags |= 0x40;
            break;
        case 0x800000:
            s->stored_x = s->x;
            s->stored_y = s->y;
            s->stored_angle = s->angle;
            s->stored_speed = s->speed;
            break;
        case 0x4000000:
            if (i0 > 0) {
                s->effects |= 0x4000000;
                s->freeze_cur = i0;
                s->freeze_f = (float)i0;
            }
            break;
        case 0x80000000:
            if (i0 > 0) {
                s->effects |= 0x80000000;
                s->wait_cur = i0;
                s->wait_f = (float)i0;
            }
            break;
        case 0x20: case 0x80: case 0x800: case 0x4000: case 0x8000: case 0x100000: case 0x1000000:
        case 0x2000000:
            break; // nothing that moves it or changes its hitbox
        default: // 0x40 bounce, 0x20000 move to a point, 0x80000 push: never in the main game
            s->unmodelled = 1;
            return;
        }
        s->next++;
    }
}

// 0x4 (0x419560) and 0x200000 (0x419780); only 0x4 sets the speed from the new velocity.
static int sim_accel(Sim *s, int *cur, int limit, float step, float ax, float ay, unsigned long bit)
{
    if (*cur >= limit) {
        s->effects &= ~bit;
        return 1;
    }
    s->speed = step + s->speed;
    s->vx = s->vx + ax;
    s->vy = s->vy + ay;
    if (fabsf(s->vx) > 9.99999975e-05f || fabsf(s->vy) > 9.99999975e-05f) {
        s->angle = wrap_angle((float)atan2((double)s->vy, (double)s->vx));
        if (bit == 0x4) s->speed = (float)sqrt((double)(s->vx * s->vx + s->vy * s->vy));
    }
    (*cur)++;
    return 0;
}

static int sim_stop(Sim *s, float ppx, float ppy)
{
    float speed;
    if (s->stop_cur >= s->stop_wait) {
        s->stop_count++;
        float a;
        switch (s->stop_mode) {
        case 0: case 5: a = s->angle + s->stop_offset; break;
        case 1: case 6: s->aimed = 1; a = aim_from(s->x, s->y, ppx, ppy) + s->stop_offset; break;
        case 2: s->aimed = 1; a = aim_from(s->stored_x, s->stored_y, ppx, ppy) + s->stop_offset; break;
        case 3: a = s->stored_angle + s->stop_offset; break;
        case 4: a = s->stop_offset; break;
        default: s->unmodelled = 1; return 0;
        }
        s->angle = wrap_angle(a);
        s->speed = s->stop_speed;
        s->stop_cur = 0;
        s->stop_f = 0.0f;
        if (s->stop_count >= s->stop_max) {
            polar(s->angle, s->speed, &s->vx, &s->vy);
            s->effects &= ~0x10;
            return 1;
        }
        speed = s->speed;
    } else {
        speed = s->speed - (s->stop_f * s->speed) / (float)s->stop_wait;
    }
    polar(s->angle, speed, &s->vx, &s->vy);
    s->stop_cur++;
    s->stop_f += 1.0f;
    return 0;
}

// 0x400000 (0x414140; mode 0, linear, is the only one the game uses): before the rest of the update.
static void sim_scale(Sim *s)
{
    float value;
    if (s->scale_limit > 0) {
        s->scale_cur++;
        s->scale_f += 1.0f;
        if (s->scale_cur >= s->scale_limit) {
            s->scale_cur = s->scale_limit;
            s->scale_f = (float)s->scale_limit;
            s->scale_limit = 0;
            value = (s->scale_mode == 7 || s->scale_mode == 0x11) ? s->scale_start : s->scale_end;
        } else {
            if (s->scale_mode != 0) s->unmodelled = 1;
            float frac = s->scale_f / (float)s->scale_limit;
            value = (s->scale_end - s->scale_start) * frac + s->scale_start;
        }
    } else {
        if (s->scale_limit < 0) s->unmodelled = 1;
        value = (s->scale_mode == 7 || s->scale_mode == 0x11) ? s->scale_start : s->scale_end;
    }
    s->scale = value;
    if (s->scale_limit == 0) {
        s->effects &= ~0x400000;
        if (value == 1.0f) s->flags &= ~0x40;
    }
}

// 0x41a380, after the move: across to the other side once fully off an edge it may wrap past.
static void sim_wrap(Sim *s)
{
    float hx = s->sprite_h * 0.5f, hy = s->sprite_w * 0.5f;
    if (-192.0f < s->x + hx && s->x - hx < 192.0f && 0.0f < s->y + hy && s->y - hy < 448.0f) return;
    int sides = s->wrap_sides;
    if ((sides & 1) && s->y < 0.0f) s->y = (s->sprite_w + 448.0f) + s->y;
    else if ((sides & 2) && s->y > 448.0f) s->y = s->y - (s->sprite_w + 448.0f);
    else if ((sides & 4) && s->x < -192.0f) s->x = (s->sprite_h + 384.0f) + s->x;
    else if ((sides & 8) && s->x > 192.0f) s->x = s->x - (s->sprite_h + 384.0f);
    else return;
    if (++s->wrap_count >= s->wrap_max) s->effects &= ~0x1000;
}

// 0x416c40: wrap, removal off screen, the counters.
static void sim_after_move(Sim *s)
{
    if (s->has_sprite) {
        if (s->effects & 0x1000) sim_wrap(s);
        if (!(s->effects & 0x100) && s->grace < 1) {
            float hx = (s->sprite_h * s->scale) * 0.5f, hy = (s->sprite_w * s->scale) * 0.5f;
            if (s->x + hx <= -192.0f || s->x - hx >= 192.0f || s->y + hy <= -64.0f || s->y - hy >= 448.0f) {
                s->gone = 1;
                return;
            }
        }
    }
    if (s->grace > 0) s->grace--;
    s->timer++;
}

// 0x416d25: at the end of the update, unless frozen (0x200), the animation steps; its sprite is the one
// the next update's off-screen test uses, and the end of its script deletes the bullet.
static void sim_animate(Sim *s)
{
    if (!s->anm || s->gone || (s->flags & 0x200)) return;
    if (anm_step(s)) {
        s->gone = 1;
        return;
    }
    if (s->anm) anm_size(s);
}

// One update of the bullet, with the player at (ppx, ppy) after its own move in that frame (the
// player updates first). Returns the number of times the game tests it against the player in it;
// for two, (mx, my) is where the first test is; (lx, ly) is where the last (or only) one is, which is
// before the wrap (0x1000) moves it.
static int sim_update(Sim *s, float ppx, float ppy, float *mx, float *my, float *lx, float *ly)
{
    int tests = 0;
    s->t++;
    if (g_near_active && (s->near_mode == 1 || s->near_mode == 2)) {
        // The player-distance rule, before the bullet's update. Its outcome depends on the move from
        // the first update at which some move could change it (the player gets at most SPEED_FAST a
        // frame from where standing still puts it): from there the bullet needs a path per move.
        float dx = s->x - ppx, dy = s->y - ppy;
        float d2 = dx * dx + dy * dy;
        float r = s->near_mode == 1 ? g_near_in : g_near_out;
        float margin = SPEED_FAST * (float)s->t + 1.0f;
        if (fabsf(sqrtf(d2) - r) <= margin) s->aimed = 1;
        if (s->near_mode == 1 && g_near_in * g_near_in > d2) {
            s->near_mode = 2;
            s->next = 5;
            s->effects = 0;
        } else if (s->near_mode == 2 && d2 >= g_near_out * g_near_out) {
            s->near_mode = 1;
            s->next = 14;
            s->effects = 0;
        }
    }
    *lx = s->x;
    *ly = s->y;
    if (s->unmodelled) { // what the copy can't follow: on in a straight line
        s->x += s->vx;
        s->y += s->vy;
        *lx = s->x;
        *ly = s->y;
        return 1;
    }
    if (s->effects & 0x400000) sim_scale(s);
    if (s->state == SPAWN_STATE) {
        s->x = s->x + (s->vx * 1.0f) * 0.5f;
        s->y = s->y + (s->vy * 1.0f) * 0.5f;
        if (s->timer >= SPAWN_HARMLESS) {
            tests = 1;
            *mx = *lx = s->x;
            *my = *ly = s->y;
        }
        // The game flies on once its animation has set I0 (+0x4d4). Without the animation, as
        // measured: on the update that starts with the timer at 14, or the next one after being sent
        // back to spawning by the queue.
        int flies = s->anm ? s->anm_ivars[0] != 0 : (s->respawned || s->timer + 1 >= SPAWN_FRAMES);
        if (!flies) {
            sim_after_move(s);
            sim_animate(s);
            return tests;
        }
        s->state = 1;
        s->respawned = 0;
    }
    for (;;) {
        if (!(s->effects & 0x4000000)) {
            sim_queue(s, ppx, ppy);
            if (s->gone) return tests;
            if (s->unmodelled) break;
        }
        if (!s->effects) break;
        int done = 0;
        if (s->effects & 0x1) {
            if (s->burst_cur > 16) {
                s->effects ^= 0x1;
                done++;
            } else {
                polar(s->angle, (5.0f - (s->burst_f * 5.0f) * 0.0625f) + s->speed, &s->vx, &s->vy);
                s->burst_cur++;
                s->burst_f += 1.0f;
            }
        }
        if (s->effects & 0x4) done += sim_accel(s, &s->acc_cur, s->acc_limit, s->acc_step, s->acc_vx, s->acc_vy, 0x4);
        if (s->effects & 0x200000) {
            done += sim_accel(s, &s->acc2_cur, s->acc2_limit, s->acc2_step, s->acc2_vx, s->acc2_vy, 0x200000);
        }
        if (s->effects & 0x8) {
            if (s->turn_cur >= s->turn_limit) {
                s->effects &= ~0x8;
                done++;
            } else {
                s->angle = wrap_angle(wrap_angle(s->turn_rate + s->angle));
                s->speed = s->turn_step + s->speed;
                polar(s->angle, s->speed, &s->vx, &s->vy);
                s->turn_cur++;
            }
        }
        if (s->effects & 0x10) done += sim_stop(s, ppx, ppy);
        if (s->effects & (0x40 | 0x20000 | 0x80000)) s->unmodelled = 1;
        if (s->effects & 0x100) {
            s->keep_f -= 1.0f;
            s->keep_cur = (int)s->keep_f;
            if (s->keep_mode) {
                s->unmodelled = 1;
            } else if (s->keep_cur <= 0) {
                s->effects ^= 0x100;
                done++;
            }
        }
        if (s->effects & 0x80000000) {
            if (s->wait_cur <= 0) {
                s->effects ^= 0x80000000;
                done++;
            } else {
                s->wait_f -= 1.0f;
                s->wait_cur = (int)s->wait_f;
            }
        }
        if (s->effects & 0x4000000) {
            if (s->freeze_cur <= 0) {
                s->flags &= ~0x200;
                s->effects ^= 0x4000000;
                done++;
            } else {
                s->flags |= 0x200;
                s->freeze_f -= 1.0f;
                s->freeze_cur = (int)s->freeze_f;
            }
        }
        if (!done || s->unmodelled) break;
    }
    if (!(s->flags & 0x200)) { // frozen: neither moved nor tested
        s->x = s->x + s->vx * 1.0f;
        s->y = s->y + s->vy * 1.0f;
        tests++;
        *lx = s->x;
        *ly = s->y;
    }
    sim_after_move(s);
    sim_animate(s);
    if (s->removed) s->gone = 1;
    return tests;
}

// ---- Enemy movement: a copy of the position part of the enemy's update (0x4230d0, then 0x423750),
// run on a copy of the start of its movement record (the enemy + 0x11f0), calling the game's own
// helpers, which only touch the record they're given and read the game speed. Its script runs after
// this each update and can change any of it: that isn't followed. ----
#define ENEMY_MOVE 0x11F0     // the enemy's movement record (the enemy update's `this`)
#define ENEMY_MOVE_BYTES 0x510 // the part the position update uses
#define GAME_SPEED 0x4D8F58
typedef struct {
    BYTE m[ENEMY_MOVE_BYTES];
    unsigned long flags;  // record + 0x4054
    float clamp[4];       // record + 0x3f60: centre x, y, size x, y (flag 0x20000)
    float rate;           // enemy + 0x14d4: its own slow-down, above 0
} EnemyMove;
#define EM_F(E, o) (*(float *)((E)->m + (o)))
#define EM_I(E, o) (*(long *)((E)->m + (o)))
typedef void(__fastcall *GameMotion)(BYTE *motion, void *edx);
typedef float *(__fastcall *GameMoveTo)(BYTE *interp, void *edx, float *out);
typedef void(__fastcall *GameOrbit)(BYTE *interp, void *edx, float *out);
#define GAME_MOTION_VELOCITY ((GameMotion)0x403CD0) // velocity from speed and angle, by mode
#define GAME_MOTION_MOVE ((GameMotion)0x403DF0)     // position += velocity, by mode
#define GAME_MOVE_TO ((GameMoveTo)0x42CD40)         // eased move to a point: returns where it is now
#define GAME_ORBIT ((GameOrbit)0x42D370)

// 0x414140 returns its value in xmm0.
static float game_interp(BYTE *interp)
{
    float r;
    __asm {
        mov ecx, interp
        mov eax, 0x414140
        call eax
        movss r, xmm0
    }
    return r;
}

// The game's angle wrap in 0x4230d0: at most 33 steps of 2 pi down then up, twice.
static float enemy_wrap(float a)
{
    for (int pass = 0; pass < 2; pass++) {
        int c = 0;
        if (a > PI_F) {
            for (;;) {
                int e = c++;
                a = a - TWO_PI_F;
                if (e > 32 || !(a > PI_F)) break;
            }
        }
        if (-PI_F > a) {
            for (;;) {
                int e = c++;
                a = a + TWO_PI_F;
                if (e > 32 || !(-PI_F > a)) break;
            }
        }
    }
    return a;
}

static void enemy_move_init(EnemyMove *E, BYTE *e)
{
    BYTE *rec = e + ENEMY_MOVE;
    memcpy(E->m, rec, ENEMY_MOVE_BYTES);
    E->flags = (unsigned long)READ_INT(rec + 0x4054);
    memcpy(E->clamp, rec + 0x3F60, sizeof(E->clamp));
    E->rate = READ_FLOAT(e + 0x14D4);
}

// One update of the enemy's position. Its position is then at E->m + 0x44.
static void enemy_move_step(EnemyMove *E)
{
    volatile float *speed = (volatile float *)GAME_SPEED;
    float saved = *speed;
    if (0.0f < E->rate) {
        // 0x424777: its own game speed for its update.
        float v = saved - E->rate * saved;
        if (v > 1.0f) v = 1.0f;
        else if (0.0f > v) v = 0.0f;
        *speed = v;
    }
    long mode;
    if (EM_I(E, 0x3F0) && (mode = EM_I(E, 0xC8) & 0xF) != 2 && mode != 3)
        EM_F(E, 0xA4) = enemy_wrap(game_interp(E->m + 0x3C8));
    if (EM_I(E, 0x420)) EM_F(E, 0xA0) = game_interp(E->m + 0x3F8);
    if (EM_I(E, 0x450) && (mode = EM_I(E, 0x10C) & 0xF) != 2 && mode != 3)
        EM_F(E, 0xE8) = enemy_wrap(game_interp(E->m + 0x428));
    if (EM_I(E, 0x480)) EM_F(E, 0xE4) = game_interp(E->m + 0x458);
    float out[8];
    if (EM_I(E, 0x4C4)) {
        GAME_ORBIT(E->m + 0x488, NULL, out);
        EM_F(E, 0xA8) = out[0];
        EM_F(E, 0xAC) = out[1];
    }
    if (EM_I(E, 0x508)) {
        GAME_ORBIT(E->m + 0x4CC, NULL, out);
        EM_F(E, 0xEC) = out[0];
        EM_F(E, 0xF0) = out[1];
    }
    if (EM_I(E, 0x348)) {
        float *r = GAME_MOVE_TO(E->m + 0x2F8, NULL, out);
        float vx = r[0] - EM_F(E, 0x88), vy = r[1] - EM_F(E, 0x8C), vz = r[2] - EM_F(E, 0x90);
        EM_F(E, 0xBC) = vx;
        EM_F(E, 0xC0) = vy;
        EM_F(E, 0xC4) = vz;
    } else {
        GAME_MOTION_VELOCITY(E->m + 0x88, NULL);
    }
    if (EM_I(E, 0x3B0)) {
        float *r = GAME_MOVE_TO(E->m + 0x360, NULL, out);
        float vx = r[0] - EM_F(E, 0xCC), vy = r[1] - EM_F(E, 0xD0), vz = r[2] - EM_F(E, 0xD4);
        EM_F(E, 0x100) = vx;
        EM_F(E, 0x104) = vy;
        EM_F(E, 0x108) = vz;
    } else {
        GAME_MOTION_VELOCITY(E->m + 0xCC, NULL);
    }
    GAME_MOTION_MOVE(E->m + 0x88, NULL);
    if (E->flags & 0x4000000) {
        EM_F(E, 0xCC) = EM_F(E, 0xCC) + READ_FLOAT(0x4D9294);
        EM_F(E, 0xD0) = EM_F(E, 0xD0) + READ_FLOAT(0x4D9298);
        EM_F(E, 0xD4) = EM_F(E, 0xD4) + READ_FLOAT(0x4D929C);
    }
    GAME_MOTION_MOVE(E->m + 0xCC, NULL);
    // 0x423750: the position follows absolute + relative, kept in a box with flag 0x20000.
    float vx = EM_F(E, 0x88) + EM_F(E, 0xCC) - EM_F(E, 0x44);
    float vy = EM_F(E, 0x8C) + EM_F(E, 0xD0) - EM_F(E, 0x48);
    float vz = EM_F(E, 0x90) + EM_F(E, 0xD4) - EM_F(E, 0x4C);
    EM_F(E, 0x78) = vx;
    EM_F(E, 0x7C) = vy;
    EM_F(E, 0x80) = vz;
    GAME_MOTION_MOVE(E->m + 0x44, NULL);
    if (E->flags & 0x20000) {
        for (int k = 0; k < 2; k++) {
            float half = E->clamp[2 + k] * 0.5f, c = E->clamp[k], v = EM_F(E, 0x44 + 4 * k);
            float lo = c - half;
            if (lo > v) {
                EM_F(E, 0x44 + 4 * k) = lo;
            } else {
                float hi = c + half;
                if (v > hi) EM_F(E, 0x44 + 4 * k) = hi;
            }
        }
        EM_F(E, 0x88) = EM_F(E, 0x44) - EM_F(E, 0xCC);
        EM_F(E, 0x8C) = EM_F(E, 0x48) - EM_F(E, 0xD0);
        EM_F(E, 0x90) = EM_F(E, 0x4C) - EM_F(E, 0xD4);
    }
    *speed = saved;
}

#pragma float_control(pop)

// Runs updates from..PATH_FRAMES with the player making move `action` from (px, py), writing them
// into p as offsets from (x0, y0). *aim_t, if given, gets the first update that aimed at the player.
// What a bullet's last path left, so the next observation can carry it on (see bullet_path).
#define PCACHE_N 2048 // bullets are 0x13f4 apart in one array: up to 2048 in a row get different entries
typedef struct {
    BYTE *b;
    long frame;   // the game frame the path started from
    int valid;
    int base;     // a ring: update k of the path from `frame` is at [(base + k) % (PATH_FRAMES + 1)]
    BYTE queue[18 * QUEUE_ENTRY];
    Sim snap[PATH_FRAMES + 1]; // the copy's state after each update (0: as read)
    float x[PATH_FRAMES + 1], y[PATH_FRAMES + 1], mx[PATH_FRAMES + 1], my[PATH_FRAMES + 1];
    float lx[PATH_FRAMES + 1], ly[PATH_FRAMES + 1], radius[PATH_FRAMES + 1]; // absolute, not offsets
    unsigned char tests[PATH_FRAMES + 1];
    int gone_t;
} PathCache;
static PathCache *g_pcache;
static unsigned long g_pcache_hits = 0, g_pcache_misses = 0;

static void sim_frames(Sim *s, Path *p, int from, float px, float py, int action, int slow_from, float x0,
                       float y0, int *aim_t, PathCache *c)
{
    for (int t = from; t <= PATH_FRAMES; t++) {
        float ox, oy, mx = 0.0f, my = 0.0f, lx = 0.0f, ly = 0.0f;
        player_offset(action, px, py, t, slow_from, &ox, &oy);
        int was_aimed = s->aimed, tests = 0;
        if (!s->gone) tests = sim_update(s, px + ox, py + oy, &mx, &my, &lx, &ly);
        if (aim_t && !was_aimed && s->aimed && *aim_t < 0) *aim_t = t;
        p->x[t] = s->x - x0;
        p->y[t] = s->y - y0;
        p->mx[t] = mx - x0;
        p->my[t] = my - y0;
        p->lx[t] = lx - x0;
        p->ly[t] = ly - y0;
        p->tests[t] = (unsigned char)tests;
        p->radius[t] = sim_radius(s);
        if (s->gone && p->gone_t > t) p->gone_t = t;
        if (c) {
            int r = (c->base + t) % (PATH_FRAMES + 1);
            c->x[r] = s->x;
            c->y[r] = s->y;
            c->mx[r] = mx;
            c->my[r] = my;
            c->lx[r] = lx;
            c->ly[r] = ly;
            c->tests[r] = (unsigned char)tests;
            c->radius[r] = p->radius[t];
            memcpy(&c->snap[r], s, sizeof(Sim));
        }
    }
    p->vx = s->vx;
    p->vy = s->vy;
}

static void path_finish(Path *p)
{
    float reach2 = 0.0f, rmax = 0.0f;
    for (int t = 1; t <= PATH_FRAMES; t++) {
        float d2 = p->x[t] * p->x[t] + p->y[t] * p->y[t];
        if (d2 > reach2) reach2 = d2;
        if (p->radius[t] > rmax) rmax = p->radius[t];
    }
    p->reach = sqrtf(reach2);
    p->radius_max = rmax;
}

// Whether a bullet needs the copy: spawning, an effect running, or a queue entry waiting. Otherwise
// it flies straight (its removal off screen is left out: by then it is out of the player's reach).
static int needs_path(BYTE *b, SHORT state)
{
    if (state == SPAWN_STATE || READ_INT(b + BULLET_EFFECTS)) return 1;
    long next = READ_INT(b + QUEUE_NEXT);
    return next >= 0 && next < 18 && READ_INT(b + QUEUE + next * QUEUE_ENTRY + 0x20) != 0;
}

// Plays a bullet forward with the copy of the game's update. Returns the index of its path in
// g_paths (standing still) and sets *aim to its per-move paths in g_aim_paths, or -1 for each.
// (px, py) is the player now; with `always`, bullets that fly straight get a path too (the audit).
static int bullet_path(BYTE *b, SHORT state, float px, float py, int slow_from, int always, int *aim)
{
    *aim = -1;
    if (!always && !needs_path(b, state)) return -1;
    if (g_path_count >= MAX_PATHS) {
        g_path_overflows++;
        return -1;
    }
    int i = g_path_count++;
    Path *p = &g_paths[i];
    static Sim s, cmp;
    sim_init(&s, b, state);
    int anm_started = s.anm;
    float x0 = s.x, y0 = s.y;
    p->x[0] = p->y[0] = p->mx[0] = p->my[0] = p->lx[0] = p->ly[0] = 0.0f;
    p->tests[0] = 0;
    p->radius[0] = sim_radius(&s);
    p->gone_t = PATH_FRAMES + 1;
    int aim_t = -1;
    // Carry on the path from 1 or 2 frames ago when the bullet is exactly where the copy said it would
    // be: its whole copied state as read now equals the copy's state after those updates, and its
    // queue is unchanged. The copy depends only on that state, the queue and fixed game data (and on
    // the player for aimed bullets and the distance rule, which aren't carried on), so the path from
    // here is the same as running it again. Positions are kept absolute so the offsets round the same.
    if (!g_pcache) {
        g_pcache = (PathCache *)VirtualAlloc(NULL, sizeof(PathCache) * PCACHE_N, MEM_COMMIT | MEM_RESERVE,
                                             PAGE_READWRITE);
    }
    PathCache *c = g_pcache ? &g_pcache[((size_t)b / 0x13F4) % PCACHE_N] : NULL;
    long now = game_frame();
    int near_on = g_near_active && (s.near_mode == 1 || s.near_mode == 2);
    int from = 1;
    if (c && c->valid && c->b == b && !near_on) {
        long d = now - c->frame;
        if (d >= 1 && d <= 2) {
            memcpy(&cmp, &c->snap[(c->base + d) % (PATH_FRAMES + 1)], sizeof(Sim));
            cmp.t = s.t;
            if (memcmp(&cmp, &s, sizeof(Sim)) == 0 && memcmp(c->queue, b + QUEUE, sizeof(c->queue)) == 0) {
                int keep = PATH_FRAMES - (int)d;
                for (int t = 1; t <= keep; t++) {
                    int o = (c->base + t + (int)d) % (PATH_FRAMES + 1);
                    p->x[t] = c->x[o] - x0;
                    p->y[t] = c->y[o] - y0;
                    p->mx[t] = c->mx[o] - x0;
                    p->my[t] = c->my[o] - y0;
                    p->lx[t] = c->lx[o] - x0;
                    p->ly[t] = c->ly[o] - y0;
                    p->tests[t] = c->tests[o];
                    p->radius[t] = c->radius[o];
                }
                if (c->gone_t <= PATH_FRAMES) p->gone_t = c->gone_t - (int)d;
                c->base = (c->base + (int)d) % (PATH_FRAMES + 1);
                if (c->gone_t <= PATH_FRAMES) c->gone_t -= (int)d;
                memcpy(&s, &c->snap[(c->base + keep) % (PATH_FRAMES + 1)], sizeof(Sim));
                s.t = keep;
                from = keep + 1;
                g_pcache_hits++;
            }
        }
    }
    if (c && from == 1) {
        g_pcache_misses++;
        c->b = b;
        c->base = 0;
        memcpy(&c->snap[0], &s, sizeof(Sim));
        memcpy(c->queue, b + QUEUE, sizeof(c->queue));
        c->gone_t = PATH_FRAMES + 1;
    }
    sim_frames(&s, p, from, px, py, 0, slow_from, x0, y0, &aim_t, c);
    if (c) {
        if (p->gone_t < c->gone_t) c->gone_t = p->gone_t;
        c->frame = now;
        c->valid = aim_t < 0 && !near_on && !s.unmodelled && !s.sprite_guess && !s.aimed;
    }
    if (s.unmodelled) g_unmodelled++;
    if (s.sprite_guess) g_sprite_guesses++;
    if (anm_started && !s.anm) g_anm_fallbacks++;
    path_finish(p);
    if (aim_t < 0) return i;
    if (g_aim_count >= MAX_AIMED) {
        g_aim_overflows++;
        return i;
    }
    // The same up to the update that aims, then once per move.
    int k = g_aim_count++;
    static Sim before, run;
    sim_init(&before, b, state);
    if (aim_t > 1) {
        for (int t = 1; t < aim_t; t++) {
            float ox, oy, mx, my, lx, ly;
            player_offset(0, px, py, t, slow_from, &ox, &oy);
            if (!before.gone) sim_update(&before, px + ox, py + oy, &mx, &my, &lx, &ly);
        }
    }
    g_aim_paths[k][0] = *p;
    for (int a = 1; a < 18; a++) {
        Path *q = &g_aim_paths[k][a];
        *q = *p;
        run = before;
        q->gone_t = p->gone_t < aim_t ? p->gone_t : PATH_FRAMES + 1;
        sim_frames(&run, q, aim_t, px, py, a, slow_from, x0, y0, NULL, NULL);
        path_finish(q);
    }
    *aim = k;
    return i;
}

// The game's circle test (0x44efa0) hits when distance^2 < player radius^2 + radius^2. This is
// the distance between centres at which a circle of `radius` touches the player.
// --- The player's hitbox radius: the float at +4 of its shot data, times +0x18308 x 3.6 while bit
// 0x10 of +0x182d4 is set (0x44efe8; docs/notes/th14-map.md). An enemy script grows the player
// (0x4504c0): +0x18308 then follows an interpolator at +0x182d8 (0x414140, stepped by the player's
// update at 0x44e1ca, which comes before the bullets' tests in a frame) from +0x182d8 to +0x182dc
// over +0x18300 frames. g_player_r[t] is the radius in look-ahead update t (0 = now).
#define PLAYER_GROWN 0x182D4
#define PLAYER_GROW_FACTOR 0x18308
static float g_player_r[OBS_LOOKAHEAD_FRAMES + 1];
static unsigned long g_grow_guesses = 0; // growths in an interpolator mode not copied

static float player_radius_now(BYTE *player)
{
    BYTE *shot = player ? READ_PTR(player + PLAYER_SHOT_DATA) : NULL;
    float base = shot ? READ_FLOAT(shot + 4) : 2.0f;
    if (player && (READ_INT(player + PLAYER_GROWN) & 0x10)) {
        return READ_FLOAT(player + PLAYER_GROW_FACTOR) * 3.6f * base;
    }
    return base;
}

// How much bigger the radius is than the player's usual one.
static float player_radius_over(BYTE *player, float radius)
{
    BYTE *shot = player ? READ_PTR(player + PLAYER_SHOT_DATA) : NULL;
    return shot ? radius - READ_FLOAT(shot + 4) : 0.0f;
}

// Fills g_player_r; returns its largest value.
static float player_radius_ahead(BYTE *player)
{
    BYTE *shot = player ? READ_PTR(player + PLAYER_SHOT_DATA) : NULL;
    float base = shot ? READ_FLOAT(shot + 4) : 2.0f;
    int grown = player && (READ_INT(player + PLAYER_GROWN) & 0x10);
    float f = grown ? READ_FLOAT(player + PLAYER_GROW_FACTOR) : 1.0f;
    int dur = grown ? READ_INT(player + 0x18300) : 0;
    int mode = grown ? READ_INT(player + 0x18304) : 0;
    float start = grown ? READ_FLOAT(player + 0x182D8) : 0.0f, end = grown ? READ_FLOAT(player + 0x182DC) : 0.0f;
    float time = grown ? READ_FLOAT(player + 0x182F4) : 0.0f;
    int cur = grown ? READ_INT(player + 0x182F0) : 0;
    if (dur > 0 && mode != 0) {
        g_grow_guesses++; // only the straight-line mode is copied: keep the size it has now
        dur = 0;
    }
    float most = 0.0f;
    for (int t = 0; t <= OBS_LOOKAHEAD_FRAMES; t++) {
        if (t > 0 && dur > 0) {
            // One step at game speed 1: the time goes up by 1.0, the frame count by 1.
            time += 1.0f;
            cur++;
            if (cur >= dur) {
                f = end;
                dur = 0;
            } else {
                f = time / (float)dur * (end - start) + start;
            }
        }
        g_player_r[t] = grown ? f * 3.6f * base : base;
        if (g_player_r[t] > most) most = g_player_r[t];
    }
    return most;
}

static float touch_distance(float radius, float player_radius)
{
    return sqrtf(radius * radius + player_radius * player_radius);
}

// OBS_LEGACY: the inputs as they were before 2026-12-18 (the sum of the radii, no bullet scale, no
// enemy bodies in the look-ahead, no enemy or boss velocities), for evaluating older networks.
static float touch_distance_for(unsigned flags, float radius, float player_radius)
{
    return (flags & OBS_LEGACY) ? radius + player_radius : touch_distance(radius, player_radius);
}

// A bullet's radius for the game's test (0x416d70): its width, times its scale only with flag 0x40;
// a box (no flag 0x10): half its longer side, an approximation.
static float bullet_radius(BYTE *b)
{
    float w = READ_FLOAT(b + BULLET_SIZE), h = READ_FLOAT(b + BULLET_SIZE + 4);
    long bullet_flags = READ_INT(b + BULLET_FLAGS);
    float scale = (bullet_flags & 0x40) ? READ_FLOAT(b + BULLET_SCALE) : 1.0f;
    if (bullet_flags & 0x10) return w * scale;
    return 0.5f * (w > h ? w : h) * scale;
}

// Enemy bodies, for the look-ahead: circles that move, like bullets.
#define MAX_BODIES 128
static Bullet g_bodies[MAX_BODIES];

static Bullet g_bullets[MAX_BULLETS];
static int g_order[MAX_BULLETS];
static float g_items[256][2];
static int g_item_count = 0;
static unsigned long g_calls = 0;
static BYTE *g_phase_boss = NULL;
static long g_phase_last_timer = -1;
static long g_phase_start_hp = 1;

void observe_layout(int bullets, unsigned flags, ObsLayout *l)
{
    if (bullets <= 0) bullets = OBS_DEFAULT_BULLETS;
    if (bullets > OBS_MAX_BULLETS) bullets = OBS_MAX_BULLETS;
    int n = 0;
    l->bullet_count = bullets;
    l->player = n;    n += 6;
    int old_section = (flags & (OBS_OLD_SECTION | OBS_NO_DANGER | OBS_LEGACY)) != 0;
    l->section = n;   n += old_section ? 5 : OBS_SECTION_INPUTS;
    l->bullets = n;   n += bullets * 6;
    l->summary = n;   n += 24;
    l->lookahead = n; n += 18;
    l->lasers = n;    n += OBS_LASERS * 7;
    int legacy = (flags & OBS_LEGACY) != 0;
    l->enemies = n;   n += OBS_ENEMIES * (legacy ? 4 : 6);
    l->boss = n;      n += legacy ? 8 : 10;
    l->items = n;     n += OBS_ITEMS * 3;
    l->danger = n;    n += (legacy || (flags & OBS_NO_DANGER)) ? 0 : 18 * OBS_DANGER_LEVELS;
    int extra = !(flags & (OBS_LEGACY | OBS_NO_DANGER | OBS_OLD_SECTION | OBS_NO_EXTRA));
    l->lasers_near = n; n += extra ? OBS_LASERS_NEAR * OBS_LASER_NEAR_INPUTS : 0;
    l->contact = n;     n += extra ? OBS_ENEMIES : 0;
    l->hitbox = n;    n += extra && !(flags & OBS_NO_HITBOX) ? 1 : 0;
    l->grid = n;      n += (flags & OBS_GRID) ? GRID_SIZE * GRID_SIZE : 0;
    l->total = n;
}

static float clamp(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// Keeps the `keep` smallest keys at the front of `order` (partial quickselect), then sorts them.
static void select_smallest(const float *keys, int stride, int *order, int total, int keep)
{
#define KEY(i) keys[(size_t)order[i] * stride]
    int low = 0, high = total - 1;
    while (keep < total && low < high) {
        float pivot = KEY((low + high) / 2);
        int i = low, j = high;
        while (i <= j) {
            while (KEY(i) < pivot) i++;
            while (KEY(j) > pivot) j--;
            if (i <= j) {
                int t = order[i]; order[i] = order[j]; order[j] = t;
                i++; j--;
            }
        }
        if (keep - 1 <= j) high = j;
        else if (keep - 1 >= i) low = i;
        else break;
    }
    int n = keep < total ? keep : total;
    for (int i = 1; i < n; i++) {
        int t = order[i], j = i - 1;
        while (j >= 0 && KEY(j) > keys[(size_t)t * stride]) { order[j + 1] = order[j]; j--; }
        order[j + 1] = t;
    }
#undef KEY
}

#ifdef LOOKAHEAD_DEBUG
#include <stdio.h>
// Test builds only: every split (queue 0x2000) waiting in a bullet's queue, once per bullet and
// entry, to <hook log>.splits.
static void split_survey(BYTE *b, SHORT state)
{
    static FILE *f;
    static DWORD seen[4096];
    long next = READ_INT(b + QUEUE_NEXT);
    for (long q = next; q >= 0 && q < 17; q++) {
        const BYTE *e = b + QUEUE + q * QUEUE_ENTRY;
        if ((DWORD)READ_INT(e + 0x20) != 0x2000) continue;
        long born = game_frame() - READ_INT(b + BULLET_TIMER);
        DWORD key = ((DWORD)(size_t)b * 2654435761u) ^ (DWORD)born * 40503u ^ (DWORD)q;
        DWORD *slot = &seen[key % 4096];
        if (*slot == key) return;
        *slot = key;
        if (!f) {
            char path[MAX_PATH];
            if (!GetEnvironmentVariableA("TOUHOU_HOOK_LOG", path, MAX_PATH - 16)) return;
            strcat(path, ".splits");
            f = fopen(path, "w");
            if (!f) return;
        }
        BYTE *frame_object = READ_PTR(ADDR_FRAME_OBJECT);
        fprintf(f, "frame %ld stage %ld bullet %p state %d timer %ld next %ld split_at %ld type %d color %d speed %.4f angle %.4f effects %lx flags %lx |",
                game_frame(), (long)READ_INT(0x4F58A4), (void *)b, (int)state, READ_INT(b + BULLET_TIMER), next, q,
                (int)*(volatile SHORT *)(b + BULLET_TYPE), (int)*(volatile SHORT *)(b + BULLET_COLOR),
                READ_FLOAT(b + BULLET_SPEED), READ_FLOAT(b + BULLET_ANGLE), (unsigned long)READ_INT(b + BULLET_EFFECTS),
                (unsigned long)READ_INT(b + BULLET_FLAGS));
        (void)frame_object;
        for (long k = 0; k < 18; k++) {
            const BYTE *g = b + QUEUE + k * QUEUE_ENTRY;
            fprintf(f, " %ld:%lx", k, (unsigned long)READ_INT(g + 0x20));
            if (k == q || k == q + 1)
                for (int w = 0; w < 8; w++) fprintf(f, "%s%08lx", w ? "," : "[", (unsigned long)READ_INT(g + 4 * w));
            if (k == q || k == q + 1) fputc(']', f);
        }
        fputc('\n', f);
        fflush(f);
    }
}
#endif

static int read_bullets(float px, float py, float player_radius, unsigned flags, int slow_from)
{
    int count = 0;
    g_path_count = 0;
    g_aim_count = 0;
    g_sprite_generation++;
    near_rule_update();
    BYTE *manager = READ_PTR(ADDR_BULLET_MANAGER_PTR);
    BYTE *node = manager ? READ_PTR(manager + BULLET_LIST) : NULL;
    while (node && count < MAX_BULLETS) {
        BYTE *b = READ_PTR(node);
        SHORT state = b ? READ_SHORT(b + BULLET_STATE) : 0;
        // The death log also wants state 3 (it just hit the player), to find what killed it.
        int can_hit = (flags & (OBS_LEGACY | NEAR_ALL_STATES)) ? state != 0 : (state == 1 || state == SPAWN_STATE);
        if (b && can_hit && (READ_INT(b + BULLET_FLAGS) & 0x2)) {
            const float *v = (const float *)(b + BULLET_DATA);
            Bullet *o = &g_bullets[count];
            o->x = v[0] - px;
            o->y = v[1] - py;
            o->vx = v[3];
            o->vy = v[4];
            o->path = -1;
            o->aim = -1;
            if (!(flags & OBS_LEGACY) && (state == 1 || state == SPAWN_STATE)) {
                o->path = bullet_path(b, state, px, py, slow_from, 0, &o->aim);
            }
            if (flags & OBS_LEGACY) {
                float w = READ_FLOAT(b + BULLET_SIZE), h = READ_FLOAT(b + BULLET_SIZE + 4);
                o->radius = (READ_INT(b + BULLET_FLAGS) & 0x10) ? w : 0.5f * (w > h ? w : h);
            } else {
                o->radius = bullet_radius(b); // as the game's test (0x416de9); a box approximated
            }
            o->ptr = b;
#ifdef LOOKAHEAD_DEBUG
            split_survey(b, state);
#endif
            if (flags & OBS_RANK_BY_DISTANCE) {
                o->key = sqrtf(o->x * o->x + o->y * o->y);
            } else {
                // Effective distance: the closest the bullet comes to where the player is now over the
                // next 60 frames, counting each frame of waiting as the distance the player could move
                // in it. A bullet moving away counts as its current distance; a fast bullet arriving
                // soon counts as close while still far. (Ranking by the time of closest approach
                // alone put distant bullets moving away ahead of nearer ones coming in.)
                static const float T[10] = {0, 4, 8, 12, 16, 24, 32, 40, 50, 60};
                float best = 1e9f;
                int gone_t = o->path >= 0 ? g_paths[o->path].gone_t : PATH_FRAMES + 1;
                for (int k = 0; k < 10 && T[k] < (float)gone_t; k++) {
                    float dx, dy;
                    bullet_offset(o, T[k], &dx, &dy);
                    float cx = o->x + dx, cy = o->y + dy;
                    float e = sqrtf(cx * cx + cy * cy) + SPEED_FAST * T[k];
                    if (e < best) best = e;
                }
                o->key = best - touch_distance_for(flags, o->radius, player_radius);
            }
            g_order[count] = count;
            count++;
        }
        node = READ_PTR(node + 4);
    }
    return count;
}

static void build_summary(float *out, int count)
{
    float counts[24] = {0};
    for (int i = 0; i < count; i++) {
        const Bullet *b = &g_bullets[i];
        float d = sqrtf(b->x * b->x + b->y * b->y);
        int band = d < 48.0f ? 0 : (d < 128.0f ? 1 : 2);
        float angle = atan2f(b->y, b->x); // -pi to pi; 0 is to the right, positive is down
        int sector = (int)floorf((angle + 3.14159265f) * (8.0f / 6.2831853f) + 0.5f) & 7;
        counts[sector * 3 + band] += 1.0f;
    }
    for (int i = 0; i < 24; i++) {
        out[i] = counts[i] / (counts[i] + 4.0f); // 0 for none, 0.5 for 4, toward 1 for many
    }
}

typedef struct {
    float x, y, dx, dy, half_width;
} Segment;

static float segment_distance(const Segment *s, float px, float py)
{
    float len2 = s->dx * s->dx + s->dy * s->dy;
    float t = len2 > 1e-6f ? ((px - s->x) * s->dx + (py - s->y) * s->dy) / len2 : 0.0f;
    t = clamp(t, 0.0f, 1.0f);
    float ex = s->x + s->dx * t - px, ey = s->y + s->dy * t - py;
    return sqrtf(ex * ex + ey * ey);
}

// For each of the 18 actions: the first frame (out of OBS_LOOKAHEAD_FRAMES) at which holding it
// would touch a bullet, an enemy's body or a laser, as a fraction; 1 when nothing is touched.
// Bullets and enemies are assumed to keep their velocity and lasers to stay put. Positions here are relative to the player.
// Where the player would be t frames from now holding action a (0 still, then up, down, left,
// right, up-left, up-right, down-left, down-right; 9 to 17 the same focused), kept inside the area
// it can move in, as an offset from where it is now.
// Per frame and axis, in pixels: [focused][action % 9]. All are whole 1/128 steps, so every sum
// below is exact in floats.
static const float DIR[2][9][2] = {
    {{0, 0}, {0, -STEP_FAST}, {0, STEP_FAST}, {-STEP_FAST, 0}, {STEP_FAST, 0},
     {-STEP_FAST_DIAGONAL, -STEP_FAST_DIAGONAL}, {STEP_FAST_DIAGONAL, -STEP_FAST_DIAGONAL},
     {-STEP_FAST_DIAGONAL, STEP_FAST_DIAGONAL}, {STEP_FAST_DIAGONAL, STEP_FAST_DIAGONAL}},
    {{0, 0}, {0, -STEP_FOCUSED}, {0, STEP_FOCUSED}, {-STEP_FOCUSED, 0}, {STEP_FOCUSED, 0},
     {-STEP_FOCUSED_DIAGONAL, -STEP_FOCUSED_DIAGONAL}, {STEP_FOCUSED_DIAGONAL, -STEP_FOCUSED_DIAGONAL},
     {-STEP_FOCUSED_DIAGONAL, STEP_FOCUSED_DIAGONAL}, {STEP_FOCUSED_DIAGONAL, STEP_FOCUSED_DIAGONAL}}};

// Focus counts only while the enemy manager's +0xd8 is nonzero and the player's +0x6a4 is 4 or more
// (0x44d3ec); otherwise the player moves at full speed whatever the focus key (the first ~30 frames
// of a stage, measured by the audit). The frame ahead from which a focused action is slow: 0 now,
// 4 - counter while the counter is below 4, and past the look-ahead while +0xd8 is 0 (when it turns
// on isn't known in advance).
#define PLAYER_FOCUS_COUNTER 0x6A4
#define ENEMY_MANAGER_FOCUS_GATE 0xD8
static int focus_from(BYTE *player)
{
    BYTE *enemies = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    if (!player || !enemies || READ_INT(enemies + ENEMY_MANAGER_FOCUS_GATE) == 0) return OBS_LOOKAHEAD_FRAMES + 1;
    long counter = READ_INT(player + PLAYER_FOCUS_COUNTER);
    return counter < 4 ? (int)(4 - counter) : 0;
}

// Movement is a whole number of 1/128 steps per axis per frame, all the same sign for one action,
// so clamping the end point is the same as clamping each frame as the game does.
static __forceinline void player_offset(int a, float px, float py, int t, int slow_from, float *dx, float *dy)
{
    const float *d = DIR[0][a % 9];
    float ox = d[0] * (float)t, oy = d[1] * (float)t;
    if (a >= 9 && slow_from < t) {
        const float *f = DIR[1][a % 9];
        int fast = slow_from > 0 ? slow_from : 0;
        ox = d[0] * (float)fast + f[0] * (float)(t - fast);
        oy = d[1] * (float)fast + f[1] * (float)(t - fast);
    }
    *dx = clamp(px + ox, AREA_LEFT, AREA_RIGHT) - px;
    *dy = clamp(py + oy, AREA_TOP, AREA_BOTTOM) - py;
}


// --- Lasers: a copy of the game's two laser types' updates and hit tests (read from the code,
// docs/notes/audit.md). The main game uses only these two.
// Line lasers (vtable 0x4be434; update 0x43be20, hit test 0x43c250): grow by +0x78 a frame up to
// +0x5d0, then fly by their velocity (+0x60), cut short at a distance +0x5d8 if set, removed when
// both ends are off screen (unless +0x5a4 counts down). Each update ends with one test: a rotated
// rectangle from 1/10 of the length, 4/5 of the length long, only while the length is over 16 and
// the width over 3. Curved lasers (vtable 0x4be2fc; update 0x440910, hit test 0x440d80): +0x5e0
// nodes at +0x14ac, 0x20 bytes each; node i is where the head's timed path (a list of pieces from
// +0x14b4) was at time (+0x48) - i, computed by the game's own functions 0x440f60 (the first node
// placed in a frame) and 0x441430 (the rest), which the copy calls on its own copy of the nodes. The
// test covers each segment from its middle, one segment long, once the length so far reaches 16.
// A laser with effects (+0x598) or in a manager state the copy doesn't follow is assumed to stay as
// it is (counted). The test (0x44f0b0) hits when the player's centre, turned into the rectangle's
// frame, is within its length (+ player +0x648) and half its width (+ +0x64c).
#define LASER_LINE 0x4BE434
#define LASER_CURVE 0x4BE2FC
#define LASER_MAX_NODES 256
#define LASER_MAX_RECTS OBS_LASER_RECTS
typedef void(__fastcall *PolarFn)(float *out, void *edx, float angle, float length);
typedef void(__fastcall *PieceFirstFn)(BYTE *piece, void *edx, float *pos, float *len, float *angle, float time);
typedef void(__fastcall *PieceNextFn)(BYTE *piece, void *edx, float *pos, float *len, float *angle, BYTE *prev,
                                      float prev_len, float prev_angle, float time);
#define GAME_POLAR ((PolarFn)0x443FE0)
#define GAME_PIECE_FIRST ((PieceFirstFn)0x440F60)
#define GAME_PIECE_NEXT ((PieceNextFn)0x441430)

typedef ObsLaserRect LaserRect; // start, length along, angle, the test's width

typedef struct {
    BYTE *ptr;
    int kind;        // 1 line, 2 curve
    int gone, frozen; // removed; assumed to stay as it is
    int reflect;      // effect 0x40 (reflect at the screen's edges) with its edges, +0x1e0
    float grace;     // +0x5a8 (+0x5a4 is its whole part)
    int grace_i;
    float w;
    // line
    float x, y, vx, vy, angle, len, speed, travel, max_len, cut;
    // curve
    int count;
    float time;
    BYTE nodes[LASER_MAX_NODES * 0x20];
} LaserSim;

static unsigned long g_laser_frozen = 0; // lasers the copy couldn't follow (per look-ahead)

static void laser_init(LaserSim *L, BYTE *laser)
{
    DWORD vtable = (DWORD)READ_INT(laser);
    L->ptr = laser;
    L->kind = vtable == LASER_LINE ? 1 : vtable == LASER_CURVE ? 2 : 0;
    L->gone = 0;
    unsigned long mflags = (unsigned long)READ_INT(laser + 0xC);
    unsigned long effects = (unsigned long)READ_INT(laser + 0x598);
    // Line lasers: effect 0x40 alone is followed until it fires (then its queue goes on, not copied).
    L->reflect = L->kind == 1 && effects == 0x40 ? (READ_INT(laser + 0x1E0) & 0x1F) | 0x100 : 0;
    if (L->reflect) {
        // Its queue (0x43b060: entries at +0x5f4, 0x2c bytes, type at +0x20; next at +0x594) waits
        // while an effect is on. With nothing waiting, the laser goes on plainly once it reflects.
        long next = READ_INT(laser + 0x594);
        if (next >= 0x12 || READ_INT(laser + 0x5F4 + next * 0x2C + 0x20) == 0) L->reflect |= 0x200;
    }
    L->frozen = L->kind == 0 || (effects != 0 && !L->reflect) || (mflags & 0xE) || READ_INT(laser + 0x10) == 1;
    L->grace = READ_FLOAT(laser + 0x5A8);
    L->grace_i = READ_INT(laser + 0x5A4);
    L->w = READ_FLOAT(laser + LASER_WIDTH);
    L->x = READ_FLOAT(laser + LASER_X);
    L->y = READ_FLOAT(laser + LASER_Y);
    L->vx = READ_FLOAT(laser + 0x60);
    L->vy = READ_FLOAT(laser + 0x64);
    L->angle = READ_FLOAT(laser + LASER_ANGLE);
    L->len = READ_FLOAT(laser + LASER_LENGTH);
    L->speed = READ_FLOAT(laser + 0x78);
    L->travel = READ_FLOAT(laser + 0x7C);
    L->max_len = READ_FLOAT(laser + 0x5D0);
    L->cut = READ_FLOAT(laser + 0x5D8);
    L->count = 0;
    if (L->kind == 2) {
        L->count = READ_INT(laser + 0x5E0);
        L->time = READ_FLOAT(laser + 0x48);
        BYTE *nodes = READ_PTR(laser + 0x14AC);
        if (L->count < 0 || L->count > LASER_MAX_NODES || !nodes) {
            L->frozen = 1;
            L->count = L->count < 0 ? 0 : L->count > LASER_MAX_NODES ? LASER_MAX_NODES : L->count;
        }
        if (nodes) memcpy(L->nodes, nodes, (size_t)L->count * 0x20);
    }
    if (L->frozen) g_laser_frozen++;
}

static int on_screen(float x, float y, float w)
{
    return !(-192.0f >= x + w) && !(x - w >= 192.0f) && !(0.0f >= y + w) && y - w < 448.0f;
}

// The grace count-down (+0x5a8 by the game speed, +0x5a4 its whole part): true while it was above 0.
static int laser_grace_step(LaserSim *L)
{
    if (L->grace_i <= 0) return 0;
    L->grace -= 1.0f;
    L->grace_i = (int)L->grace;
    return 1;
}

static void curve_nodes(LaserSim *L)
{
    BYTE *laser = L->ptr;
    int placed = 0;
    for (int i = 0; i < L->count; i++) {
        BYTE *node = L->nodes + 0x20 * i;
        float tau = L->time - (float)i;
        if (tau >= 0.0f) {
            BYTE *piece = laser + 0x14B4;
            while (piece && !(tau >= READ_FLOAT(piece + 8) && READ_FLOAT(piece + 0xC) > tau)) piece = READ_PTR(piece);
            if (piece) {
                if (!placed) {
                    GAME_PIECE_FIRST(piece, NULL, (float *)node, (float *)(node + 0x1C), (float *)(node + 0x18), tau);
                } else {
                    BYTE *prev = node - 0x20;
                    GAME_PIECE_NEXT(piece, NULL, (float *)node, (float *)(node + 0x1C), (float *)(node + 0x18), prev,
                                    *(float *)(prev + 0x1C), *(float *)(prev + 0x18), tau);
                }
            }
            placed = 1;
        } else {
            memcpy(node, laser + 0x5C0, 12);
            memcpy(node + 0xC, (const void *)0x4F7AFC, 12);
            memcpy(node + 0x18, laser + 0x5CC, 4);
            memcpy(node + 0x1C, laser + 0x5D4, 4);
        }
    }
}

// One update of the laser (the next frame's). Sets gone when the game removes it in it.
static void laser_step(LaserSim *L)
{
    if (L->gone || L->frozen) return;
    if (L->kind == 1) {
        if (L->reflect) {
            // 0x43b730: fires when the tip is off screen past an edge it reflects at (bits 1 top,
            // 2 bottom, 4 left, 8 right); it makes a new laser and clears itself, and the same update
            // goes on. Then the queue goes on, which the copy doesn't follow, unless nothing waits in it.
            float tx, ty;
            polar(L->angle, L->len, &tx, &ty);
            tx = L->x + tx;
            ty = L->y + ty;
            int inside = !(-192.0f >= tx + 0.0f) && !(tx - 0.0f >= 192.0f) && !(0.0f >= ty + 0.0f) && ty - 0.0f < 448.0f;
            int e = L->reflect;
            if (!inside && (((e & 1) && 0.0f > ty) || ((e & 2) && ty > 448.0f) || ((e & 4) && -192.0f > tx) ||
                            ((e & 8) && tx > 192.0f))) {
                if (e & 0x200) {
                    L->reflect = 0;
                } else {
                    L->frozen = 1;
                    g_laser_frozen++;
                    return;
                }
            }
        }
        if (L->max_len > L->len) {
            L->len = L->speed * 1.0f + L->len;
            if (L->len > L->max_len) L->len = L->max_len;
        } else {
            L->travel = L->speed * 1.0f + L->travel;
            L->x = L->x + L->vx * 1.0f;
            L->y = L->vy * 1.0f + L->y;
            if (L->cut > 0.0f && L->travel + L->len > L->cut) {
                L->len = L->cut - L->travel;
                L->max_len = L->len;
                if (0.0f >= L->len) {
                    L->gone = 1;
                    return;
                }
            }
        }
        if (!laser_grace_step(L)) {
            float ex, ey;
            polar(L->angle, L->len, &ex, &ey);
            if (!on_screen(L->x, L->y, L->w) && !on_screen(L->x + ex, ey + L->y, L->w)) L->gone = 1;
        }
    } else {
        curve_nodes(L);
        int effects_100 = (READ_INT(L->ptr + 0x598) & 0x100) != 0;
        if (!laser_grace_step(L) && !effects_100) {
            int any = 0;
            for (int i = 0; i < L->count && !any; i++) {
                const float *pos = (const float *)(L->nodes + 0x20 * i);
                any = on_screen(pos[0], pos[1], L->w);
            }
            if (!any) L->gone = 1;
        }
        L->time += 1.0f;
    }
}

// The rectangles the game's test uses for the laser as it is now (in its state after an update).
static int laser_rects(const LaserSim *L, LaserRect *out, int max)
{
    int n = 0;
    if (L->gone) return 0;
    if (L->kind == 1 || (L->frozen && L->kind != 2)) {
        if (L->len > 16.0f && L->w > 3.0f && n < max) {
            float vx, vy;
            polar(L->angle, L->len / 10.0f, &vx, &vy);
            LaserRect *r = &out[n++];
            r->x = vx + L->x;
            r->y = L->y + vy;
            r->len = L->len * 4.0f / 5.0f;
            r->angle = L->angle;
            r->w = 32.0f > L->w ? L->w * 0.5f : L->w - (L->w + 16.0f) * 0.5f;
        }
    } else {
        float total = 0.0f;
        for (int i = 0; i < L->count - 1 && n < max; i++) {
            const BYTE *node = L->nodes + 0x20 * i;
            float len = *(const float *)(node + 0x1C), angle = *(const float *)(node + 0x18);
            total = total + len;
            if (!(total >= 16.0f)) continue;
            float vx, vy;
            polar(angle, len * 0.5f, &vx, &vy);
            LaserRect *r = &out[n++];
            r->x = *(const float *)node + vx;
            r->y = *(const float *)(node + 4) + vy;
            r->len = len;
            r->angle = angle;
            r->w = L->w * 0.5f;
        }
    }
    return n;
}

// The game's test (0x44f0b0) of a player centred at (px, py) with box half-sizes (bw, bh): the
// player's offset rotated by -angle (sin and cos in double, rounded to float; worked out once per
// rectangle by the caller, the same values), against the rectangle. With a quick miss when the point is surely out of reach: a hit needs along in [-bw, len + bw] and
// |across| <= w / 2 + bh, so distance <= len + w / 2 + bw + bh (2 px spare for rounding).
static __forceinline int laser_rect_hit_sc(const LaserRect *r, float s, float c, float reach2, float px, float py,
                                           float bw, float bh)
{
    float dx = px - r->x, dy = py - r->y;
    if (dx * dx + dy * dy > reach2) return 0;
    float across = dy * c + s * dx;
    float along = c * dx - dy * s;
    if (along - bw > r->len) return 0;
    if (across - bh > r->w * 0.5f) return 0;
    if (0.0f > along + bw) return 0;
    if (r->w * -0.5f > bh + across) return 0;
    return 1;
}

static BYTE *g_laser_ptrs[256];

// --- Curved lasers' predictions carried on (2026-12-21), as bullet paths are. Each curved laser's
// copied state after every update of its last prediction is kept, with the rectangles of each frame
// (and the sin, cos and reach the test uses). At the next look-ahead, 1 or 2 frames later, if the
// laser as read now is, in everything its copy uses, byte for byte the copy's state after that many
// updates, and the memory the copy reads from the game while updating is unchanged (its timed path
// pieces, +0x5c0..+0x5d7, +0x598 and the fixed vector at 0x4f7afc), the prediction is carried on: the
// copy depends on nothing else, so it's the same as working it out again. Only the frames beyond the
// kept ones are worked out. Build with /DLASER_CACHE=0 to turn it off, /DLASER_CACHE_CHECK to also
// work every frame out afresh and count any difference (speed report), /DLASER_TIMING to time parts.
#ifndef LASER_CACHE
#define LASER_CACHE 1
#endif
#define LC_N 64                          // entries, by laser address
#define LC_RING (OBS_LOOKAHEAD_FRAMES + 1) // update t of the prediction at [(base + t) % LC_RING]
#define LC_PIECES 32                     // a laser with more path pieces isn't carried on
#define LC_PIECE 0x3C                    // a path piece's size (0x43a0d0 allocates 0x3c)
#define LC_GONE_UNKNOWN 0x7FFF
typedef struct {
    int n;
    LaserRect r[LASER_MAX_RECTS];
    float s[LASER_MAX_RECTS], c[LASER_MAX_RECTS], reach2[LASER_MAX_RECTS];
} LaserFrame;
typedef struct {
    BYTE *ptr;
    long frame;  // the game frame of update 0
    int valid, base;
    int done;    // updates worked out (1..done)
    int gone_t;  // the update in which the game removes it, or LC_GONE_UNKNOWN
    int pieces;
    BYTE piece[LC_PIECES * LC_PIECE];
    BYTE extra[0x18];  // +0x5c0..+0x5d7
    BYTE origin[12];   // 0x4f7afc
    long effects;      // +0x598
    LaserSim snap[LC_RING];  // the copy's state after each update (0: as read)
    LaserFrame fr[LC_RING];  // the rectangles after each update (1..done)
} LaserCache;
static LaserCache *g_lcache;
static int g_lcache_failed;
// hits, misses, not carried (too many pieces), checks, differences, then (LASER_TIMING) ticks of:
// reading and comparing, updates, rectangles, tests, the whole laser part; curved lasers seen,
// updates worked out.
static double g_lstats[OBS_LASER_STATS];
#ifdef LASER_TIMING
#include <intrin.h>
#define LT_DECL unsigned __int64 lt0 = __rdtsc(), lt_all = lt0, lt1
#define LT_LAP(k) (lt1 = __rdtsc(), g_lstats[k] += (double)(lt1 - lt0), lt0 = lt1)
#define LT_ALL(k) (g_lstats[k] += (double)(__rdtsc() - lt_all))
#else
#define LT_DECL
#define LT_LAP(k) ((void)0)
#define LT_ALL(k) ((void)0)
#endif

void observe_laser_stats(double *out)
{
    for (int i = 0; i < OBS_LASER_STATS; i++) out[i] = g_lstats[i];
}

// The rectangles after an update, and the test's sin, cos and reach for each (one copy of this code
// serves both the carried-on and the fresh predictions).
static __declspec(noinline) void laser_frame(const LaserSim *L, LaserFrame *f, float bw, float bh)
{
    int n = laser_rects(L, f->r, LASER_MAX_RECTS);
    for (int k = 0; k < n; k++) {
        float na = -f->r[k].angle;
        f->s[k] = (float)sin((double)na);
        f->c[k] = (float)cos((double)na);
        float reach = f->r[k].len + f->r[k].w * 0.5f + bw + bh + 2.0f;
        f->reach2[k] = reach * reach;
    }
    f->n = n;
}

// Tests one frame's rectangles against every move still clear at update t.
static __declspec(noinline) void laser_test(const LaserFrame *f, int t, int *first, float px, float py,
                                            float (*path_x)[OBS_LOOKAHEAD_FRAMES + 1],
                                            float (*path_y)[OBS_LOOKAHEAD_FRAMES + 1], float bw, float bh)
{
    for (int a = 0; a < 18; a++) {
        if (t >= first[a]) continue;
        float ax = px + path_x[a][t], ay = py + path_y[a][t];
        for (int k = 0; k < f->n; k++) {
            if (laser_rect_hit_sc(&f->r[k], f->s[k], f->c[k], f->reach2[k], ax, ay, bw, bh)) {
                first[a] = t;
                break;
            }
        }
    }
}

// Everything of a curved laser's copied state that its updates and rectangles use.
static int curve_same(const LaserSim *a, const LaserSim *b)
{
    return a->ptr == b->ptr && a->kind == b->kind && a->gone == b->gone && a->frozen == b->frozen &&
           memcmp(&a->grace, &b->grace, 4) == 0 && a->grace_i == b->grace_i && memcmp(&a->w, &b->w, 4) == 0 &&
           a->count == b->count && memcmp(&a->time, &b->time, 4) == 0 &&
           memcmp(a->nodes, b->nodes, (size_t)a->count * 0x20) == 0;
}

// The game memory the copy reads while updating: saved (save = 1) or compared with what was saved.
static int curve_memory(LaserCache *c, BYTE *laser, int save)
{
    BYTE *piece = laser + 0x14B4; // the first piece is part of the laser; the rest follow from +0
    int n = 0;
    while (piece) {
        if (n >= LC_PIECES) return 0;
        if (save) memcpy(c->piece + n * LC_PIECE, piece, LC_PIECE);
        else if (memcmp(c->piece + n * LC_PIECE, piece, LC_PIECE) != 0) return 0;
        n++;
        piece = READ_PTR(piece);
    }
    if (save) {
        c->pieces = n;
        memcpy(c->extra, laser + 0x5C0, sizeof(c->extra));
        memcpy(c->origin, (const void *)0x4F7AFC, sizeof(c->origin));
        c->effects = READ_INT(laser + 0x598);
        return 1;
    }
    return n == c->pieces && memcmp(c->extra, laser + 0x5C0, sizeof(c->extra)) == 0 &&
           memcmp(c->origin, (const void *)0x4F7AFC, sizeof(c->origin)) == 0 && c->effects == READ_INT(laser + 0x598);
}

// A curved laser's prediction for updates 1..need (fewer if it's removed first), carried on where it
// can be. sim is the laser as read now (laser_init). NULL: work it out afresh as before.
static LaserCache *curve_prediction(const LaserSim *sim, int need, float bw, float bh)
{
    if (!g_lcache && !g_lcache_failed) {
        g_lcache = (LaserCache *)VirtualAlloc(NULL, sizeof(LaserCache) * LC_N, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        g_lcache_failed = g_lcache == NULL;
    }
    if (!g_lcache) return NULL;
    LaserCache *c = &g_lcache[((size_t)sim->ptr >> 4) % LC_N];
    long now = game_frame();
    int carried = 0;
    if (c->valid && c->ptr == sim->ptr) {
        long d = now - c->frame;
        if (d >= 1 && d <= 2 && d <= c->done && d < c->gone_t &&
            curve_same(sim, &c->snap[(c->base + d) % LC_RING]) && curve_memory(c, sim->ptr, 0)) {
            c->base = (c->base + (int)d) % LC_RING;
            c->done -= (int)d;
            if (c->gone_t != LC_GONE_UNKNOWN) c->gone_t -= (int)d;
            carried = 1;
            g_lstats[0]++;
        }
    }
    if (!carried) {
        g_lstats[1]++;
        c->valid = 0;
        if (!curve_memory(c, sim->ptr, 1)) {
            g_lstats[2]++;
            return NULL;
        }
        c->ptr = sim->ptr;
        c->base = 0;
        c->done = 0;
        c->gone_t = LC_GONE_UNKNOWN;
        memcpy(&c->snap[0], sim, sizeof(LaserSim));
        c->valid = 1;
    }
    c->frame = now;
    if (c->done < need && c->gone_t == LC_GONE_UNKNOWN) {
        static LaserSim w;
        memcpy(&w, &c->snap[(c->base + c->done) % LC_RING], sizeof(LaserSim));
        for (int t = c->done + 1; t <= need; t++) {
            laser_step(&w);
            g_lstats[11]++;
            if (w.gone) {
                c->gone_t = t;
                break;
            }
            int r = (c->base + t) % LC_RING;
            laser_frame(&w, &c->fr[r], bw, bh);
            memcpy(&c->snap[r], &w, sizeof(LaserSim));
            c->done = t;
        }
    }
    return c;
}

#ifdef LOOKAHEAD_DEBUG
#include <stdio.h>
// Test builds only: every bullet within 30 px at each look-ahead, with what its path says, to
// <hook log>.lookdebug (one line each).
static FILE *g_ldbg;
static void lookahead_debug(const Bullet *b, const Path *p)
{
    if (!g_ldbg) {
        char path[MAX_PATH];
        if (!GetEnvironmentVariableA("TOUHOU_HOOK_LOG", path, MAX_PATH - 16)) return;
        strcat(path, ".lookdebug");
        g_ldbg = fopen(path, "w");
        if (!g_ldbg) return;
        fprintf(g_ldbg, "frame,ptr,x,y,vx,vy,radius,state,timer,flags,effects,path,aim,gone_t,tests,radii,px,py,next,queue\n");
    }
    BYTE *g = b->ptr;
    fprintf(g_ldbg, "%ld,%p,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%ld,%lx,%lx,%d,%d,%d,", game_frame(), (void *)g, b->x, b->y,
            b->vx, b->vy, b->radius, g ? (int)*(volatile SHORT *)(g + BULLET_STATE) : -1,
            g ? READ_INT(g + BULLET_TIMER) : -1, g ? (unsigned long)READ_INT(g + BULLET_FLAGS) : 0,
            g ? (unsigned long)READ_INT(g + BULLET_EFFECTS) : 0, b->path, b->aim, p ? p->gone_t : -1);
    for (int t = 1; t <= 8; t++) fprintf(g_ldbg, "%s%d", t > 1 ? ";" : "", p ? p->tests[t] : -1);
    fputc(',', g_ldbg);
    for (int t = 1; t <= 8; t++) fprintf(g_ldbg, "%s%.2f", t > 1 ? ";" : "", p ? p->radius[t] : -1.0f);
    fputc(',', g_ldbg);
    for (int t = 1; t <= 4; t++) fprintf(g_ldbg, "%s%.2f", t > 1 ? ";" : "", p ? p->lx[t] : -1.0f);
    fputc(',', g_ldbg);
    for (int t = 1; t <= 4; t++) fprintf(g_ldbg, "%s%.2f", t > 1 ? ";" : "", p ? p->ly[t] : -1.0f);
    // The queue from its next entry: type, then the entry's first two ints.
    long next = g ? READ_INT(g + QUEUE_NEXT) : -1;
    fprintf(g_ldbg, ",%ld,", next);
    for (long q = next; g && q >= 0 && q < 18 && q < next + 4; q++) {
        const BYTE *e = g + QUEUE + q * QUEUE_ENTRY;
        fprintf(g_ldbg, "%s%lx/%ld/%ld", q > next ? ";" : "", (unsigned long)READ_INT(e + 0x20), READ_INT(e), READ_INT(e + 4));
    }
    fputc('\n', g_ldbg);
    fflush(g_ldbg);
}
#endif

static void build_lookahead(float *out, unsigned flags, int count, const Bullet *bodies, int body_count,
                            const Segment *lasers, int laser_count, float px, float py, float player_radius,
                            int slow_from)
{
    const int H = OBS_LOOKAHEAD_FRAMES;
    int first[18];
    float path_x[18][OBS_LOOKAHEAD_FRAMES + 1], path_y[18][OBS_LOOKAHEAD_FRAMES + 1];
    for (int a = 0; a < 18; a++) {
        first[a] = H + 1;
        for (int t = 1; t <= H; t++) {
            player_offset(a, px, py, t, slow_from, &path_x[a][t], &path_y[a][t]);
        }
    }
    for (int i = 0; i < count + body_count; i++) {
        // Bullets, then enemy bodies (circles, moved by the copy of their movement).
        const Bullet *b = i < count ? &g_bullets[i] : &bodies[i - count];
        const Path *p = b->path >= 0 ? &g_paths[b->path] : NULL;
        float reach, radius_max = b->radius;
        if (p) {
            reach = p->reach;
            radius_max = p->radius_max > b->radius ? p->radius_max : b->radius;
            if (b->aim >= 0) {
                for (int a = 1; a < 18; a++) {
                    const Path *q = &g_aim_paths[b->aim][a];
                    if (q->reach > reach) reach = q->reach;
                    if (q->radius_max > radius_max) radius_max = q->radius_max;
                }
            }
            reach += SPEED_FAST * H;
        } else {
            reach = (SPEED_FAST + sqrtf(b->vx * b->vx + b->vy * b->vy)) * H;
        }
        float hit_max = touch_distance_for(flags, radius_max, player_radius);
        if (sqrtf(b->x * b->x + b->y * b->y) - hit_max > reach) {
            continue; // can't get close enough within the look-ahead
        }
#ifdef LOOKAHEAD_DEBUG
        if (i < count && b->x * b->x + b->y * b->y < 30.0f * 30.0f) lookahead_debug(b, p);
#endif
        if (!p) {
            // Flies straight, tested once each update, the same size throughout.
            float bx[OBS_LOOKAHEAD_FRAMES + 1], by[OBS_LOOKAHEAD_FRAMES + 1], hit2[OBS_LOOKAHEAD_FRAMES + 1];
            for (int t = 1; t <= H; t++) {
                bx[t] = b->x + b->vx * (float)t;
                by[t] = b->y + b->vy * (float)t;
                float hit = touch_distance_for(flags, b->radius, g_player_r[t]);
                hit2[t] = hit * hit;
            }
            for (int a = 0; a < 18; a++) {
                for (int t = 1; t < first[a]; t++) {
                    float ex = bx[t] - path_x[a][t], ey = by[t] - path_y[a][t];
                    if (ex * ex + ey * ey < hit2[t]) {
                        first[a] = t;
                        break;
                    }
                }
            }
            continue;
        }
        // Its own path: tested 0, 1 or 2 times an update (spawning, frozen, the update spawning ends),
        // with its hitbox size in each, until it is removed. The game's circle test hits when
        // distance^2 < radius^2 + player radius^2.
        for (int a = 0; a < 18; a++) {
            const Path *q = b->aim >= 0 ? &g_aim_paths[b->aim][a] : p;
            int end = q->gone_t < first[a] ? q->gone_t + 1 : first[a];
            if (end > H + 1) end = H + 1;
            for (int t = 1; t < end; t++) {
                int n = q->tests[t];
                if (!n) continue;
                float r = q->radius[t], pr = g_player_r[t];
                float hit2 = (flags & OBS_LEGACY) ? (r + pr) * (r + pr) : r * r + pr * pr;
                float ex = b->x + q->lx[t] - path_x[a][t], ey = b->y + q->ly[t] - path_y[a][t];
                int hit = ex * ex + ey * ey < hit2;
                if (!hit && n == 2) {
                    ex = b->x + q->mx[t] - path_x[a][t];
                    ey = b->y + q->my[t] - path_y[a][t];
                    hit = ex * ex + ey * ey < hit2;
                }
                if (hit) {
                    first[a] = t;
                    break;
                }
            }
        }
    }
    // Lasers: the copy of each one's updates, tested with the game's rectangles (positions here are
    // relative to the player: path_x/path_y are offsets, so add the player's place back).
    (void)lasers;
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    float bw = player ? READ_FLOAT(player + 0x648) : 2.0f, bh = player ? READ_FLOAT(player + 0x64C) : 2.0f;
    static LaserSim sim;
    static LaserFrame frame;
    LT_DECL;
    for (int l = 0; l < laser_count; l++) {
        int latest = 0;
        for (int a = 0; a < 18; a++) if (first[a] > latest) latest = first[a];
        if (latest <= 1) break;
        int need = latest - 1 < H ? latest - 1 : H;
        laser_init(&sim, g_laser_ptrs[l]);
        LaserCache *c = (LASER_CACHE && sim.kind == 2) ? curve_prediction(&sim, need, bw, bh) : NULL;
        if (sim.kind == 2) g_lstats[10]++;
        LT_LAP(5);
        if (c) {
#ifdef LASER_CACHE_CHECK
            // The same prediction worked out afresh: every frame's rectangles, sin, cos and reach.
            static LaserSim fresh;
            static LaserFrame ff;
            memcpy(&fresh, &sim, sizeof(LaserSim));
            for (int t = 1; t <= need; t++) {
                laser_step(&fresh);
                int gone_here = fresh.gone != 0, gone_kept = t >= c->gone_t;
                g_lstats[3]++;
                if (gone_here != gone_kept) {
                    g_lstats[4]++;
                    break;
                }
                if (gone_here) break;
                laser_frame(&fresh, &ff, bw, bh);
                const LaserFrame *k = &c->fr[(c->base + t) % LC_RING];
                if (ff.n != k->n || memcmp(ff.r, k->r, sizeof(LaserRect) * ff.n) ||
                    memcmp(ff.s, k->s, 4 * ff.n) || memcmp(ff.c, k->c, 4 * ff.n) ||
                    memcmp(ff.reach2, k->reach2, 4 * ff.n) || !curve_same(&fresh, &c->snap[(c->base + t) % LC_RING]))
                    g_lstats[4]++;
            }
#endif
            for (int t = 1; t <= need && t < c->gone_t; t++) {
                laser_test(&c->fr[(c->base + t) % LC_RING], t, first, px, py, path_x, path_y, bw, bh);
            }
            LT_LAP(8);
            continue;
        }
        for (int t = 1; t <= need; t++) {
            laser_step(&sim);
            if (sim.gone) break;
            LT_LAP(6);
            laser_frame(&sim, &frame, bw, bh);
            LT_LAP(7);
            laser_test(&frame, t, first, px, py, path_x, path_y, bw, bh);
            LT_LAP(8);
        }
    }
    LT_ALL(9);
    for (int a = 0; a < 18; a++) {
        out[a] = first[a] > H ? 1.0f : (float)first[a] / H;
    }
}

static int read_lasers(float *out, Segment *segments, float px, float py)
{
    static float keys[256];
    static Segment all[256];
    static int order[256];
    int count = 0, seen = 0;
    BYTE *manager = READ_PTR(ADDR_LASER_MANAGER_PTR);
    BYTE *laser = manager ? READ_PTR(manager + LASER_LIST) : NULL;
    while (laser && count < 256 && seen < MAX_LIST) {
        float angle = READ_FLOAT(laser + LASER_ANGLE), length = READ_FLOAT(laser + LASER_LENGTH);
        Segment *s = &all[count];
        s->x = READ_FLOAT(laser + LASER_X) - px;
        s->y = READ_FLOAT(laser + LASER_Y) - py;
        s->dx = cosf(angle) * length;
        s->dy = sinf(angle) * length;
        s->half_width = 0.5f * READ_FLOAT(laser + LASER_WIDTH);
        keys[count] = segment_distance(s, 0.0f, 0.0f) - s->half_width;
        g_laser_ptrs[count] = laser;
        order[count] = count;
        count++;
        seen++;
        laser = READ_PTR(laser + LASER_NEXT);
    }
    select_smallest(keys, 1, order, count, OBS_LASERS);
    int kept = count < OBS_LASERS ? count : OBS_LASERS;
    for (int i = 0; i < kept; i++) {
        const Segment *s = &all[order[i]];
        float length = sqrtf(s->dx * s->dx + s->dy * s->dy);
        float *row = out + i * 7;
        row[0] = s->x * POS_SCALE;
        row[1] = s->y * POS_SCALE;
        row[2] = length > 1e-6f ? s->dx / length : 1.0f;
        row[3] = length > 1e-6f ? s->dy / length : 0.0f;
        row[4] = length * (1.0f / 400.0f);
        row[5] = s->half_width * (2.0f / 32.0f);
        row[6] = 1.0f;
    }
    // Every laser counts for look-ahead, not just the nearest few.
    memcpy(segments, all, (size_t)count * sizeof(Segment));
    return count;
}

// ---- Movement orders waiting in an enemy's script (0x425270), applied to the copy of its movement when
// the script will run them. Copied: move to a point (401, 403; 436, 437 from where it is), set direction
// and speed (404, 406, 428, 430) or ease to them (405, 407, 429, 431), direction only (440 to 443), speed
// only (444 to 447). Not followed: orders with values worked out as they run, orbits (408 to 411), and
// 412 and 413, which pick a random direction. Even opcodes and odd ones pair up as set and ease; each
// pair comes once for the main movement (record + 0x88) and once for the one added to it (+ 0xcc). ----
#define ORDER_KEEP -999999.0 // "leave as it is"

static void order_ease(BYTE *interp, float from, float to, long frames, long mode) // 0x414350
{
    *(float *)(interp + 0x0) = from;
    *(float *)(interp + 0x4) = to;
    *(float *)(interp + 0x8) = *(float *)(interp + 0xC) = 0.0f;
    *(long *)(interp + 0x28) = frames;
    *(long *)(interp + 0x2C) = mode;
    if (!(*(long *)(interp + 0x24) & 1)) {
        *(DWORD *)(interp + 0x20) = GAME_SPEED;
        *(long *)(interp + 0x24) |= 1;
    }
    *(long *)(interp + 0x18) = 0;
    *(float *)(interp + 0x1C) = 0.0f;
    *(long *)(interp + 0x14) = -1;
}

static float order_mirror(float angle)
{
    return enemy_wrap(HALF_PI_F - enemy_wrap(angle - HALF_PI_F));
}

// Runs the movement order at i on the copy. flags: the enemy's when it runs. Returns 0 if not followed.
static int enemy_order(EnemyMove *E, const BYTE *i, unsigned long flags)
{
    int op = READ_SHORT(i + 4), variable = (unsigned short)READ_SHORT(i + 8);
    const long *whole = (const long *)(i + 0x10);
    const float *real = (const float *)(i + 0x10);
    int mirrored = (flags & 0x80000) != 0;
    int main_part = op == 401 || op == 436 || op == 404 || op == 428 || op == 405 || op == 429 || op == 440 ||
                    op == 441 || op == 444 || op == 445;
    BYTE *part = E->m + (main_part ? 0x88 : 0xCC);
    BYTE *angle_ease = E->m + (main_part ? 0x3C8 : 0x428), *speed_ease = E->m + (main_part ? 0x3F8 : 0x458);
    float *speed = (float *)(part + 0x18), *angle = (float *)(part + 0x1C);
    switch (op) {
    case 401: case 403: case 436: case 437: {
        if (variable & 0xF) return 0;
        BYTE *move = E->m + (main_part ? 0x2F8 : 0x360);
        float x = real[2], y = real[3];
        if (whole[0] <= 0) {
            *(long *)(move + 0x50) = 0;
            return 1;
        }
        if (op >= 436) {
            x = mirrored ? *(float *)part - x : *(float *)part + x;
            y = *(float *)(part + 4) + y;
        }
        *(long *)(move + 0x50) = whole[0];
        memcpy(move + 0x24, (const void *)0x4F7AFC, 12);
        memcpy(move + 0x30, (const void *)0x4F7AFC, 12);
        *(long *)(move + 0x64) &= ~1L;
        *(long *)(move + 0x60) = whole[1];
        memcpy(move + 0xC, part, 12);
        *(float *)(move + 0x18) = (double)x > ORDER_KEEP ? x : *(float *)part;
        *(float *)(move + 0x1C) = (double)y > ORDER_KEEP ? y : *(float *)(part + 4);
        *(float *)(move + 0x20) = 0.0f;
        if (!(*(long *)(move + 0x4C) & 1)) { // 0x42d310
            *(DWORD *)(move + 0x48) = GAME_SPEED;
            *(long *)(move + 0x4C) |= 1;
        }
        *(long *)(move + 0x40) = 0;
        *(float *)(move + 0x44) = 0.0f;
        *(long *)(move + 0x3C) = -1;
        break;
    }
    case 404: case 406: case 428: case 430:
        if (variable & 0x3) return 0;
        if ((double)real[0] > ORDER_KEEP)
            *angle = enemy_wrap(mirrored && op <= 406 ? order_mirror(real[0]) : real[0]);
        if ((double)real[1] > ORDER_KEEP) *speed = real[1];
        break;
    case 440: case 442:
        if (variable & 0x1) return 0;
        *angle = enemy_wrap(mirrored ? order_mirror(real[0]) : real[0]);
        break;
    case 444: case 446:
        if (variable & 0x1) return 0;
        if ((double)real[0] > ORDER_KEEP) *speed = real[0];
        break;
    case 405: case 407: case 429: case 431: case 441: case 443: {
        int with_speed = op < 440;
        if (variable & (with_speed ? 0xF : 0x7)) return 0;
        if (whole[0] <= 0) {
            *(long *)(angle_ease + 0x28) = 0;
            if (with_speed) *(long *)(speed_ease + 0x28) = 0;
            return 1;
        }
        long mode = whole[1];
        int turn = mirrored && (op <= 407 || op >= 441);
        float from = *angle, to = real[2];
        if (mode == 7) to = (double)to > ORDER_KEEP ? (turn ? -to : to) : 0.0f;
        else to = (double)to > ORDER_KEEP ? (turn ? order_mirror(to) : to) : *angle;
        if (fabsf(from - to) >= PI_F) {
            if (to > from) from += TWO_PI_F;
            else to += TWO_PI_F;
        }
        order_ease(angle_ease, from, to, whole[0], mode);
        if (with_speed) {
            float goal = (double)real[3] > ORDER_KEEP ? real[3] : mode == 7 ? 0.0f : *speed;
            order_ease(speed_ease, *speed, goal, whole[0], mode);
        }
        break;
    }
    case 445: case 447: {
        if (variable & 0x7) return 0;
        if (whole[0] <= 0) {
            *(long *)(speed_ease + 0x28) = 0;
            return 1;
        }
        float goal = (double)real[2] > ORDER_KEEP ? real[2] : whole[1] == 7 ? 0.0f : *speed;
        order_ease(speed_ease, *speed, goal, whole[0], whole[1]);
        break;
    }
    default:
        return 0;
    }
    *(long *)(part + 0x40) &= ~0xFL;
    return 1;
}

// ---- When an enemy can be touched. The game tests an enemy for contact unless its flags have 0x22 or
// 0x4000000, or its no-contact countdown is above 0 (0x423d4d). Many enemies come in with flag 0x2 set
// and their script clears it after a wait, so an enemy that can't be touched now can be solid within
// the look-ahead. Each update the game moves the enemy, runs its script, then tests contact, so a
// change in update t counts from update t. This reads the script's next instructions and plays them
// forward by the game's rules (0x482380): one runs once the thread's clock reaches its time, then the
// clock goes up by the game speed. Only what decides contact is followed: waits, plain jumps, and the
// instructions that set or clear flags or start the countdown. A thread is followed no further than an
// instruction that depends on a value worked out as it runs; the state it had there is kept. ----
#define CONTACT_BLOCK 0x4000022
#define ENEMY_NO_CONTACT_F 0x51F8     // the countdown as a float
#define ENEMY_NO_CONTACT_SPEED 0x51FC // the speed it goes by
#define ENEMY_SCRIPT 0x52DC           // the enemy's script runner
#define SCRIPT_THREADS 0x11D0         // its threads: nodes of {thread, next, previous}
#define THREAD_RANKS 0x101C           // difficulty bits, matched with an instruction's own
#define MAX_THREADS 16
#define MAX_ORDERS 16
typedef struct {
    unsigned char tests[PATH_FRAMES + 1]; // whether the game tests contact in update t
    unsigned char open[PATH_FRAMES + 1];  // whether it could be touched as things are after update t
    int any;                              // tested in at least one of them
    int orders;                           // movement orders its script runs in them, in order
    struct {
        int t;
        const BYTE *at;
        unsigned long flags;
    } order[MAX_ORDERS];
} Contact;

static float script_speed(BYTE *speed, float own)
{
    if (speed == (BYTE *)GAME_SPEED) return own;
    return speed ? READ_FLOAT(speed) : 1.0f;
}

static int script_dialogue(void)
{
    BYTE *gui = READ_PTR(0x4DB550);
    return gui && READ_PTR(gui + 0x194) != NULL;
}

static int script_boss(void)
{
    BYTE *manager = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    return manager && (READ_PTR(manager + 0x5C) || READ_PTR(manager + 0x60) || READ_PTR(manager + 0x64));
}

static void contact_ahead(BYTE *e, Contact *c)
{
    unsigned long flags = (unsigned long)READ_INT(e + ENEMY_FLAGS);
    long left = READ_INT(e + ENEMY_NO_CONTACT);
    float left_f = READ_FLOAT(e + ENEMY_NO_CONTACT_F);
    float own = READ_FLOAT(GAME_SPEED), rate = READ_FLOAT(e + 0x14D4);
    if (0.0f < rate) { // 0x424777: its own game speed for its update
        own = own - rate * own;
        if (own > 1.0f) own = 1.0f;
        else if (0.0f > own) own = 0.0f;
    }
    float clock_speed = script_speed(READ_PTR(e + 0x14B8), own);
    float left_speed = script_speed(READ_PTR(e + ENEMY_NO_CONTACT_SPEED), own);
    if (left_speed > 0.99f && left_speed < 1.01f) left_speed = 1.0f;
    BYTE *ip[MAX_THREADS];
    float clock[MAX_THREADS];
    unsigned char ranks[MAX_THREADS];
    int n = 0;
    BYTE *runner = READ_PTR(e + ENEMY_SCRIPT);
    for (BYTE *node = runner ? runner + SCRIPT_THREADS : NULL; node && n < MAX_THREADS; node = READ_PTR(node + 4)) {
        BYTE *thread = READ_PTR(node);
        if (!thread || !READ_PTR(thread + 4)) continue;
        ip[n] = READ_PTR(thread + 4);
        clock[n] = READ_FLOAT(thread);
        ranks[n] = *(volatile BYTE *)(thread + THREAD_RANKS);
        n++;
    }
    c->any = 0;
    c->orders = 0;
    c->tests[0] = 0;
    c->open[0] = !(flags & CONTACT_BLOCK) && left < 1;
    for (int t = 1; t <= PATH_FRAMES; t++) {
        for (int k = 0; k < n; k++) {
            int steps = 0;
            while (ip[k] && (float)READ_INT(ip[k]) <= clock[k]) {
                BYTE *i = ip[k];
                int op = READ_SHORT(i + 4), size = (unsigned short)READ_SHORT(i + 6);
                int variable = READ_SHORT(i + 8) & 1; // its first value is a variable
                if (size < 0x10 || ++steps > 256) {
                    ip[k] = NULL;
                    break;
                }
                if (*(volatile BYTE *)(i + 0xA) & ranks[k]) {
                    if (op == 12) { // jump
                        clock[k] = (float)READ_INT(i + 0x14);
                        ip[k] = i + READ_INT(i + 0x10);
                        continue;
                    }
                    // The script stands still here, its clock too: 519 while a dialogue runs, 520 while there is
                    // a boss (0x428847); 566 can hold it as well. When that ends isn't known.
                    if ((op == 519 && script_dialogue()) || (op == 520 && script_boss()) || op == 566) {
                        ip[k] = NULL;
                        break;
                    }
                    if (op == 1 || op == 10 || op == 11 || op == 13 || op == 14 || op == 24 ||
                        (variable && (op == 23 || op == 502 || op == 503 || op == 541))) {
                        ip[k] = NULL; // an end, a call, a jump on a condition, or a value not known here
                        break;
                    }
                    long value = size >= 0x14 ? READ_INT(i + 0x10) : 0;
                    if (op == 23) clock[k] -= (float)value; // wait
                    else if (op == 502) flags |= (unsigned long)value;
                    else if (op == 503) flags &= ~(unsigned long)value;
                    else if (op == 541) {
                        left = value;
                        left_f = (float)value;
                    } else if (op >= 401 && op <= 447 && c->orders < MAX_ORDERS) {
                        c->order[c->orders].t = t;
                        c->order[c->orders].at = i;
                        c->order[c->orders].flags = flags;
                        c->orders++;
                    }
                }
                ip[k] = i + size;
            }
            clock[k] += clock_speed;
        }
        c->tests[t] = !(flags & CONTACT_BLOCK) && left < 1;
        if (c->tests[t]) c->any = 1;
        if (left > 0) { // after the test (0x4115a0)
            left_f -= left_speed;
            left = (long)left_f;
        }
        c->open[t] = !(flags & CONTACT_BLOCK) && left < 1;
    }
}

// One update of the enemy's movement and then its script's movement orders in update t. *next: the first
// order not yet run.
static void enemy_update(EnemyMove *E, const Contact *c, int t, int *next)
{
    enemy_move_step(E);
    for (; *next < c->orders && c->order[*next].t <= t; ++*next)
        enemy_order(E, c->order[*next].at, c->order[*next].flags);
}

// An enemy body's path from the copy of its movement: tested once in each update it can be touched, the
// same size throughout.
static int body_path(BYTE *e, float r, const Contact *c)
{
    if (g_path_count >= MAX_PATHS) {
        g_path_overflows++;
        return -1;
    }
    int i = g_path_count++;
    Path *p = &g_paths[i];
    static EnemyMove E;
    int next = 0;
    enemy_move_init(&E, e);
    float x0 = EM_F(&E, 0x44), y0 = EM_F(&E, 0x48);
    p->x[0] = p->y[0] = p->mx[0] = p->my[0] = p->lx[0] = p->ly[0] = 0.0f;
    p->tests[0] = 0;
    p->radius[0] = r;
    for (int t = 1; t <= PATH_FRAMES; t++) {
        enemy_update(&E, c, t, &next);
        p->x[t] = p->mx[t] = p->lx[t] = EM_F(&E, 0x44) - x0;
        p->y[t] = p->my[t] = p->ly[t] = EM_F(&E, 0x48) - y0;
        p->tests[t] = c->tests[t];
        p->radius[t] = r;
    }
    p->vx = p->x[PATH_FRAMES] - p->x[PATH_FRAMES - 1];
    p->vy = p->y[PATH_FRAMES] - p->y[PATH_FRAMES - 1];
    p->gone_t = PATH_FRAMES + 1;
    path_finish(p);
    return i;
}

// Every enemy (the boss included) the game would test for contact with the player in one of the next
// updates, as circles relative to the player. Mirrors the enemy update's test (0x423d86).
static int read_bodies(Bullet *out, int max, float px, float py)
{
    int count = 0, seen = 0;
    BYTE *manager = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    BYTE *node = manager ? READ_PTR(manager + ENEMY_LIST) : NULL;
    while (node && count < max && seen < MAX_LIST) {
        BYTE *e = READ_PTR(node);
        if (e) {
            long flags = READ_INT(e + ENEMY_FLAGS);
            Contact contact;
            contact_ahead(e, &contact);
            if (contact.any) {
                Bullet *o = &out[count++];
                o->x = READ_FLOAT(e + ENEMY_X) - px;
                o->y = READ_FLOAT(e + ENEMY_Y) - py;
                enemy_velocity(e, &o->vx, &o->vy);
                // A rotated box (flag 0x1000) is approximated by a circle of half its length (no enemy
                // in the game was seen with one, nor with its own contact test).
                o->radius = 0.5f * READ_FLOAT(e + ((flags & 0x1000) ? ENEMY_BOX_LENGTH : ENEMY_CONTACT));
                o->key = 0.0f;
                o->path = body_path(e, o->radius, &contact);
                // No room for a path: as a body flying straight, which is only right if it's solid now.
                if (o->path < 0 && !contact.tests[1]) count--;
                o->aim = -1;
                o->ptr = e;
            }
        }
        seen++;
        node = READ_PTR(node + 4);
    }
    return count;
}

// The enemies build_enemies gave, in order.
static BYTE *g_enemy_rows[OBS_ENEMIES];
static int g_enemy_row_count = 0;

static void build_enemies(float *out, int legacy, BYTE *boss, float px, float py)
{
    static float keys[512][1];
    static BYTE *enemies[512];
    static int order[512];
    int count = 0, seen = 0;
    BYTE *manager = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    BYTE *node = manager ? READ_PTR(manager + ENEMY_LIST) : NULL;
    while (node && count < 512 && seen < MAX_LIST) {
        BYTE *e = READ_PTR(node);
        if (e && e != boss) {
            float x = READ_FLOAT(e + ENEMY_X), y = READ_FLOAT(e + ENEMY_Y);
            // Skips the list's bodiless script runners (seen at 0, 0 with flags 0x10020).
            if (!(READ_INT(e + ENEMY_FLAGS) & 0x20) && !(x == 0.0f && y == 0.0f)) {
                keys[count][0] = (x - px) * (x - px) + (y - py) * (y - py);
                enemies[count] = e;
                order[count] = count;
                count++;
            }
        }
        seen++;
        node = READ_PTR(node + 4);
    }
    select_smallest(&keys[0][0], 1, order, count, OBS_ENEMIES);
    int kept = count < OBS_ENEMIES ? count : OBS_ENEMIES;
    g_enemy_row_count = kept;
    for (int i = 0; i < kept; i++) {
        BYTE *e = enemies[order[i]];
        g_enemy_rows[i] = e;
        long hp = READ_INT(e + ENEMY_HP), max_hp = READ_INT(e + ENEMY_MAX_HP);
        float *row = out + i * (legacy ? 4 : 6);
        row[0] = (READ_FLOAT(e + ENEMY_X) - px) * POS_SCALE;
        row[1] = (READ_FLOAT(e + ENEMY_Y) - py) * POS_SCALE;
        row[2] = max_hp > 0 ? clamp((float)hp / (float)max_hp, 0.0f, 1.0f) : 0.0f;
        row[3] = 1.0f;
        if (!legacy) {
            float vx, vy;
            enemy_velocity(e, &vx, &vy);
            row[4] = vx * 0.125f; // same scale as bullet velocities
            row[5] = vy * 0.125f;
        }
    }
}

// When each enemy given can hurt by touch: 1 now, falling to 0 for not within the look-ahead.
static void build_contact(float *out)
{
    for (int i = 0; i < g_enemy_row_count; i++) {
        Contact c;
        contact_ahead(g_enemy_rows[i], &c);
        for (int t = 1; t <= PATH_FRAMES; t++) {
            if (c.tests[t]) {
                out[i] = 1.0f - (float)(t - 1) / (float)PATH_FRAMES;
                break;
            }
        }
    }
}

// The lasers nearest the player by their real shape (a curved laser's nodes, a straight one's line):
// for each, its nearest point to the player, which way it runs there (the way it travels), how much of
// it lies ahead and behind along it, half its width, whether it's long and wide enough to hurt, and its
// speed. 10 values each, the last 1 for a laser.
typedef struct {
    float key, x, y, tx, ty, ahead, behind, half, hurts, speed;
} NearLaser;

static int near_laser(BYTE *laser, float px, float py, NearLaser *n)
{
    n->half = 0.5f * READ_FLOAT(laser + LASER_WIDTH);
    float best = 1e18f, length = 0.0f;
    if ((DWORD)READ_INT(laser) == 0x4BE2FCu) { // curved: node 0 leads, each a frame's travel behind the last
        long count = READ_INT(laser + 0x5E0);
        BYTE *nodes = READ_PTR(laser + 0x14AC);
        if (!nodes || count < 2 || count > LASER_MAX_NODES) return 0;
        for (long i = 0; i + 1 < count; i++) {
            float ax = READ_FLOAT(nodes + 0x20 * i) - px, ay = READ_FLOAT(nodes + 0x20 * i + 4) - py;
            float bx = READ_FLOAT(nodes + 0x20 * (i + 1)) - px, by = READ_FLOAT(nodes + 0x20 * (i + 1) + 4) - py;
            float dx = ax - bx, dy = ay - by, len2 = dx * dx + dy * dy;
            if (!(len2 > 1e-6f) || len2 > 1e6f) continue; // nodes still on top of each other
            float t = clamp((ax * dx + ay * dy) / len2, 0.0f, 1.0f); // along the piece, back from node i
            float x = ax - dx * t, y = ay - dy * t, d2 = x * x + y * y, len = sqrtf(len2);
            if (d2 < best) {
                best = d2;
                n->x = x;
                n->y = y;
                n->tx = dx / len;
                n->ty = dy / len;
                n->ahead = length + len * t;
                n->speed = len;
            }
            length += len;
        }
        if (best > 1e17f) return 0;
        n->behind = length - n->ahead;
        n->hurts = length >= 16.0f ? 1.0f : 0.0f;
    } else {
        float angle = READ_FLOAT(laser + LASER_ANGLE), len = READ_FLOAT(laser + LASER_LENGTH);
        float x = READ_FLOAT(laser + LASER_X) - px, y = READ_FLOAT(laser + LASER_Y) - py;
        n->tx = cosf(angle);
        n->ty = sinf(angle);
        float t = clamp(-(x * n->tx + y * n->ty), 0.0f, len > 0.0f ? len : 0.0f);
        n->x = x + n->tx * t;
        n->y = y + n->ty * t;
        n->ahead = len - t;
        n->behind = t;
        n->speed = READ_FLOAT(laser + 0x78);
        n->hurts = (len > 16.0f && n->half > 1.5f) ? 1.0f : 0.0f;
        best = n->x * n->x + n->y * n->y;
    }
    n->key = sqrtf(best) - n->half;
    return 1;
}

static void build_lasers_near(float *out, float px, float py)
{
    static NearLaser all[256];
    static int order[256];
    int count = 0, seen = 0;
    BYTE *manager = READ_PTR(ADDR_LASER_MANAGER_PTR);
    BYTE *laser = manager ? READ_PTR(manager + LASER_LIST) : NULL;
    while (laser && count < 256 && seen < MAX_LIST) {
        if (near_laser(laser, px, py, &all[count])) {
            order[count] = count;
            count++;
        }
        seen++;
        laser = READ_PTR(laser + LASER_NEXT);
    }
    select_smallest(&all[0].key, sizeof(NearLaser) / sizeof(float), order, count, OBS_LASERS_NEAR);
    int kept = count < OBS_LASERS_NEAR ? count : OBS_LASERS_NEAR;
    for (int i = 0; i < kept; i++) {
        const NearLaser *n = &all[order[i]];
        float *row = out + i * OBS_LASER_NEAR_INPUTS;
        row[0] = clamp(n->x * POS_SCALE, -4.0f, 4.0f);
        row[1] = clamp(n->y * POS_SCALE, -4.0f, 4.0f);
        row[2] = n->tx;
        row[3] = n->ty;
        row[4] = clamp(n->ahead * (1.0f / 400.0f), 0.0f, 2.0f);
        row[5] = clamp(n->behind * (1.0f / 400.0f), 0.0f, 2.0f);
        row[6] = n->half * (2.0f / 32.0f);
        row[7] = n->hurts;
        row[8] = clamp(n->speed * 0.125f, -4.0f, 4.0f);
        row[9] = 1.0f;
    }
}

static void build_boss(float *out, int legacy, BYTE *boss, float px, float py)
{
    if (!boss) {
        g_phase_boss = NULL;
        return;
    }
    long hp = READ_INT(boss + ENEMY_HP), timer = READ_INT(boss + ENEMY_TIMER);
    // The phase's starting HP isn't stored, so it's noted when a phase starts (the timer resets).
    if (boss != g_phase_boss || timer < g_phase_last_timer) {
        g_phase_boss = boss;
        g_phase_start_hp = hp;
    }
    g_phase_last_timer = timer;
    long threshold = -1, limit = 0;
    for (int i = 0; i < 8; i++) {
        const LONG *entry = (const LONG *)(boss + ENEMY_PHASES + i * 16);
        if (entry[0] >= 0) {
            threshold = entry[0];
            limit = entry[1];
            break;
        }
    }
    out[0] = 1.0f;
    out[1] = (READ_FLOAT(boss + ENEMY_X) - px) * POS_SCALE;
    out[2] = (READ_FLOAT(boss + ENEMY_Y) - py) * POS_SCALE;
    if (threshold >= 0) {
        long span = g_phase_start_hp - threshold;
        out[3] = span > 0 ? clamp((float)(hp - threshold) / (float)span, 0.0f, 1.0f) : 0.0f;
        out[4] = limit > 0 ? clamp((float)(limit - timer) / (float)limit, 0.0f, 1.0f) : 0.0f;
        out[7] = 1.0f; // a phase is active
    }
    out[5] = (READ_INT(boss + ENEMY_SPELL_MODE) & 1) ? 1.0f : 0.0f;
    out[6] = READ_INT(boss + ENEMY_INVULNERABLE) > 0 ? 1.0f : 0.0f;
    if (!legacy) {
        float vx, vy;
        enemy_velocity(boss, &vx, &vy);
        out[8] = vx * 0.125f;
        out[9] = vy * 0.125f;
    }
}

// Scanning every item slot is expensive, so the list is only refreshed every few frames.
static void scan_items(void)
{
    g_item_count = 0;
    BYTE *manager = READ_PTR(ADDR_ITEM_MANAGER_PTR);
    if (!manager) return;
    BYTE *slot = manager + ITEM_ARRAY;
    for (int i = 0; i < ITEM_SLOTS && g_item_count < 256; i++, slot += ITEM_SIZE) {
        if (READ_INT(slot + ITEM_STATE) != 0) {
            g_items[g_item_count][0] = READ_FLOAT(slot + ITEM_X);
            g_items[g_item_count][1] = READ_FLOAT(slot + ITEM_Y);
            g_item_count++;
        }
    }
}

static void build_items(float *out, float px, float py)
{
    static float keys[256];
    static int order[256];
    for (int i = 0; i < g_item_count; i++) {
        float dx = g_items[i][0] - px, dy = g_items[i][1] - py;
        keys[i] = dx * dx + dy * dy;
        order[i] = i;
    }
    select_smallest(keys, 1, order, g_item_count, OBS_ITEMS);
    int kept = g_item_count < OBS_ITEMS ? g_item_count : OBS_ITEMS;
    for (int i = 0; i < kept; i++) {
        float *row = out + i * 3;
        row[0] = (g_items[order[i]][0] - px) * POS_SCALE;
        row[1] = (g_items[order[i]][1] - py) * POS_SCALE;
        row[2] = 1.0f;
    }
}

// Time spent in each part of observe_build, in microseconds, summed over calls (speed measurements).
static double g_obs_us[OBS_TIMING_PARTS];
static LARGE_INTEGER g_obs_qpf;
static __forceinline void obs_lap(LARGE_INTEGER *last, int part)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    g_obs_us[part] += (double)(now.QuadPart - last->QuadPart) * 1e6 / (double)g_obs_qpf.QuadPart;
    *last = now;
}
void observe_path_cache(unsigned long *hits, unsigned long *misses)
{
    *hits = g_pcache_hits;
    *misses = g_pcache_misses;
}

void observe_timing(double *out)
{
    for (int i = 0; i < OBS_TIMING_PARTS; i++) out[i] = g_obs_us[i];
}

void observe_build(const ObsLayout *l, unsigned flags, const ObsContext *c, float *out, ObsInfo *info)
{
    LARGE_INTEGER lap;
    if (!g_obs_qpf.QuadPart) QueryPerformanceFrequency(&g_obs_qpf);
    QueryPerformanceCounter(&lap);
    memset(out, 0, (size_t)l->total * sizeof(float));
    BYTE *frame_object = READ_PTR(ADDR_FRAME_OBJECT);
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    float px = player ? READ_FLOAT(player + PLAYER_X) : 0.0f;
    float py = player ? READ_FLOAT(player + PLAYER_Y) : 400.0f;
    float player_radius_max = player_radius_ahead(player);
    float player_radius = g_player_r[0];
    if (info) {
        info->player_x = px;
        info->player_y = py;
        info->player_radius = player_radius;
        info->game_frame = frame_object ? READ_INT(frame_object + 0x14) : -1;
    }

    float *p = out + l->player;
    p[0] = px / 192.0f;
    p[1] = (py - 224.0f) / 224.0f;
    p[2] = c->focused ? 1.0f : 0.0f;
    p[3] = player ? clamp((float)READ_INT(player + PLAYER_INVINCIBLE) / 120.0f, 0.0f, 1.0f) : 0.0f;
    p[4] = clamp(((float)READ_INT(ADDR_POWER) - 100.0f) / 300.0f, 0.0f, 1.0f);
    p[5] = (player && READ_INT(player + PLAYER_STATE) == 1) ? 1.0f : 0.0f;

    float *s = out + l->section;
    const SectionInfo *where = (c->section >= 0 && c->section < SECTION_COUNT) ? &SECTIONS[c->section] : NULL;
    if (l->bullets - l->section == 5) {
        // Older networks: which of the 4 kinds (Stage 1's sections), then frames into it.
        if (where) s[where->kind] = 1.0f;
        s[4] = clamp((float)c->section_frames / 3000.0f, 0.0f, 3.0f);
    } else {
        if (where) {
            s[where->stage - 1] = 1.0f;
            s[6 + where->kind] = 1.0f;
            if (where->kind == SECTION_MIDBOSS || where->kind == SECTION_BOSS) {
                int phase = episode_phase_count();
                s[10 + (phase < OBS_PHASES ? phase : OBS_PHASES - 1)] = 1.0f;
            }
        }
        s[20] = clamp((float)c->section_frames / 3000.0f, 0.0f, 3.0f);
    }

    int slow_from = focus_from(player);
    int count = read_bullets(px, py, player_radius, flags, slow_from);
    obs_lap(&lap, 0);
    select_smallest(&g_bullets[0].key, sizeof(Bullet) / sizeof(float), g_order, count, l->bullet_count);
    int kept = count < l->bullet_count ? count : l->bullet_count;
    for (int i = 0; i < kept; i++) {
        const Bullet *b = &g_bullets[g_order[i]];
        float *row = out + l->bullets + i * 6;
        row[0] = b->x * POS_SCALE;
        row[1] = b->y * POS_SCALE;
        // How far it actually moves next frame (half while spawning, a burst, a turn).
        float next_x = b->vx, next_y = b->vy;
        if (b->path >= 0) {
            next_x = g_paths[b->path].x[1];
            next_y = g_paths[b->path].y[1];
        }
        row[2] = next_x * 0.125f;
        row[3] = next_y * 0.125f;
        if (l->bullets - l->section != 5) {
            // The 693-input layout: a bullet wrapping to the other edge (Stage 5) moves about 480 px
            // in a frame, which read as 60; capped at 32 px a frame (older layouts unchanged).
            row[2] = clamp(row[2], -4.0f, 4.0f);
            row[3] = clamp(row[3], -4.0f, 4.0f);
        }
        row[4] = b->radius * (1.0f / 16.0f);
        row[5] = 1.0f;
    }
    if (!(flags & OBS_NO_SUMMARY)) build_summary(out + l->summary, count);

    static Segment segments[256];
    obs_lap(&lap, 1);
    int laser_count = read_lasers(out + l->lasers, segments, px, py);
    obs_lap(&lap, 2);
    if (flags & OBS_NO_LOOKAHEAD) {
        for (int a = 0; a < 18; a++) out[l->lookahead + a] = 1.0f;
    } else {
        int bodies = (flags & OBS_LEGACY) ? 0 : read_bodies(g_bodies, MAX_BODIES, px, py);
        obs_lap(&lap, 3);
        build_lookahead(out + l->lookahead, flags, count, g_bodies, bodies, segments, laser_count, px, py,
                        player_radius_max, slow_from);
        obs_lap(&lap, 4);
    }

    BYTE *manager = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    BYTE *boss = manager ? READ_PTR(manager + ENEMY_BOSS) : NULL;
    build_enemies(out + l->enemies, (flags & OBS_LEGACY) != 0, boss, px, py);
    build_boss(out + l->boss, (flags & OBS_LEGACY) != 0, boss, px, py);

    if (g_calls++ % ITEM_SCAN_INTERVAL == 0) scan_items();
    build_items(out + l->items, px, py);
    if (l->contact > l->lasers_near) {
        build_lasers_near(out + l->lasers_near, px, py);
        build_contact(out + l->contact);
    }
    if (l->grid > l->hitbox) out[l->hitbox] = player_radius_over(player, player_radius) / OBS_HITBOX_SCALE;
    if (l->lasers_near > l->danger) {
        // From the look-ahead values just built (first frame hit / 30, 1 for none within 30 frames).
        float *danger = out + l->danger;
        for (int a = 0; a < 18; a++) {
            float v = out[l->lookahead + a];
            int first = v >= 1.0f ? OBS_LOOKAHEAD_FRAMES + 1 : (int)(v * OBS_LOOKAHEAD_FRAMES + 0.5f);
            for (int k = 0; k < OBS_DANGER_LEVELS; k++)
                danger[a * OBS_DANGER_LEVELS + k] = first <= OBS_DANGER_FRAMES[k] ? 1.0f : 0.0f;
        }
    }
    obs_lap(&lap, 5);

    if (flags & OBS_GRID) {
        float *grid = out + l->grid;
        for (int i = 0; i < count; i++) {
            int cx = (int)floorf(g_bullets[i].x / GRID_CELL) + GRID_SIZE / 2;
            int cy = (int)floorf(g_bullets[i].y / GRID_CELL) + GRID_SIZE / 2;
            if (cx >= 0 && cx < GRID_SIZE && cy >= 0 && cy < GRID_SIZE) grid[cy * GRID_SIZE + cx] += 0.25f;
        }
    }
}

void observe_reset(void)
{
    g_calls = 0;
    g_item_count = 0;
    g_phase_boss = NULL;
    g_phase_last_timer = -1;
    g_phase_start_hp = 1;
}

// Keeps the `max` entries with the smallest gap, sorted, in `out`.
static void keep_nearest(NearObject *out, int *count, int max, const NearObject *o)
{
    int n = *count;
    if (n == max && o->gap >= out[n - 1].gap) return;
    int i = n < max ? n : max - 1;
    while (i > 0 && out[i - 1].gap > o->gap) {
        out[i] = out[i - 1];
        i--;
    }
    out[i] = *o;
    if (n < max) *count = n + 1;
}

int observe_near(int bullet_count, unsigned flags, NearObject *out, int max)
{
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    if (!player || max <= 0) return 0;
    float px = READ_FLOAT(player + PLAYER_X), py = READ_FLOAT(player + PLAYER_Y);
    BYTE *shot = READ_PTR(player + PLAYER_SHOT_DATA);
    float pr = shot ? READ_FLOAT(shot + 4) : 2.0f;
    int kept = 0;
    NearObject o;

    // The real radii, whatever inputs the network has: this is for judging what hit the player.
    // (The threat order, and so `rank`, still follows the network's own inputs.)
    int count = read_bullets(px, py, pr, flags | NEAR_ALL_STATES, focus_from(player));
    for (int i = 0; i < count; i++) {
        const Bullet *b = &g_bullets[i];
        memset(&o, 0, sizeof(o));
        o.type = NEAR_BULLET;
        o.x = b->x;
        o.y = b->y;
        o.vx = b->vx;
        o.vy = b->vy;
        o.size_a = READ_FLOAT(b->ptr + BULLET_SIZE);
        o.size_b = READ_FLOAT(b->ptr + BULLET_SIZE + 4);
        o.gap = sqrtf(b->x * b->x + b->y * b->y) - touch_distance(bullet_radius(b->ptr), pr);
        o.flags = (unsigned long)READ_INT(b->ptr + BULLET_FLAGS);
        o.id = (long)(size_t)b->ptr;
        o.state = READ_SHORT(b->ptr + BULLET_STATE);
        o.timer = READ_INT(b->ptr + BULLET_TIMER);
        // The network sees the bullet_count with the smallest keys among bullets in states 1 and 2;
        // bullets that hit the player or are fading (kept here for the death log) don't count.
        int rank = 0;
        for (int j = 0; j < count; j++) {
            short sj = READ_SHORT(g_bullets[j].ptr + BULLET_STATE);
            if (sj != 1 && sj != SPAWN_STATE) continue;
            if (g_bullets[j].key < b->key || (g_bullets[j].key == b->key && j < i)) rank++;
        }
        o.rank = rank;
        keep_nearest(out, &kept, max, &o);
    }
    (void)bullet_count;

    static float laser_rows[OBS_LASERS * 7];
    static Segment segments[256];
    int lasers = read_lasers(laser_rows, segments, px, py);
    for (int i = 0; i < lasers; i++) {
        const Segment *g = &segments[i];
        float length = sqrtf(g->dx * g->dx + g->dy * g->dy);
        memset(&o, 0, sizeof(o));
        o.type = NEAR_LASER;
        o.x = g->x;
        o.y = g->y;
        o.vx = length > 1e-6f ? g->dx / length : 1.0f;
        o.vy = length > 1e-6f ? g->dy / length : 0.0f;
        o.size_a = length;
        o.size_b = 2.0f * g->half_width;
        o.gap = segment_distance(g, 0.0f, 0.0f) - g->half_width - pr;
        o.rank = -1;
        keep_nearest(out, &kept, max, &o);
    }

    BYTE *manager = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    BYTE *boss = manager ? READ_PTR(manager + ENEMY_BOSS) : NULL;
    BYTE *node = manager ? READ_PTR(manager + ENEMY_LIST) : NULL;
    int seen = 0;
    while (node && seen < MAX_LIST) {
        BYTE *e = READ_PTR(node);
        if (e) {
            float x = READ_FLOAT(e + ENEMY_X) - px, y = READ_FLOAT(e + ENEMY_Y) - py;
            long enemy_flags = READ_INT(e + ENEMY_FLAGS);
            if (!(enemy_flags & 0x22) && !(enemy_flags & 0x4000000) && READ_INT(e + ENEMY_NO_CONTACT) < 1) {
                memset(&o, 0, sizeof(o));
                o.type = e == boss ? NEAR_BOSS : NEAR_ENEMY;
                o.x = x;
                o.y = y;
                o.vx = READ_FLOAT(e + ENEMY_VX);
                o.vy = READ_FLOAT(e + ENEMY_VY);
                float radius = 0.5f * READ_FLOAT(e + ((enemy_flags & 0x1000) ? ENEMY_BOX_LENGTH : ENEMY_CONTACT));
                o.size_a = radius;
                o.gap = sqrtf(x * x + y * y) - touch_distance(radius, pr);
                o.rank = -1;
                o.flags = (unsigned long)enemy_flags;
                keep_nearest(out, &kept, max, &o);
            }
        }
        seen++;
        node = READ_PTR(node + 4);
    }
    return kept;
}

// For the look-ahead audit (audit.c): the look-ahead's own prediction for one bullet, frames 0 to
// OBS_LOOKAHEAD_FRAMES ahead, with the player making move `action` from now: the same copy of the
// game's update (bullet_path) that build_lookahead uses, run for every bullet (also those it lets fly
// straight, so their removal is predicted too). Borrows the top of the path pools and gives them back,
// so a frame's observation is left as it was. Returns 0 when the bullet isn't in state 1 or 2.
int observe_audit_path(BYTE *b, int action, ObsAuditPath *out)
{
    SHORT state = READ_SHORT(b + BULLET_STATE);
    if (state != 1 && state != SPAWN_STATE) return 0;
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    if (!player) return 0;
    float px = READ_FLOAT(player + PLAYER_X), py = READ_FLOAT(player + PLAYER_Y);
    int saved = g_path_count, saved_aim = g_aim_count, aim;
    near_rule_update();
    // The sprite sizes by type are remembered for one game frame here (one observation in play).
    static long last_frame = -2;
    BYTE *frame_object = READ_PTR(ADDR_FRAME_OBJECT);
    long game_frame = frame_object ? READ_INT(frame_object + 0x14) : -1;
    if (game_frame != last_frame) {
        last_frame = game_frame;
        g_sprite_generation++;
    }
    int i = bullet_path(b, state, px, py, focus_from(player), 1, &aim);
    if (i < 0) return 0;
    const Path *p = aim >= 0 ? &g_aim_paths[aim][action] : &g_paths[i];
    for (int t = 0; t <= OBS_LOOKAHEAD_FRAMES; t++) {
        out->dx[t] = p->x[t];
        out->dy[t] = p->y[t];
        out->radius[t] = p->radius[t];
        out->tests[t] = p->tests[t];
        out->tx[t] = p->lx[t];
        out->ty[t] = p->ly[t];
        out->alive[t] = (unsigned char)(t < p->gone_t);
    }
    out->aimed = aim >= 0;
    g_path_count = saved;
    g_aim_count = saved_aim;
    return 1;
}

// For the audit: the player's predicted hitbox radius in each of the next updates (0 = now).
void observe_audit_player_radius(float *out)
{
    player_radius_ahead(READ_PTR(ADDR_PLAYER_PTR));
    for (int t = 0; t <= OBS_LOOKAHEAD_FRAMES; t++) out[t] = g_player_r[t];
}

float observe_player_radius_now(void)
{
    return player_radius_now(READ_PTR(ADDR_PLAYER_PTR));
}

// For the audit: bit t is whether the enemy could be touched after t updates, by the look-ahead.
unsigned long observe_audit_contact(BYTE *e)
{
    Contact c;
    contact_ahead(e, &c);
    unsigned long mask = 0;
    for (int t = 0; t <= PATH_FRAMES; t++) mask |= (unsigned long)c.open[t] << t;
    return mask;
}

int observe_audit_body(BYTE *e, int h, float *x, float *y, float *r, int *kind)
{
    long flags = READ_INT(e + ENEMY_FLAGS);
    if ((flags & 0x22) || (flags & 0x4000000) || READ_INT(e + ENEMY_NO_CONTACT) >= 1) return 0;
    static EnemyMove E;
    enemy_move_init(&E, e);
    Contact c;
    int next = 0;
    if (h) contact_ahead(e, &c);
    for (int t = 1; t <= h; t++) enemy_update(&E, &c, t, &next);
    *x = EM_F(&E, 0x44);
    *y = EM_F(&E, 0x48);
    *r = 0.5f * READ_FLOAT(e + ((flags & 0x1000) ? ENEMY_BOX_LENGTH : ENEMY_CONTACT));
    *kind = READ_INT(e + 0x5308) ? 2 : (flags & 0x1000) ? 1 : 0; // 0x5308: own contact function (0x423d73)
    return 1;
}

void observe_audit_laser(BYTE *laser, int count, const int *updates, ObsLaserPred *out)
{
    static LaserSim sim;
    laser_init(&sim, laser);
    int done = 0;
    for (int k = 0; k < count; k++) {
        while (done < updates[k]) {
            laser_step(&sim);
            done++;
        }
        out[k].alive = !sim.gone;
        out[k].frozen = sim.frozen;
        out[k].n = laser_rects(&sim, out[k].r, OBS_LASER_RECTS);
    }
}

unsigned long observe_laser_frozen(void)
{
    return g_laser_frozen;
}

unsigned long observe_grow_guesses(void)
{
    return g_grow_guesses;
}

void observe_near_rule(unsigned long *calls, float *in, float *out)
{
    *calls = g_near_calls;
    *in = g_near_in;
    *out = g_near_out;
}

unsigned long observe_anm_fallbacks(void)
{
    return g_anm_fallbacks;
}

unsigned long observe_path_overflows(void)
{
    return g_path_overflows;
}

void observe_path_counts(unsigned long *aim_overflows, unsigned long *unmodelled, unsigned long *sprite_guesses)
{
    *aim_overflows = g_aim_overflows;
    *unmodelled = g_unmodelled;
    *sprite_guesses = g_sprite_guesses;
}

// For the audit: whether the look-ahead counts this bullet as touching the player when its centre
// is (dx, dy) from the player's, with the same radius and touch distance it uses; also the two.
int observe_audit_touch(BYTE *b, float dx, float dy, float *radius, float *player_radius)
{
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    *player_radius = player_radius_now(player);
    *radius = bullet_radius(b);
    return sqrtf(dx * dx + dy * dy) < touch_distance(*radius, *player_radius);
}

// For the audit: the look-ahead's offset of the player after t frames of action a, as above.
void observe_audit_player(int action, float px, float py, int t, int slow_from, float *dx, float *dy)
{
    player_offset(action, px, py, t, slow_from, dx, dy);
}

int observe_focus_from(void)
{
    return focus_from(READ_PTR(ADDR_PLAYER_PTR));
}
