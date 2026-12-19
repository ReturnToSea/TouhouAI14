// Builds what the AI sees, from game memory. See docs/notes/design.md, section 2, and
// docs/notes/th14-map.md for the addresses. Reads only: never writes game memory or touches the
// game's random numbers.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <string.h>

#include "observe.h"
#include "shared.h"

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
// Movement effects (+0xc04), applied each frame in state 1 before the move (0x416883):
// 0x1 (0x419490): for 17 frames, speed = base + 5 - count * 5 / 16 along the angle: a burst that
//     eases back to the base speed. Measured on 40% of bullets just out of their spawn phase.
// 0x8 (0x419970): until its counter reaches its limit, the angle turns and the speed changes by a
//     fixed amount each frame.
// Velocity is (cos angle, sin angle) * speed (0x41bf40). Other effects are assumed to leave the
// velocity alone (about 3% of velocity changes in Stage 1).
#define BULLET_EFFECTS 0xC04
#define BULLET_SPEED 0xBD8
#define BULLET_ANGLE 0xBDC
#define BURST_COUNT 0xF44   // int
#define BURST_FCOUNT 0xF48  // float
#define TURN_COUNT 0xFD4
#define TURN_ACCEL 0xFE4
#define TURN_RATE 0xFE8
#define TURN_LIMIT 0x1004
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
// frame): anything over 16 counts as standing still.
#define ENEMY_SPEED_LIMIT 16.0f
static void enemy_velocity(BYTE *e, float *vx, float *vy)
{
    *vx = READ_FLOAT(e + ENEMY_VX);
    *vy = READ_FLOAT(e + ENEMY_VY);
    if (fabsf(*vx) > ENEMY_SPEED_LIMIT || fabsf(*vy) > ENEMY_SPEED_LIMIT) *vx = *vy = 0.0f;
}

typedef struct {
    float x, y, vx, vy, radius, key;
    int harmless; // spawning: the first frame ahead in which the game tests it against the player, else 0
    int path;     // index into g_path_* when it doesn't fly straight, else -1
    BYTE *ptr;    // the game's bullet, for the death log
} Bullet;

// Paths of bullets that don't fly straight: offsets from where they are now for frames 0 to
// PATH_FRAMES, and the velocity after the last frame, to go on in a straight line.
static float g_path_x[MAX_PATHS][PATH_FRAMES + 1], g_path_y[MAX_PATHS][PATH_FRAMES + 1];
static float g_path_vx[MAX_PATHS], g_path_vy[MAX_PATHS];
static float g_path_reach[MAX_PATHS]; // the farthest it gets from where it is now within PATH_FRAMES
// The frame it leaves its spawn phase (0 if not within PATH_FRAMES). That frame the game tests it
// twice: after the half-speed move, then again after a full move in flight (0x416700, state 2 to 1).
static int g_path_mid_t[MAX_PATHS];
static float g_path_mid_x[MAX_PATHS], g_path_mid_y[MAX_PATHS];
static int g_path_count = 0;
static unsigned long g_path_overflows = 0; // bullets left flying straight: the pool was full

// Where a bullet will be t frames from now, relative to where it is now.
static __forceinline void bullet_offset(const Bullet *b, float t, float *dx, float *dy)
{
    if (b->path < 0) {
        *dx = b->vx * t;
        *dy = b->vy * t;
        return;
    }
    int whole = (int)t;
    if (whole >= PATH_FRAMES) {
        *dx = g_path_x[b->path][PATH_FRAMES] + g_path_vx[b->path] * (t - PATH_FRAMES);
        *dy = g_path_y[b->path][PATH_FRAMES] + g_path_vy[b->path] * (t - PATH_FRAMES);
        return;
    }
    float f = t - (float)whole;
    *dx = g_path_x[b->path][whole] + (g_path_x[b->path][whole + 1] - g_path_x[b->path][whole]) * f;
    *dy = g_path_y[b->path][whole] + (g_path_y[b->path][whole + 1] - g_path_y[b->path][whole]) * f;
}

