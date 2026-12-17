// The network that decides, inside the game. See ai.c.

#ifndef AI_H
#define AI_H

#include "observe.h"
#include "shared.h"

// Returns 0 if there isn't enough memory. hidden is the size of each hidden layer; bullets and
// flags (OBS_*) choose what the AI sees.
int ai_init(int hidden, int bullets, unsigned flags);

// Builds what the AI sees, runs the networks, stores the step, and returns the keys to press.
unsigned long ai_step(int section, long section_frames, long episode, int policy);

// The shared step buffer (layout in shared.h). A full buffer starts over at the next ai_step,
// unless the caller waits for new weights and calls ai_buffer_reset first.
StepsHeader *ai_steps(void);
int ai_buffer_full(void);
void ai_buffer_reset(void);
// Adds a frame's reward to the latest step, the one whose action is being held.
void ai_add_reward(float reward);
// Marks the latest step as the last of its episode (END_*), with the value of the state reached
// for a cut-off.
void ai_end_episode(int end, float end_value);
// The value network's estimate for the state now, without storing a step.
float ai_value_now(int section, long section_frames);
// Loads both networks from a weight block (native/net.h layout). Returns 0 if it doesn't match.
int ai_load_weights(const void *block);

// Seeds the AI's own random numbers (action sampling). Each game copy should use its own.
void ai_seed(unsigned int seed);

int ai_input_count(void);
const ObsLayout *ai_layout(void);

// The inputs of the latest step, and the positions they were built from.
const float *ai_last_inputs(ObsInfo *info);

#endif
