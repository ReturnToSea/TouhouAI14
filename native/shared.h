// Memory shared between the hook DLL and Python. tools/pc/th14_control.py has to match this.
// Each game copy has its own block, named Local\TouhouAI14_<game pid>.

#ifndef SHARED_H
#define SHARED_H

#define SHARED_MAGIC 0x31344854 // "TH41" in memory
#define SHARED_VERSION 2

#define MODE_NORMAL 0 // the keyboard controls the game
#define MODE_AI 1     // the input field below controls the game

#define SPEED_NORMAL 0   // the game's own frame timing
#define SPEED_DRAW 1     // no frame limit, still drawing
#define SPEED_NO_DRAW 2  // no frame limit, no drawing

typedef struct {
    volatile unsigned long magic;
    volatile unsigned long version;
    volatile unsigned long frame; // counts up once per game frame
    volatile unsigned long mode;  // set by Python
    volatile unsigned long input; // set by Python, used in MODE_AI
    volatile unsigned long ping;  // set by Python
    volatile unsigned long pong;  // set by the hook to match ping, on the game's thread
    volatile unsigned long speed;      // set by Python, one of SPEED_*
    volatile unsigned long invincible; // set by Python. For testing only, never for training
    // Set by the hook once per frame, so Python can see what the game is doing.
    volatile long difficulty;
    volatile long character;
    volatile long shot;
    volatile long stage;
    volatile long lives;
    volatile long player_state; // -1 if there's no player
    volatile long bullets;      // -1 if there's no bullet manager
} SharedBlock;

#endif
