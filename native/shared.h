// Memory shared between the hook DLL and Python. tools/pc/th14_control.py has to match this.
// Each game copy has its own block, named Local\TouhouAI14_<game pid>.

#ifndef SHARED_H
#define SHARED_H

#define SHARED_MAGIC 0x31344854 // "TH41" in memory
#define SHARED_VERSION 26

#define MODE_NORMAL 0 // the keyboard controls the game
#define MODE_AI 1     // the input field below controls the game

#define SPEED_NORMAL 0   // the game's own frame timing
#define SPEED_DRAW 1     // no frame limit, still drawing
#define SPEED_NO_DRAW 2  // no frame limit, no drawing

// Optimizations, as bits of the skip field. Each one has to keep traces identical.
#define SKIP_SOUND 0x1 // don't start sound effects
#define SKIP_RENDER_SETUP 0x2 // no per-frame graphics setup, when not drawing
#define SKIP_ANM_UPDATE 0x4   // no animation manager update. Animations then pile up
#define SKIP_GUI 0x8          // no HUD update
#define SKIP_POPUPS 0x10      // no score popup update
#define SKIP_STAGE 0x20       // no stage background update
#define SKIP_EFFECTS 0x40     // no effects update
#define SKIP_SCREEN 0x80      // no screen effect updates

#define SNAP_TAKE 1
#define SNAP_RESTORE 2

