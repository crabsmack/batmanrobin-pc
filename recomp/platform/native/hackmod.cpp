/* hackmod.cpp - a ROM hack on the native machine. The port is the game's code as C, so a patch that
 * changes or adds 68000 code has nothing to run on; with a patch loaded, the 68000 code runs in an
 * interpreter instead (the engine's, m68k_interp.c, one instruction at a time: hack_cpu.c), on the same
 * machine, memory and stack as the C. Without one, none of this runs.
 *
 * Who runs what: a routine stays our C, enhancements included, when the patch changes none of the bytes
 * its C stands for (hack_funcs.inc, tools/hack_ranges.py); the rest, and the code the patch adds, is
 * interpreted. An interpreted routine's own enhancements come back at points of its code (hack_hooks.cpp).
 * The one thing C cannot promise a hack: a C caller passes only the registers the original routine reads,
 * and the patch's code may read others. `tools/hackcheck.py --patch` looks for that (a hack played with
 * everything interpreted and with the C must be the same game), and BR_HACK_C is the way around it:
 *   BR_HACK_C=all (default)   every routine the patch leaves alone is C
 *             enhanced        only those with an enhancement
 *             none            none: everything is interpreted (the hooks still run)
 *             hooked          all, but the routines with hooks are interpreted (the hooks' check)
 *
 * How the two meet: flow.cpp's dispatcher asks here first (Host.interp). The interpreter runs until
 *   - the next instruction is a function C keeps: dk::jump there (a jsr has already pushed its return
 *     address; the C's RTS comes back to it through the dispatcher, which asks here again);
 *   - an RTS or an interrupt's RTE: the flow runtime's own (the return may be a token C waits for);
 *   - RAM code (the H-int raster): dk::jump, as from C.
 * A loop that waits for an interrupt (the same branch back with the same registers, nothing written and
 * no hardware read since) gets it there, as the C's IRQ_WAIT does.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "dk_mem.h"
#include "runtime/dk_flow_rt.h"
#include "native_machine.h"
#include "hackmod.h"
#include "hack_cpu.h"
#include "hack_hooks.h"
#include "crc32_fast.h"
#include "state.h"

using dk::flow::g_regs;
namespace dk { extern uint32_t g_fn_current; }   /* flow.cpp: the function running, for a fatal message */

#include "hack_funcs.inc"   /* k_ranges, k_entries */

static const uint32_t CART = 0x200000u;
enum { M_C = 1, M_ENTRY = 2, M_HOOK = 4 };   /* s_map, per word: C has it; an entry (nm_entry); a hook's point */
static std::vector<uint8_t> s_map;
static int s_on;
static size_t s_rom_size;
static unsigned s_kept, s_hooks;
static uint64_t s_insns, s_runs, s_to_c, s_waits, s_plant, s_hook_runs;

static std::string s_patch, s_name;

int hack_active(void) { return s_on; }
int hack_ui(void)
{
    static const int on = [] { const char *e = getenv("BR_HACK_UI"); return e && *e == '1'; }();
    return on;
}
void hack_select(const std::string &patch) { s_patch = patch; }
std::string hack_name(void) { return s_on ? s_name : ""; }

/* IPS: records of a 24-bit offset and a 16-bit length (0: a run, its length and byte). "EOF" can also
   be an offset ($454F46), so it ends the patch only where the file ends (or before a truncation long).
   "", or why the patch cannot be played (a sentence for the player). */
