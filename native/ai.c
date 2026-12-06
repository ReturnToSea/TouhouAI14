// A small network that makes a decision each game frame, running on the CPU inside the game.
// For now, its weights are random, because this measures speed. See docs/notes/plan.md.
//
// Reads game memory, and doesn't touch the game's random numbers.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <malloc.h>
#include <math.h>
#include <string.h>

#include "ai.h"

// Game addresses, for th14.exe v1.00b. See docs/notes/th14-map.md.
#define ADDR_PLAYER_PTR 0x4DB67C
#define ADDR_BULLET_MANAGER_PTR 0x4DB530
#define ADDR_ENEMY_MANAGER_PTR 0x4DB544
#define ADDR_LASER_MANAGER_PTR 0x4DB664
#define ADDR_ITEM_MANAGER_PTR 0x4DB660
#define ADDR_POWER 0x4F5858
#define ADDR_LIVES 0x4F5864

#define PLAYER_X 0x5E0
#define PLAYER_Y 0x5E4
#define PLAYER_STATE 0x684
#define BULLET_LIST 0x80
#define BULLET_DATA 0xBC0   // x, y, z, vx, vy, vz
#define BULLET_RADIUS 0xBE0
#define ENEMY_LIST 0xD0
#define ENEMY_X 0x1234
#define ENEMY_Y 0x1238
#define ENEMY_HP 0x5164
#define LASER_LIST 0x18
#define LASER_NEXT 0x8
#define LASER_X 0x54
#define LASER_Y 0x58
#define LASER_ANGLE 0x6C
#define LASER_LENGTH 0x70
#define LASER_WIDTH 0x74
#define ITEM_ARRAY 0x14
#define ITEM_COUNT 4696
#define ITEM_SIZE 0xC18
#define ITEM_X 0xBAC
#define ITEM_Y 0xBB0
#define ITEM_STATE 0xBF0

// Input layout.
#define SCALARS 6
#define BULLETS_KEPT 64
#define BULLET_FEATURES 5
#define ENEMIES_KEPT 8
#define ENEMY_FEATURES 3
#define LASERS_KEPT 8
#define LASER_FEATURES 5
#define ITEMS_KEPT 8
#define ITEM_FEATURES 2
#define LIST_INPUTS                                                             \
    (SCALARS + BULLETS_KEPT * BULLET_FEATURES + ENEMIES_KEPT * ENEMY_FEATURES + \
     LASERS_KEPT * LASER_FEATURES + ITEMS_KEPT * ITEM_FEATURES)
#define GRID_SIZE 24
#define GRID_CELL 16.0f
#define GRID_INPUTS (GRID_SIZE * GRID_SIZE)
#define MAX_INPUTS (LIST_INPUTS + GRID_INPUTS)
#define ACTIONS 18 // 9 directions, focused or not
#define ROLLOUT_STEPS 2048
#define ITEM_SCAN_INTERVAL 8
#define MAX_BULLETS 2048
#define POSITION_SCALE (1.0f / 200.0f)
#define MAX_LIST_LENGTH 5000

#define READ_INT(address) (*(volatile LONG *)(address))
#define READ_FLOAT(address) (*(volatile float *)(address))
#define READ_PTR(address) (*(BYTE *volatile *)(address))

typedef struct {
    int inputs, hidden, outputs;
    float *weights_1, *bias_1; // inputs -> hidden
    float *weights_2, *bias_2; // hidden -> hidden
    float *weights_3, *bias_3; // hidden -> outputs
} Network;

// One stored step, for learning later. Followed by the inputs.
typedef struct {
    int action;
    float log_probability;
    float value;
    float reward;
} StepHeader;

static Network g_actor, g_critic;
static BYTE *g_rollout = NULL;
static size_t g_step_size = 0;
static unsigned long g_rollout_index = 0;
static int g_inputs = 0;
static int g_use_grid = 0;
static unsigned int g_random_state = 0x9E3779B9u;
static float *g_hidden_a = NULL, *g_hidden_b = NULL;
static float g_item_inputs[ITEMS_KEPT * ITEM_FEATURES];
static unsigned long g_item_counter = 0;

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