typedef struct {
    volatile unsigned long magic;
    volatile unsigned long version;
    volatile unsigned long frame; // counts up once per update, including empty loading frames
    volatile unsigned long game_frames; // counts only frames where the game really advanced
    volatile unsigned long mode;  // set by Python
    volatile unsigned long input; // set by Python, used in MODE_AI
    volatile unsigned long ping;  // set by Python
    volatile unsigned long pong;  // set by the hook to match ping, on the game's thread
    volatile unsigned long speed;      // set by Python, one of SPEED_*
    volatile unsigned long invincible; // set by Python, can be switched off again. Setup and tests only, never for recorded steps
    // Set by the hook once per frame, so Python can see what the game is doing.
    volatile long difficulty;
    volatile long character;
    volatile long shot;
    volatile long stage;
    volatile long lives;
    volatile long player_state; // -1 if there's no player
    volatile long bullets;      // -1 if there's no bullet manager
    volatile long power;
    volatile long score;
    volatile long bombs;
    volatile long game_mode;
    // Python raises restart by one to ask for a restart. The hook sets restart_done to match
    // once it has asked the game, and restart_ready once the new player can move.
    volatile unsigned long restart;
    volatile unsigned long restart_done;
    volatile unsigned long restart_ready;
    // Trace: after the next restart, seed the random numbers, play a fixed set of inputs,
    // and record trace_frames frames to a file next to the log.
    volatile unsigned long trace_frames; // Python sets this before asking for the restart
    volatile unsigned long trace_seed_a;
    volatile unsigned long trace_seed_b;
    volatile unsigned long trace_count;  // frames recorded so far
    volatile unsigned long trace_done;   // 1 once the file is written
    // Profile: Python sets profile_ms to sample the game's main thread for that long, into a
    // file next to the log.
    volatile unsigned long profile_ms;
    volatile unsigned long profile_samples;
    volatile unsigned long profile_done;
    volatile unsigned long skip; // set by Python, SKIP_* bits. Can't be turned back off.
    volatile unsigned long anm_every; // set by Python. Run animation updates every N frames
    // Set by Python, before the AI starts. ai_hidden above 0 turns the AI on.
    volatile unsigned long ai_hidden;
    volatile unsigned long ai_grid;
    volatile unsigned long ai_decisions; // set by the hook
    // Set by Python before asking for a trace. The trace then also records heap use and
    // outside activity each frame, plus which game code allocates. A measurement only.
    volatile unsigned long heap_stats;
    // Set by the hook each frame: the heap region's use, in bytes.
    volatile unsigned long region_top;
    volatile unsigned long region_touched;
    // Snapshots. Python sets snap_op (SNAP_*) and snap_slot, then raises snap_request by one.
    // The hook does it in AI mode, then sets the results and snap_done to match.
    volatile unsigned long snap_op;
    volatile unsigned long snap_slot;
    volatile unsigned long snap_request;
    volatile unsigned long snap_done;
    volatile unsigned long snap_ok;
    volatile unsigned long snap_pages;
    volatile unsigned long snap_micros;
    volatile unsigned long snap_full;
    // Snapshot test during a trace: save at trace frame snap_test_at, then after snap_test_len
    // frames restore and replay, snap_test_repeats times. Set by Python before the trace.
    volatile unsigned long snap_test_at;
    volatile unsigned long snap_test_len;
    volatile unsigned long snap_test_repeats;
    volatile unsigned long snap_test_alternate; // 1: every other restore copies everything
    // What the AI sees. Set by Python before the AI starts; 0 gives the agreed baseline.
    volatile unsigned long ai_bullets; // bullets in the list, 0 for the default 64
    volatile unsigned long ai_flags;   // OBS_* bits, see observe.h
    // The section being played (0 to 3). The hook notes the game frame it changed at.
    volatile unsigned long ai_section;
    // Debug dump: when the game frame reaches ai_dump_frame, the hook writes the AI's inputs to a
    // file next to the log, sets ai_dump_done to that frame, and holds the game there until
    // Python changes ai_dump_frame (to the next frame to dump, or 0).
    volatile unsigned long ai_dump_frame;
    volatile unsigned long ai_dump_done;
    // Episodes. Set by Python before the AI starts: ai_playthrough 1 plays Stage 1 from section 0
    // and starts each next section's episode itself (a test mode; a death starts a new episode
    // in the same section). ai_decide_every: game frames per decision, 0 for the agreed 2.
    volatile unsigned long ai_playthrough;
    volatile unsigned long ai_decide_every;
    // Set by the hook: episodes ended, the last one's end reason (END_*), and its summed reward
    // in thousandths.
    volatile unsigned long ai_episodes;
    volatile unsigned long ai_last_end;
    volatile long ai_last_return;
    // Set by the hook each frame: the game's own frame counter (-1 outside play), and 1 while a
    // boss is present.
    volatile long stage_frame;
    volatile unsigned long boss_present;
    // Setup pass: Python sets ai_setup to the copy's section plus 1 (1 to 4) along with
    // ai_playthrough, with invincibility on. The hook plays up to that section and saves slot
    // section * 4 + k at 0, 20, 40 and 60 frames into it, then switches invincibility and
    // play-through off and sets setup_done. Only the copy's own section: each snapshot is about
    // 100 MB, and a 32-bit game copy ran out of room at the ninth. Each slot's game frame and
    // power are kept here.
    volatile unsigned long ai_setup;
    volatile unsigned long setup_taken;
    volatile unsigned long setup_done;
    volatile long setup_frame[16];
    volatile long setup_power[16];
    volatile long setup_lives; // lives when the setup pass ended
    // Tests: with snap_verify set, every restore is followed by a comparison of all game memory
    // with the snapshot; snap_mismatch is the number of pages that differed (0: exact).
    volatile unsigned long snap_verify;
    volatile unsigned long snap_mismatch;
    // Snapshot test during a trace: when nonzero, each restore sets the gameplay random number,
    // to the low 16 bits on odd replays and the high 16 bits on even ones.
    volatile unsigned long snap_test_reseed;
    // Episode loop. Python sets ai_seed (0: from the process id and time), then ai_train to 1 once
    // setup_done is 1. The hook then plays episodes of the setup section without stopping: at each
    // end it restores a random one of the section's 4 snapshots, reseeds the gameplay random
    // number, warms up (section 1 only: 0 to 60 frames of random movement, not recorded) and
    // starts again. One line per episode goes to <log>.episodes.
    volatile unsigned long ai_seed;
    volatile unsigned long ai_train;
    volatile unsigned long train_frames; // episode frames played, warm-ups left out
    volatile unsigned long train_redone; // warm-ups redone because the player was hit in them
    // Set by Python: 1 makes a copy with a full step buffer wait for a newer weights update
    // before carrying on (synchronous training). Set the hook's waiting time is in sync_wait_ms.
    volatile unsigned long ai_sync;
    volatile unsigned long weights_update; // set by the hook: the update it's using
    volatile unsigned long sync_wait_ms;   // set by the hook: total time spent waiting
    // A lost Direct3D device makes the game reset it and then open the pause menu (bit 0x10 of
    // 0x4d9684), which freezes a copy. In AI mode the hook clears that bit before each frame.
    volatile unsigned long pause_blocked; // set by the hook: pauses blocked
    volatile unsigned long device_resets; // set by the hook: device resets the game was told to do
    // Set by Python, for testing: the device's next N checks report "lost, needs reset", so the
    // game runs its own full reset path. Counts down.
    volatile unsigned long test_device_reset;
    // Evaluation (tools/train/evaluate.py). ai_policy is the policy to play (POLICY_*); the episode
    // loop takes it up at the start and at each restart request. Changing ai_restart drops the
    // current episode, reseeds the episode-start random numbers from ai_seed and takes up
    // ai_policy, so every policy faces the same starts; the hook copies it to ai_restart_done.
    volatile unsigned long ai_policy;
    volatile unsigned long ai_restart;
    volatile unsigned long ai_restart_done;
    // 1: section 1 starts at the stage start (its first snapshot) with no warm-up, as a real run.
    volatile unsigned long ai_eval; // 2: evaluation with full Stage 1 runs (hook.c, train_frame)
    // Set before the AI starts: 0 reads the training weights (WEIGHTS_NAME); otherwise the block
    // WEIGHTS_NAME "_<tag>", so an evaluation copy can play a checkpoint while training goes on.
    volatile unsigned long ai_weights_tag;
    // Evaluation, fixed starts: set with the setup pass, before Python asks for a restart. The hook
    // holds still until that restart, then on its first frame sets both game random numbers from
    // ai_seed (as a trace does) and starts the setup pass there. So a seed always gives the same
    // snapshots, whichever launch or checkpoint. The setup pass then plays random moves from the
    // seed rather than the untrained network, so the snapshots don't depend on the inputs either.
    volatile unsigned long ai_fixed_start;
    // Evaluation and replays: 1 writes each death to <log>.deaths (DeathHeader below).
    volatile unsigned long ai_death_log;
    // Replay: Python writes an episode's actions (one byte per decision) to <log>.replay, sets the
    // slot and gameplay seed it started from, and raises ai_replay by one. The hook plays that
    // episode again from the snapshot (no warm-up) and sets ai_replay_done to match when it ends,
    // with ai_replay_frames its length and ai_replay_end its END_* reason.
    volatile unsigned long ai_replay;
    volatile unsigned long ai_replay_done;
    volatile unsigned long ai_replay_slot;
    volatile unsigned long ai_replay_seed;
    volatile unsigned long ai_replay_frames;
    volatile unsigned long ai_replay_end;
    // During a replay: when the episode has played ai_hold_frame frames, the hook sets
    // ai_hold_done to it and holds the game until Python changes ai_hold_frame, for a screenshot.
    volatile unsigned long ai_hold_frame;
    volatile unsigned long ai_hold_done;
    // Training (version 24): on a section 1 copy, 1 makes each episode the whole of Stage 1, from
    // the stage start to the boss beaten or a death. Sections follow on from each other as in a
    // real run, so the network meets each join from wherever its own play takes it.
    volatile unsigned long ai_full_stage;
    // Look-ahead audit (version 25; native/audit.c, tools/train/audit.py). Python sets audit_seed,
    // then audit to 1, with the player invincible and mode MODE_AI. The hook then drives the input
    // itself (wandering, shooting only in a midboss's non-spell attacks) and checks the look-ahead
    // against the game on every frame, writing <log>.audit. Never on in training or evaluation.
    volatile unsigned long audit; // 1 audit, 2 audit and record bullets (<log>.record), 3-5 speed
    volatile unsigned long audit_seed;
    volatile unsigned long audit_frames;  // game frames audited so far, set by the hook
    volatile unsigned long audit_reports; // times <log>.audit has been written, set by the hook
    // Version 26 (2026-12-21): game restarts that start whole-game episodes (they never restore a snapshot).
    volatile unsigned long train_restarts;
} SharedBlock;

