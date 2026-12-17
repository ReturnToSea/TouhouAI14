// The network that decides, inside the game. See ai.c.

#ifndef AI_H
#define AI_H

#include "observe.h"

// Returns 0 if there isn't enough memory. hidden is the size of each hidden layer; bullets and
// flags (OBS_*) choose what the AI sees.
int ai_init(int hidden, int bullets, unsigned flags);

// Builds what the AI sees, runs the networks, stores the step, and returns the keys to press.
unsigned long ai_step(int section, long section_frames);

// Seeds the AI's own random numbers (action sampling). Each game copy should use its own.
void ai_seed(unsigned int seed);

int ai_input_count(void);
const ObsLayout *ai_layout(void);

// The inputs of the latest step, and the positions they were built from.
const float *ai_last_inputs(ObsInfo *info);

#endif
