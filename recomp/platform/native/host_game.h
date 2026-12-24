/* host_game.h - this game's answers for the shared window code (controls.cpp, shader.cpp): the one file a game
 * writes, as online_game.h is for online play.
 */
#pragma once

#define HOST_PLAYERS     2                /* players with controls of their own */
#define HOST_SIX_BUTTONS 0                /* the game reads a 3-button pad (Pad_ReadPort) */
#define HOST_INI_NAME    "settings.ini"   /* the options' file, named in messages */
#define HOST_HUD_LEFT    0.0f             /* the on-screen D-pad stays above this part of the screen's height; 0: in the corner */

#include "options.h"   /* declares options_exe_dir, options_shader_preset, options_ini_get and options_ini_write */