static std::string apply_ips(const std::string &path, uint8_t *rom, size_t cap, size_t *rom_size, std::string *name)
{
    std::vector<uint8_t> p;
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return "That file can't be opened.";
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        p.insert(p.end(), buf, buf + n);
        if (p.size() > 0x1000000u) break;
    }
    fclose(f);
    auto starts = [&](const char *m) { return p.size() >= strlen(m) && !memcmp(p.data(), m, strlen(m)); };
    if (starts("PK\x03\x04") || starts("7z\xBC\xAF") || starts("Rar!"))
        return "That's an archive. Extract it first, then choose the .ips file inside.";
    if (starts("BPS1") || starts("UPS1") || starts("\xD6\xC3\xC4"))
        return "That's a patch in another format (BPS, UPS or xdelta). Only .ips patches work so far.";
    if (!starts("PATCH") || p.size() > 0x1000000u)
        return "That isn't an .ips patch. Choose the hack's patch file, not a ROM with the hack already in it.";
    const char *const cut = "That patch is damaged: it ends in the middle. Try downloading it again.";
    size_t i = 5, records = 0;
    for (;;) {
        if (i + 3 > p.size()) return cut;
        size_t left = p.size() - (i + 3);
        if (!memcmp(&p[i], "EOF", 3) && (left == 0 || left == 3)) break;
        if (i + 5 > p.size()) return cut;
        size_t at = (size_t)p[i] << 16 | (size_t)p[i + 1] << 8 | p[i + 2], len = (size_t)p[i + 3] << 8 | p[i + 4];
        i += 5;
        const bool run = !len;
        if (run) {
            if (i + 3 > p.size()) return cut;
            len = (size_t)p[i] << 8 | p[i + 1];
            i += 2;
        }
        if (i + (run ? 1 : len) > p.size()) return cut;
        if (at + len > cap) return "That hack makes the ROM bigger than 4 MB, which isn't supported.";
        if (run) memset(rom + at, p[i], len);
        else memcpy(rom + at, &p[i], len);
        i += run ? 1 : len;
        if (at + len > *rom_size) *rom_size = at + len;
        records++;
    }
    if (!records) return "That patch is empty.";
    if (name) {
        char crc[32];
        snprintf(crc, sizeof crc, " (CRC-32 %08X)", (unsigned)(crc32_fast_update(0xFFFFFFFFu, p.data(), p.size()) ^ 0xFFFFFFFFu));
        size_t cut_at = path.find_last_of("/\\");
        *name = (cut_at == std::string::npos ? path : path.substr(cut_at + 1)) + crc;
    }
    return "";
}

/* ---- who runs what ---- */

/* the routine's C stands for nothing the patch changed */
static bool untouched(size_t k, const uint8_t *rom, const uint8_t *cart)
{
    for (unsigned i = k_entries[k].first; i < k_entries[k].first + (unsigned)k_entries[k].count; i++)
        if (memcmp(rom + k_ranges[i][0], cart + k_ranges[i][0], k_ranges[i][1] - k_ranges[i][0])) return false;
    return true;
}

/* a hook's instruction, and those of the hooks it works with, are the cartridge's */
static bool hook_there(const HackHook &h, const uint8_t *rom, const uint8_t *cart)
{
    for (size_t i = 0; i < k_hack_hooks_n; i++)
        if (!strcmp(k_hack_hooks[i].what, h.what) && memcmp(rom + k_hack_hooks[i].at, cart + k_hack_hooks[i].at, 2)) return false;
    return true;
}

/* what a player loses with an interpreted routine: its hooks that are gone, or (none written) its kinds */
static void lost_with(size_t k, const uint8_t *rom, const uint8_t *cart, std::vector<std::string> *out)
{
    enum { K_PLACE = 1, K_DRAW = 2, K_HUD = 4, K_OPTION = 8, K_SOUND = 16 };   /* tools/hack_ranges.py KINDS */
    static const struct { int bit; const char *what; } kinds[] = {
        { K_PLACE, "16:9: some things may appear or vanish inside the picture" },
        { K_DRAW, "16:9, high frame rate and unlimited sprites: some things may be drawn wrong" },
        { K_HUD, "16:9: part of the status display may be out of place" },
        { K_OPTION, "Gameplay options: some may do nothing" },
        { K_SOUND, "Sound options: some may do nothing" },
    };
    auto add = [&](const char *t) {
        for (const std::string &o : *out) if (o == t) return;
        out->push_back(t);
    };
    bool hooks = false;
    for (size_t i = 0; i < k_hack_hooks_n; i++)
        if (k_hack_hooks[i].entry == k_entries[k].entry) {
            hooks = true;
            if (!hook_there(k_hack_hooks[i], rom, cart)) add(k_hack_hooks[i].what);
        }
    for (const auto &x : kinds)
        if (!hooks && (k_entries[k].enhanced & x.bit)) add(x.what);
}