#define POLICY_SAMPLE 0 // the network, sampling its action (training)
#define POLICY_GREEDY 1 // the network's most likely action
#define POLICY_RANDOM 2 // uniform over the 18 actions
#define POLICY_STILL 3  // no movement, unfocused, shooting
#define POLICY_DODGE 4  // the action whose look-ahead stays clear longest; ties to the first
#define POLICY_REPLAY 5 // the actions of a recorded episode (ai_replay)

// Step buffer, one per game copy: shared memory "Local\TouhouAI14_<pid>_steps", made by the hook
// when the AI starts. A 64-byte header, then `capacity` steps of `step_bytes` each: a StepRecord,
// then the step's inputs. tools/train/rollout.py has to match.
#define STEPS_MAGIC 0x50545354u // "TSTP"
#define STEPS_VERSION 1
#define STEPS_HEADER_BYTES 64
#define STEPS_PER_ROLLOUT 4096 // the default quota (wanted), and every copy's rollout before quotas
#define STEPS_CAPACITY 16384 // room for a fast copy's quota (wanted); 4096 until 2026-12-21
typedef struct {
    unsigned long magic, version, inputs, capacity, step_bytes, record_bytes;
    volatile unsigned long count;    // steps written so far in this rollout
    volatile unsigned long full;     // 1 while the copy waits for new weights
    volatile unsigned long update;   // the weights update these steps were collected with
    volatile float tail_value;       // value of the state after the last step, set when full
    volatile unsigned long wraps;    // times the buffer started over with no trainer waiting
    volatile unsigned long wanted;   // steps per rollout, set by the trainer (0: capacity); the copy's quota
    unsigned long reserved[4];
} StepsHeader;

