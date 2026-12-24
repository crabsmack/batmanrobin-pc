/* hack_cpu.c - the engine's 68000 interpreter (runner/m68k_interp.c and its decoder, unmodified, compiled
 * in here) for ROM hacks (hackmod.cpp). Only its single step is used: its scheduler, cycle counts and game
 * hooks belong to the emulated runners, so what it asks of them is answered with nothing below.
 * PolyForm Noncommercial License 1.0.0, Copyright (c) 2026 Matthew Stan (the engine's).
 */
#include <stddef.h>
#include "hack_cpu.h"
#include "genesis_runtime.h"       /* before the names below: its own declarations stay as they are */

static uint8_t hack_no_ram[0x10000];
#define g_cpu (*(M68KState *)&hack_cpu)
#define g_ram hack_no_ram          /* code is never fetched from work RAM here (hackmod.cpp) */
#include "m68k_interp.c"
#include "m68k_decoder.c"
#include "m68k_cycles.c"

HackCpu hack_cpu;

/* What m68k_interp.c asks of the emulated runners. Its scheduler, cycle counts and hooks: none. */
int g_exact, g_xtrace, g_xabort, g_xrts_new;
uint32_t g_pchi, g_xclk, g_xstart, g_xend, g_xpc, g_xrts, g_xa7min;
uint64_t g_xinsn, g_native_insn_count;
uint32_t g_cycle_accumulator, g_vblank_threshold = 0xFFFFFFFFu, g_audio_cycle_counter;
int hack_cpu_rte;
int *g_rte_pending_ptr = &hack_cpu_rte;
const GameSpec g_game_spec;
void glue_check_vblank(void) { g_cycle_accumulator = 0; }
int  game_instruction_hook_site(uint32_t pc) { (void)pc; return 0; }
int  genesis_game_instruction_hook(uint32_t pc) { (void)pc; return 0; }
void x68k_slice(uint32_t pc) { (void)pc; }
void x68k_trace(uint32_t pc) { (void)pc; }
void x68k_sr_pre(void) {}
void x68k_sr_written(void) {}   /* interrupts come at the waits only (machine.cpp) */
void x68k_rte(void) {}
void x68k_divide_by_zero(uint32_t next_pc) { (void)next_pc; s_illegal_ea = 1; }   /* no trap: the step fails, loudly */
uint8_t  rom_read8(const GenesisRom *rom, uint32_t a) { return rom->read8_override(a, rom->read8_user); }
uint16_t rom_read16(const GenesisRom *rom, uint32_t a) { return (uint16_t)(rom_read8(rom, a) << 8 | rom_read8(rom, a + 1)); }
uint32_t rom_read32(const GenesisRom *rom, uint32_t a) { return (uint32_t)rom_read16(rom, a) << 16 | rom_read16(rom, a + 2); }

typedef char hack_cpu_layout[(sizeof(HackCpu) == sizeof(M68KState)
                              && offsetof(HackCpu, sr) == offsetof(M68KState, SR)
                              && offsetof(HackCpu, pc) == offsetof(M68KState, PC)
                              && offsetof(HackCpu, usp) == offsetof(M68KState, USP)) ? 1 : -1];

/* movep.w/.l: a register from or to every other byte (the engine's interpreter has none: no game it runs
   uses it; a hack may) */
static void movep(uint16_t op)
{
    const int dn = (op >> 9) & 7, n = (op & 0x40) ? 4 : 2;
    uint32_t at = hack_cpu.a[op & 7] + (uint32_t)(int32_t)(int16_t)m68k_read16(hack_cpu.pc + 2u);
    if (op & 0x80) {
        for (int i = n - 1; i >= 0; i--, at += 2) m68k_write8(at, (uint8_t)(hack_cpu.d[dn] >> (8 * i)));
    } else {
        uint32_t v = 0;
        for (int i = 0; i < n; i++, at += 2) v = v << 8 | m68k_read8(at);
        hack_cpu.d[dn] = n == 4 ? v : (hack_cpu.d[dn] & 0xFFFF0000u) | v;
    }
    hack_cpu.pc += 4;
}

int hack_cpu_step(void)
{
    s_xmode = 2;   /* exact, untimed: the divides as the reference does them (docs/NOTES.md) */
    const uint16_t op = m68k_read16(hack_cpu.pc);
    if ((op & 0xF138u) == 0x0108u) { movep(op); return 1; }
    return m68k_interp_step() == M68KI_OK;
}
