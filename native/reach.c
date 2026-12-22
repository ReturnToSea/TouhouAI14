// The smarter look-ahead, for the test on recordings (tools/train/lookahead_test.py). Not in the hook.
//
// Today's look-ahead asks how long each move can be held. This asks, for each first move, how long the
// player can last when it may change direction at every decision (every 2 frames), and how much room is
// left. Both are worked out here from one network input vector (950 inputs, native/observe.c), so they
// see the same things: at most 64 bullets flying straight, enemies and lasers by their inputs.
//
// The search keeps real reachable positions, one per small cell, each with a mask of the first moves
// that got there. Hits are looked up in a half-pixel map of what is dangerous in each frame.
//
// Build (64-bit, for Python): cl /O2 /arch:AVX2 /fp:fast /LD reach.c

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define FRAMES_MAX 60
#define MAP_W 740 // half pixels, x from -184 to 184
#define MAP_H 804 // y from 32 to 432
#define CELL 1.5f
#define CELLS_W 248
#define CELLS_H 270
#define LEFT -184.0f
#define RIGHT 184.0f
#define TOP 32.0f
#define BOTTOM 432.0f

// Where the inputs are.
#define IN_BULLETS 27
#define IN_ENEMIES 509
#define IN_BOSS 605
#define IN_LASERS_NEAR 693
#define IN_CONTACT 933
#define IN_HITBOX 949
#define ENEMY_RADIUS 8.0f // nearly all enemies at the recorded deaths; not among the inputs
#define BOSS_RADIUS 24.0f

static const float STEP[2][2] = {{4.5f, 407.0f / 128.0f}, {2.0f, 181.0f / 128.0f}};
static const int DX[9] = {0, 0, 0, -1, 1, -1, 1, -1, 1}, DY[9] = {0, -1, 1, 0, 0, -1, -1, 1, 1};

typedef struct { float x, y, vx, vy, r2; int from; } Circle;
typedef struct { float x, y, tx, ty, back, ahead, half, speed; } Line;
typedef struct { float x, y; unsigned mask; } State;
typedef struct {
    unsigned char map[FRAMES_MAX + 1][MAP_H * MAP_W];
    int seen[CELLS_H * CELLS_W];
    State a[CELLS_H * CELLS_W + 64], b[CELLS_H * CELLS_W + 64];
} Work;

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static void move_of(int a, float *dx, float *dy)
{
    int d = a % 9, slow = a >= 9;
    float s = STEP[slow][DX[d] && DY[d]];
    *dx = DX[d] * s;
    *dy = DY[d] * s;
}

static int read_hazards(const float *in, float pr, Circle *c, Line *l, int *lines, int with_lasers)
{
    float px = in[0] * 192.0f, py = in[1] * 224.0f + 224.0f;
    int n = 0;
    for (int i = 0; i < 64; i++) {
        const float *b = in + IN_BULLETS + i * 6;
        if (b[5] < 0.5f) continue;
        float r = b[4] * 16.0f;
        Circle k = {px + b[0] * 200.0f, py + b[1] * 200.0f, b[2] * 8.0f, b[3] * 8.0f, r * r + pr * pr, 1};
        c[n++] = k;
    }
    for (int i = 0; i < 16; i++) {
        const float *e = in + IN_ENEMIES + i * 6;
        float contact = in[IN_CONTACT + i];
        if (e[3] < 0.5f || contact <= 0.0f) continue;
        Circle k = {px + e[0] * 200.0f, py + e[1] * 200.0f, e[4] * 8.0f, e[5] * 8.0f,
                    ENEMY_RADIUS * ENEMY_RADIUS + pr * pr, 1 + (int)((1.0f - contact) * 30.0f + 0.5f)};
        c[n++] = k;
    }
    const float *b = in + IN_BOSS;
    if (b[0] > 0.5f) {
        Circle k = {px + b[1] * 200.0f, py + b[2] * 200.0f, b[8] * 8.0f, b[9] * 8.0f,
                    BOSS_RADIUS * BOSS_RADIUS + pr * pr, 1};
        c[n++] = k;
    }
    *lines = 0;
    for (int i = 0; with_lasers && i < 24; i++) {
        const float *s = in + IN_LASERS_NEAR + i * 10;
        if (s[9] < 0.5f || s[7] < 0.5f) continue;
        Line k = {px + s[0] * 200.0f, py + s[1] * 200.0f, s[2], s[3], s[5] * 400.0f, s[4] * 400.0f, s[6] * 16.0f,
                  s[8] * 8.0f};
        l[(*lines)++] = k;
    }
    return n;
}

