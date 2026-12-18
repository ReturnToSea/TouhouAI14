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
#define SPEED_FAST 4.5f // measured, see docs/log.md
#define SPEED_FOCUSED 2.0f
// Where the player can go. Assumed from the play area (x -192 to 192, y 0 to 448) and the
// positions seen so far; to check by moving into each edge.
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

typedef struct {
    float x, y, vx, vy, radius, key;
    BYTE *ptr; // the game's bullet, for the death log
} Bullet;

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
    BYTE *manager = READ_PTR(ADDR_BULLET_MANAGER_PTR);
    BYTE *node = manager ? READ_PTR(manager + BULLET_LIST) : NULL;
    while (node && count < MAX_BULLETS) {
        BYTE *b = READ_PTR(node);
        if (b && READ_SHORT(b + BULLET_STATE) != 0 && (READ_INT(b + BULLET_FLAGS) & 0x2)) {
            const float *v = (const float *)(b + BULLET_DATA);
            Bullet *o = &g_bullets[count];
            o->x = v[0] - px;
            o->y = v[1] - py;
            o->vx = v[3];
            o->vy = v[4];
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
                    float cx = o->x + o->vx * T[k], cy = o->y + o->vy * T[k];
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
static void build_lookahead(float *out, unsigned flags, int count, const Bullet *bodies, int body_count,
                            const Segment *lasers, int laser_count, float px, float py, float player_radius)
{
    static const float DIR[9][2] = {{0, 0},           {0, -1},          {0, 1},
                                    {-1, 0},          {1, 0},           {-0.70710678f, -0.70710678f},
                                    {0.70710678f, -0.70710678f},        {-0.70710678f, 0.70710678f},
                                    {0.70710678f, 0.70710678f}};
    const int H = OBS_LOOKAHEAD_FRAMES;
    int first[18];
    float path_x[18][OBS_LOOKAHEAD_FRAMES + 1], path_y[18][OBS_LOOKAHEAD_FRAMES + 1];
    for (int a = 0; a < 18; a++) {
        first[a] = H + 1;
        float speed = a >= 9 ? SPEED_FOCUSED : SPEED_FAST;
        const float *d = DIR[a % 9];
        for (int t = 1; t <= H; t++) {
            // Where the player would be, kept inside the area it can move in.
            path_x[a][t] = clamp(px + d[0] * speed * t, AREA_LEFT, AREA_RIGHT) - px;
            path_y[a][t] = clamp(py + d[1] * speed * t, AREA_TOP, AREA_BOTTOM) - py;
        }
    }
    for (int i = 0; i < count + body_count; i++) {
        // Bullets, then enemy bodies: both are circles assumed to keep their velocity.
        const Bullet *b = i < count ? &g_bullets[i] : &bodies[i - count];
        float reach = (SPEED_FAST + sqrtf(b->vx * b->vx + b->vy * b->vy)) * H;
        float hit = touch_distance_for(flags, b->radius, player_radius);
        if (sqrtf(b->x * b->x + b->y * b->y) - hit > reach) {
            continue; // can't get close enough within the look-ahead
        }
        float hit2 = hit * hit;
        for (int a = 0; a < 18; a++) {
            for (int t = 1; t < first[a]; t++) {
                float ex = b->x + b->vx * t - path_x[a][t];
                float ey = b->y + b->vy * t - path_y[a][t];
                if (ex * ex + ey * ey < hit2) {
                    first[a] = t;
                    break;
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
                o->vx = READ_FLOAT(e + ENEMY_VX);
                o->vy = READ_FLOAT(e + ENEMY_VY);
                // A rotated box (flag 0x1000) is approximated by a circle of half its length.
                o->radius = 0.5f * READ_FLOAT(e + ((flags & 0x1000) ? ENEMY_BOX_LENGTH : ENEMY_CONTACT));
                o->key = 0.0f;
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
            row[4] = READ_FLOAT(e + ENEMY_VX) * 0.125f; // same scale as bullet velocities
            row[5] = READ_FLOAT(e + ENEMY_VY) * 0.125f;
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
        out[8] = READ_FLOAT(boss + ENEMY_VX) * 0.125f;
        out[9] = READ_FLOAT(boss + ENEMY_VY) * 0.125f;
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
        row[2] = b->vx * 0.125f;
        row[3] = b->vy * 0.125f;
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
                        player_radius);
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
    int count = read_bullets(px, py, pr, flags);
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
        int rank = 0; // the network sees the bullet_count with the smallest keys
        for (int j = 0; j < count; j++) {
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
