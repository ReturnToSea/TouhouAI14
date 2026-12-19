// Rewards and episode ends, from game memory. See docs/notes/design.md, sections 3 and 4.

#ifndef EPISODE_H
#define EPISODE_H

// The four Stage 1 sections.
#define SECTION_OPENING 0
#define SECTION_MIDBOSS 1
#define SECTION_SECOND 2
#define SECTION_BOSS 3

// Why an episode ended.
#define END_NONE 0
#define END_DEATH 1       // terminal
#define END_CUTOFF 2      // section 1-3 over: a cut-off, learning uses the value estimate
#define END_BOSS_DONE 3   // the boss left after its last phase: terminal

// Things that happened on a frame, as bits, for the reward log.
#define EVENT_PHASE_BEATEN 0x1
#define EVENT_PHASE_TIMEOUT 0x2
#define EVENT_BOSS_ARRIVED 0x4
#define EVENT_BOSS_LEFT 0x8
#define EVENT_DAMAGE_MASKED 0x10 // the damage counters were ignored this frame
#define EVENT_SECOND_LIMIT 0x20  // section 3 hit its safety limit without the boss dialogue starting

typedef struct {
    float damage, survival, death, power, phase, clear;
} RewardParts;

typedef struct {
    long game_frame;
    long section;
    long events;
    long end;
    long raw_damage; // the counters' sum, before masking
    RewardParts parts;
} RewardFrame;

// Starts an episode in `section` at the current game state.
void episode_start(int section);

// Called once for each game frame that advanced, while an episode runs. Fills `out` with this
// frame's rewards and events, and returns END_* (END_NONE while it continues).
int episode_frame(long game_frame, RewardFrame *out);

float reward_total(const RewardParts *p);

// For the test mode that plays the stage straight through: whether the next section's episode
// should start now, after `section` ended. Sets *next.
int episode_next_ready(int section, long game_frame, int *next);

// 1 while a dialogue is running (the GUI's dialogue runner, [0x4db550]+0x194, is set).
int episode_dialogue(void);
// The death penalty of a section (0 to 3), as episode_frame gives it.
float episode_death_penalty(int section);

#endif
