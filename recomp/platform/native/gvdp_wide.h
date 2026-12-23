/* gvdp_wide.h - the engine's VDP renderer (engine/runner/video/genesis_vdp.c) widened for views up to 48:9.
 *
 * The engine is a pinned submodule, sized for one 16:9-like margin: 512 output columns, 8 margin columns
 * of 2-cell V-scroll a side, 10-bit sprite x. gvdp_wide.cmake makes the native runner's copy of
 * genesis_vdp.c in the build tree with the few lines below hooked in (it stops the configure if the
 * engine's text ever changes under it), and this header goes after every include of genesis_vdp.h:
 *   GVDP_MAX_WIDTH      1280 (48:9 is 320 + 2 x 440 = 1200)
 *   GVDP_WS_VCOL_SIDE   28 columns of 16 px a side (448 px)
 *   sprite x            with gvdp_wide_set_signed_x(1) the x words (the table's in VRAM, the host table's)
 *                       are signed 16-bit VDP x: a 1200-px view spans VDP x -312..887, more than the 10
 *                       bits hold. GVDP_WIDE_X_MASK stands for the x the hardware masks a line with (0),
 *                       which is an ordinary place in the wide view
 *   the planes          gvdp_wide_set_plane_hook: called on each line after both planes were fetched from
 *                       VRAM and before they are composited with the sprites; the host rewrites margin
 *                       pixels there (packed: bits 0-5 the CRAM index, 6 opaque, 7 priority) with what a
 *                       name table of 512 px cannot hold
 * With neither set the output is the engine's. */
#pragma once
#include "video/genesis_vdp.h"

#undef GVDP_MAX_WIDTH
#define GVDP_MAX_WIDTH 1280
#undef GVDP_WS_VCOL_SIDE
#define GVDP_WS_VCOL_SIDE 28

#define GVDP_WIDE_X_MASK 0x8000u

#ifdef __cplusplus
extern "C" {
#endif

/* output column = screen x + offset */
typedef void (*GVDPWidePlaneHook)(const GVDP *v, int line, int total, int offset, uint8_t *plane_a, uint8_t *plane_b);
void gvdp_wide_set_plane_hook(GVDPWidePlaneHook hook);
void gvdp_wide_set_signed_x(int on);
int  gvdp_wide_signed_x(void);

#ifdef __cplusplus
}
#endif

/* a game's 10-bit x word as signed: nothing the game draws starts past VDP x 703 (screen 575) */
static inline int gvdp_wide_from10(unsigned x)
{
    int v = (int)(x & 0x3FFu);
    return v >= 0x2C0 ? v - 0x400 : v;
}
/* the x word of a drawn sprite (screen x + 128), whichever form it is in */
static inline int gvdp_wide_x(unsigned w)
{
    return gvdp_wide_signed_x() ? ((w & 0xFFFFu) == GVDP_WIDE_X_MASK ? 0 : (int)(int16_t)(uint16_t)w) : (int)(w & 0x3FFu);
}

#ifdef GVDP_WIDE_IMPL
static GVDPWidePlaneHook s_wide_plane_hook;
static int s_wide_signed_x;
void gvdp_wide_set_plane_hook(GVDPWidePlaneHook hook) { s_wide_plane_hook = hook; }
void gvdp_wide_set_signed_x(int on) { s_wide_signed_x = on != 0; }
int  gvdp_wide_signed_x(void) { return s_wide_signed_x; }
/* the x as sprite_draw_one takes it, and whether it masks */
static int wide_xword(unsigned w) { return s_wide_signed_x ? (int)(int16_t)(uint16_t)w : (int)(w & 0x3FFu); }
static int wide_masks(int xword)
{
    return s_wide_signed_x ? (uint16_t)xword == GVDP_WIDE_X_MASK : (xword & 0x1FF) == 0;
}
#endif
