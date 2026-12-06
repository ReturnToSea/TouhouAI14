// Memory shared between the hook DLL and Python. tools/pc/th14_control.py has to match this.
// Each game copy has its own block, named Local\TouhouAI14_<game pid>.

#ifndef SHARED_H
#define SHARED_H

#define SHARED_MAGIC 0x31344854 // "TH41" in memory
#define SHARED_VERSION 1

#define MODE_NORMAL 0 // the keyboard controls the game
#define MODE_AI 1     // the input field below controls the game

typedef struct {
    volatile unsigned long magic;
    volatile unsigned long version;
    volatile unsigned long frame; // counts up once per game frame
    volatile unsigned long mode;  // set by Python
    volatile unsigned long input; // set by Python, used in MODE_AI
    volatile unsigned long ping;  // set by Python
    volatile unsigned long pong;  // set by the hook to match ping, on the game's thread
} SharedBlock;

#endif
