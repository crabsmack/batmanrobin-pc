/* hack_cpu.h - one 68000 instruction at a time (hack_cpu.c: the engine's interpreter), for hackmod.cpp.
   The caller supplies m68k_read8/16/32 and m68k_write8/16/32. */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* The engine's M68KState, field for field (hack_cpu.c checks): d0-d7, a0-a7, SR, PC, USP. */
typedef struct HackCpu {
    uint32_t d[8], a[8];
    uint16_t sr, pad_;
    uint32_t pc, usp;
} HackCpu;
extern HackCpu hack_cpu;
extern int hack_cpu_rte;   /* the interpreter's RTE flag: a part of its state (hackmod.cpp hack_state_init) */

/* Runs the instruction at hack_cpu.pc and moves pc to the next. 0: it has none (hack_cpu is as it was). */
int hack_cpu_step(void);

#ifdef __cplusplus
}
#endif
