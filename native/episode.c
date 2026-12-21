// Rewards and episode ends, from game memory. See docs/notes/design.md, sections 3 and 4, and
// docs/notes/th14-map.md for the addresses. Reads only.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>

#include "episode.h"

#define ADDR_PLAYER_PTR 0x4DB67C
#define ADDR_ENEMY_MANAGER_PTR 0x4DB544
#define ADDR_POWER 0x4F5858
#define ADDR_GUI_PTR 0x4DB550
#define GUI_DIALOGUE 0x194 // the running dialogue script, or 0 (th14-map.md, "Dialogue")
#define PLAYER_STATE 0x684
#define MANAGER_DAMAGE_A 0x24 // damage to all enemies in the last enemy update, zeroed each update
#define MANAGER_DAMAGE_B 0x28
#define MANAGER_BOSS 0x5C
#define ENEMY_TIMER 0x14B0
#define ENEMY_HP 0x5164
#define ENEMY_SPELL_MODE 0x517C
#define ENEMY_INVULNERABLE 0x51E0
#define ENEMY_FLAGS 0x5244
#define ENEMY_PHASES 0x525C
#define ADDR_STAGE 0x4F58A4 // the stage being played, 1 to 6
#define FLAG_TIMED_OUT 0x1000000

// Agreed starting sizes (design.md, section 3).
#define DAMAGE_SCALE (1.0f / 100.0f)
#define SURVIVAL_PER_FRAME 0.01f
#define POWER_PER_UNIT 0.02f
#define PHASE_BASE 5.0f
#define PHASE_SPEED 10.0f
#define SPELL_TIMEOUT 3.0f
#define BOSS_BEATEN 20.0f
static const float DEATH[4] = {-34.0f, -200.0f, -34.0f, -200.0f}; // by kind of section

// Phases from the whole-game audit (audit-v3-full20): Stage 5's boss has 7, Stage 6's 10. Split
// into parts of about equal time limits: Stage 5 phases 0-3 and 4-6; Stage 6 0-3, 4-7 and 8-9 (its
// last two spell cards are the longest).
const SectionInfo SECTIONS[SECTION_COUNT] = {
    {1, SECTION_OPENING, 0, -1}, {1, SECTION_MIDBOSS, 0, -1}, {1, SECTION_SECOND, 0, -1}, {1, SECTION_BOSS, 0, -1},
    {2, SECTION_OPENING, 0, -1}, {2, SECTION_MIDBOSS, 0, -1}, {2, SECTION_SECOND, 0, -1}, {2, SECTION_BOSS, 0, -1},
    {3, SECTION_OPENING, 0, -1}, {3, SECTION_MIDBOSS, 0, -1}, {3, SECTION_SECOND, 0, -1}, {3, SECTION_BOSS, 0, -1},
    {4, SECTION_OPENING, 0, -1}, {4, SECTION_MIDBOSS, 0, -1}, {4, SECTION_SECOND, 0, -1}, {4, SECTION_BOSS, 0, -1},
    {5, SECTION_OPENING, 0, -1}, {5, SECTION_MIDBOSS, 0, -1}, {5, SECTION_SECOND, 0, -1},
    {5, SECTION_BOSS, 0, 3}, {5, SECTION_BOSS, 4, -1},
    {6, SECTION_OPENING, 0, -1}, {6, SECTION_MIDBOSS, 0, -1}, {6, SECTION_SECOND, 0, -1},
    {6, SECTION_BOSS, 0, 3}, {6, SECTION_BOSS, 4, 7}, {6, SECTION_BOSS, 8, -1},
};

static int kind_of(int section)
{
    return (section >= 0 && section < SECTION_COUNT) ? SECTIONS[section].kind : SECTION_OPENING;
}
// Section 3 (the second stretch) ends when the boss dialogue starts. The stage clock waits for the
// midboss, so the stretch has the same length whenever the midboss leaves (1,561 frames, one run).
// SECOND_LIMIT is only a safety net in case no dialogue comes: the midboss leaves by about frame
// 5,500 at the latest, so the dialogue should start by about 7,100.
#define SECOND_LIMIT 8000L
// Later stages are longer (the whole-game check of 2026-12-21 passed frame 8,000 in Stages 3-5 before
// the dialogue), so there the net counts frames into the section instead.
#define SECOND_LIMIT_FRAMES 12000L
// The boss section's snapshots wait for this frame as well as the first phase, as before, so the
// boss section's starts are unchanged.
#define SECOND_CUTOFF 5400L

