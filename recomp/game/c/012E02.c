#include "game.h"

/* native, the view past 16:9 (dk_ws.h): does this trigger place a thing that stands or moves in the world
 * from just right of its key (the trash cans, urns, gift boxes, fires, brutes, plants, tanks, bomb
 * droppers...)? It then fires as soon as the wide view reaches it. Not the fights: the waves (their
 * enemies are placed past the wide view's edge whenever they come), the camera locks, the bosses and
 * their weapon drops; nor what is placed in the view (x at or left of the key: signs blown up, boxes
 * dropped) or drops in from above it (y < 0, the clowns). */
static bool stands_in_world(const TriggerEntry *e)
{
    if (e->x <= (int16_t)(uint16_t)e->x_key || e->y < 0)
        return false;
    switch (e->callback & 0xFFFFFFu) {
    case at_Wave_StartFromEntry:
    case at_Camera_LockRightEdge:
    case at_WeaponDrop_Command:
    case at_Stage1_SpawnPoliceCar:
    case at_Stage1_SpawnBankBombing:
    case at_Stage1_StartFireAt:                               /* the wide view draws every fire (widescreen.cpp) */
    case at_Enemy_Clown_Spawn:
    case at_Boss_Harley_Spawn:
    case at_Boss_HarleyJet_Spawn:
    case at_Boss_Claw_Spawn:
    case at_Boss_JokerBalloon_Spawn:
    case at_Boss_CatHead_Spawn:
    case at_Boss_Freeze_Spawn:
        return false;
    }
    return true;
}

/* Trigger_RunX - per gameplay frame: fires the triggers whose x key has come onto the screen
 * (g_CameraX to g_CameraX + $140), in key order from g_TriggerNext; keys already left of the
 * screen are skipped for good, and a callback that asks to be retried stops the walk there, to be
 * tried again next frame. Nothing while the screen-clear pause runs.
 * In:  g_TriggerNext, g_TriggerTable, g_CameraX; g_ScreenClearTimer
 * Out: g_TriggerNext = the first element not passed; left/right = the screen's x range (d6/d7 low
 *      words); next/table (a2/a3); d0 = the last element read, swapped (Trigger_Fire's); the
 *      callbacks' registers
 * Evidence: tst.w (g_ScreenClearTimer).w / move.l (a2)+,d0 / swap / cmp.w d7,d0 / bcc / cmp.w d6,d0
 *           / bcs / bsr Trigger_Fire / beq / subq.l #4,a2; the gameplay frames $9BC0/$9BD4 and the
 *           stage loops ($03334A, $0401DA, ...); 77k TAS frames
 */
void Trigger_RunX(uint32_t *d0, uint32_t *d1, uint32_t *d2, uint32_t d3, uint32_t *d4, uint32_t *d5, uint32_t *left,
                  uint32_t *right, uint32_t *a0, uint32_t *a1, const TriggerKey **next, const u8 **table,
                  uint32_t *a4, uint32_t *a5, uint32_t *a6)
{
    if (g_ScreenClearTimer != 0)
        return;
    PTR(const TriggerKey) n;
    n.v = (uint32_t)g_TriggerNext;
    *next = n;
    PTR(const u8) t;
    t.v = (uint32_t)g_TriggerTable;
    *table = t;
    uint16_t x = (uint16_t)(g_CameraX >> 16);
    *left = (*left & 0xFFFF0000u) | x;
    *right = (*right & 0xFFFF0000u) | (uint16_t)(x + 0x140 + WS_FIGHT_R());   /* native: + the view right of 4:3 (R4, R20), 16:9's at most */
    for (;;) {
        const TriggerKey *k = (*next)++;
        uint16_t key = k->key;
        *d0 = ((uint32_t)(uint16_t)k->offset << 16) | key;   /* move.l (a2)+,d0 / swap */
        if (key >= (uint16_t)*right)
            break;                                            /* not on screen yet */
        if (key < (uint16_t)*left)
            continue;                                         /* already behind the camera */
        dk::Flags fired = {};
        Trigger_Fire(d0, d1, d2, d3, d4, d5, *left, *right, a0, a1, ADDR68(*next), *table, a4, a5, a6, &fired);
        if (!fired.z)
            break;                                            /* retried next frame */
        /* native, past 16:9: the jet flies in from just off the 4:3 screen, inside the wide view: from
           past its edge */
        if (WS_FAR_R() != 0 &&
            (((const TriggerEntry *)(*table + k->offset))->callback & 0xFFFFFFu) == at_Boss_HarleyJet_Spawn) {
            PTR(Vm2Obj) jet;
            jet.v = *a6;
            jet->x = (int16_t)(jet->x + (int16_t)WS_FAR_R());
        }
    }
    --*next;
    g_TriggerNext = ADDR68(*next);

    /* native, past 16:9: what stands in the world between there and the wide view's edge fires now, ahead
       of the fights before it. Its element leaves the list (those before it move up one), so the walk
       above never meets it again. */
    if (WS_FAR_R() == 0)
        return;
    uint16_t far_right = (uint16_t)(*right + WS_FAR_R());
    TriggerKey *first = (TriggerKey *)(const TriggerKey *)*next;
    for (TriggerKey *k = first; k->key < far_right && k->key != 0xFFFF; k++) {
        if (k->key < (uint16_t)*right || !stands_in_world((const TriggerEntry *)(*table + k->offset)))
            continue;                                         /* the walk's own (one it is retrying), or a fight */
        uint32_t v = ((uint32_t)(uint16_t)k->offset << 16) | k->key;
        dk::Flags fired = {};
        Trigger_Fire(&v, d1, d2, d3, d4, d5, *left, far_right, a0, a1, ADDR68(k + 1), *table, a4, a5, a6, &fired);
        if (!fired.z)
            break;                                            /* the pool is short: next frame */
        for (TriggerKey *p = k; p > first; p--)
            *p = p[-1];
        first++;
    }
    PTR(const TriggerKey) left_off;
    left_off.v = ADDR68(first);
    *next = left_off;
    g_TriggerNext = left_off.v;
}
