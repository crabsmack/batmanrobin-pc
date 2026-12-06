/* launcher.h - the start window (launcher.cpp). */
#pragma once
#include <string>
#include <vector>

/* what the launcher hands the game: the ROM to play, and for online play (phase 7) the --netplay
   arguments the command line would take (netplay.cpp), empty for a game on this PC */
struct LaunchPlan {
    std::string rom;
    std::vector<std::string> netplay;
};

/* The launcher: the ROM (rom, "" if none found), every option, the controls, online play. true: PLAY (or an
   online game settled), *plan says what to start and the options are set (and written to settings.ini with
   the controls); false: Quit. */
bool launcher_run(const std::string &rom, LaunchPlan *plan);

std::string rom_check_path(const char *path);   /* runner.cpp: "" if it is the cartridge, else why not */
