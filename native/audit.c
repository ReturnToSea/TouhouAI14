// Look-ahead audit: checks, on every frame, what the AI is told about bullets against what the game
// actually does. Off unless the shared block's `audit` is set (tools/train/audit.py); never in training
// or evaluation. See docs/notes/audit.md.
//
// Three checks:
// - Paths: the look-ahead's own prediction for each bullet (observe_audit_path, the same code the
//   network's inputs use) against where the bullet really is 1 to 30 frames later.
// - Hits: the game's own verdict, from a wrapper around its per-bullet hit test (0x416d70), against
//   whether the look-ahead counts the bullet as touching at that moment (observe_audit_touch).
// - The player: the look-ahead's movement for the input actually held (observe_audit_player)
//   against where the player really is 1 to 30 frames later, while the same input is held.
// - A survey: movement effects, hitbox shapes, lasers and the player's hitbox, per attack.
// Everything is grouped by attack: a new attack starts when the stage, the boss, its phase entry or
// spell flag changes, or the boss timer goes back.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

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

#define BULLET_LIST 0x80
#define BULLET_STRIDE 0x13C8
#define BULLET_FLAGS 0x20
#define BULLET_DATA 0xBC0
#define BULLET_SIZE 0xBE0
#define BULLET_SPEED 0xBD8
#define BULLET_ANGLE 0xBDC
#define BULLET_EFFECTS 0xC04
#define BULLET_STATE 0xC0E
#define BULLET_SCALE 0x13BC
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
#define HORIZONS 6
static const int HORIZON[HORIZONS] = {1, 2, 4, 8, 16, 30};
#define MAX_SLOTS 2200 // bullets sit in an array in the manager, 0x13c8 apart: about 2,000
#define MAX_ATTACKS 1024
#define MAX_GROUPS 16384
#define GROUP_TABLE 65536 // hash table of group indices, a power of two, under a quarter full
#define MAX_SHAPES 12
#define MAX_LASER_TYPES 6
#define MAX_EXAMPLES 200
#define SHAPE_KINDS 4 // circle, circle scaled (0x40), box, box scaled

typedef struct {
    LONG birth; // stage frame minus timer, or LONG_MIN when the slot is empty
    long stage;
    long frame[RING];      // the frame each ring entry was written in, or -1
    int attack[RING];      // the attack it was predicted in
    float x[RING], y[RING];
    float px[RING][HORIZONS], py[RING][HORIZONS]; // predicted positions, absolute
    unsigned long effects[RING];
    float vx[RING], vy[RING], speed[RING], angle[RING];
    long timer[RING];
    short state[RING];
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
    // Hits, by shape kind: tests, both say hit, only the game, only the look-ahead.
    unsigned long tests[SHAPE_KINDS], both[SHAPE_KINDS], game_only[SHAPE_KINDS], ours_only[SHAPE_KINDS];
    unsigned long excluded; // tests skipped: dialogue running or the player not in state 1
    unsigned long timer_resets; // bullets whose timer went back in place (kept as the same bullet)
    unsigned long nonfinite;    // path checks with a non-finite error, left out
    // Player movement, by horizon: checks, mean error (as a sum), max, over 0.5 px.
    unsigned long move_n[HORIZONS], move_over[HORIZONS];
    double move_sum[HORIZONS];
    float move_max[HORIZONS];
} Attack;