static float *aligned_floats(size_t count)
{
    return (float *)_aligned_malloc(count * sizeof(float), 32);
}

static void fill_weights(float *weights, size_t count, float scale)
{
    for (size_t i = 0; i < count; i++) {
        weights[i] = (random_unit() * 2.0f - 1.0f) * scale;
    }
}

static int network_create(Network *net, int inputs, int hidden, int outputs)
{
    net->inputs = inputs;
    net->hidden = hidden;
    net->outputs = outputs;
    net->weights_1 = aligned_floats((size_t)inputs * hidden);
    net->bias_1 = aligned_floats(hidden);
    net->weights_2 = aligned_floats((size_t)hidden * hidden);
    net->bias_2 = aligned_floats(hidden);
    net->weights_3 = aligned_floats((size_t)hidden * outputs);
    net->bias_3 = aligned_floats(outputs);
    if (!net->weights_1 || !net->bias_1 || !net->weights_2 || !net->bias_2 || !net->weights_3 ||
        !net->bias_3) {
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

static void dense_tanh(const float *weights, const float *bias, const float *in, int in_count,
                       float *out, int out_count)
{
    for (int o = 0; o < out_count; o++) {
        const float *row = weights + (size_t)o * in_count;
        float sum = bias[o];
        for (int i = 0; i < in_count; i++) {
            sum += row[i] * in[i];
        }
        // A cheap, smooth stand-in for tanh, with the same shape and the same kind of cost
        // as the fast approximation a real version would use.
        float clipped = sum > 3.0f ? 3.0f : (sum < -3.0f ? -3.0f : sum);
        out[o] = clipped * (27.0f + clipped * clipped) / (27.0f + 9.0f * clipped * clipped);
    }
}

static void network_run(const Network *net, const float *inputs, float *outputs)
{
    dense_tanh(net->weights_1, net->bias_1, inputs, net->inputs, g_hidden_a, net->hidden);
    dense_tanh(net->weights_2, net->bias_2, g_hidden_a, net->hidden, g_hidden_b, net->hidden);
    for (int o = 0; o < net->outputs; o++) {
        const float *row = net->weights_3 + (size_t)o * net->hidden;
        float sum = net->bias_3[o];
        for (int i = 0; i < net->hidden; i++) {
            sum += row[i] * g_hidden_b[i];
        }
        outputs[o] = sum;
    }
}

int ai_init(int hidden, int use_grid)
{
    g_use_grid = use_grid;
    g_inputs = LIST_INPUTS + (use_grid ? GRID_INPUTS : 0);
    if (!network_create(&g_actor, g_inputs, hidden, ACTIONS) ||
        !network_create(&g_critic, g_inputs, hidden, 1)) {
        return 0;
    }
    g_hidden_a = aligned_floats(hidden);
    g_hidden_b = aligned_floats(hidden);
    g_step_size = sizeof(StepHeader) + (size_t)g_inputs * sizeof(float);
    g_rollout = (BYTE *)VirtualAlloc(NULL, g_step_size * ROLLOUT_STEPS, MEM_COMMIT | MEM_RESERVE,
                                     PAGE_READWRITE);
    memset(g_item_inputs, 0, sizeof(g_item_inputs));
    return g_hidden_a && g_hidden_b && g_rollout;
}

// Keeps the count closest entries at the front of the arrays, using a partial quickselect.
static void select_nearest(float *distances, int *indices, int total, int keep)
{
    int low = 0, high = total - 1;
    while (low < high) {
        float pivot = distances[(low + high) / 2];
        int i = low, j = high;
        while (i <= j) {
            while (distances[i] < pivot) i++;
            while (distances[j] > pivot) j--;
            if (i <= j) {
                float d = distances[i];
                int n = indices[i];
                distances[i] = distances[j];
                indices[i] = indices[j];
                distances[j] = d;
                indices[j] = n;
                i++;
                j--;
            }
        }
        if (keep - 1 <= j) {
            high = j;
        } else if (keep - 1 >= i) {
            low = i;
        } else {
            return;
        }
    }
}

static void build_bullets(float *out, float *grid, float player_x, float player_y)
{
    static float data[MAX_BULLETS][5];
    static float distances[MAX_BULLETS];
    static int indices[MAX_BULLETS];

    int count = 0;
    BYTE *manager = READ_PTR(ADDR_BULLET_MANAGER_PTR);
    BYTE *node = manager ? READ_PTR(manager + BULLET_LIST) : NULL;
    while (node && count < MAX_BULLETS) {
        BYTE *bullet = READ_PTR(node);
        if (bullet) {
            const float *values = (const float *)(bullet + BULLET_DATA);
            float dx = values[0] - player_x;
            float dy = values[1] - player_y;
            float *row = data[count];
            row[0] = dx * POSITION_SCALE;
            row[1] = dy * POSITION_SCALE;
            row[2] = values[3] * 0.25f;
            row[3] = values[4] * 0.25f;
            row[4] = READ_FLOAT(bullet + BULLET_RADIUS) * 0.125f;
            distances[count] = dx * dx + dy * dy;
            indices[count] = count;
            if (grid) {
                int cell_x = (int)floorf(dx / GRID_CELL) + GRID_SIZE / 2;
                int cell_y = (int)floorf(dy / GRID_CELL) + GRID_SIZE / 2;
                if (cell_x >= 0 && cell_x < GRID_SIZE && cell_y >= 0 && cell_y < GRID_SIZE) {
                    grid[cell_y * GRID_SIZE + cell_x] += 0.25f;
                }
            }
            count++;
        }
        node = READ_PTR(node + 4);
    }

    int keep = count < BULLETS_KEPT ? count : BULLETS_KEPT;
    if (count > BULLETS_KEPT) {
        select_nearest(distances, indices, count, BULLETS_KEPT);
    }
    for (int i = 0; i < keep; i++) {
        memcpy(out + i * BULLET_FEATURES, data[indices[i]], BULLET_FEATURES * sizeof(float));
    }
}

static void build_enemies(float *out, float player_x, float player_y)
{
    int kept = 0, count = 0;
    BYTE *manager = READ_PTR(ADDR_ENEMY_MANAGER_PTR);
    BYTE *node = manager ? READ_PTR(manager + ENEMY_LIST) : NULL;
    while (node && kept < ENEMIES_KEPT && count < MAX_LIST_LENGTH) {
        BYTE *enemy = READ_PTR(node);
        if (enemy) {
            float *row = out + kept * ENEMY_FEATURES;
            row[0] = (READ_FLOAT(enemy + ENEMY_X) - player_x) * POSITION_SCALE;
            row[1] = (READ_FLOAT(enemy + ENEMY_Y) - player_y) * POSITION_SCALE;
            row[2] = (float)READ_INT(enemy + ENEMY_HP) * 0.0001f;
            kept++;
        }
        count++;
        node = READ_PTR(node + 4);
    }
}

static void build_lasers(float *out, float player_x, float player_y)
{
    int kept = 0, count = 0;
    BYTE *manager = READ_PTR(ADDR_LASER_MANAGER_PTR);
    BYTE *laser = manager ? READ_PTR(manager + LASER_LIST) : NULL;
    while (laser && kept < LASERS_KEPT && count < MAX_LIST_LENGTH) {
        float *row = out + kept * LASER_FEATURES;
        row[0] = (READ_FLOAT(laser + LASER_X) - player_x) * POSITION_SCALE;
        row[1] = (READ_FLOAT(laser + LASER_Y) - player_y) * POSITION_SCALE;
        row[2] = READ_FLOAT(laser + LASER_ANGLE) * 0.3183f;
        row[3] = READ_FLOAT(laser + LASER_LENGTH) * 0.005f;
        row[4] = READ_FLOAT(laser + LASER_WIDTH) * 0.05f;
        kept++;
        count++;
        laser = READ_PTR(laser + LASER_NEXT);
    }
}

// Scanning every slot is expensive, so this only refreshes every few frames.
static void build_items(float player_x, float player_y)
{
    memset(g_item_inputs, 0, sizeof(g_item_inputs));
    BYTE *manager = READ_PTR(ADDR_ITEM_MANAGER_PTR);
    if (!manager) {
        return;
    }
    BYTE *slot = manager + ITEM_ARRAY;
    int kept = 0;
    for (int i = 0; i < ITEM_COUNT && kept < ITEMS_KEPT; i++, slot += ITEM_SIZE) {
        if (READ_INT(slot + ITEM_STATE) != 0) {
            g_item_inputs[kept * ITEM_FEATURES] = (READ_FLOAT(slot + ITEM_X) - player_x) * POSITION_SCALE;
            g_item_inputs[kept * ITEM_FEATURES + 1] = (READ_FLOAT(slot + ITEM_Y) - player_y) * POSITION_SCALE;
            kept++;
        }
    }
}

static void build_inputs(float *inputs)
{
    memset(inputs, 0, (size_t)g_inputs * sizeof(float));

    BYTE *player = READ_PTR(ADDR_PLAYER_PTR);
    float x = player ? READ_FLOAT(player + PLAYER_X) : 0.0f;
    float y = player ? READ_FLOAT(player + PLAYER_Y) : 0.0f;

    float *cursor = inputs;
    cursor[0] = x * POSITION_SCALE;
    cursor[1] = y * POSITION_SCALE;
    cursor[2] = player ? (float)READ_INT(player + PLAYER_STATE) * 0.25f : -1.0f;
    cursor[3] = (float)READ_INT(ADDR_POWER) * 0.0025f;
    cursor[4] = (float)READ_INT(ADDR_LIVES) * 0.125f;
    cursor[5] = 1.0f;
    cursor += SCALARS;

    float *grid = g_use_grid ? inputs + LIST_INPUTS : NULL;
    build_bullets(cursor, grid, x, y);
    cursor += BULLETS_KEPT * BULLET_FEATURES;

    build_enemies(cursor, x, y);
    cursor += ENEMIES_KEPT * ENEMY_FEATURES;

    build_lasers(cursor, x, y);
    cursor += LASERS_KEPT * LASER_FEATURES;

    if (g_item_counter++ % ITEM_SCAN_INTERVAL == 0) {
        build_items(x, y);
    }
    memcpy(cursor, g_item_inputs, sizeof(g_item_inputs));
}

// Samples an action from the outputs, and returns the log of its probability.
static int sample_action(const float *logits, float *log_probability)
{
    float best = logits[0];
    for (int i = 1; i < ACTIONS; i++) {
        if (logits[i] > best) {
            best = logits[i];
        }
    }
    float probabilities[ACTIONS];
    float total = 0.0f;
    for (int i = 0; i < ACTIONS; i++) {
        probabilities[i] = expf(logits[i] - best);
        total += probabilities[i];
    }
    float pick = random_unit() * total;
    int action = ACTIONS - 1;
    for (int i = 0; i < ACTIONS; i++) {
        pick -= probabilities[i];
        if (pick <= 0.0f) {
            action = i;
            break;
        }
    }
    *log_probability = logf(probabilities[action] / total);
    return action;
}

unsigned long ai_step(void)
{
    static const unsigned long DIRECTIONS[9] = {0, 0x10, 0x20, 0x40, 0x80, 0x50, 0x90, 0x60, 0xA0};

    BYTE *step = g_rollout + g_step_size * g_rollout_index;
    StepHeader *header = (StepHeader *)step;
    float *inputs = (float *)(step + sizeof(StepHeader));
    float logits[ACTIONS];

    build_inputs(inputs);
    network_run(&g_actor, inputs, logits);
    network_run(&g_critic, inputs, &header->value);
    header->action = sample_action(logits, &header->log_probability);
    header->reward = 0.0f;

    g_rollout_index = (g_rollout_index + 1) % ROLLOUT_STEPS;

    int direction = header->action % 9;
    int focused = header->action >= 9;
    return 0x1 | DIRECTIONS[direction] | (focused ? 0x8 : 0);
}