// The laser's piece near the player: straight along its direction there, moving along it. The game tests
// the middle 4/5 of a straight laser, with the player's radius added to half the width.
static int line_hit(const Line *l, int t, float pr, float x, float y)
{
    float ex = x - l->x, ey = y - l->y;
    float along = ex * l->tx + ey * l->ty, across = fabsf(ey * l->tx - ex * l->ty);
    float cut = 0.1f * (l->back + l->ahead);
    return across < l->half + pr && along > cut - l->back - pr && along < l->ahead - cut + l->speed * t + pr;
}

static int hit_exact(const Circle *c, int n, const Line *l, int lines, float pr, int t, float x, float y)
{
    for (int i = 0; i < n; i++) {
        if (t < c[i].from) continue;
        float ex = c[i].x + c[i].vx * t - x, ey = c[i].y + c[i].vy * t - y;
        if (ex * ex + ey * ey < c[i].r2) return 1;
    }
    for (int i = 0; i < lines; i++) if (line_hit(&l[i], t, pr, x, y)) return 1;
    return 0;
}

static void draw_map(unsigned char *m, const Circle *c, int n, const Line *l, int lines, float pr, int t, float px,
                     float py)
{
    // Only what the player could reach by frame t.
    float far = 4.5f * t + 1.0f;
    int x0 = (int)((clampf(px - far, LEFT, RIGHT) - LEFT) * 2), x1 = (int)((clampf(px + far, LEFT, RIGHT) - LEFT) * 2) + 1;
    int y0 = (int)((clampf(py - far, TOP, BOTTOM) - TOP) * 2), y1 = (int)((clampf(py + far, TOP, BOTTOM) - TOP) * 2) + 1;
    if (x1 > MAP_W - 1) x1 = MAP_W - 1;
    if (y1 > MAP_H - 1) y1 = MAP_H - 1;
    for (int y = y0; y <= y1; y++) memset(m + y * MAP_W + x0, 0, (size_t)(x1 - x0 + 1));
    for (int i = 0; i < n; i++) {
        if (t < c[i].from) continue;
        float cx = (c[i].x + c[i].vx * t - LEFT) * 2, cy = (c[i].y + c[i].vy * t - TOP) * 2, r2 = c[i].r2 * 4;
        float r = sqrtf(r2);
        int a = (int)ceilf(cy - r), b = (int)floorf(cy + r);
        if (a < y0) a = y0;
        if (b > y1) b = y1;
        for (int y = a; y <= b; y++) {
            float w2 = r2 - (y - cy) * (y - cy);
            if (w2 <= 0) continue;
            float w = sqrtf(w2);
            int p = (int)ceilf(cx - w), q = (int)floorf(cx + w);
            if (p < x0) p = x0;
            if (q > x1) q = x1;
            if (q >= p) memset(m + y * MAP_W + p, 1, (size_t)(q - p + 1));
        }
    }
    for (int i = 0; i < lines; i++)
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++)
                if (line_hit(&l[i], t, pr, LEFT + x * 0.5f, TOP + y * 0.5f)) m[y * MAP_W + x] = 1;
}

__declspec(dllexport) void *reach_new(void) { return malloc(sizeof(Work)); }
__declspec(dllexport) void reach_free(void *w) { free(w); }

