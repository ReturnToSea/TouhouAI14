// The AI's decisions: builds what it sees (observe.c), runs the networks (net.c), picks an action
// with its own random numbers, and stores the step for learning. Weights are random until
// training sends real ones. Doesn't touch the game's random numbers.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <malloc.h>
#include <math.h>
#include <string.h>

#include "ai.h"
#include "net.h"
#include "observe.h"

#define ACTIONS 18 // 9 directions, focused or not
#define ROLLOUT_STEPS 2048

// One stored step, for learning later. Followed by the inputs.
typedef struct {
    int action;
    float log_probability;
    float value;
    float reward;
} StepHeader;

static Network g_actor, g_critic;
static ObsLayout g_layout;
static unsigned g_flags = 0;
static BYTE *g_rollout = NULL;
static size_t g_step_size = 0;
static unsigned long g_rollout_index = 0;
static float *g_last_inputs = NULL;
static ObsInfo g_last_info;
static int g_last_action = 0;
static unsigned int g_random_state = 0x9E3779B9u;
static float *g_scratch = NULL;

// The AI's own random numbers. The game's must stay untouched, or gameplay would change.
static unsigned int next_random(void)
{
    unsigned int x = g_random_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_random_state = x;
    return x;
}

static float random_unit(void)
{
    return (float)(next_random() >> 8) * (1.0f / 16777216.0f);
}

static void fill_weights(float *weights, size_t count, float scale)
{
    for (size_t i = 0; i < count; i++) {
        weights[i] = (random_unit() * 2.0f - 1.0f) * scale;
    }
}

// Random weights, until training sends real ones.
static int network_create(Network *net, int inputs, int hidden, int outputs)
{
    if (!net_create(net, inputs, hidden, outputs, NET_ACTIVATION_TANH)) {
        return 0;
    }
    fill_weights(net->weights_1, (size_t)inputs * hidden, 1.0f / sqrtf((float)inputs));
    fill_weights(net->bias_1, hidden, 0.01f);
    fill_weights(net->weights_2, (size_t)hidden * hidden, 1.0f / sqrtf((float)hidden));
    fill_weights(net->bias_2, hidden, 0.01f);
    fill_weights(net->weights_3, (size_t)hidden * outputs, 0.01f);
    fill_weights(net->bias_3, outputs, 0.01f);
    return 1;
}

int ai_init(int hidden, int bullets, unsigned flags)
{
    g_flags = flags;
    observe_layout(bullets, flags, &g_layout);
    if (!network_create(&g_actor, g_layout.total, hidden, ACTIONS) ||
        !network_create(&g_critic, g_layout.total, hidden, 1)) {
        return 0;
    }
    g_scratch = (float *)_aligned_malloc(2 * (size_t)hidden * sizeof(float), 32);
    g_step_size = sizeof(StepHeader) + (size_t)g_layout.total * sizeof(float);
    g_rollout = (BYTE *)VirtualAlloc(NULL, g_step_size * ROLLOUT_STEPS, MEM_COMMIT | MEM_RESERVE,
                                     PAGE_READWRITE);
    return g_scratch && g_rollout;
}

int ai_input_count(void)
{
    return g_layout.total;
}

const ObsLayout *ai_layout(void)
{
    return &g_layout;
}

void ai_seed(unsigned int seed)
{
    g_random_state = seed ? seed : 0x9E3779B9u;
}

const float *ai_last_inputs(ObsInfo *info)
{
    if (info) *info = g_last_info;
    return g_last_inputs;
}

unsigned long ai_step(int section, long section_frames)
{
    static const unsigned long DIRECTIONS[9] = {0, 0x10, 0x20, 0x40, 0x80, 0x50, 0x90, 0x60, 0xA0};

    BYTE *step = g_rollout + g_step_size * g_rollout_index;
    StepHeader *header = (StepHeader *)step;
    float *inputs = (float *)(step + sizeof(StepHeader));
    float logits[ACTIONS];

    ObsContext context = {section, section_frames, g_last_action >= 9};
    observe_build(&g_layout, g_flags, &context, inputs, &g_last_info);
    g_last_inputs = inputs;
    net_run(&g_actor, inputs, logits, g_scratch);
    net_run(&g_critic, inputs, &header->value, g_scratch);
    header->action = net_sample(logits, ACTIONS, random_unit(), &header->log_probability);
    header->reward = 0.0f;
    g_last_action = header->action;

    g_rollout_index = (g_rollout_index + 1) % ROLLOUT_STEPS;

    int direction = header->action % 9;
    int focused = header->action >= 9;
    return 0x1 | DIRECTIONS[direction] | (focused ? 0x8 : 0);
}
