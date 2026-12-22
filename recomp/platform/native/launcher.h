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

/* the launcher's look and input on a window (Dear ImGui), also the Android in-game menu's (host_sdl.cpp) */
struct SDL_Window;
struct SDL_Renderer;
union SDL_Event;
float launcher_ui_scale(int w, int h);   /* Android: for a screen of w x h */
void  launcher_ui_begin(SDL_Window *win, SDL_Renderer *r, float scale);
void  launcher_ui_event(const SDL_Event &e);
void  launcher_ui_touch(void);           /* Android: after NewFrame */
void  launcher_ui_end(void);

std::string rom_check_path(const char *path);   /* runner.cpp: "" if it is the cartridge, else why not */