static const size_t k_entries_n = sizeof k_entries / sizeof k_entries[0];

HackInfo hack_inspect(const std::vector<uint8_t> &cart, const std::string &patch)
{
    HackInfo r;
    std::vector<uint8_t> rom(0x400000u);
    memcpy(rom.data(), cart.data(), cart.size());
    r.rom_size = cart.size();
    r.error = apply_ips(patch, rom.data(), rom.size(), &r.rom_size, nullptr);
    if (!r.error.empty()) return r;
    r.routines = (unsigned)k_entries_n;
    for (size_t k = 0; k < k_entries_n; k++)
        if (!untouched(k, rom.data(), cart.data())) {
            r.changed++;
            if (k_entries[k].enhanced) lost_with(k, rom.data(), cart.data(), &r.lost);
        }
    return r;
}

int hack_load(uint8_t *rom, size_t cart_size, size_t rom_cap, std::string *why)
{
    const char *env = getenv("BR_HACK"), *self = getenv("BR_HACK_INTERP");
    const std::string patch = !s_patch.empty() ? s_patch : env ? env : "";
    if (patch.empty() && !(self && *self && *self != '0')) return 0;
    const std::vector<uint8_t> cart(rom, rom + cart_size);
    s_rom_size = cart_size;
    s_name = "none: the cartridge, interpreted";
    if (!patch.empty()) {
        *why = apply_ips(patch, rom, rom_cap, &s_rom_size, &s_name);
        if (!why->empty()) return -1;
        fprintf(stderr, "[hack] %s: the ROM is now %zu bytes\n", s_name.c_str(), s_rom_size);
    }
    const char *mode = getenv("BR_HACK_C");
    if (!mode || !*mode) mode = "all";
    const char *off = getenv("BR_HACK_NOHOOKS");   /* the hooks' control: leave out "all", or one by its address */
    const bool no_hooks = off && !strcmp(off, "all");
    const uint32_t no_hook = off && !no_hooks ? (uint32_t)strtoul(off, nullptr, 16) : 0;
    const bool none = !strcmp(mode, "none"), enhanced = !strcmp(mode, "enhanced"), hooked = !strcmp(mode, "hooked");
    if (!none && !enhanced && !hooked && strcmp(mode, "all")) { *why = "BR_HACK_C is none, enhanced, hooked or all."; return -1; }
    s_map.assign(rom_cap / 2, 0);
    for (int i = 0; i < dk_code_count; i++)
        if (dk_code_table[i].addr < CART) s_map[dk_code_table[i].addr / 2] |= M_ENTRY;
    unsigned changed = 0;
    std::vector<std::string> lost;
    for (size_t k = 0; k < k_entries_n; k++) {
        const auto &e = k_entries[k];
        const bool same = untouched(k, rom, cart.data());
        changed += !same;
        bool keep = same && !none && (e.enhanced || !enhanced) && (s_map[e.entry / 2] & M_ENTRY);
        for (size_t i = 0; keep && hooked && i < k_hack_hooks_n; i++) keep = k_hack_hooks[i].entry != e.entry;
        if (keep) {
            s_map[e.entry / 2] |= M_C;
            s_kept++;
            continue;
        }
        if (!same && e.enhanced) lost_with(k, rom, cart.data(), &lost);
        for (size_t i = 0; !no_hooks && i < k_hack_hooks_n; i++) {   /* its hooks, where their instructions are still there */
            const HackHook &h = k_hack_hooks[i];
            if (h.entry != e.entry || h.at == no_hook || !hook_there(h, rom, cart.data())) continue;
            s_map[h.at / 2] |= M_HOOK;
            s_hooks++;
        }
    }
    fprintf(stderr, "[hack] %u of %zu routines changed; %u are C (%s)\n", changed, k_entries_n, s_kept, mode);
    for (const std::string &t : lost) fprintf(stderr, "[hack] this patch turns off an enhancement: %s\n", t.c_str());
    if (const char *e = getenv("BR_HACK_PLANT")) s_plant = strtoull(e, nullptr, 0);
    s_on = 1;
    return 1;
}

