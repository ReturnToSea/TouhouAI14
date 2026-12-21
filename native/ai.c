// The AI's decisions: builds what it sees (observe.c), runs the networks (net.c), picks an action
// with its own random numbers, and stores the step for learning. Weights are random until
// training sends real ones. Doesn't touch the game's random numbers.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ai.h"
#include "net.h"
#include "observe.h"

#define ACTIONS 18 // 9 directions, focused or not

static Network g_actor, g_critic;
static ObsLayout g_layout;
static unsigned g_flags = 0;
static StepsHeader *g_steps = NULL; // the shared step buffer
static size_t g_step_size = 0;
static float *g_value_inputs = NULL; // inputs built only for a value estimate, not stored
static float *g_last_inputs = NULL;
static ObsInfo g_last_info;
static int g_last_action = 0;
static unsigned int g_random_state = 0x9E3779B9u;
static float *g_scratch = NULL;
static const unsigned char *g_replay = NULL; // POLICY_REPLAY: the recorded actions
static long g_replay_count = 0, g_replay_next = 0;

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
    g_value_inputs = (float *)_aligned_malloc((size_t)g_layout.total * sizeof(float), 32);
    g_step_size = sizeof(StepRecord) + (size_t)g_layout.total * sizeof(float);
    // The step buffer is shared memory, named after the process, for Python to read.
    char name[64];
    _snprintf(name, sizeof(name) - 1, "Local\\TouhouAI14_%lu_steps", GetCurrentProcessId());
    name[sizeof(name) - 1] = 0;
    DWORD bytes = (DWORD)(STEPS_HEADER_BYTES + g_step_size * STEPS_CAPACITY);
    HANDLE mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, bytes, name);
    g_steps = mapping ? (StepsHeader *)MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, bytes) : NULL;
    if (!g_scratch || !g_value_inputs || !g_steps) {
        return 0;
    }
    memset(g_steps, 0, STEPS_HEADER_BYTES);
    g_steps->inputs = (unsigned long)g_layout.total;
    g_steps->capacity = STEPS_CAPACITY;
    g_steps->wanted = STEPS_PER_ROLLOUT;
    g_steps->step_bytes = (unsigned long)g_step_size;
    g_steps->record_bytes = sizeof(StepRecord);
    g_steps->version = STEPS_VERSION;
    g_steps->magic = STEPS_MAGIC; // last, so a reader never sees a half-made header
    return 1;
}

static StepRecord *step_at(unsigned long index)
{
    return (StepRecord *)((BYTE *)g_steps + STEPS_HEADER_BYTES + g_step_size * index);
}

int ai_buffer_full(void)
{
    unsigned long wanted = g_steps->wanted;
    return g_steps->count >= (wanted && wanted < g_steps->capacity ? wanted : g_steps->capacity);
}

void ai_buffer_reset(void)
{
    g_steps->count = 0;
}

StepsHeader *ai_steps(void)
{
    return g_steps;
}

void ai_add_reward(float reward)
{
    if (g_steps->count > 0) {
        step_at(g_steps->count - 1)->reward += reward;
    }
}

void ai_end_episode(int end, float end_value)
{
    if (g_steps->count > 0) {
        StepRecord *step = step_at(g_steps->count - 1);
        step->end = end;
        step->end_value = end_value;
    }
}

float ai_value_now(int section, long section_frames)
{
    ObsContext context = {section, section_frames, g_last_action >= 9};
    ObsInfo info;
    float value;
    observe_build(&g_layout, g_flags, &context, g_value_inputs, &info);
    net_run(&g_critic, g_value_inputs, &value, g_scratch);
    return value;
}

int ai_load_weights(const void *block)
{
    const NetHeader *h = (const NetHeader *)block;
    if (h->magic != NET_MAGIC || h->layout != NET_LAYOUT || (int)h->inputs != g_layout.total ||
        (int)h->hidden != g_actor.hidden || (int)h->actions != ACTIONS) {
        return 0;
    }
    const float *floats = (const float *)((const BYTE *)block + NET_HEADER_BYTES);
    floats += net_load(&g_actor, floats);
    net_load(&g_critic, floats);
    g_actor.activation = g_critic.activation = (int)h->activation;
    return 1;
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

// The action a policy other than sampling picks. log_probability is left at 0 for these.
static int pick_action(int policy, const float *logits, const float *inputs)
{
    int best = 0;
    if (policy == POLICY_GREEDY) {
        for (int a = 1; a < ACTIONS; a++) {
            if (logits[a] > logits[best]) best = a;
        }
    } else if (policy == POLICY_RANDOM) {
        best = (int)(random_unit() * ACTIONS);
        if (best >= ACTIONS) best = ACTIONS - 1;
    } else if (policy == POLICY_DODGE) {
        // The look-ahead: for each action, the first frame holding it would touch something, as a
        // fraction of the horizon (1 = nothing). Ties go to the lowest action: staying still first.
        const float *ahead = inputs + g_layout.lookahead;
        for (int a = 1; a < ACTIONS; a++) {
            if (ahead[a] > ahead[best]) best = a;
        }
    }
    return best; // POLICY_STILL: action 0
}

unsigned long ai_step(int section, long section_frames, long episode, int policy)
{
    static const unsigned long DIRECTIONS[9] = {0, 0x10, 0x20, 0x40, 0x80, 0x50, 0x90, 0x60, 0xA0};

    if (ai_buffer_full()) {
        g_steps->count = 0; // no trainer waiting: start over (tests only)
        g_steps->wraps++;
    }
    StepRecord *header = step_at(g_steps->count);
    float *inputs = (float *)((BYTE *)header + sizeof(StepRecord));
    float logits[ACTIONS];

    ObsContext context = {section, section_frames, g_last_action >= 9};
    observe_build(&g_layout, g_flags, &context, inputs, &g_last_info);
    g_last_inputs = inputs;
    net_run(&g_actor, inputs, logits, g_scratch);
    net_run(&g_critic, inputs, &header->value, g_scratch);
    if (policy == POLICY_SAMPLE) {
        header->action = net_sample(logits, ACTIONS, random_unit(), &header->log_probability);
    } else if (policy == POLICY_REPLAY) {
        // Past the end of the recording: stand still.
        header->action = g_replay_next < g_replay_count ? g_replay[g_replay_next] % ACTIONS : 0;
        g_replay_next++;
        header->log_probability = 0.0f;
    } else {
        header->action = pick_action(policy, logits, inputs);
        header->log_probability = 0.0f;
    }
    header->reward = 0.0f;
    header->end = 0;
    header->end_value = 0.0f;
    header->section = section;
    header->episode = episode;
    g_last_action = header->action;
    g_steps->count++;

    int direction = header->action % 9;
    int focused = header->action >= 9;
    return 0x1 | DIRECTIONS[direction] | (focused ? 0x8 : 0);
}

void ai_reset_history(void)
{
    g_last_action = 0;
    observe_reset();
}

int ai_last_action(void)
{
    return g_last_action;
}

unsigned ai_flags(void)
{
    return g_flags;
}

void ai_set_replay(const unsigned char *actions, long count)
{
    g_replay = actions;
    g_replay_count = count;
    g_replay_next = 0;
}
