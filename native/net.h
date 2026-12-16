// The policy and value networks, run on the CPU inside each game copy. tools/train/net.py
// defines the same networks in PyTorch; tools/train/check_net.py checks that both agree.

#ifndef NET_H
#define NET_H

#include <stddef.h>

#define NET_ACTIVATION_TANH 0
#define NET_ACTIVATION_RELU 1

// Weight block layout, shared with tools/train/net.py. All values little-endian, 4 bytes each.
// A 64-byte header, then the actor's layers, then the critic's, each layer's weights in
// PyTorch's nn.Linear order (one row of `inputs` values per output), followed by its biases.
#define NET_MAGIC 0x54454E54u // "TNET"
#define NET_LAYOUT 1
#define NET_HEADER_BYTES 64

typedef struct {
    unsigned int magic, layout, activation, inputs, hidden, actions, update;
    unsigned int reserved[9];
} NetHeader;

typedef struct {
    int inputs, hidden, outputs, activation;
    float *weights_1, *bias_1; // inputs -> hidden
    float *weights_2, *bias_2; // hidden -> hidden
    float *weights_3, *bias_3; // hidden -> outputs
} Network;

// Returns 0 if there isn't enough memory.
int net_create(Network *net, int inputs, int hidden, int outputs, int activation);

// Floats one network takes in a weight block.
size_t net_float_count(int inputs, int hidden, int outputs);

// Copies weights in from a block, starting at `floats`. Returns the floats read.
size_t net_load(Network *net, const float *floats);

// Runs the network. `scratch` needs room for 2 * hidden floats.
void net_run(const Network *net, const float *inputs, float *outputs, float *scratch);

// Picks an action from the policy outputs using `uniform` (0 to 1), from the caller's own
// random numbers. Returns the action and sets the log of its probability.
int net_sample(const float *logits, int count, float uniform, float *log_probability);

#endif
