#include "game.h"

/* Op4_ChildAddXY - a4 op: adds signed pixel words to the integer words of the last spawned
 * child's x and y: the x here, then the code falls into Op4_ChildAddY (the next file) for the y.
 * In:  script = word dx, word dy; child = a5
 * Out: d0 = dx; child->x; then Op4_ChildAddY
 * Evidence: move.w (a4)+,d0 / add.w d0,$2E(a5) with no NEXT before $58DA; script use $49544;
 *           1 corpus run
 */
void Op4_ChildAddXY(uint16_t *d0, const u16 **script, Vm4Obj *child)
{
    *d0 = *(*script)++;
    child->x = (int16_t)(uint16_t)((uint16_t)child->x + *d0);
#if DK_MODE_NATIVE
    /* native (R20, the user's ruling 2026-12-17): the game-over snow's side flakes ($49544: the
       screen centre $A0 + 170 = screen x 330) placed for the wide view's edge in the gameplay mode,
       as ws_place_x places screen spawns; d0 keeps the operand */
    if (dk::addr(*script) == 0x049548u) {
        uint16_t sx = (uint16_t)(0xA0u + *d0), placed = ws_place_x(sx);
        if (placed != sx) {
            child->x = (int16_t)(uint16_t)((uint16_t)child->x + (uint16_t)(placed - sx));
            WS_NOTE_PLACE(WS_PLACE_ON_SCREEN, (int16_t)sx, (int16_t)(uint16_t)(placed - sx), dk::addr(child),
                          0x049544u);
        }
    }
#endif
    dk::jump(at_Op4_ChildAddY);
}
