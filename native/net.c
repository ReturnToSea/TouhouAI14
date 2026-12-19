// The policy and value networks. See net.h.

#include <malloc.h>
#include <math.h>
#include <string.h>

#include "net.h"

static float *aligned_floats(size_t count)
{
    return (float *)_aligned_malloc(count * sizeof(float), 32);
}

int net_create(Network *net, int inputs, int hidden, int outputs, int activation)
{
    net->inputs = inputs;
    net->hidden = hidden;
    net->outputs = outputs;
    net->activation = activation;
    net->weights_1 = aligned_floats((size_t)inputs * hidden);
    net->bias_1 = aligned_floats(hidden);
    net->weights_2 = aligned_floats((size_t)hidden * hidden);
    net->bias_2 = aligned_floats(hidden);
    net->weights_3 = aligned_floats((size_t)hidden * outputs);
    net->bias_3 = aligned_floats(outputs);
    return net->weights_1 && net->bias_1 && net->weights_2 && net->bias_2 && net->weights_3 &&
           net->bias_3;
}

size_t net_float_count(int inputs, int hidden, int outputs)
{
    return (size_t)inputs * hidden + hidden + (size_t)hidden * hidden + hidden +
           (size_t)hidden * outputs + outputs;
}

static const float *take(float *to, const float *from, size_t count)
{
    memcpy(to, from, count * sizeof(float));
    return from + count;
}

size_t net_load(Network *net, const float *floats)
{
    const float *p = floats;
    p = take(net->weights_1, p, (size_t)net->inputs * net->hidden);
    p = take(net->bias_1, p, net->hidden);
    p = take(net->weights_2, p, (size_t)net->hidden * net->hidden);
    p = take(net->bias_2, p, net->hidden);
    p = take(net->weights_3, p, (size_t)net->hidden * net->outputs);
    p = take(net->bias_3, p, net->outputs);
    return (size_t)(p - floats);
}

// tanh as a rational function (the coefficients the Eigen library uses), at most 4e-7 from true
// tanh across all inputs (measured in float32). The C library's tanhf halved the frame rate.
static float fast_tanh(float x)
{
    x = x > 7.90531110763549805f ? 7.90531110763549805f : (x < -7.90531110763549805f ? -7.90531110763549805f : x);
    float x2 = x * x;
    float p = -2.76076847742355e-16f;
    p = p * x2 + 2.00018790482477e-13f;
    p = p * x2 + -8.60467152213735e-11f;
    p = p * x2 + 5.12229709037114e-08f;
    p = p * x2 + 1.48572235717979e-05f;
    p = p * x2 + 6.37261928875436e-04f;
    p = p * x2 + 4.89352455891786e-03f;
    p = p * x;
    float q = 1.19825839466702e-06f;
    q = q * x2 + 1.18534705686654e-04f;
    q = q * x2 + 2.26843463243900e-03f;
    q = q * x2 + 4.89352518554385e-03f;
    return p / q;
}

static void dense(const float *weights, const float *bias, const float *in, int in_count, float *out,
                  int out_count, int activation)
{
    for (int o = 0; o < out_count; o++) {
        const float *row = weights + (size_t)o * in_count;
        float sum = bias[o];
        for (int i = 0; i < in_count; i++) {
            sum += row[i] * in[i];
        }
        out[o] = sum;
    }
    // A separate loop with no branches, so the compiler can do 8 at a time.
    if (activation == NET_ACTIVATION_TANH) {
        for (int o = 0; o < out_count; o++) {
            out[o] = fast_tanh(out[o]);
        }
    } else if (activation == NET_ACTIVATION_RELU) {
        for (int o = 0; o < out_count; o++) {
            out[o] = out[o] > 0.0f ? out[o] : 0.0f;
        }
    }
}

void net_run(const Network *net, const float *inputs, float *outputs, float *scratch)
{
    float *a = scratch, *b = scratch + net->hidden;
    dense(net->weights_1, net->bias_1, inputs, net->inputs, a, net->hidden, net->activation);
    dense(net->weights_2, net->bias_2, a, net->hidden, b, net->hidden, net->activation);
    dense(net->weights_3, net->bias_3, b, net->hidden, outputs, net->outputs, -1);
}

int net_sample(const float *logits, int count, float uniform, float *log_probability)
{
    float best = logits[0];
    for (int i = 1; i < count; i++) {
        if (logits[i] > best) {
            best = logits[i];
        }
    }
    float probabilities[64];
    float total = 0.0f;
    for (int i = 0; i < count; i++) {
        probabilities[i] = expf(logits[i] - best);
        total += probabilities[i];
    }
    float pick = uniform * total;
    // Never an action whose probability rounded to 0: rounding can leave pick just above 0 after
    // the last subtraction, or uniform can be exactly 0.
    int action = 0;
    for (int i = count - 1; i >= 0; i--) {
        if (probabilities[i] > 0.0f) {
            action = i;
            break;
        }
    }
    for (int i = 0; i < count; i++) {
        if (probabilities[i] <= 0.0f) {
            continue;
        }
        pick -= probabilities[i];
        if (pick <= 0.0f) {
            action = i;
            break;
        }
    }
    // log softmax, written this way so it stays accurate for unlikely actions.
    *log_probability = (logits[action] - best) - logf(total);
    return action;
}
