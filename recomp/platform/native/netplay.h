/* netplay.h - online play (phase 7: docs/phases/P7-online.md): netplay.cpp's entry points and the
 * runner's hooks it drives (runner.cpp). A tick is one host frame of the session machine
 * (nm_set_play(1), nm_run_frame); tick t is host frame t+1. */
#pragma once

#include <stdint.h>
#include <string>
#include <vector>

/* ---- netplay.cpp ---- */
bool        netplay_arg(int argc, char **argv, int *i);   /* --netplay lan|ice ... (consumes its value) */
bool        netplay_enabled(void);
const char *netplay_version(void);                        /* NP_VERSION: both seats must share it */
void        netplay_print_json(void);
/* the session: frames = 0 played (a window; ends when it closes), else the harness (headless, paced at
   the NTSC rate, the seat's pads from its script column; ends after `frames` ticks agreed by every seat) */
[[noreturn]] void netplay_run(uint64_t frames);

/* ---- runner.cpp: the runner's side ---- */
uint16_t main_local_pad(uint64_t frame, int col);   /* this seat's pad for host frame `frame` (1-based) */
void     main_np_tick(const uint16_t pads[2], int replay);   /* one tick: the pads, the frame, its sound,
                                                                 (live, played) its picture */
uint64_t main_np_digest(uint64_t parts[3]);         /* the canonical digest now (P7-online.md Definitions) */
void     main_np_slip(double us);                   /* the scheduler held a frame (played: the present clocks) */
void     main_np_write_rows(uint64_t ticks);        /* the final rows of ticks 0..ticks-1 to their files */
void     main_np_log_mark(uint32_t tick);           /* the session's input log where tick `tick` begins ... */
void     main_np_log_back(uint32_t tick);           /* ... and back there (a rollback loaded tick's state) */
int      main_pad_type(int port);                   /* settings.ini [input.pN] pad_type (sealed online) */
void     main_set_pad_types(int t1, int t2);