typedef struct {
    long action;
    float log_probability;
    float value;
    float reward;     // summed over the frames the action was held
    long end;         // END_* (episode.h): 0 while the episode goes on
    float end_value;  // for a cut-off: the value of the state reached
    long section;
    long episode;
} StepRecord;

// Weights: one shared block for every copy, "Local\TouhouAI14_weights", made by Python. The
// native/net.h layout; Python writes the header's `update` last.
#define WEIGHTS_NAME "Local\\TouhouAI14_weights"

// Header of an inputs dump file, followed by the inputs. tools/pc/draw_inputs.py has to match.
typedef struct {
    unsigned long magic; // "TOBS"
    unsigned long version;
    long game_frame;
    unsigned long total, bullet_count, flags;
    float player_x, player_y, player_radius;
    long player, section, bullets, summary, lookahead, lasers, enemies, boss, items, grid;
} InputsDumpHeader;
#define INPUTS_DUMP_MAGIC 0x53424F54ul
#define INPUTS_DUMP_VERSION 1

// One death, written to <log>.deaths by an evaluation copy (ai_death_log). tools/train/deaths.py
// has to match. Followed by `steps` DeathSteps (oldest first, each followed by `inputs` floats),
// then `nearby` NearObjects, then `actions` bytes: every action of the episode, one per decision.
#define DEATH_MAGIC 0x48544454ul // "TDTH"
#define DEATH_VERSION 3 // 2: gaps use the game's circle test, enemies carry their contact radius
                        // 3: objects carry the bullet's state and timer
#define DEATH_WINDOW 90 // decisions kept before a death: 3 s at one decision per 2 frames
#define DEATH_MAX_ACTIONS 16384
typedef struct {
    unsigned long magic, version;
    long episode, section, slot;
    unsigned long seed; // the gameplay random number the episode started from
    long policy, warmup;
    long start_frame, death_frame; // game frames
    long episode_frames, decisions;
    long inputs, steps, nearby, actions;
    float player_x, player_y, player_radius;
    long player_state, lives;
    unsigned long weights_update;
    long lookahead, bullets, bullet_count, lasers, enemies, boss; // where each input group starts
    long reserved[4];
} DeathHeader;
typedef struct {
    long game_frame, episode_frame, action;
    float player_x, player_y;
} DeathStep;

// One object near the player, read from game memory at the moment of a death.
#define NEAR_BULLET 1
#define NEAR_LASER 2
#define NEAR_ENEMY 3
#define NEAR_BOSS 4
typedef struct {
    long type;
    float x, y;       // relative to the player
    float vx, vy;     // bullets: velocity; lasers: direction
    float size_a, size_b; // bullets: width and height; lasers: length and width; enemies: contact radius
    float gap;        // how far from touching, by the game's test (below 0: touching)
    long rank;        // bullets: place in the network's threat order (0 = first); -1 otherwise
    unsigned long flags; // bullets: the game's flags
    long id;          // bullets: slot address, to match across frames; 0 otherwise
    long state;       // bullets: the game's state (1 flying, 2 spawning), version 3 on
    long timer;       // bullets: frames since it appeared, version 3 on
} NearObject;
#define NEAR_MAX 24

// One sample of a profile. tools/pc/profile_report.py has to match this.
typedef struct {
    unsigned long instruction; // where the main thread was
    unsigned long game_caller; // the nearest address in th14.exe found up the stack
} ProfileSample;

// One frame of a trace. tools/pc/compare_traces.py has to match this.
typedef struct {
    unsigned long frame;
    unsigned long game_frame; // the game's own counter, which only advances during play
    unsigned long input;
    unsigned long rng_a;
    unsigned long rng_b;
    float player_x;
    float player_y;
    long player_state;
    long score;
    long power;
    long lives;
    long stage;
    unsigned long bullet_count;
    unsigned long bullet_hash;
    unsigned long enemy_count;
    unsigned long enemy_hash;
    unsigned long laser_count;
    unsigned long laser_hash;
    // Scanning every item slot is slow, so these only change once per second of game time.
    unsigned long item_count;
    unsigned long item_hash;
} TraceRow;

// One frame of heap measurement, recorded alongside a trace. tools/pc/heap_report.py has to
// match this. Counts are for this frame only, except live_bytes and peak_bytes.
typedef struct {
    unsigned long game_frame;
    long stage;
    unsigned long allocs; // HeapAlloc, and HeapReAlloc to a new block, from the game
    unsigned long frees;
    unsigned long alloc_bytes;
    unsigned long free_bytes;
    unsigned long live_bytes; // all the game's heaps together
    unsigned long peak_bytes; // highest live_bytes since the game started
    unsigned long textures;   // D3DX texture and surface loads
    unsigned long file_opens; // CreateFileA and CreateFileW
    unsigned long file_reads; // ReadFile
    unsigned long threads;    // CreateThread
} HeapRow;

#endif
