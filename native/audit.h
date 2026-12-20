// Look-ahead audit: see audit.c and docs/notes/audit.md.

#ifndef AUDIT_H
#define AUDIT_H

// Starts (or restarts) an audit writing <log_path>.audit, and installs the hit-test wrapper the
// first time. Returns 0 if it can't (memory, or the game's code isn't as expected). With record, also
// writes <log_path>.record: whole bullets and their next 30 frames (audit.c, "Recorder").
// mode: 1 audit, 2 audit and record, 3 to 5 speed (audit.c, "Speed mode").
int audit_start(const char *log_path, unsigned long seed, int mode);
// Once per input update while auditing: checks the frame if it's a new one, and returns the input
// to use.
unsigned long audit_frame(long stage, long frame, unsigned long input);
unsigned long audit_frames(void);
// How many times the report has been written, so Python can wait for the final one.
unsigned long audit_reports(void);
// Writes the report. The audit can be started again afterwards.
void audit_stop(void);

#endif