// Plays a bullet's movement forward with the game's own rules: the spawn phase, then effects 0x1
// and 0x8. Returns -1 when it flies straight anyway (or the path pool is full).
static int bullet_path(BYTE *b, SHORT state)
{
    // Each field is read only when needed: they sit far apart in the 5 KB bullet, and reading them
    // all for every bullet cost about a quarter of the training speed (measured). The effects sit
    // beside the state, which is already read.
    unsigned long effects = (unsigned long)READ_INT(b + BULLET_EFFECTS);
    if (state != SPAWN_STATE && !(effects & 0x9)) return -1;
    long timer = state == SPAWN_STATE ? READ_INT(b + BULLET_TIMER) : SPAWN_FRAMES;
    // A bullet still in state 2 at timer 15 or more switches on the next frame (5 of 1,795 switched
    // at timer 16 in a live count), with the same 1.5x move and double test.
    int spawning = state == SPAWN_STATE;
    long burst_count = (effects & 0x1) ? READ_INT(b + BURST_COUNT) : 17;
    long turn_count = 0, turn_limit = 0;
    if (effects & 0x8) {
        turn_count = READ_INT(b + TURN_COUNT);
        turn_limit = READ_INT(b + TURN_LIMIT);
    }
    int burst = burst_count < 17;
    int turn = turn_count < turn_limit;
    if (!spawning && !burst && !turn) return -1;
    if (g_path_count >= MAX_PATHS) {
        g_path_overflows++;
        return -1;
    }
    int i = g_path_count++;
    const float *v = (const float *)(b + BULLET_DATA);
    float vx = v[3], vy = v[4], x = 0.0f, y = 0.0f;
    float speed = READ_FLOAT(b + BULLET_SPEED), angle = READ_FLOAT(b + BULLET_ANGLE);
    float burst_fcount = READ_FLOAT(b + BURST_FCOUNT);
    float accel = READ_FLOAT(b + TURN_ACCEL), rate = READ_FLOAT(b + TURN_RATE);
    // The direction as a unit vector: the burst keeps its angle and the turn adds the same angle
    // each frame, so one rotation per frame replaces a cos and sin per frame.
    float cs = cosf(angle), sn = sinf(angle);
    float rot_c = turn ? cosf(rate) : 1.0f, rot_s = turn ? sinf(rate) : 0.0f;
    g_path_x[i][0] = g_path_y[i][0] = 0.0f;
    g_path_mid_t[i] = 0;
    float reach2 = 0.0f;
    for (int t = 1; t <= PATH_FRAMES; t++) {
        int flying = 1;
        if (spawning) {
            // Half speed; the frame its timer reaches SPAWN_FRAMES it also makes a full move.
            x += 0.5f * vx;
            y += 0.5f * vy;
            flying = timer + t >= SPAWN_FRAMES;
            if (flying) {
                spawning = 0;
                g_path_mid_t[i] = t;
                g_path_mid_x[i] = x;
                g_path_mid_y[i] = y;
            }
        }
        if (flying) {
            if (burst && burst_count < 17) {
                float sp = speed + 5.0f - burst_fcount * 5.0f * 0.0625f;
                vx = cs * sp;
                vy = sn * sp;
                burst_count++;
                burst_fcount += 1.0f;
            }
            if (turn && turn_count < turn_limit) {
                float c2 = cs * rot_c - sn * rot_s;
                sn = sn * rot_c + cs * rot_s;
                cs = c2;
                speed += accel;
                vx = cs * speed;
                vy = sn * speed;
                turn_count++;
            }
            x += vx;
            y += vy;
        }
        g_path_x[i][t] = x;
        g_path_y[i][t] = y;
        if (x * x + y * y > reach2) reach2 = x * x + y * y;
    }
    g_path_reach[i] = sqrtf(reach2);
    g_path_vx[i] = vx;
    g_path_vy[i] = vy;
    return i;
}

// The game's circle test (0x44efa0) hits when distance^2 < player radius^2 + radius^2. This is
// the distance between centres at which a circle of `radius` touches the player.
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