#define READ_INT(a) (*(volatile LONG *)(a))
#define READ_PTR(a) (*(BYTE *volatile *)(a))

typedef struct {
    BYTE *boss;
    int active; // a phase is running
    long index, threshold, limit, timer, spell;
} Phase;

static int g_section = 0;
static long g_last_power = 0;
static long g_last_state = 1;
static BYTE *g_last_boss = NULL;
static Phase g_phase;
static int g_last_phase_beaten = 0;
static int g_phase_count = 0; // phases ended since the boss or midboss arrived
static long g_section_frames = 0; // frames since this episode started

int episode_phase_count(void)
{
    return g_phase_count;
}

static void read_phase(BYTE *boss, Phase *p)
{
    memset(p, 0, sizeof(*p));
    p->boss = boss;
    p->index = -1;
    if (!boss) return;
    for (int i = 0; i < 8; i++) {
        const LONG *entry = (const LONG *)(boss + ENEMY_PHASES + i * 16);
        if (entry[0] >= 0) {
            p->active = 1;
            p->index = i;
            p->threshold = entry[0];
            p->limit = entry[1];
            break;
        }
    }
    p->timer = READ_INT(boss + ENEMY_TIMER);
    p->spell = READ_INT(boss + ENEMY_SPELL_MODE) & 1;
}

static int dialogue_running(void)
{
    BYTE *gui = READ_PTR(ADDR_GUI_PTR);
    return gui && READ_PTR(gui + GUI_DIALOGUE) != NULL;
}

int episode_dialogue(void)
{
    return dialogue_running();
}

static BYTE *current_boss(void)
{
    BYTE *manager = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    return manager ? READ_PTR(manager + MANAGER_BOSS) : NULL;
}

void episode_start(int section)
{
    g_section = section;
    g_last_power = READ_INT(ADDR_POWER);
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    g_last_state = player ? READ_INT(player + PLAYER_STATE) : 1;
    g_last_boss = current_boss();
    read_phase(g_last_boss, &g_phase);
    g_last_phase_beaten = 0;
    // The hook's count isn't in game memory, so a start restored from a snapshot sets it here.
    g_section_frames = 0;
    g_phase_count = (section >= 0 && section < SECTION_COUNT && SECTIONS[section].kind == SECTION_BOSS)
                        ? SECTIONS[section].first_phase : 0;
}

float episode_death_penalty(int section)
{
    return DEATH[kind_of(section)];
}

float reward_total(const RewardParts *p)
{
    return p->damage + p->survival + p->death + p->power + p->phase + p->clear;
}

