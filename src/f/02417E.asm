; ---------------------------------------------------------------------------
; Stage2_LiftArriveTop - turns the lift section into the stage 2 boss arena when the lift reaches the top: swaps the V-int object to Stage2_ArenaVIntScroll, sets arena mode (g_SceneVars = 1), the tilting-floor terrain routines and the arena's pivot and floor values, then starts the boss
; In:  -
; Out: $F5C2 object handler = Stage2_ArenaVIntScroll; g_TerrainFn/Alt = Coll_Stage2TiltFloor/Rest; $F59E/$F5A6 = $A8 (pivot x), $F5AA = $C4 (floor y), $F5B4 = -$46, $F5B8 = -$12C; jmp $025BE2
; Evidence: only caller Stage2_LiftUpdate; TAS f32065 (one frame), the same frame $025BE2 first runs; png f032400 shows the arena under the boss machine (Two-Face boss: the continue scenario idles there)
; ---------------------------------------------------------------------------
Stage2_LiftArriveTop:
	addq.b	#$1,(g_VIntOff).w
	movea.w	(g_SceneVars2+$24).w,a0
	move.l	#$2456A,(a0)
	move.w	#$1,(g_SceneVars).w
	subq.b	#$1,(g_VIntOff).w
	move.l	#$247C6,(g_TerrainFn).w
	move.l	#$247F8,(g_TerrainFnAlt).w
	move.w	#$FFBA,(g_SceneVars2+$16).w
	move.w	#$FED4,(g_SceneVars2+$1A).w
	move.w	#$A8,(g_SceneVars2+$8).w
	move.w	#$A8,(g_SceneVars2).w
	move.w	#$A8,(g_SceneVars2+$8).w
	move.w	#$C4,(g_SceneVars2+$C).w
	jmp	(Boss_Stage2_Spawn).l
; ---------------------------------------------------------------------------
; Stage2_ArenaRequestTilt - boss-script native: when the arena is live ($F5F6) and the floor is not already turning ($F5B0 = 0), arms the next floor tilt in 4 frames ($F5C0) and resets the debris timer $F5F5
; In:  -
; Out: $F5C0 = 4 when accepted
; Evidence: dc.l at $026B58 and $026C52 in the boss's a4 script Scr4_026A46; Stage2_UpdateScroll counts $F5C0 down (rumbling) and then flips the tilt target; executed in the continue/game-over scenarios and fuzz-25200..32400
; ---------------------------------------------------------------------------
Stage2_ArenaRequestTilt:
	tst.b	(g_Stage2TiltAllowed).w
	beq.s	loc_0241DC
	tst.l	(g_SceneVars2+$12).w
	beq.s	Stage2_ArenaForceTilt
loc_0241DC:
	rts
