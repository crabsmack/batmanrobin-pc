/* dk_opts.h - the native runner's game-changing options the game's native branches read (phase 6,
 * docs/phases/P6-enhance.md R24; recomp/platform/native/options.cpp). Native only (ruling R2): in
 * the emulated-PC modes each is the cartridge's value, so the branches compile to the original and
 * verify keeps proving the C. */
#pragma once
#include <stdint.h>

#if DK_MODE_NATIVE
extern "C" int opt_weapon_level(void);   /* weapon_level: 0 = the cartridge's, else 1-6 */
/* Main_Start's start weapon level (g_StartWeaponLvl, copied to each player's record +$2A when it
   spawns): the option's level when set, else the cartridge's */
#define OPT_START_WEAPON_LVL(v)  (opt_weapon_level() ? (uint16_t)opt_weapon_level() : (uint16_t)(v))
extern "C" int opt_start_section(void);  /* start_stage: 0 = the cartridge's, else a section id */
/* Main_NewGame's g_SectionId: the section the order table steps from to the start_stage option's
   section (Section_RunNext then goes there first), else the cartridge's 0 (stage 1's opening) */
#define OPT_START_SECTION(v)     (opt_start_section() ? (uint16_t)opt_start_section() : (uint16_t)(v))
extern "C" int opt_lives(void);          /* lives (R36): 0 = the cartridge's, 1-99, -1 = inf */
/* Main_Start's g_StartLives (copied to each player's record +6 when it spawns or continues): the
   option's count, 9 for inf (what the HUD's one digit can show), else the cartridge's */
#define OPT_START_LIVES(v)       (opt_lives() < 0 ? (uint16_t)9 : opt_lives() ? (uint16_t)opt_lives() : (uint16_t)(v))
/* Player_LoseLife's decrement: none with inf (the rest of a lost life still happens: the health
   refilled, the weapon level halved) */
#define OPT_LOSE_LIFE(n)         (opt_lives() < 0 ? (uint16_t)(n) : (uint16_t)((n) - 1))
extern "C" int opt_weapon_loss(void);    /* weapon_loss (R41): 0 = half (the cartridge's), 1 = one, 2 = none */
/* Player_LoseLife's weapon level after a lost life: halved (the cartridge's lsr.w), one level down
   (not below 0), or kept */
#define OPT_WEAPON_LOSS(v)       (opt_weapon_loss() == 2 ? (uint16_t)(v) \
                                  : opt_weapon_loss() == 1 ? (uint16_t)((v) ? (v) - 1 : 0) \
                                  : (uint16_t)((uint16_t)(v) >> 1))
/* high_fps (platform/native/present.cpp hf_spr_piece): the next sprite adds are one piece's, named by
   its frame slot, so the frames in between pair it with itself and not with whichever piece of the
   same object took its place in the depth order; HF_PIECE(0) after them. Presentation only. */
extern "C" void hf_spr_piece(uint32_t slot);
#define HF_PIECE(slot)           hf_spr_piece((uint32_t)(slot))
#else
#define HF_PIECE(slot)           ((void)0)
#define OPT_START_WEAPON_LVL(v)  ((uint16_t)(v))
#define OPT_START_SECTION(v)     ((uint16_t)(v))
#define OPT_START_LIVES(v)       ((uint16_t)(v))
#define OPT_LOSE_LIFE(n)         ((uint16_t)((n) - 1))
#define OPT_WEAPON_LOSS(v)       ((uint16_t)((uint16_t)(v) >> 1))
#endif