int episode_frame(long game_frame, RewardFrame *out)
{
    memset(out, 0, sizeof(*out));
    out->game_frame = game_frame;
    out->section = g_section;
    RewardParts *r = &out->parts;
    BYTE *manager = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    BYTE *boss = current_boss();
    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    Phase now;
    read_phase(boss, &now);

    // Damage, ignored while the boss can't lose HP: invulnerable, or between phases.
    long damage = manager ? READ_INT(manager + MANAGER_DAMAGE_A) + READ_INT(manager + MANAGER_DAMAGE_B) : 0;
    out->raw_damage = damage;
    if (boss && (READ_INT(boss + ENEMY_INVULNERABLE) > 0 || !now.active)) {
        out->events |= EVENT_DAMAGE_MASKED;
    } else {
        r->damage = (float)damage * DAMAGE_SCALE;
    }

    int kind = kind_of(g_section);
    if (kind == SECTION_OPENING || kind == SECTION_SECOND) {
        r->survival = SURVIVAL_PER_FRAME;
    }

    long power = READ_INT(ADDR_POWER);
    if (power > g_last_power) {
        r->power = (float)(power - g_last_power) * POWER_PER_UNIT;
    }
    g_last_power = power;

    // A phase ended: the boss left, its active phase entry changed, or its timer went back down.
    if (g_phase.active && (boss != g_phase.boss || now.index != g_phase.index ||
                           now.threshold != g_phase.threshold || now.timer < g_phase.timer)) {
        // With the boss gone its flags can't be read: a phase that ran to its time limit timed out
        // (a midboss leaves on the frame its last phase times out, which paid "beaten" before).
        int timed_out = boss == g_phase.boss ? (READ_INT(boss + ENEMY_FLAGS) & FLAG_TIMED_OUT) != 0
                                             : (g_phase.limit > 0 && g_phase.timer >= g_phase.limit - 1);
        if (timed_out) {
            out->events |= EVENT_PHASE_TIMEOUT;
            if (g_phase.spell) r->phase = SPELL_TIMEOUT;
            g_last_phase_beaten = 0;
        } else {
            out->events |= EVENT_PHASE_BEATEN;
            float left = g_phase.limit > 0 ? (float)(g_phase.limit - g_phase.timer) / (float)g_phase.limit : 0.0f;
            if (left < 0.0f) left = 0.0f;
            r->phase = PHASE_BASE + PHASE_SPEED * left;
            g_last_phase_beaten = 1;
        }
        g_phase_count++;
    }
    if (boss && !g_last_boss) {
        out->events |= EVENT_BOSS_ARRIVED;
        g_phase_count = 0;
    }
    if (!boss && g_last_boss) out->events |= EVENT_BOSS_LEFT;

    long state = player ? READ_INT(player + PLAYER_STATE) : 1;
    int end = END_NONE;
    if (state == 4 && g_last_state != 4) {
        r->death = DEATH[kind];
        end = END_DEATH;
    } else if (kind == SECTION_OPENING && boss) {
        end = END_CUTOFF;
    } else if (kind == SECTION_MIDBOSS && !boss && g_last_boss) {
        end = END_CUTOFF;
    } else if (kind == SECTION_SECOND &&
               (dialogue_running() || (SECTIONS[g_section].stage == 1 ? game_frame >= SECOND_LIMIT
                                                                     : g_section_frames >= SECOND_LIMIT_FRAMES))) {
        if (!dialogue_running()) out->events |= EVENT_SECOND_LIMIT;
        end = END_CUTOFF;
    } else if (kind == SECTION_BOSS && !boss && g_last_boss) {
        if (g_last_phase_beaten) r->clear = BOSS_BEATEN;
        end = END_BOSS_DONE;
    } else if (kind == SECTION_BOSS && SECTIONS[g_section].last_phase >= 0 &&
               g_phase_count > SECTIONS[g_section].last_phase) {
        // A part of a split boss fight: over when its last phase ends (the next part's snapshots
        // start at the next phase).
        end = END_CUTOFF;
    }
    g_last_state = state;
    // A death on the frame the boss leaves keeps the old boss, so the section end shows next frame
    // (a full run plays on after a death, and lost the section end before).
    if (!(end == END_DEATH && !boss)) {
        g_last_boss = boss;
    }
    g_phase = now;
    g_section_frames++;
    out->end = end;
    return end;
}

int episode_next_ready(int section, long game_frame, int *next)
{
    BYTE *boss = current_boss();
    Phase p;
    read_phase(boss, &p);
    if (section < 0 || section >= SECTION_COUNT) {
        *next = -1;
        return 0;
    }
    const SectionInfo *s = &SECTIONS[section];
    *next = section + 1 < SECTION_COUNT ? section + 1 : -1;
    switch (s->kind) {
    case SECTION_OPENING: return boss != NULL;
    case SECTION_MIDBOSS: return boss == NULL;
    // The boss section starts once the dialogue is over and the first phase is running. Stage 1
    // keeps its frame rule, so its starts are unchanged.
    case SECTION_SECOND:
        if (s->stage == 1) return game_frame >= SECOND_CUTOFF && boss && p.active;
        return boss && p.active && !dialogue_running();
    default:
        // The next part of a split boss fight: once its first phase is running.
        if (s->last_phase >= 0) return boss && p.active;
        // After the stage boss: the next stage's opening, once that stage is being played.
        if (*next < 0) return 0;
        return READ_INT(ADDR_STAGE) == SECTIONS[*next].stage && !boss;
    }
}
