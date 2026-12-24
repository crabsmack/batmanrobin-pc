/* achievements_game.h - this game's names for the RetroAchievements client (achievements.cpp, http.cpp):
 * the one file a game writes, as online_game.h is for the online pieces.
 *
 * achievements.cpp and http.cpp are the same in every Mega Drive port (X-Men 2's were the first); each
 * game says here what its program is called in the User-Agent RetroAchievements asks of ports, the
 * prefix of its test switches, its settings file's name as players see it, and where the 68000's work
 * RAM image comes from.
 */
#pragma once

#include <stdint.h>
#include "options.h"   /* declares options_exe_dir, options_ini_get and options_ini_write */

#define ACH_AGENT_NAME "batmanrobin-pc"        /* the User-Agent's product: the public repository's name */
#define ACH_ENV(name)  "BR_" name              /* the tests' switches: BR_RA_FAKE, BR_RA_SKIP_RESTORE, ... */
#define ACH_INI_NAME   "settings.ini"          /* where [achievements] is kept (options.cpp's file) */
#define ACH_LOG_TAG    "[achievements]"

/* Work RAM ($FF0000-$FFFFFF) as the 68000 sees it, big-endian, 65,536 bytes: the image the sync rows are
   made from (game/runtime/arena.cpp dk_arena_image; export.cpp's step 1) */
extern "C" void dk_arena_image(uint8_t *out);
static inline void ach_game_ram(uint8_t ram[0x10000]) { dk_arena_image(ram); }