typedef struct {
    int attack;
    unsigned long mask; // every effect flag the bullet carried between prediction and check
    int horizon;        // index into HORIZON
    unsigned long n, over_half, over_two;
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

static Slot *g_slots = NULL;
static Attack *g_attacks = NULL;
static Group *g_groups = NULL;
static int *g_group_table = NULL; // index + 1, or 0
static int g_attack_count = 0, g_group_count = 0, g_group_overflow = 0;
static Example g_examples[MAX_EXAMPLES];
static int g_example_count = 0;
static unsigned long g_untracked = 0, g_path_skips = 0;
static int g_installed = 0;
static char g_path[MAX_PATH] = "";
static long g_frame = -1, g_stage = -1;
static unsigned long g_frames = 0, g_reports = 0;

// The player, for the movement check: position at the start of each frame and the action held in it.
static struct { long frame; float x, y; int action; int attack; } g_player[RING];

// The current attack.
static BYTE *g_boss = NULL;
static int g_phase = -2, g_spell = -1, g_dialogue_seen = 0;
static long g_boss_timer = 0;
static int g_attack = -1;

// Input.
static unsigned long g_rng = 1;
static float g_target_x = 0.0f, g_target_y = 380.0f;
static int g_focus = 0;
static long g_target_until = 0;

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

// The game's per-bullet hit test, wrapped. `test_only` is its stack argument (ret 4, as __fastcall
// with ecx and edx). The look-ahead's verdict is taken first, from the same positions the game tests.
typedef int(__fastcall *HitTest)(BYTE *bullet, void *edx, int test_only);

static int __fastcall audited_hit_test(BYTE *b, void *edx, int test_only)
{
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    int counted = !test_only && player && g_attack >= 0 && (READ_INT(b + BULLET_FLAGS) & 0x2);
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

int audit_start(const char *log_path, unsigned long seed)
{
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
    for (int i = 0; i < MAX_SLOTS; i++) g_slots[i].birth = LONG_MIN;
    memset(g_group_table, 0, sizeof(int) * GROUP_TABLE);
    for (int r = 0; r < RING; r++) g_player[r].frame = -1;
    g_attack_count = g_group_count = g_group_overflow = g_example_count = 0;
    g_reports = 0;
    g_untracked = g_path_skips = 0;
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
    if (!g_installed) {
        for (int i = 0; i < 3; i++) {
            if (!patch_call(HIT_CALLS[i], (void *)audited_hit_test, (void *)ADDR_BULLET_HIT_TEST)) return 0;
        }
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

static void check_bullets(long stage, long frame)
{
    BYTE *manager = READ_PTR(ADDR_BULLET_MANAGER_PTR);
    BYTE *node = manager ? READ_PTR(manager + BULLET_LIST) : NULL;
    Attack *a = &g_attacks[g_attack];
    static float dx[H + 1], dy[H + 1];
    int seen = 0;
    while (node && seen < 5000) {
        BYTE *b = READ_PTR(node);
        node = READ_PTR(node + 4);
        seen++;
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
        LONG birth = frame - timer;
        unsigned long effects = (unsigned long)READ_INT(b + BULLET_EFFECTS);
        const float *v = (const float *)(b + BULLET_DATA);
        if (s->birth != birth || s->stage != stage) {
            // The same bullet whose timer went back (seen last frame, nearby): keep its history.
            int prev = (frame - 1) & (RING - 1);
            int same = s->stage == stage && s->frame[prev] == frame - 1 && fabsf(v[0] - s->x[prev]) < 32.0f &&
                       fabsf(v[1] - s->y[prev]) < 32.0f && timer < s->timer[prev];
            s->birth = birth;
            s->stage = stage;
            if (same) {
                a->timer_resets++;
            } else {
                for (int r = 0; r < RING; r++) s->frame[r] = -1;
                a->bullets++;
            }
        }
        survey_bullet(a, b, effects);
        float x = v[0], y = v[1];
        // Check the predictions made 1 to 30 frames ago.
        unsigned long mask = effects;
        int next_h = 0;
        for (int back = 1; back <= HORIZON[HORIZONS - 1]; back++) {
            int r = (frame - back) & (RING - 1);
            if (s->frame[r] != frame - back) break; // the bullet wasn't checked then
            mask |= s->effects[r];
            if (back != HORIZON[next_h]) continue;
            float ex = x - s->px[r][next_h], ey = y - s->py[r][next_h];
            float err = sqrtf(ex * ex + ey * ey);
            if (!_finite(err)) {
                g_attacks[s->attack[r]].nonfinite++;
                next_h++;
                continue;
            }
            // Filed under the attack the prediction was made in.
            Group *g = find_group(s->attack[r], mask, next_h);
            if (g) {
                g->n++;
                g->sum += err;
                if (err > g->max) g->max = err;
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
            next_h++;
        }
        // This frame's prediction.
        if (!observe_audit_path(b, dx, dy)) {
            g_path_skips++;
            continue;
        }
        int r = frame & (RING - 1);
        s->frame[r] = frame;
        s->attack[r] = g_attack;
        s->x[r] = x;
        s->y[r] = y;
        for (int k = 0; k < HORIZONS; k++) {
            s->px[r][k] = x + dx[HORIZON[k]];
            s->py[r][k] = y + dy[HORIZON[k]];
        }
        s->effects[r] = effects;
        s->vx[r] = v[3];
        s->vy[r] = v[4];
        s->speed[r] = READ_FLOAT(b + BULLET_SPEED);
        s->angle[r] = READ_FLOAT(b + BULLET_ANGLE);
        s->timer[r] = timer;
        s->state[r] = state;
    }
}

static int g_action = 0; // the action chosen for this frame, set by choose_input

// The look-ahead's player movement for the input actually held, against where the player went.
static void check_player(long frame)
{
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    if (!player || READ_INT(player + PLAYER_STATE) != 1) return;
    float x = READ_FLOAT(player + PLAYER_X), y = READ_FLOAT(player + PLAYER_Y);
    int next_h = 0;
    for (int back = 1; back <= HORIZON[HORIZONS - 1] && next_h < HORIZONS; back++) {
        int r = (frame - back) & (RING - 1);
        if (g_player[r].frame != frame - back) break;
        // The same action must have been held from then until now.
        int r_next = (frame - back + 1) & (RING - 1);
        if (back > 1 && g_player[r_next].action != g_player[r].action) break;
        if (back != HORIZON[next_h]) continue;
        float dx, dy;
        observe_audit_player(g_player[r].action, g_player[r].x, g_player[r].y, back, &dx, &dy);
        float ex = x - (g_player[r].x + dx), ey = y - (g_player[r].y + dy);
        float err = sqrtf(ex * ex + ey * ey);
        Attack *a = &g_attacks[g_player[r].attack];
        if (_finite(err)) {
            a->move_n[next_h]++;
            a->move_sum[next_h] += err;
            if (err > a->move_max[next_h]) a->move_max[next_h] = err;
            if (err > 0.5f) a->move_over[next_h]++;
        }
        next_h++;
    }
}

static void record_player(long frame)
{
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    int r = frame & (RING - 1);
    if (!player || READ_INT(player + PLAYER_STATE) != 1) {
        g_player[r].frame = -1;
        return;
    }
    g_player[r].frame = frame;
    g_player[r].x = READ_FLOAT(player + PLAYER_X);
    g_player[r].y = READ_FLOAT(player + PLAYER_Y);
    g_player[r].action = g_action;
    g_player[r].attack = g_attack;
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

// Wanders: a new random spot every 40 to 100 frames in the lower part of the screen, moving
// towards it at full speed (a quarter of the moves focused). In a midboss's non-spell attack it
// instead stays under the midboss and shoots unfocused, so the midboss moves on to its spell card,
// which then times out (shooting while wandering didn't beat the Stage 1 midboss in time). Every
// other attack times out too and so plays in full.
static unsigned long choose_input(void)
{
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    g_action = 0;
    if (!player) return 0;
    if (g_frame >= g_target_until || g_frame < g_target_until - 200) {
        g_target_x = (float)((long)(next_random() % 341) - 170);
        g_target_y = 220.0f + (float)(next_random() % 211);
        g_target_until = g_frame + 40 + (long)(next_random() % 61);
        g_focus = next_random() % 4 == 0; // a quarter of the moves focused, to check that speed too
    }
    float x = READ_FLOAT(player + PLAYER_X), y = READ_FLOAT(player + PLAYER_Y);
    unsigned long input = 0;
    Attack *a = g_attack >= 0 ? &g_attacks[g_attack] : NULL;
    int shoot = a && a->boss == 1 && !a->spell && !dialogue_running() && g_boss;
    if (shoot) {
        g_target_x = READ_FLOAT(g_boss + ENEMY_X);
        g_focus = 0;
    }
    if (g_target_x < x - 3.0f) input |= 0x40;
    if (g_target_x > x + 3.0f) input |= 0x80;
    if (g_target_y < y - 3.0f) input |= 0x10;
    if (g_target_y > y + 3.0f) input |= 0x20;
    if (g_focus) input |= 0x8;
    // The look-ahead's action for these keys (observe_audit_player).
    int h = (input & 0x40) ? -1 : (input & 0x80) ? 1 : 0, v = (input & 0x10) ? -1 : (input & 0x20) ? 1 : 0;
    static const int ACTION[3][3] = {{5, 1, 6}, {3, 0, 4}, {7, 2, 8}}; // [v + 1][h + 1]
    g_action = ACTION[v + 1][h + 1] + (g_focus ? 9 : 0);
    if (shoot) input |= 0x1;
    return input;
}

static void write_report(void);

static unsigned long g_input = 0; // the input chosen for the current frame

unsigned long audit_frame(long stage, long frame, unsigned long input)
{
    (void)input;
    if (!g_slots || frame <= 0) return 0;
    if (frame != g_frame || stage != g_stage) {
        if (stage != g_stage) {
            for (int r = 0; r < RING; r++) g_player[r].frame = -1;
        }
        track_attack(stage, frame);
        g_frame = frame;
        g_stage = stage;
        check_bullets(stage, frame);
        check_player(frame);
        survey_frame();
        // One input per game frame, so the movement check knows what was held in it.
        g_input = choose_input();
        record_player(frame);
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
    if (g_slots && g_attack >= 0) write_report();
    g_attack = -1; // the hit-test wrapper only calls through from now on
}

// Non-finite numbers would make the report invalid JSON: they are written as -1e30.
static double fin(double v)
{
    return _finite(v) ? v : -1e30;
}

static void write_report(void)
{
    char tmp[MAX_PATH + 8];
    _snprintf(tmp, sizeof(tmp) - 1, "%s.tmp", g_path);
    tmp[sizeof(tmp) - 1] = 0;
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "{\"frames\": %lu, \"untracked\": %lu, \"path_skips\": %lu, \"group_overflow\": %d,\n",
            g_frames, g_untracked, g_path_skips, g_group_overflow);
    fprintf(f, "\"horizons\": [");
    for (int k = 0; k < HORIZONS; k++) fprintf(f, "%s%d", k ? ", " : "", HORIZON[k]);
    fprintf(f, "],\n\"attacks\": [\n");
    for (int i = 0; i < g_attack_count; i++) {
        const Attack *a = &g_attacks[i];
        fprintf(f, "{\"stage\": %ld, \"start\": %ld, \"end\": %ld, \"frames\": %lu, \"boss\": %d, \"phase\": %d, "
                   "\"spell\": %d, \"bullets\": %lu, \"bullet_frames\": %lu, \"timer_resets\": %lu, \"nonfinite\": %lu, "
                   "\"move\": [",
                a->stage, a->start, a->end, a->frames, a->boss, a->phase, a->spell, a->bullets, a->bullet_frames,
                a->timer_resets, a->nonfinite);
        for (int k = 0; k < HORIZONS; k++) {
            fprintf(f, "%s[%lu, %.6g, %.6g, %lu]", k ? ", " : "", a->move_n[k], a->move_sum[k], a->move_max[k],
                    a->move_over[k]);
        }
        fprintf(f, "], \"effects\": {");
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
                   "\"box_w\": [%g, %g], \"box_h\": [%g, %g], \"excluded\": %lu, \"hits\": [",
                a->grown_frames, fin(a->grow_factor_max), fin(a->player_radius_min), fin(a->player_radius_max),
                fin(a->box_w_min), fin(a->box_w_max), fin(a->box_h_min), fin(a->box_h_max), a->excluded);
        for (int k = 0; k < SHAPE_KINDS; k++) {
            fprintf(f, "%s[%lu, %lu, %lu, %lu]", k ? ", " : "", a->tests[k], a->both[k], a->game_only[k],
                    a->ours_only[k]);
        }
        fprintf(f, "]}%s\n", i + 1 < g_attack_count ? "," : "");
    }
    fprintf(f, "],\n\"groups\": [\n");
    for (int i = 0; i < g_group_count; i++) {
        const Group *g = &g_groups[i];
        fprintf(f, "[%d, %lu, %d, %lu, %.6g, %.6g, %lu, %lu, [%.6g, %ld, %ld, %d, %lu, %.6g, %.6g, %.6g, %.6g]]%s\n",
                g->attack, g->mask, HORIZON[g->horizon], g->n, fin(g->sum), fin(g->max), g->over_half, g->over_two,
                fin(g->w_err), g->w_frame, g->w_timer, g->w_state, g->w_effects, fin(g->w_vx), fin(g->w_vy),
                fin(g->w_speed), fin(g->w_angle),
                i + 1 < g_group_count ? "," : "");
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
    fprintf(f, "]}\n");
    fclose(f);
    if (MoveFileExA(tmp, g_path, MOVEFILE_REPLACE_EXISTING)) g_reports++;
}
