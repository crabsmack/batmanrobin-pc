/* options.h - the native runner's phase-6 options (docs/phases/P6-enhance.md, R1).
 *
 * One record every part of the native runner reads; the options layer (options.cpp: the command
 * line `--options K=V,...`, the settings file beside the exe, `--options --json`) fills it before
 * the machine starts. Each option is off by default except music_voices (R13); every check that
 * compares with the original runs with every field at its cartridge setting (0, fm_ladder 1).
 */
#pragma once

struct NativeOptions {
    int widescreen;           /* 0 = 4:3, 1 = wide (R4, R5): the option widescreen = W:H or W:H-gameplay, 16:10 to 20:9 */
    int widescreen_gameplay;  /* 1 = objects activate across the wide view (R4's second mode, R20):
                                 widescreen = W:H-gameplay (R23: one setting) */
    int high_fps;             /* 0 = off, else the present rate in Hz (R3) */
    int unlimited_sprites;    /* 1 = no per-line limits, no 80-entry cap (R10) */
    int music_voices;         /* 1 = the music on a sound machine of its own (R13, R14) */
    int fm_ladder;            /* 1 = the YM2612's ladder effect (the cartridge), 0 = removed (R15) */
    int fm_filter;            /* 0 = the cartridge's output low-pass, 1 = the cleaner one (R15) */
    int weapon_level;         /* 0 = the cartridge's start weapon level, 1-6 = start at it (R24) */
    int start_section;        /* start_stage: 0 = the cartridge's (g_SectionId 0 at a new game), else the
                                 section id the order table steps from to reach the chosen start */
    int lives;                /* 0 = the cartridge's (2 at the start), 1-99 = the lives every player
                                 starts with, -1 = inf: never spent (R36) */
    int weapon_loss;          /* a lost life's weapon level: 0 = halved (the cartridge's), 1 = one level
                                 down, 2 = kept (R41) */
    int ws_margin;            /* the wide view's px per side of the original 320, a multiple of 8: 16 = 16:10
                                 (352 wide), 40 = 16:9 (400), 80 = 19.5:9 (480), 88 = 20:9 (496);
                                 40 while widescreen is 0 */
};

extern NativeOptions g_opt;

#ifdef __cplusplus
#include <string>
#include <utility>
#include <vector>
/* The settings file beside the exe ([options]), then `--options K=V,...` (removed from argv);
   `--options --json` prints every option and exits 0. Call first in main, before the ROM. */
void options_init(int *argc, char **argv);
std::string options_effective_json(void);   /* {"name": "value", ...}: the trace's "options" */
void options_toggle_high_fps(void);         /* played runs: F9 */
void options_toggle_widescreen(void);       /* played runs: F10 */
/* high_fps / widescreen `auto` (R36, X-Men 2's rule): the display the window opens on, w x h desktop
   pixels at hz (0 = unknown); aspect=false looks at the rate only (the window moved to another display).
   Until a window has looked (every headless run) auto is off. */
void options_detect_display(int w, int h, int hz, bool aspect);
bool options_high_fps_auto(void);           /* high_fps is auto: a display change looks again */
int options_auto_hz(void);                  /* what auto means here: the rate (0 = off) ... */
int options_auto_wide(void);                /* ... and the wide view's px per side (0 = 4:3) */
std::string options_aspect_name(int margin);   /* a margin's aspect as the option spells it: "16:9", "20:9", ... */
int options_set_now(const char *name, const char *value);   /* an input script's OPTION line */
/* online play (phase 7 R3; netplay.cpp): the host's game options as text ("lives=0,weapon_level=0,
   start_stage=0,weapon_loss=half,gameplay=0"), taken by every seat (false: not such a text); options_online marks the
   session online (F10 then never reaches 16:9-gameplay, or is refused when the host's is sealed) */
std::string options_game_text(void);
bool options_adopt_game(const std::string &t);
void options_online(int gameplay_margin);   /* the host's W:H-gameplay view's px per side, 0 = none */
int options_is_online(void);
/* the settings a session shares that differ from the cartridge's, for the players ("20:9 wide gameplay", "infinite
   lives", ...): the host's own on the launcher's page before it hosts, the host's once a seat has taken them */
std::vector<std::string> options_shared(bool brief);   /* brief: in few letters, for the game's own picture */
/* The window's own options (R32, R34): presentation only, read by host_sdl.cpp and shader.cpp, never
   by the game (no NativeOptions field, no trace sees them) */
enum { SCALE_SHARP_BILINEAR, SCALE_INTEGER, SCALE_NEAREST };   /* scaling's values, in the table's order */
int options_scaling(void);                  /* SCALE_* */
void options_toggle_scaling(void);          /* played runs: F4, the next of the three */
std::string options_shader_preset(void);    /* shader_preset as given ("" = none) */

/* The front door (runner.cpp, launcher.cpp, controls.cpp): the folder the runner is in, the settings
   file's other sections ([rom], [launcher], [player1], [player2]; the kit's [input.pN] are kept as
   they are), and the options table for the launcher. */
std::string options_exe_dir(void);
std::string options_ini_path(void);
std::string options_ini_get(const char *section, const char *key, const std::string &def);
/* settings.ini's [section] becomes kv (after a `# comment` line); no kv: the section goes. The rest of
   the file stays as it was (a new file if none). false: it could not be written. */
bool options_ini_write(const char *section, const std::vector<std::pair<std::string, std::string>> &kv,
                       const char *comment);
std::string options_ini_rom(void);                     /* [rom] path: the ROM last chosen ("" none) */
bool options_remember_rom(const std::string &path);    /* writes [rom] path */
int options_count(void);
const char *options_name(int i);
const char *options_what(int i);
const char *options_cartridge(int i);                  /* the cartridge's setting of option i */
std::vector<std::string> options_values(int i);        /* the default first */
std::string options_get(int i);
bool options_set(int i, const std::string &v);         /* false: not one of its values */
bool options_save(void);                               /* [options]: every option not at its default */
#endif
