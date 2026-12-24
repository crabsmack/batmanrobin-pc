/* hack_hooks.cpp - enhancements at points of the 68000 code, for the routines a ROM hack changes
 * (hackmod.cpp). A routine a patch leaves alone is our C, enhancements included; one it changes is
 * interpreted, and its C's enhancement would go with it. These put it back: each runs before one
 * instruction, by the instruction's address.
 *
 * The rules, for a new one:
 *   - pick an instruction a hack has little reason to change, and act on the game's state there, not on
 *     what the original did just before (a hack may have changed that); a patch that changes the
 *     instruction's first word drops the hook, and the loader says so;
 *   - do nothing at the option's cartridge value: the hack's own rule then stands. Set to anything else, the
 *     player's choice wins over the hack's;
 *   - the same rule as the C (dk_opts.h, dk_ws.h), never a second version of it. tools/hackcheck.py's
 *     `hooked` mode interprets these routines on the unpatched cartridge with the options on, and every
 *     sync row must be the C's.
 */
#include "dk_mem.h"
#include "dk_opts.h"
#include "dk_ws.h"
#include "hack_cpu.h"
#include "hack_hooks.h"
#include "state.h"

static uint32_t ram(uint32_t a) { return 0xFFFF0000u | (a & 0xFFFFu); }
static uint16_t get16(uint32_t a) { return (uint16_t)*AT68(const u16, ram(a)); }
static void put16(uint32_t a, uint16_t v) { *AT68(u16, ram(a)) = v; }

enum : uint32_t {
    CAMERA_X = 0xDFC4, CAMERA_Y = 0xDFC8, CAMERA_LOCK_X = 0xDFC0,                      /* 16.16: the pixels are the high word */
    SECTION_ID = 0xF602, START_WEAPON_LVL = 0xF616, START_LIVES = 0xF618,
    PLAYER_REC = 0x1E, REC_LIVES = 6, REC_WEAPON_LVL = 0x2A,        /* a player object's record, and its words */
};

/* Main_Start, after it has set the new-game defaults (once, at power-on) */
static void start_defaults(void)
{
    put16(START_LIVES, OPT_START_LIVES(get16(START_LIVES)));
    put16(START_WEAPON_LVL, OPT_START_WEAPON_LVL(get16(START_WEAPON_LVL)));
}

/* Main_NewGame, the section cleared and the players about to be set up */
static void start_section(void) { put16(SECTION_ID, OPT_START_SECTION(get16(SECTION_ID))); }

/* Player_LoseLife: the level it came in with; the decrement; the way out with lives left */
static uint16_t s_weapon_lvl;
void hack_hooks_state_init(void) { STATE_VAR("hack", s_weapon_lvl); }
static uint32_t player_rec(void) { return get16(hack_cpu.a[6] + PLAYER_REC + 2); }
static void lose_life_in(void) { s_weapon_lvl = get16(player_rec() + REC_WEAPON_LVL); }
static void lose_life(void)
{
    const uint32_t lives = player_rec() + REC_LIVES;
    put16(lives, (uint16_t)(OPT_LOSE_LIFE(get16(lives)) + 1));      /* the instruction takes one */
}
static void lose_life_out(void)
{
    if (opt_weapon_loss()) put16(player_rec() + REC_WEAPON_LVL, OPT_WEAPON_LOSS(s_weapon_lvl));
}

/* VM5_SpawnEntry (R20): d4 / d5 = the world x / y it spawns at, a1 past the entry's x and y words; a
   screen-placed entry (y negative, or any under a camera locked at x 0) starts past the wide view's edge, and
   so does a world-placed one that walks in, in a view past 16:9 (ws_walk_in) */
static void wave_place(void)
{
    const uint16_t camera = get16(CAMERA_X), x = (uint16_t)hack_cpu.d[4];
    const uint32_t y = (hack_cpu.a[1] - 2u) & 0xFFFFFFu;
    const bool on_screen = m68k_read16(y) & 0x8000u;
    const bool fixed_screen = !on_screen && camera == 0 && (get16(CAMERA_LOCK_X) | get16(CAMERA_LOCK_X + 2)) != 0;
    const uint16_t sx = (uint16_t)(x - camera);
    const bool above = (int16_t)(uint16_t)hack_cpu.d[5] < (int16_t)get16(CAMERA_Y);
    const int moved = on_screen || fixed_screen ? ws_place_x(sx) - sx : ws_walk_in(sx, above);
    hack_cpu.d[4] = (hack_cpu.d[4] & 0xFFFF0000u) | (uint16_t)(x + moved);
}

const HackHook k_hack_hooks[] = {
    { 0x00700E, 0x006FEA, "16:9 gameplay: enemy waves may start inside the picture", wave_place },
    { 0x009E92, 0x009E02, "The starting lives and weapon level options do nothing", start_defaults },
    { 0x009EFA, 0x009E02, "The start at stage option does nothing", start_section },
    { 0x01048E, 0x01048E, "The weapon loss option does nothing", lose_life_in },
    { 0x010492, 0x01048E, "The infinite lives option does nothing", lose_life },
    { 0x0104A6, 0x01048E, "The weapon loss option does nothing", lose_life_out },
};
const size_t k_hack_hooks_n = sizeof k_hack_hooks / sizeof k_hack_hooks[0];
