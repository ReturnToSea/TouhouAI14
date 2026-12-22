// The video block: Python makes it as Local\TouhouAI14_video_<pid> (tools/train/view.py has to match).

#ifndef VIDEO_H
#define VIDEO_H

#define VIDEO_MAGIC 0x56343154 // "T14V"
#define VIDEO_HEADER 4096
#define VIDEO_MAX_FRAMES 32

typedef struct {
    unsigned long magic;
    unsigned long width, height, frames; // set by Python: the picture's size and the ring's length
    volatile unsigned long on;           // set by Python
    volatile unsigned long written;      // counts up as the hook fills a frame
    volatile unsigned long read;         // counts up as Python finishes one
    volatile unsigned long dropped;      // frames lost because the ring was full
    volatile long error;                 // the last failed Direct3D call
    volatile unsigned long back_width, back_height, back_format; // set if the game's picture doesn't fit
    __declspec(align(8)) volatile LONGLONG time[VIDEO_MAX_FRAMES]; // performance counter when drawn
} VideoBlock;                                                      // the frames follow at VIDEO_HEADER, 32-bit BGRX rows

int video_wrap(void *device);

#endif