// held[18]: today's question, the frame at which holding each move hits, or frames + 1 for never.
// life[18]: the longest any sequence starting with each move lasts, the same way.
// room[3][18]: how many cells can still be reached alive after a third, two thirds and all of the frames.
// room_all[3]: the same for any first move. only: -1, or the one first move to search (to check the masks).
__declspec(dllexport) void reach_run(Work *w, const float *in, int frames, int with_lasers, int only, float *held,
                                     float *life, float *room, float *room_all)
{
    Circle c[96];
    Line l[24];
    int lines;
    float pr = 2.0f + 20.0f * in[IN_HITBOX], px = in[0] * 192.0f, py = in[1] * 224.0f + 224.0f;
    int n = read_hazards(in, pr, c, l, &lines, with_lasers);
    float mx[18], my[18];
    for (int a = 0; a < 18; a++) move_of(a, &mx[a], &my[a]);
    for (int a = 0; a < 18; a++) {
        held[a] = (float)(frames + 1);
        for (int t = 1; t <= frames; t++)
            if (hit_exact(c, n, l, lines, pr, t, clampf(px + mx[a] * t, LEFT, RIGHT), clampf(py + my[a] * t, TOP, BOTTOM))) {
                held[a] = (float)t;
                break;
            }
    }
    for (int t = 1; t <= frames; t++) draw_map(w->map[t], c, n, l, lines, pr, t, px, py);
    memset(w->seen, 0, sizeof(w->seen));
    memset(room, 0, 54 * sizeof(float));
    memset(room_all, 0, 3 * sizeof(float));
    for (int a = 0; a < 18; a++) life[a] = 1.0f;
    State *now = w->a, *next = w->b;
    int count = 1, step = 0;
    now[0].x = px;
    now[0].y = py;
    now[0].mask = 0;
    for (int t = 0; t < frames && count; t += 2) {
        int made = 0;
        unsigned alive = 0;
        step++;
        static __declspec(thread) int where[CELLS_H * CELLS_W];
        for (int i = 0; i < count; i++) {
            for (int a = 0; a < 18; a++) {
                if (a == 9 && t > 0) continue; // still, focused: the same as still
                if (t == 0 && only >= 0 && a != only) continue;
                unsigned mask = t == 0 ? 1u << a : now[i].mask;
                float x1 = clampf(now[i].x + mx[a], LEFT, RIGHT), y1 = clampf(now[i].y + my[a], TOP, BOTTOM);
                if (w->map[t + 1][(int)((y1 - TOP) * 2 + 0.5f) * MAP_W + (int)((x1 - LEFT) * 2 + 0.5f)]) {
                    continue;
                }
                float x2 = clampf(x1 + mx[a], LEFT, RIGHT), y2 = clampf(y1 + my[a], TOP, BOTTOM);
                if (w->map[t + 2][(int)((y2 - TOP) * 2 + 0.5f) * MAP_W + (int)((x2 - LEFT) * 2 + 0.5f)]) {
                    continue;
                }
                int cell = (int)((y2 - TOP) / CELL) * CELLS_W + (int)((x2 - LEFT) / CELL);
                alive |= mask;
                if (w->seen[cell] == step) {
                    next[where[cell]].mask |= mask;
                    continue;
                }
                w->seen[cell] = step;
                where[cell] = made;
                next[made].x = x2;
                next[made].y = y2;
                next[made++].mask = mask;
            }
        }
        for (int a = 0; a < 18; a++) if (alive >> a & 1) life[a] = (float)(t + 3); // alive to t + 2
        State *swap = now;
        now = next;
        next = swap;
        count = made;
        for (int k = 0; k < 3; k++) {
            if (t + 2 != (frames * (k + 1) / 3 + 1) / 2 * 2) continue;
            room_all[k] = (float)count;
            for (int i = 0; i < count; i++)
                for (int a = 0; a < 18; a++) room[k * 18 + a] += (float)(now[i].mask >> a & 1);
        }
    }
}
