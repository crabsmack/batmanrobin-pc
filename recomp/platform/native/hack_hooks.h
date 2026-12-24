/* hack_hooks.h - the enhancements of the routines a ROM hack has interpreted (hack_hooks.cpp). */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* An enhancement tied to a point of the game's 68000 code, not to our C of the routine around it: run just
   before the instruction at `at` executes, with the CPU's registers in hack_cpu (hack_cpu.h). `entry`:
   the routine whose C carries the same enhancement; `what`: its name for the player. Hooks with the same name
   work together: a patch that changes one's instruction drops them all. */
struct HackHook {
    uint32_t at, entry;
    const char *what;
    void (*run)(void);
};
extern const HackHook k_hack_hooks[];
extern const size_t k_hack_hooks_n;
void hack_hooks_state_init(void);   /* what the hooks remember, into the savestates (hack_state_init) */
