#include "game.h"

/* the arena's 8 debris effect scripts (a table of a4 script longs, ROM) */
static constexpr uint32_t Scr4_024360 = 0x024360u;

static constexpr int16_t ARENA_PIVOT_X = 0xA8;         /* the pivot (16.16 integer part) at rest */
static constexpr int16_t ARENA_FLOOR_Y = 0xC4;
static constexpr int16_t ARENA_PICTURE_X = -0x46;    /* the hull picture's start */
static constexpr int16_t ARENA_PICTURE_Y = -0x12C;
static constexpr uint16_t ARENA_TILT_WARNING = 4;      /* frames of rumble before the floor turns */
static constexpr int16_t ARENA_SLOPE_RIGHT = 0x1800;   /* the slope targets and their pivots */
static constexpr int16_t ARENA_PIVOT_RIGHT = 0x118;
static constexpr int16_t ARENA_SLOPE_LEFT = -0x1800;
static constexpr int16_t ARENA_PIVOT_LEFT = 0x28;
static constexpr int16_t ARENA_SLOPE_ACCEL = 2;
static constexpr uint8_t ARENA_DEBRIS_RATE = 0x24;     /* an effect on each carry of the timer */
static constexpr uint16_t ARENA_DEBRIS_KINDS = 0x20;   /* Rand_Below: 8 scripts x 4 bytes */
static constexpr uint16_t ARENA_DEBRIS_SPREAD = 0x50;
static constexpr uint32_t ARENA_DEBRIS_Y = 0xE00000u;  /* 224 px below the camera top, 16.16 */
static constexpr int32_t ARENA_ROLL_ACCEL = 0x2000;
static constexpr int32_t ARENA_ROLL_MAX = 0x30000;
static constexpr int32_t ARENA_PIVOT_ACCEL = 0x1200;

/* `move.w #v,long`: the integer part of a 16.16 long, its fraction kept */
[[maybe_unused]] static void set_whole(s32 &fixed, int16_t v) { fixed = (int32_t)(((uint32_t)(uint16_t)v << 16) | ((uint32_t)fixed & 0xFFFFu)); }
[[maybe_unused]] static int16_t whole(const s32 &fixed) { return (int16_t)((uint32_t)fixed >> 16); }

/* Stage2_LiftArriveTop - turns the lift section into the stage 2 boss arena when the lift reaches
 * the top: swaps the V-int object's handler to Stage2_ArenaVIntScroll (with the V-int held off),
 * sets arena mode, the tilting-floor terrain routines and the arena's pivot and floor values, then
 * spawns the boss
 * In:  the registers for Boss_Stage2_Spawn (d4/d5 its position)
 * Out: g_SceneVars arena = 1; g_TerrainFn/Alt = Coll_Stage2TiltFloor/Rest; the pivot target and x
 *      $A8, floor y $C4, the hull picture at (-$46, -$12C); a0 = the V-int object; then as Boss_Stage2_Spawn
 * Evidence: addq.b #1,g_VIntOff / movea.w g_SceneVars2+$24,a0 / move.l #$2456A,(a0) / move.w
 *           #1,g_SceneVars / subq.b #1,g_VIntOff / move.l #$247C6 / #$247F8 to g_TerrainFn/Alt / the
 *           five word stores ($A8 to +8 twice) / jmp Boss_Stage2_Spawn; only caller
 *           Stage2_LiftUpdate; TAS f32065
 */
void Stage2_LiftArriveTop(uint32_t *d0, uint16_t *d1, uint16_t d4, uint16_t d5, uint32_t *d7, uint32_t *a2,
                          uint32_t *a3, uint32_t *a4, uint32_t *a5, uint32_t *a6)
{
    Stage2Vars2 *arena = g_Stage2Vars2;
    g_VIntOff = (uint8_t)(g_VIntOff + 1);     /* no V-int while its handler changes */
    PTR(u32) handler;
    handler.v = (uint32_t)(int32_t)arena->vint_obj;   /* movea.w: the V-int object's handler long */
    *handler = at_Stage2_ArenaVIntScroll;
    g_Stage2Vars->arena = 1;
    g_VIntOff = (uint8_t)(g_VIntOff - 1);
    g_TerrainFn = at_Coll_Stage2TiltFloor;
    g_TerrainFnAlt = at_Coll_Stage2TiltFloorRest;
    set_whole(arena->picture_x, ARENA_PICTURE_X);
    set_whole(arena->picture_y, ARENA_PICTURE_Y);
    set_whole(arena->pivot_x, ARENA_PIVOT_X);     /* written twice in the original */
    set_whole(arena->pivot_target, ARENA_PIVOT_X);
    set_whole(arena->floor_y, ARENA_FLOOR_Y);
    dk::jump(at_Boss_Stage2_Spawn);
}

/* Stage2_ArenaRequestTilt - boss-script native: when the arena is live (g_Stage2TiltAllowed) and the
 * floor is not already turning (roll_speed 0), arms the next floor tilt in 4 frames and resets the
 * debris timer
 * In:  -
 * Out: tilt_countdown = 4 and g_Stage2DebrisTimer = 0 when accepted; the condition codes of the
 *      last test (Z clear: refused) or of the clr.b (Z set)
 * Evidence: tst.b g_Stage2TiltAllowed / beq / tst.l g_SceneVars2+$12 / beq / rts / move.w
 *           #4,g_SceneVars2+$22 / clr.b g_Stage2DebrisTimer; dc.l at $026B58 and $026C52 in
 *           Scr4_026A46; the continue/game-over scenarios and fuzz-25200..32400
 */
void Stage2_ArenaRequestTilt(dk::Flags *ccr)
{
    Stage2Vars2 *arena = g_Stage2Vars2;
    *ccr = dk::Flags::test(g_Stage2TiltAllowed, 1, ccr->x);
    if (g_Stage2TiltAllowed == 0)
        return;
    *ccr = dk::Flags::test((uint32_t)arena->roll_speed, 4, ccr->x);
    if (arena->roll_speed != 0)
        return;
    arena->tilt_countdown = ARENA_TILT_WARNING;
    g_Stage2DebrisTimer = 0;
    *ccr = dk::Flags::test(0, 1, ccr->x);
}
