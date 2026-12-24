/* hackmod.h - a ROM hack on the native machine (hackmod.cpp): the player's own cartridge plus a patch. */
#pragma once
#include <stddef.h>
#include <stdint.h>

int hack_active(void);
/* The launcher's ROM Hacks page and settings.ini's [hack]: off until hacks are tried more (the user, 2026-12-23: v1.9
   ships without them). BR_HACK_UI=1 shows them (tools/hackcheck.py --launcher). --hack and BR_HACK work either way. */
int hack_ui(void);
void hack_report(void);   /* at exit: [hack] {...}, the instructions interpreted and the C entered */

/* The flow runtime's hook (dk_flow_rt.h Host.interp): run the code at `a` interpreted until it leaves for
   C, returns, or ends an interrupt. 0: `a` is not interpreted (C has it, or it is RAM code). */
int hack_interp(uint32_t a);

void hack_state_init(void);   /* the interpreter's part of a savestate (machine.cpp nm_state_init); none without a hack */

#ifdef __cplusplus
#include <string>
#include <vector>

/* The patch to play: --hack FILE, or the launcher's ROM Hacks page (settings.ini [hack]); BR_HACK=FILE when neither
   says. "" = none. Before hack_load. */
void hack_select(const std::string &patch);
std::string hack_name(void);   /* the patch playing: its file name and CRC-32, for a report ("" = none) */

/* After the cartridge is in g_rom: applies the patch there and decides which routines stay C. 1: a hack is on.
   0: none is chosen (nor BR_HACK_INTERP=1: the cartridge itself, interpreted: the check of the interpreter against
   the C), and nothing changes. -1: *why says what is wrong with the patch (rom is then not to be played). */
int hack_load(uint8_t *rom, size_t cart_size, size_t rom_cap, std::string *why);

/* What a patch would do to the cartridge, for the launcher; it changes nothing. */
struct HackInfo {
    std::string error;               /* "" = it can be played; else why not, for the player */
    size_t rom_size = 0;
    unsigned changed = 0, routines = 0;
    std::vector<std::string> lost;   /* the enhancements it turns off, for the player */
};
HackInfo hack_inspect(const std::vector<uint8_t> &cart, const std::string &patch);
#endif
