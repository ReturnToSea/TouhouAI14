// Runs the hook's networks on inputs from a file, for tools/train/check_net.py.
//
//   net_test WEIGHTS INPUTS UNIFORMS OUT
//
// WEIGHTS is a weight block (see net.h). INPUTS holds N input vectors of floats, UNIFORMS N floats
// from 0 to 1. For each vector, OUT gets the policy outputs, the value, the sampled action (as a
// float) and its log probability.

#include <stdio.h>
#include <stdlib.h>

#include "net.h"

static void *read_file(const char *path, long *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *data = malloc(*size);
    if (data && fread(data, 1, *size, f) != (size_t)*size) {
        free(data);
        data = NULL;
    }
    fclose(f);
    return data;
}

int main(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr, "usage: net_test WEIGHTS INPUTS UNIFORMS OUT\n");
        return 2;
    }
    long weights_size, inputs_size, uniforms_size;
    unsigned char *block = read_file(argv[1], &weights_size);
    float *inputs = read_file(argv[2], &inputs_size);
    float *uniforms = read_file(argv[3], &uniforms_size);
    if (!block || !inputs || !uniforms || weights_size < NET_HEADER_BYTES) {
        fprintf(stderr, "could not read the input files\n");
        return 1;
    }
    const NetHeader *h = (const NetHeader *)block;
    if (h->magic != NET_MAGIC || h->layout != NET_LAYOUT) {
        fprintf(stderr, "not a weight block of layout %d\n", NET_LAYOUT);
        return 1;
    }
    size_t expected = NET_HEADER_BYTES + sizeof(float) * (net_float_count(h->inputs, h->hidden, h->actions) +
                                                         net_float_count(h->inputs, h->hidden, 1));
    if ((size_t)weights_size != expected) {
        fprintf(stderr, "weight block is %ld bytes, expected %zu\n", weights_size, expected);
        return 1;
    }
    Network actor, critic;
    if (!net_create(&actor, h->inputs, h->hidden, h->actions, h->activation) ||
        !net_create(&critic, h->inputs, h->hidden, 1, h->activation)) {
        return 1;
    }
    const float *floats = (const float *)(block + NET_HEADER_BYTES);
    floats += net_load(&actor, floats);
    net_load(&critic, floats);

    long count = uniforms_size / (long)sizeof(float);
    if (inputs_size != count * (long)(h->inputs * sizeof(float))) {
        fprintf(stderr, "inputs and uniforms disagree on the number of vectors\n");
        return 1;
    }
    FILE *out = fopen(argv[4], "wb");
    float *scratch = malloc(2 * h->hidden * sizeof(float));
    float *row = malloc((h->actions + 3) * sizeof(float));
    for (long n = 0; n < count; n++) {
        const float *in = inputs + n * h->inputs;
        net_run(&actor, in, row, scratch);
        net_run(&critic, in, row + h->actions, scratch);
        float log_probability;
        int action = net_sample(row, h->actions, uniforms[n], &log_probability);
        row[h->actions + 1] = (float)action;
        row[h->actions + 2] = log_probability;
        fwrite(row, sizeof(float), h->actions + 3, out);
    }
    fclose(out);
    printf("ran %ld vectors: inputs %u, hidden %u, actions %u, activation %u\n", count, h->inputs,
           h->hidden, h->actions, h->activation);
    return 0;
}