void hack_report(void)
{
    if (s_on)
        fprintf(stderr, "[hack] {\"instructions\": %llu, \"runs\": %llu, \"entered_c\": %llu, \"waits\": %llu, "
                "\"hooks\": %u, \"hook_runs\": %llu}\n",
                (unsigned long long)s_insns, (unsigned long long)s_runs, (unsigned long long)s_to_c,
                (unsigned long long)s_waits, s_hooks, (unsigned long long)s_hook_runs);
}

/* ---- the CPU's memory (hack_cpu.c's m68k_read / write): work RAM through dk_mem.h as the C stores it,
   the ROM, and the machine's hardware ports ---- */

static uint32_t s_writes, s_hw;   /* what a wait loop must not do between two rounds */

static inline bool is_ram(uint32_t a) { return a >= 0xE00000u; }
static inline uint32_t ram(uint32_t a) { return 0xFFFF0000u | (a & 0xFFFFu); }
static inline bool is_mapper(uint32_t a) { return a >= 0xA13000u && a < 0xA13100u; }

extern "C" uint8_t m68k_read8(uint32_t a)
{
    a &= 0xFFFFFFu;
    if (is_ram(a)) return (uint8_t)*AT68(const u8, ram(a));
    if (a < 0x400000u) return g_rom[a];
    s_hw++;
    return nm_bus_read8(a);
}

extern "C" uint16_t m68k_read16(uint32_t a)
{
    a &= 0xFFFFFFu;
    if (a & 1) dk::fatal("hack: a word read at the odd address $%06X (PC $%06X)", (unsigned)a, (unsigned)hack_cpu.pc);
    if (is_ram(a)) return (uint16_t)*AT68(const u16, ram(a));
    if (a < 0x400000u) return (uint16_t)(g_rom[a] << 8 | g_rom[a + 1]);
    s_hw++;
    return nm_bus_read16(a);
}

extern "C" uint32_t m68k_read32(uint32_t a)
{
    a &= 0xFFFFFFu;
    if (is_ram(a) && !(a & 1) && (a & 0xFFFFu) <= 0xFFFCu) return (uint32_t)*AT68(const u32, ram(a));
    uint32_t hi = m68k_read16(a);
    return hi << 16 | m68k_read16(a + 2);
}

extern "C" void m68k_write8(uint32_t a, uint8_t v)
{
    a &= 0xFFFFFFu;
    s_writes++;
    if (is_ram(a)) *AT68(u8, ram(a)) = v;
    else if (a >= 0x400000u && !is_mapper(a)) nm_bus_write8(a, v);
}

extern "C" void m68k_write16(uint32_t a, uint16_t v)
{
    a &= 0xFFFFFFu;
    if (a & 1) dk::fatal("hack: a word write at the odd address $%06X (PC $%06X)", (unsigned)a, (unsigned)hack_cpu.pc);
    s_writes++;
    if (is_ram(a)) *AT68(u16, ram(a)) = v;
    else if (a >= 0x400000u && !is_mapper(a)) nm_bus_write16(a, v);
}

extern "C" void m68k_write32(uint32_t a, uint32_t v)
{
    a &= 0xFFFFFFu;
    if (is_ram(a) && !(a & 1) && (a & 0xFFFFu) <= 0xFFFCu) {
        s_writes++;
        *AT68(u32, ram(a)) = v;
        return;
    }
    m68k_write16(a, (uint16_t)(v >> 16));
    m68k_write16(a + 2, (uint16_t)v);
}

/* ---- running ---- */

