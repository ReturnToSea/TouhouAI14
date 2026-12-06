// The network that decides each game frame. See ai.c.

#ifndef AI_H
#define AI_H

// Returns 0 if there isn't enough memory. hidden is the size of each hidden layer.
int ai_init(int hidden, int use_grid);

// Builds inputs from game memory, runs the networks, stores the step, and returns the keys.
unsigned long ai_step(void);

#endif