// A bullet's radius for the game's test (a box: half its longer side).
static float bullet_radius(BYTE *b)
{
    float w = READ_FLOAT(b + BULLET_SIZE), h = READ_FLOAT(b + BULLET_SIZE + 4);
    long bullet_flags = READ_INT(b + BULLET_FLAGS);
    if (bullet_flags & 0x10) return w * READ_FLOAT(b + BULLET_SCALE);
    return 0.5f * (w > h ? w : h) * ((bullet_flags & 0x40) ? READ_FLOAT(b + BULLET_SCALE) : 1.0f);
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
    l->section = n;   n += 5;
    l->bullets = n;   n += bullets * 6;
    l->summary = n;   n += 24;
    l->lookahead = n; n += 18;
    l->lasers = n;    n += OBS_LASERS * 7;
    int legacy = (flags & OBS_LEGACY) != 0;
    l->enemies = n;   n += OBS_ENEMIES * (legacy ? 4 : 6);
    l->boss = n;      n += legacy ? 8 : 10;
    l->items = n;     n += OBS_ITEMS * 3;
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

static int read_bullets(float px, float py, float player_radius, unsigned flags)
{
    int count = 0;
    g_path_count = 0;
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
            o->harmless = 0;
            o->path = -1;
            if (!(flags & OBS_LEGACY)) {
                if (state == SPAWN_STATE) {
                    long timer = READ_INT(b + BULLET_TIMER);
                    // Tested in an update only if its timer was already 8 at the start of it (the timer
                    // goes up after the test): t frames ahead the timer is timer + t - 1 at the start
                    // of that update, so the first test is 9 - timer frames ahead (checked by the audit).
                    o->harmless = timer < SPAWN_HARMLESS ? (int)(SPAWN_HARMLESS + 1 - timer) : 0;
                }
                o->path = bullet_path(b, state);
            }
            if (flags & OBS_LEGACY) {
                float w = READ_FLOAT(b + BULLET_SIZE), h = READ_FLOAT(b + BULLET_SIZE + 4);
                o->radius = (READ_INT(b + BULLET_FLAGS) & 0x10) ? w : 0.5f * (w > h ? w : h);
            } else {
                o->radius = bullet_radius(b); // as the game's test (0x416de9); a box approximated
            }
            o->ptr = b;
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
                for (int k = 0; k < 10; k++) {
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
        // Bullets, then enemy bodies: both are circles assumed to keep their velocity.
        const Bullet *b = i < count ? &g_bullets[i] : &bodies[i - count];
        float reach = b->path >= 0 ? SPEED_FAST * H + g_path_reach[b->path]
                                   : (SPEED_FAST + sqrtf(b->vx * b->vx + b->vy * b->vy)) * H;
        float hit = touch_distance_for(flags, b->radius, player_radius);
        if (sqrtf(b->x * b->x + b->y * b->y) - hit > reach) {
            continue; // can't get close enough within the look-ahead
        }
        float hit2 = hit * hit;
        // Its positions once, then every action against them (fetching them per action and frame
        // cost more than half the game thread's time in the midboss section, measured).
        float bx[OBS_LOOKAHEAD_FRAMES + 1], by[OBS_LOOKAHEAD_FRAMES + 1];
        if (b->path >= 0) {
            for (int t = 1; t <= H; t++) {
                bx[t] = b->x + g_path_x[b->path][t];
                by[t] = b->y + g_path_y[b->path][t];
            }
        } else {
            for (int t = 1; t <= H; t++) {
                bx[t] = b->x + b->vx * (float)t;
                by[t] = b->y + b->vy * (float)t;
            }
        }
        int mid_t = b->path >= 0 ? g_path_mid_t[b->path] : 0;
        float mx = mid_t ? b->x + g_path_mid_x[b->path] : 0.0f, my = mid_t ? b->y + g_path_mid_y[b->path] : 0.0f;
        int start = b->harmless > 1 ? b->harmless : 1;
        for (int a = 0; a < 18; a++) {
            for (int t = start; t < first[a]; t++) {
                float ex = bx[t] - path_x[a][t];
                float ey = by[t] - path_y[a][t];
                if (ex * ex + ey * ey < hit2) {
                    first[a] = t;
                    break;
                }
                if (t == mid_t) {
                    ex = mx - path_x[a][t];
                    ey = my - path_y[a][t];
                    if (ex * ex + ey * ey < hit2) {
                        first[a] = t;
                        break;
                    }
                }
            }
        }
    }
    for (int l = 0; l < laser_count; l++) {
        for (int a = 0; a < 18; a++) {
            for (int t = 1; t < first[a]; t++) {
                if (segment_distance(&lasers[l], path_x[a][t], path_y[a][t]) < lasers[l].half_width + player_radius) {
                    first[a] = t;
                    break;
                }
            }
        }
    }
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

// Every enemy (the boss included) the game would test for contact with the player now, as circles
// relative to the player. Mirrors the enemy update's test (0x423d86).
static int read_bodies(Bullet *out, int max, float px, float py)
{
    int count = 0, seen = 0;
    BYTE *manager = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    BYTE *node = manager ? READ_PTR(manager + ENEMY_LIST) : NULL;
    while (node && count < max && seen < MAX_LIST) {
        BYTE *e = READ_PTR(node);
        if (e) {
            long flags = READ_INT(e + ENEMY_FLAGS);
            if (!(flags & 0x22) && !(flags & 0x4000000) && READ_INT(e + ENEMY_NO_CONTACT) < 1) {
                Bullet *o = &out[count++];
                o->x = READ_FLOAT(e + ENEMY_X) - px;
                o->y = READ_FLOAT(e + ENEMY_Y) - py;
                enemy_velocity(e, &o->vx, &o->vy);
                // A rotated box (flag 0x1000) is approximated by a circle of half its length.
                o->radius = 0.5f * READ_FLOAT(e + ((flags & 0x1000) ? ENEMY_BOX_LENGTH : ENEMY_CONTACT));
                o->key = 0.0f;
                o->harmless = 0;
                o->path = -1;
                o->ptr = e;
            }
        }
        seen++;
        node = READ_PTR(node + 4);
    }
    return count;
}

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
    for (int i = 0; i < kept; i++) {
        BYTE *e = enemies[order[i]];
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

void observe_build(const ObsLayout *l, unsigned flags, const ObsContext *c, float *out, ObsInfo *info)
{
    memset(out, 0, (size_t)l->total * sizeof(float));
    BYTE *frame_object = READ_PTR(ADDR_FRAME_OBJECT);
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    float px = player ? READ_FLOAT(player + PLAYER_X) : 0.0f;
    float py = player ? READ_FLOAT(player + PLAYER_Y) : 400.0f;
    BYTE *shot = player ? READ_PTR(player + PLAYER_SHOT_DATA) : NULL;
    float player_radius = shot ? READ_FLOAT(shot + 4) : 2.0f;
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
    if (c->section >= 0 && c->section < 4) s[c->section] = 1.0f;
    s[4] = clamp((float)c->section_frames / 3000.0f, 0.0f, 3.0f);

    int count = read_bullets(px, py, player_radius, flags);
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
            next_x = g_path_x[b->path][1];
            next_y = g_path_y[b->path][1];
        }
        row[2] = next_x * 0.125f;
        row[3] = next_y * 0.125f;
        row[4] = b->radius * (1.0f / 16.0f);
        row[5] = 1.0f;
    }
    if (!(flags & OBS_NO_SUMMARY)) build_summary(out + l->summary, count);

    static Segment segments[256];
    int laser_count = read_lasers(out + l->lasers, segments, px, py);
    if (flags & OBS_NO_LOOKAHEAD) {
        for (int a = 0; a < 18; a++) out[l->lookahead + a] = 1.0f;
    } else {
        int bodies = (flags & OBS_LEGACY) ? 0 : read_bodies(g_bodies, MAX_BODIES, px, py);
        build_lookahead(out + l->lookahead, flags, count, g_bodies, bodies, segments, laser_count, px, py,
                        player_radius, focus_from(player));
    }

    BYTE *manager = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    BYTE *boss = manager ? READ_PTR(manager + ENEMY_BOSS) : NULL;
    build_enemies(out + l->enemies, (flags & OBS_LEGACY) != 0, boss, px, py);
    build_boss(out + l->boss, (flags & OBS_LEGACY) != 0, boss, px, py);

    if (g_calls++ % ITEM_SCAN_INTERVAL == 0) scan_items();
    build_items(out + l->items, px, py);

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
    int count = read_bullets(px, py, pr, flags | NEAR_ALL_STATES);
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
// OBS_LOOKAHEAD_FRAMES ahead, using bullet_path, bullet_offset and the spawn rules exactly as
// build_lookahead does. Borrows the top of the path pool and gives it back, so a frame's
// observation is left as it was. Returns 0 when the bullet isn't in a state the look-ahead uses.
int observe_audit_path(BYTE *b, int action, ObsAuditPath *p)
{
    (void)action; // nothing in the look-ahead depends on the action yet
    SHORT state = READ_SHORT(b + BULLET_STATE);
    if (state != 1 && state != SPAWN_STATE) return 0;
    int saved = g_path_count;
    const float *v = (const float *)(b + BULLET_DATA);
    Bullet o;
    memset(&o, 0, sizeof(o));
    o.vx = v[3];
    o.vy = v[4];
    if (state == SPAWN_STATE) {
        long timer = READ_INT(b + BULLET_TIMER);
        o.harmless = timer < SPAWN_HARMLESS ? (int)(SPAWN_HARMLESS + 1 - timer) : 0; // as read_bullets
    }
    o.path = bullet_path(b, state);
    int start = o.harmless > 1 ? o.harmless : 1; // as build_lookahead
    int mid_t = o.path >= 0 ? g_path_mid_t[o.path] : 0;
    float radius = bullet_radius(b);
    for (int t = 0; t <= OBS_LOOKAHEAD_FRAMES; t++) {
        bullet_offset(&o, (float)t, &p->dx[t], &p->dy[t]);
        p->radius[t] = radius;
        p->tests[t] = (unsigned char)(t == 0 ? 0 : (t >= start) + (t == mid_t));
        p->alive[t] = 1;
    }
    p->aimed = 0;
    g_path_count = saved;
    return 1;
}

unsigned long observe_path_overflows(void)
{
    return g_path_overflows;
}

// For the audit: whether the look-ahead counts this bullet as touching the player when its centre
// is (dx, dy) from the player's, with the same radius and touch distance it uses; also the two.
int observe_audit_touch(BYTE *b, float dx, float dy, float *radius, float *player_radius)
{
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    BYTE *shot = player ? READ_PTR(player + PLAYER_SHOT_DATA) : NULL;
    *player_radius = shot ? READ_FLOAT(shot + 4) : 2.0f;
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