static void regs_out(void)   /* the CPU's registers to the flow runtime's record */
{
    memcpy(g_regs.d, hack_cpu.d, sizeof g_regs.d);
    memcpy(g_regs.a, hack_cpu.a, sizeof g_regs.a);
    g_regs.sr = hack_cpu.sr;
    g_regs.usp = hack_cpu.usp;
}

static void regs_in(void)
{
    memcpy(hack_cpu.d, g_regs.d, sizeof g_regs.d);
    memcpy(hack_cpu.a, g_regs.a, sizeof g_regs.a);
    hack_cpu.sr = g_regs.sr;
    hack_cpu.usp = g_regs.usp;
}

int hack_interp(uint32_t a)
{
    a &= 0xFFFFFFu;
    if (!s_on || a >= s_rom_size || (a & 1) || (s_map[a / 2] & M_C)) return 0;
    const uint32_t fn = dk::g_fn_current;
    const int left = dk::flow::g_left;
    s_runs++;
    if (s_map[a / 2] & M_ENTRY) nm_entry(a);      /* the sync point parks here: the registers are the record's */
    regs_in();
    hack_cpu.pc = a;
    HackCpu loop;                                  /* the last taken branch back, as it was */
    uint32_t loop_writes = 0, loop_hw = 0;
    loop.pc = 1;
    for (;;) {
        const uint32_t pc = hack_cpu.pc;
        const uint16_t op = (uint16_t)(g_rom[pc] << 8 | g_rom[pc + 1]);
        dk::g_fn_current = pc;
        if (s_map[pc / 2] & M_HOOK)
            for (size_t i = 0; i < k_hack_hooks_n; i++)
                if (k_hack_hooks[i].at == pc) {
                    k_hack_hooks[i].run();
                    s_hook_runs++;
                }
        if (op == 0x4E75u) {                       /* rts */
            regs_out();
            dk::flow::rts();
            break;
        }
        if (op == 0x4E73u && dk::flow::in_interrupt()) {   /* rte (outside one: a task the game resumes, below) */
            regs_out();
            dk::rte();
            break;
        }
        if (++s_insns && s_plant && s_insns % s_plant == 0) hack_cpu.d[0] ^= 1u;   /* tools/hackcheck.py's control */
        if (!hack_cpu_step())
            dk::fatal("hack: the interpreter cannot run $%04X at $%06X", op, (unsigned)pc);
        const uint32_t to = hack_cpu.pc;
        if (to >= s_rom_size || (to & 1) || (s_map[to / 2] & M_C)) {   /* C's, RAM code, or nowhere (fatal there) */
            regs_out();
            if (to < s_rom_size) s_to_c++;
            dk::jump(to);
            break;
        }
        if (to > pc && to <= pc + 10u) continue;   /* the next instruction */
        if ((s_map[to / 2] & M_ENTRY)) {
            regs_out();
            nm_entry(to);
            regs_in();
            hack_cpu.pc = to;
        }
        if (to <= pc && pc - to <= 64u) {          /* a branch back: is it a wait for an interrupt? */
            if (loop.pc == to && loop_writes == s_writes && loop_hw == s_hw && !memcmp(&loop, &hack_cpu, sizeof loop)) {
                s_waits++;
                regs_out();
                dk::flow::irq_wait();
                regs_in();
                hack_cpu.pc = to;
                loop.pc = 1;
            } else {
                memcpy(&loop, &hack_cpu, sizeof loop);
                loop_writes = s_writes;
                loop_hw = s_hw;
            }
        }
    }
    dk::flow::g_left = left;                       /* dk::jump / rte set it for a C slot: there is none here */
    dk::g_fn_current = fn;
    return 1;
}

/* A frame can end inside an instruction (a hardware read that runs the clock), so the CPU is part of a
   savestate. Without a hack there is no section: the normal game's states are as they were. */
void hack_state_init(void)
{
    if (!s_on) return;
    STATE_VAR("hack", hack_cpu);
    STATE_VAR("hack", hack_cpu_rte);
    STATE_VAR("hack", s_writes);
    STATE_VAR("hack", s_hw);
    hack_hooks_state_init();
}
