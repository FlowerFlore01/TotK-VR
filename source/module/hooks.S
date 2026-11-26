// TotK VR code module: hook trampolines. Each one saves what C may clobber (x0-x18, x30, flags;
// their C handlers are target("general-regs-only"), so no FP/SIMD registers), calls its C handler, restores,
// runs the instruction the hook replaced, then returns to main through a register that is free
// at that site. Return addresses are filled in by totkvr_module_init (main.c).

    .macro SAVE_CALL_RESTORE fn
    sub  sp, sp, #0xb0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x9, [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x30, [sp, #0x90]
    mrs  x0, nzcv
    str  x0, [sp, #0xa0]
    bl   \fn
    ldr  x0, [sp, #0xa0]
    msr  nzcv, x0
    ldp  x18, x30, [sp, #0x90]
    ldp  x16, x17, [sp, #0x80]
    ldp  x14, x15, [sp, #0x70]
    ldp  x12, x13, [sp, #0x60]
    ldp  x10, x11, [sp, #0x50]
    ldp  x8, x9, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    add  sp, sp, #0xb0
    .endm

    .text

// main+0x628c14 (game camera calc). Replaced: ldr x8, [x19, #0x18]. x8 is reloaded by it and w21
// is set by the next instruction (mov w21, #1), so x21 carries the return address.
    .global totkvr_cam_tramp
    .hidden totkvr_cam_tramp
totkvr_cam_tramp:
    SAVE_CALL_RESTORE totkvr_on_camera_update
    adrp x8, g_cam_return
    ldr  x21, [x8, :lo12:g_cam_return]
    ldr  x8, [x19, #0x18]
    br   x21

// main+0x973e8: `bl 0x97fb0` (per-layer draw: x0 = layer, x1 = draw info) became `bl` here, so x30
// = main+0x973ec. A call site: only the arguments (x0-x8, q0-q7) and x30 must survive; C may use
// FP. Calls totkvr_marker (layer mask + 3D/UI marker clear per eye), then tail-calls 0x97fb0,
// which returns straight to 0x973ec.
    .global totkvr_marker_tramp
    .hidden totkvr_marker_tramp
totkvr_marker_tramp:
    sub  sp, sp, #0xe0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x30, [sp, #0x40]
    stp  q0, q1, [sp, #0x50]
    stp  q2, q3, [sp, #0x70]
    stp  q4, q5, [sp, #0x90]
    stp  q6, q7, [sp, #0xb0]
    bl   totkvr_marker
    ldp  q6, q7, [sp, #0xb0]
    ldp  q4, q5, [sp, #0x90]
    ldp  q2, q3, [sp, #0x70]
    ldp  q0, q1, [sp, #0x50]
    ldr  x8, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    adrp x16, g_marker_callee
    ldr  x16, [x16, :lo12:g_marker_callee]
    blr  x16
    str  x0, [sp, #0xd0]
    str  q0, [sp, #0x50]
    ldp  x0, x1, [sp, #0x00]
    bl   totkvr_marker_end
    ldr  q0, [sp, #0x50]
    ldr  x0, [sp, #0xd0]
    ldr  x30, [sp, #0x48]
    add  sp, sp, #0xe0
    ret

// main+0x760c38: `bl 0x760fd0` in the game's per-view graphics hook (0x760b44), where x20 = the game's
// graphics manager. Remembers it, then tail-calls 0x760fd0 (arguments untouched).
    .global totkvr_g_tramp
    .hidden totkvr_g_tramp
totkvr_g_tramp:
    // Local reflection source for both eyes. main+0x6285a4 `bl 0x629790` comes here.
    // 0x629790(table [G+0x9c0], view index w1, position a x2, position b x3, s0, s1) fills one entry of the
    // per-view settings table (0x428 bytes each: +0x35c/+0x368 the two positions, +0x374, +0x38c, +0x398,
    // flags +0x358: bit 3 off, bit 1 on). The caller passes the main world layer's view index
    // (byte +0x908 of the layer = 0), so the second view kept the default source. The same call is
    // repeated for view 1 when the game makes it for view 0.
    stp  x29, x30, [sp, #-0x50]!
    mov  x29, sp
    stp  x0, x1, [sp, #0x10]
    stp  x2, x3, [sp, #0x20]
    stp  d0, d1, [sp, #0x30]
    adrp x16, g_g_callee
    ldr  x16, [x16, :lo12:g_g_callee]
    blr  x16
    str  x0, [sp, #0x40]
    ldp  x0, x1, [sp, #0x10]
    cbnz w1, 1f
    ldr  w16, [x0, #8]          // views in the table
    cmp  w16, #2
    b.lo 1f
    mov  w1, #1
    ldp  x2, x3, [sp, #0x20]
    ldp  d0, d1, [sp, #0x30]
    adrp x16, g_g_callee
    ldr  x16, [x16, :lo12:g_g_callee]
    blr  x16
1:
    ldr  x0, [sp, #0x40]
    ldp  x29, x30, [sp], #0x50
    ret

    .global totkvr_fog_tramp
    .type totkvr_fog_tramp, %function
totkvr_fog_tramp:
    // main+0x7a9764 `bl 0x1c1e40` (release of the fog simulation texture) comes here.
    // x0 = texture pool, x1 = the texture; x22 still holds the view index of the callback (0x7a9140).
    mov  x2, x22
    b    totkvr_fog_release

    .global totkvr_hl_mask_tramp
    .type totkvr_hl_mask_tramp, %function
totkvr_hl_mask_tramp:
    // main+0x585ac8 `bl 0x2830850` (highlight mask of view 0) comes here.
    // x0 = view 0's object, w1 = type, w2 = mode, w3 = mask; x21 = the renderer's view list (0x585ab0).
    mov  x4, x21
    b    totkvr_hl_mask

    .global totkvr_hl_param_tramp
    .type totkvr_hl_param_tramp, %function
totkvr_hl_param_tramp:
    // main+0x585aec `bl 0x283086c` (highlight parameters of view 0) comes here.
    // x0 = view 0's object, w1 = type, x2 = 16 bytes; x21 = the renderer's view list.
    mov  x3, x21
    b    totkvr_hl_param

    .global totkvr_view_tramp
    .type totkvr_view_tramp, %function
totkvr_view_tramp:
    // The view hook cave (pchtxt, main+0x6289a4) branches here when it is done; x20 = the camera whose
    // view matrix it has just written. Everything is saved (the C handler uses floating point), then
    // the replaced instruction runs and control returns to main+0x6289a8. x30 is free at that site: the
    // function is past its prologue and calls others right after (0x6289d0 blr).
    sub  sp, sp, #0x2d0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x9, [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x29, [sp, #0x90]
    mrs  x0, nzcv
    mrs  x1, fpcr
    stp  x0, x1, [sp, #0xa0]
    mrs  x0, fpsr
    str  x0, [sp, #0xb0]
    stp  q0, q1, [sp, #0xc0]
    stp  q2, q3, [sp, #0xe0]
    stp  q4, q5, [sp, #0x100]
    stp  q6, q7, [sp, #0x120]
    stp  q8, q9, [sp, #0x140]
    stp  q10, q11, [sp, #0x160]
    stp  q12, q13, [sp, #0x180]
    stp  q14, q15, [sp, #0x1a0]
    stp  q16, q17, [sp, #0x1c0]
    stp  q18, q19, [sp, #0x1e0]
    stp  q20, q21, [sp, #0x200]
    stp  q22, q23, [sp, #0x220]
    stp  q24, q25, [sp, #0x240]
    stp  q26, q27, [sp, #0x260]
    stp  q28, q29, [sp, #0x280]
    stp  q30, q31, [sp, #0x2a0]
    mov  x0, x20
    bl   totkvr_view_own
    ldp  q30, q31, [sp, #0x2a0]
    ldp  q28, q29, [sp, #0x280]
    ldp  q26, q27, [sp, #0x260]
    ldp  q24, q25, [sp, #0x240]
    ldp  q22, q23, [sp, #0x220]
    ldp  q20, q21, [sp, #0x200]
    ldp  q18, q19, [sp, #0x1e0]
    ldp  q16, q17, [sp, #0x1c0]
    ldp  q14, q15, [sp, #0x1a0]
    ldp  q12, q13, [sp, #0x180]
    ldp  q10, q11, [sp, #0x160]
    ldp  q8, q9, [sp, #0x140]
    ldp  q6, q7, [sp, #0x120]
    ldp  q4, q5, [sp, #0x100]
    ldp  q2, q3, [sp, #0xe0]
    ldp  q0, q1, [sp, #0xc0]
    ldr  x0, [sp, #0xb0]
    msr  fpsr, x0
    ldp  x0, x1, [sp, #0xa0]
    msr  nzcv, x0
    msr  fpcr, x1
    ldp  x18, x29, [sp, #0x90]
    ldp  x16, x17, [sp, #0x80]
    ldp  x14, x15, [sp, #0x70]
    ldp  x12, x13, [sp, #0x60]
    ldp  x10, x11, [sp, #0x50]
    ldp  x8, x9, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    add  sp, sp, #0x2d0
    adrp x30, g_view_return
    ldr  x30, [x30, :lo12:g_view_return]
    ldr  x8, [x19, #0x20]       // the instruction the view hook replaced
    br   x30

    .global totkvr_proj_tramp
    .type totkvr_proj_tramp, %function
totkvr_proj_tramp:
    // main+0x628c8c (`ldr x8, [x19, #0x10]`, after the camera's projection fields were copied to the projection
    // object x20) branches here: BetterVR's render projection (stereo_port.inc totkvr_proj_own). Everything is
    // saved, then the replaced instruction runs and control returns to main+0x628c90. x30 is free at that site
    // (the function called sinf/cosf/tanf just before) and x8 is redefined by the replaced instruction.
    sub  sp, sp, #0x2d0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x9, [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x29, [sp, #0x90]
    mrs  x0, nzcv
    mrs  x1, fpcr
    stp  x0, x1, [sp, #0xa0]
    mrs  x0, fpsr
    str  x0, [sp, #0xb0]
    stp  q0, q1, [sp, #0xc0]
    stp  q2, q3, [sp, #0xe0]
    stp  q4, q5, [sp, #0x100]
    stp  q6, q7, [sp, #0x120]
    stp  q8, q9, [sp, #0x140]
    stp  q10, q11, [sp, #0x160]
    stp  q12, q13, [sp, #0x180]
    stp  q14, q15, [sp, #0x1a0]
    stp  q16, q17, [sp, #0x1c0]
    stp  q18, q19, [sp, #0x1e0]
    stp  q20, q21, [sp, #0x200]
    stp  q22, q23, [sp, #0x220]
    stp  q24, q25, [sp, #0x240]
    stp  q26, q27, [sp, #0x260]
    stp  q28, q29, [sp, #0x280]
    stp  q30, q31, [sp, #0x2a0]
    mov  x0, x20
    bl   totkvr_proj_own
    ldp  q30, q31, [sp, #0x2a0]
    ldp  q28, q29, [sp, #0x280]
    ldp  q26, q27, [sp, #0x260]
    ldp  q24, q25, [sp, #0x240]
    ldp  q22, q23, [sp, #0x220]
    ldp  q20, q21, [sp, #0x200]
    ldp  q18, q19, [sp, #0x1e0]
    ldp  q16, q17, [sp, #0x1c0]
    ldp  q14, q15, [sp, #0x1a0]
    ldp  q12, q13, [sp, #0x180]
    ldp  q10, q11, [sp, #0x160]
    ldp  q8, q9, [sp, #0x140]
    ldp  q6, q7, [sp, #0x120]
    ldp  q4, q5, [sp, #0x100]
    ldp  q2, q3, [sp, #0xe0]
    ldp  q0, q1, [sp, #0xc0]
    ldr  x0, [sp, #0xb0]
    msr  fpsr, x0
    ldp  x0, x1, [sp, #0xa0]
    msr  nzcv, x0
    msr  fpcr, x1
    ldp  x18, x29, [sp, #0x90]
    ldp  x16, x17, [sp, #0x80]
    ldp  x14, x15, [sp, #0x70]
    ldp  x12, x13, [sp, #0x60]
    ldp  x10, x11, [sp, #0x50]
    ldp  x8, x9, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    add  sp, sp, #0x2d0
    adrp x30, g_proj_return
    ldr  x30, [x30, :lo12:g_proj_return]
    ldr  x8, [x19, #0x10]       // the instruction the projection hook replaced
    br   x30

    .global totkvr_skin_tramp
    .type totkvr_skin_tramp, %function
totkvr_skin_tramp:
    // main+0x28453b4 `bl 0x821e0` (skeleton object, buffer index) comes here; x20 = the model unit.
    mov  x2, x20
    b    totkvr_skin

    .global totkvr_skelcalc_tramp
    .type totkvr_skelcalc_tramp, %function
totkvr_skelcalc_tramp:
    // main+0x4518a4 `blr x8` became `bl` here: x0 = skeleton object, x1 = base matrix, x8 = the world-matrix
    // function to call, x19 = the model unit, x30 = main+0x4518a8.
    stp  x0, x1, [sp, #-0x20]!
    stp  x8, x30, [sp, #0x10]
    mov  x2, x19
    bl   totkvr_skel_pose
    ldp  x8, x30, [sp, #0x10]
    ldp  x0, x1, [sp], #0x20
    br   x8

    .global totkvr_anim_tramp
    .type totkvr_anim_tramp, %function
totkvr_anim_tramp:
    // main+0x2471b0 (actor model update, x19 = actor) branches here. (Comment below is the view tramp's:
    // view matrix it has just written. Everything is saved (the C handler uses floating point), then
    // the replaced instruction runs and control returns to main+0x6289a8. x30 is free at that site: the
    // function is past its prologue and calls others right after (0x6289d0 blr).
    sub  sp, sp, #0x2d0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x9, [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x29, [sp, #0x90]
    mrs  x0, nzcv
    mrs  x1, fpcr
    stp  x0, x1, [sp, #0xa0]
    mrs  x0, fpsr
    str  x0, [sp, #0xb0]
    stp  q0, q1, [sp, #0xc0]
    stp  q2, q3, [sp, #0xe0]
    stp  q4, q5, [sp, #0x100]
    stp  q6, q7, [sp, #0x120]
    stp  q8, q9, [sp, #0x140]
    stp  q10, q11, [sp, #0x160]
    stp  q12, q13, [sp, #0x180]
    stp  q14, q15, [sp, #0x1a0]
    stp  q16, q17, [sp, #0x1c0]
    stp  q18, q19, [sp, #0x1e0]
    stp  q20, q21, [sp, #0x200]
    stp  q22, q23, [sp, #0x220]
    stp  q24, q25, [sp, #0x240]
    stp  q26, q27, [sp, #0x260]
    stp  q28, q29, [sp, #0x280]
    stp  q30, q31, [sp, #0x2a0]
    mov  x0, x19
    bl   totkvr_actor_pose
    ldp  q30, q31, [sp, #0x2a0]
    ldp  q28, q29, [sp, #0x280]
    ldp  q26, q27, [sp, #0x260]
    ldp  q24, q25, [sp, #0x240]
    ldp  q22, q23, [sp, #0x220]
    ldp  q20, q21, [sp, #0x200]
    ldp  q18, q19, [sp, #0x1e0]
    ldp  q16, q17, [sp, #0x1c0]
    ldp  q14, q15, [sp, #0x1a0]
    ldp  q12, q13, [sp, #0x180]
    ldp  q10, q11, [sp, #0x160]
    ldp  q8, q9, [sp, #0x140]
    ldp  q6, q7, [sp, #0x120]
    ldp  q4, q5, [sp, #0x100]
    ldp  q2, q3, [sp, #0xe0]
    ldp  q0, q1, [sp, #0xc0]
    ldr  x0, [sp, #0xb0]
    msr  fpsr, x0
    ldp  x0, x1, [sp, #0xa0]
    msr  nzcv, x0
    msr  fpcr, x1
    ldp  x18, x29, [sp, #0x90]
    ldp  x16, x17, [sp, #0x80]
    ldp  x14, x15, [sp, #0x70]
    ldp  x12, x13, [sp, #0x60]
    ldp  x10, x11, [sp, #0x50]
    ldp  x8, x9, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    add  sp, sp, #0x2d0
    adrp x30, g_anim_return
    ldr  x30, [x30, :lo12:g_anim_return]
    ldr  x0, [sp, #0xe0]        // the instruction the hook replaced (sp is back to the game's)
    br   x30


    // Dynamic frame rate: port of flabanabba8/totk-60fps-1.4.3 dynamic/timing.s (MIT, Copyright its author).
    // main+0x3e6818 `fmul s1, s0, s2` branches here. s0 = frame interval in 1/60 s units, x0 = timing object.
    // s0 becomes the real time since the last call * 60 (1/240 .. 1/20 s; 1/60 s on the first call, for another
    // timing object, or after 1 s or more), the replaced fmul runs, and control returns to main+0x3e681c.
    .global totkvr_dt_tramp
    .type totkvr_dt_tramp, %function
totkvr_dt_tramp:
    stp  x8, x9, [sp, #-96]!
    stp  x10, x11, [sp, #16]
    stp  q2, q3, [sp, #32]
    mrs  x8, cntpct_el0
    adrp x9, totkvr_dt_state
    add  x9, x9, :lo12:totkvr_dt_state
    ldp  x10, x11, [x9]
    stp  x8, x0, [x9]
    cbz  x10, 1f
    cmp  x11, x0
    b.ne 1f
    subs x10, x8, x10
    b.ls 1f
    ucvtf s0, x10
    mrs  x11, cntfrq_el0
    cbz  x11, 1f
    ucvtf s3, x11
    fdiv s0, s0, s3
    fmov s3, #1.0
    fcmp s0, s3
    b.ge 1f
    ldr  s3, 4f
    fmin s0, s0, s3
    ldr  s3, 5f
    fmax s0, s0, s3
    b    2f
1:  ldr  s0, 3f
2:  ldr  s3, 6f
    fmul s0, s0, s3
    ldp  q2, q3, [sp, #32]
    ldp  x10, x11, [sp, #16]
    ldp  x8, x9, [sp], #96
    fmul s1, s0, s2
    b    __module_start - 0x414B000 + 0x3E681C
3:  .word 0x3c888889   // 1/60
4:  .word 0x3d4ccccd   // 1/20
5:  .word 0x3b888889   // 1/240
6:  .word 0x42700000   // 60
    .section .data
    .balign 8
    .global totkvr_dt_state
totkvr_dt_state:
    .quad 0, 0
    .text

    .global totkvr_vi_tramp
    .type totkvr_vi_tramp, %function
totkvr_vi_tramp:
    // main+0xb6388 (`ldur x8, [x29, #-0x60]`, right after the camera values were stored into the block at x8)
    // branches here (stereo_port.inc totkvr_vi_block). x30 is dead there (blr just before); x8 is redefined by
    // the replaced instruction. Returns to main+0xb638c.
    sub  sp, sp, #0x2d0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x9, [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x29, [sp, #0x90]
    mrs  x0, nzcv
    mrs  x1, fpcr
    stp  x0, x1, [sp, #0xa0]
    mrs  x0, fpsr
    str  x0, [sp, #0xb0]
    stp  q0, q1, [sp, #0xc0]
    stp  q2, q3, [sp, #0xe0]
    stp  q4, q5, [sp, #0x100]
    stp  q6, q7, [sp, #0x120]
    stp  q8, q9, [sp, #0x140]
    stp  q10, q11, [sp, #0x160]
    stp  q12, q13, [sp, #0x180]
    stp  q14, q15, [sp, #0x1a0]
    stp  q16, q17, [sp, #0x1c0]
    stp  q18, q19, [sp, #0x1e0]
    stp  q20, q21, [sp, #0x200]
    stp  q22, q23, [sp, #0x220]
    stp  q24, q25, [sp, #0x240]
    stp  q26, q27, [sp, #0x260]
    stp  q28, q29, [sp, #0x280]
    stp  q30, q31, [sp, #0x2a0]
    mov  x0, x8
    bl   totkvr_vi_block
    ldp  q30, q31, [sp, #0x2a0]
    ldp  q28, q29, [sp, #0x280]
    ldp  q26, q27, [sp, #0x260]
    ldp  q24, q25, [sp, #0x240]
    ldp  q22, q23, [sp, #0x220]
    ldp  q20, q21, [sp, #0x200]
    ldp  q18, q19, [sp, #0x1e0]
    ldp  q16, q17, [sp, #0x1c0]
    ldp  q14, q15, [sp, #0x1a0]
    ldp  q12, q13, [sp, #0x180]
    ldp  q10, q11, [sp, #0x160]
    ldp  q8, q9, [sp, #0x140]
    ldp  q6, q7, [sp, #0x120]
    ldp  q4, q5, [sp, #0x100]
    ldp  q2, q3, [sp, #0xe0]
    ldp  q0, q1, [sp, #0xc0]
    ldr  x0, [sp, #0xb0]
    msr  fpsr, x0
    ldp  x0, x1, [sp, #0xa0]
    msr  nzcv, x0
    msr  fpcr, x1
    ldp  x18, x29, [sp, #0x90]
    ldp  x16, x17, [sp, #0x80]
    ldp  x14, x15, [sp, #0x70]
    ldp  x12, x13, [sp, #0x60]
    ldp  x10, x11, [sp, #0x50]
    ldp  x8, x9, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    add  sp, sp, #0x2d0
    adrp x30, g_vi_return
    ldr  x30, [x30, :lo12:g_vi_return]
    ldur x8, [x29, #-0x60]   // the instruction the hook replaced
    br   x30

    .global totkvr_vp_tramp
    .type totkvr_vp_tramp, %function
totkvr_vp_tramp:
    // main+0xa5e40 (`ldr x8, [x19]`, right after the camera values were stored into the block at x8) branches
    // here (stereo_port.inc totkvr_vp_block). x30 is dead there (blr just before); x8 is redefined by the
    // replaced instruction. Returns to main+0xa5e44.
    sub  sp, sp, #0x2d0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x9, [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x29, [sp, #0x90]
    mrs  x0, nzcv
    mrs  x1, fpcr
    stp  x0, x1, [sp, #0xa0]
    mrs  x0, fpsr
    str  x0, [sp, #0xb0]
    stp  q0, q1, [sp, #0xc0]
    stp  q2, q3, [sp, #0xe0]
    stp  q4, q5, [sp, #0x100]
    stp  q6, q7, [sp, #0x120]
    stp  q8, q9, [sp, #0x140]
    stp  q10, q11, [sp, #0x160]
    stp  q12, q13, [sp, #0x180]
    stp  q14, q15, [sp, #0x1a0]
    stp  q16, q17, [sp, #0x1c0]
    stp  q18, q19, [sp, #0x1e0]
    stp  q20, q21, [sp, #0x200]
    stp  q22, q23, [sp, #0x220]
    stp  q24, q25, [sp, #0x240]
    stp  q26, q27, [sp, #0x260]
    stp  q28, q29, [sp, #0x280]
    stp  q30, q31, [sp, #0x2a0]
    mov  x0, x8
    bl   totkvr_vp_block
    ldp  q30, q31, [sp, #0x2a0]
    ldp  q28, q29, [sp, #0x280]
    ldp  q26, q27, [sp, #0x260]
    ldp  q24, q25, [sp, #0x240]
    ldp  q22, q23, [sp, #0x220]
    ldp  q20, q21, [sp, #0x200]
    ldp  q18, q19, [sp, #0x1e0]
    ldp  q16, q17, [sp, #0x1c0]
    ldp  q14, q15, [sp, #0x1a0]
    ldp  q12, q13, [sp, #0x180]
    ldp  q10, q11, [sp, #0x160]
    ldp  q8, q9, [sp, #0x140]
    ldp  q6, q7, [sp, #0x120]
    ldp  q4, q5, [sp, #0x100]
    ldp  q2, q3, [sp, #0xe0]
    ldp  q0, q1, [sp, #0xc0]
    ldr  x0, [sp, #0xb0]
    msr  fpsr, x0
    ldp  x0, x1, [sp, #0xa0]
    msr  nzcv, x0
    msr  fpcr, x1
    ldp  x18, x29, [sp, #0x90]
    ldp  x16, x17, [sp, #0x80]
    ldp  x14, x15, [sp, #0x70]
    ldp  x12, x13, [sp, #0x60]
    ldp  x10, x11, [sp, #0x50]
    ldp  x8, x9, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    add  sp, sp, #0x2d0
    adrp x30, g_vp_return
    ldr  x30, [x30, :lo12:g_vp_return]
    ldr  x8, [x19]   // the instruction the hook replaced
    br   x30

    .global totkvr_decal_tramp
    .type totkvr_decal_tramp, %function
totkvr_decal_tramp:
    // main+0xcc640 (`ldr x8, [x20]`, right after the camera values were stored into the block at x8) branches
    // here (stereo_port.inc totkvr_decal_block). x8 is redefined by the replaced instruction. Returns to main+0xcc644.
    sub  sp, sp, #0x2d0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x9, [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x29, [sp, #0x90]
    mrs  x0, nzcv
    mrs  x1, fpcr
    stp  x0, x1, [sp, #0xa0]
    mrs  x0, fpsr
    str  x0, [sp, #0xb0]
    stp  q0, q1, [sp, #0xc0]
    stp  q2, q3, [sp, #0xe0]
    stp  q4, q5, [sp, #0x100]
    stp  q6, q7, [sp, #0x120]
    stp  q8, q9, [sp, #0x140]
    stp  q10, q11, [sp, #0x160]
    stp  q12, q13, [sp, #0x180]
    stp  q14, q15, [sp, #0x1a0]
    stp  q16, q17, [sp, #0x1c0]
    stp  q18, q19, [sp, #0x1e0]
    stp  q20, q21, [sp, #0x200]
    stp  q22, q23, [sp, #0x220]
    stp  q24, q25, [sp, #0x240]
    stp  q26, q27, [sp, #0x260]
    stp  q28, q29, [sp, #0x280]
    stp  q30, q31, [sp, #0x2a0]
    mov  x0, x8
    bl   totkvr_decal_block
    ldp  q30, q31, [sp, #0x2a0]
    ldp  q28, q29, [sp, #0x280]
    ldp  q26, q27, [sp, #0x260]
    ldp  q24, q25, [sp, #0x240]
    ldp  q22, q23, [sp, #0x220]
    ldp  q20, q21, [sp, #0x200]
    ldp  q18, q19, [sp, #0x1e0]
    ldp  q16, q17, [sp, #0x1c0]
    ldp  q14, q15, [sp, #0x1a0]
    ldp  q12, q13, [sp, #0x180]
    ldp  q10, q11, [sp, #0x160]
    ldp  q8, q9, [sp, #0x140]
    ldp  q6, q7, [sp, #0x120]
    ldp  q4, q5, [sp, #0x100]
    ldp  q2, q3, [sp, #0xe0]
    ldp  q0, q1, [sp, #0xc0]
    ldr  x0, [sp, #0xb0]
    msr  fpsr, x0
    ldp  x0, x1, [sp, #0xa0]
    msr  nzcv, x0
    msr  fpcr, x1
    ldp  x18, x29, [sp, #0x90]
    ldp  x16, x17, [sp, #0x80]
    ldp  x14, x15, [sp, #0x70]
    ldp  x12, x13, [sp, #0x60]
    ldp  x10, x11, [sp, #0x50]
    ldp  x8, x9, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    add  sp, sp, #0x2d0
    adrp x30, g_decal_return
    ldr  x30, [x30, :lo12:g_decal_return]
    ldr  x8, [x20]   // the instruction the hook replaced
    br   x30

    .global totkvr_gloom_tramp
    .type totkvr_gloom_tramp, %function
totkvr_gloom_tramp:
    // main+0x119914 (`mov w12, #1`, right after the gloom volume block was stored at x12) branches here
    // (stereo_port.inc totkvr_gloom_block). x12 is redefined by the replaced instruction. Returns to main+0x119918.
    sub  sp, sp, #0x2d0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x9, [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x29, [sp, #0x90]
    mrs  x0, nzcv
    mrs  x1, fpcr
    stp  x0, x1, [sp, #0xa0]
    mrs  x0, fpsr
    str  x0, [sp, #0xb0]
    stp  q0, q1, [sp, #0xc0]
    stp  q2, q3, [sp, #0xe0]
    stp  q4, q5, [sp, #0x100]
    stp  q6, q7, [sp, #0x120]
    stp  q8, q9, [sp, #0x140]
    stp  q10, q11, [sp, #0x160]
    stp  q12, q13, [sp, #0x180]
    stp  q14, q15, [sp, #0x1a0]
    stp  q16, q17, [sp, #0x1c0]
    stp  q18, q19, [sp, #0x1e0]
    stp  q20, q21, [sp, #0x200]
    stp  q22, q23, [sp, #0x220]
    stp  q24, q25, [sp, #0x240]
    stp  q26, q27, [sp, #0x260]
    stp  q28, q29, [sp, #0x280]
    stp  q30, q31, [sp, #0x2a0]
    mov  x0, x12
    mov  x1, x26            // the builder's context: [x26+0x20] = the view record whose +0x118 view it used
    bl   totkvr_gloom_block
    ldp  q30, q31, [sp, #0x2a0]
    ldp  q28, q29, [sp, #0x280]
    ldp  q26, q27, [sp, #0x260]
    ldp  q24, q25, [sp, #0x240]
    ldp  q22, q23, [sp, #0x220]
    ldp  q20, q21, [sp, #0x200]
    ldp  q18, q19, [sp, #0x1e0]
    ldp  q16, q17, [sp, #0x1c0]
    ldp  q14, q15, [sp, #0x1a0]
    ldp  q12, q13, [sp, #0x180]
    ldp  q10, q11, [sp, #0x160]
    ldp  q8, q9, [sp, #0x140]
    ldp  q6, q7, [sp, #0x120]
    ldp  q4, q5, [sp, #0x100]
    ldp  q2, q3, [sp, #0xe0]
    ldp  q0, q1, [sp, #0xc0]
    ldr  x0, [sp, #0xb0]
    msr  fpsr, x0
    ldp  x0, x1, [sp, #0xa0]
    msr  nzcv, x0
    msr  fpcr, x1
    ldp  x18, x29, [sp, #0x90]
    ldp  x16, x17, [sp, #0x80]
    ldp  x14, x15, [sp, #0x70]
    ldp  x12, x13, [sp, #0x60]
    ldp  x10, x11, [sp, #0x50]
    ldp  x8, x9, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    add  sp, sp, #0x2d0
    adrp x30, g_gloom_return
    ldr  x30, [x30, :lo12:g_gloom_return]
    mov  w12, #1     // the instruction the hook replaced
    br   x30

    .global totkvr_campos_tramp
    .type totkvr_campos_tramp, %function
totkvr_campos_tramp:
    // main+0x3439b0 (`str w9, [x8, #0x4c]`, the last store of the camera position block at x8) branches here
    // (stereo_port.inc totkvr_campos_block). Returns to main+0x3439b4. x30 is not live there (saved in the
    // function's frame, calls follow).
    str  w9, [x8, #0x4c]     // the instruction the hook replaced
    sub  sp, sp, #0x2d0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x9, [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x29, [sp, #0x90]
    mrs  x0, nzcv
    mrs  x1, fpcr
    stp  x0, x1, [sp, #0xa0]
    mrs  x0, fpsr
    str  x0, [sp, #0xb0]
    stp  q0, q1, [sp, #0xc0]
    stp  q2, q3, [sp, #0xe0]
    stp  q4, q5, [sp, #0x100]
    stp  q6, q7, [sp, #0x120]
    stp  q8, q9, [sp, #0x140]
    stp  q10, q11, [sp, #0x160]
    stp  q12, q13, [sp, #0x180]
    stp  q14, q15, [sp, #0x1a0]
    stp  q16, q17, [sp, #0x1c0]
    stp  q18, q19, [sp, #0x1e0]
    stp  q20, q21, [sp, #0x200]
    stp  q22, q23, [sp, #0x220]
    stp  q24, q25, [sp, #0x240]
    stp  q26, q27, [sp, #0x260]
    stp  q28, q29, [sp, #0x280]
    stp  q30, q31, [sp, #0x2a0]
    mov  x0, x8
    bl   totkvr_campos_block
    ldp  q30, q31, [sp, #0x2a0]
    ldp  q28, q29, [sp, #0x280]
    ldp  q26, q27, [sp, #0x260]
    ldp  q24, q25, [sp, #0x240]
    ldp  q22, q23, [sp, #0x220]
    ldp  q20, q21, [sp, #0x200]
    ldp  q18, q19, [sp, #0x1e0]
    ldp  q16, q17, [sp, #0x1c0]
    ldp  q14, q15, [sp, #0x1a0]
    ldp  q12, q13, [sp, #0x180]
    ldp  q10, q11, [sp, #0x160]
    ldp  q8, q9, [sp, #0x140]
    ldp  q6, q7, [sp, #0x120]
    ldp  q4, q5, [sp, #0x100]
    ldp  q2, q3, [sp, #0xe0]
    ldp  q0, q1, [sp, #0xc0]
    ldr  x0, [sp, #0xb0]
    msr  fpsr, x0
    ldp  x0, x1, [sp, #0xa0]
    msr  nzcv, x0
    msr  fpcr, x1
    ldp  x18, x29, [sp, #0x90]
    ldp  x16, x17, [sp, #0x80]
    ldp  x14, x15, [sp, #0x70]
    ldp  x12, x13, [sp, #0x60]
    ldp  x10, x11, [sp, #0x50]
    ldp  x8, x9, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    add  sp, sp, #0x2d0
    adrp x30, g_campos_return
    ldr  x30, [x30, :lo12:g_campos_return]
    br   x30

    .global totkvr_vpblk_tramp
    .type totkvr_vpblk_tramp, %function
totkvr_vpblk_tramp:
    // main+0x5e7cb8 (`ldr x8, [x19, #0x18]`, right after the view*projection rows were stored at x9) branches
    // here (stereo_port.inc totkvr_vpblk_block). x30 is dead there (blr just before); x8 is redefined by the
    // replaced instruction. Returns to main+0x5e7cbc.
    sub  sp, sp, #0x2d0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x9, [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x29, [sp, #0x90]
    mrs  x0, nzcv
    mrs  x1, fpcr
    stp  x0, x1, [sp, #0xa0]
    mrs  x0, fpsr
    str  x0, [sp, #0xb0]
    stp  q0, q1, [sp, #0xc0]
    stp  q2, q3, [sp, #0xe0]
    stp  q4, q5, [sp, #0x100]
    stp  q6, q7, [sp, #0x120]
    stp  q8, q9, [sp, #0x140]
    stp  q10, q11, [sp, #0x160]
    stp  q12, q13, [sp, #0x180]
    stp  q14, q15, [sp, #0x1a0]
    stp  q16, q17, [sp, #0x1c0]
    stp  q18, q19, [sp, #0x1e0]
    stp  q20, q21, [sp, #0x200]
    stp  q22, q23, [sp, #0x220]
    stp  q24, q25, [sp, #0x240]
    stp  q26, q27, [sp, #0x260]
    stp  q28, q29, [sp, #0x280]
    stp  q30, q31, [sp, #0x2a0]
    mov  x0, x9
    bl   totkvr_vpblk_block
    ldp  q30, q31, [sp, #0x2a0]
    ldp  q28, q29, [sp, #0x280]
    ldp  q26, q27, [sp, #0x260]
    ldp  q24, q25, [sp, #0x240]
    ldp  q22, q23, [sp, #0x220]
    ldp  q20, q21, [sp, #0x200]
    ldp  q18, q19, [sp, #0x1e0]
    ldp  q16, q17, [sp, #0x1c0]
    ldp  q14, q15, [sp, #0x1a0]
    ldp  q12, q13, [sp, #0x180]
    ldp  q10, q11, [sp, #0x160]
    ldp  q8, q9, [sp, #0x140]
    ldp  q6, q7, [sp, #0x120]
    ldp  q4, q5, [sp, #0x100]
    ldp  q2, q3, [sp, #0xe0]
    ldp  q0, q1, [sp, #0xc0]
    ldr  x0, [sp, #0xb0]
    msr  fpsr, x0
    ldp  x0, x1, [sp, #0xa0]
    msr  nzcv, x0
    msr  fpcr, x1
    ldp  x18, x29, [sp, #0x90]
    ldp  x16, x17, [sp, #0x80]
    ldp  x14, x15, [sp, #0x70]
    ldp  x12, x13, [sp, #0x60]
    ldp  x10, x11, [sp, #0x50]
    ldp  x8, x9, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    add  sp, sp, #0x2d0
    adrp x30, g_vpblk_return
    ldr  x30, [x30, :lo12:g_vpblk_return]
    ldr  x8, [x19, #0x18]   // the instruction the hook replaced
    br   x30

    .global totkvr_plight2_tramp
    .type totkvr_plight2_tramp, %function
totkvr_plight2_tramp:
    // main+0x2392c (`ldr x8, [x19, #0x60]`, right after the light rows were stored at x10) branches here
    // (stereo_port.inc totkvr_plight_block). x30 is dead there (no call since main+0x23644); x8 is redefined by
    // the replaced instruction. Returns to main+0x23930.
    sub  sp, sp, #0x2d0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x9, [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x29, [sp, #0x90]
    mrs  x0, nzcv
    mrs  x1, fpcr
    stp  x0, x1, [sp, #0xa0]
    mrs  x0, fpsr
    str  x0, [sp, #0xb0]
    stp  q0, q1, [sp, #0xc0]
    stp  q2, q3, [sp, #0xe0]
    stp  q4, q5, [sp, #0x100]
    stp  q6, q7, [sp, #0x120]
    stp  q8, q9, [sp, #0x140]
    stp  q10, q11, [sp, #0x160]
    stp  q12, q13, [sp, #0x180]
    stp  q14, q15, [sp, #0x1a0]
    stp  q16, q17, [sp, #0x1c0]
    stp  q18, q19, [sp, #0x1e0]
    stp  q20, q21, [sp, #0x200]
    stp  q22, q23, [sp, #0x220]
    stp  q24, q25, [sp, #0x240]
    stp  q26, q27, [sp, #0x260]
    stp  q28, q29, [sp, #0x280]
    stp  q30, q31, [sp, #0x2a0]
    mov  x0, x10
    bl   totkvr_plight_block
    ldp  q30, q31, [sp, #0x2a0]
    ldp  q28, q29, [sp, #0x280]
    ldp  q26, q27, [sp, #0x260]
    ldp  q24, q25, [sp, #0x240]
    ldp  q22, q23, [sp, #0x220]
    ldp  q20, q21, [sp, #0x200]
    ldp  q18, q19, [sp, #0x1e0]
    ldp  q16, q17, [sp, #0x1c0]
    ldp  q14, q15, [sp, #0x1a0]
    ldp  q12, q13, [sp, #0x180]
    ldp  q10, q11, [sp, #0x160]
    ldp  q8, q9, [sp, #0x140]
    ldp  q6, q7, [sp, #0x120]
    ldp  q4, q5, [sp, #0x100]
    ldp  q2, q3, [sp, #0xe0]
    ldp  q0, q1, [sp, #0xc0]
    ldr  x0, [sp, #0xb0]
    msr  fpsr, x0
    ldp  x0, x1, [sp, #0xa0]
    msr  nzcv, x0
    msr  fpcr, x1
    ldp  x18, x29, [sp, #0x90]
    ldp  x16, x17, [sp, #0x80]
    ldp  x14, x15, [sp, #0x70]
    ldp  x12, x13, [sp, #0x60]
    ldp  x10, x11, [sp, #0x50]
    ldp  x8, x9, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    add  sp, sp, #0x2d0
    adrp x30, g_plight2_return
    ldr  x30, [x30, :lo12:g_plight2_return]
    ldr  x8, [x19, #0x60]   // the instruction the hook replaced
    br   x30

    .global totkvr_rainbox_tramp
    .type totkvr_rainbox_tramp, %function
totkvr_rainbox_tramp:
    // main+0x613008 (`ldrsb w1, [x20, #0x3d]`, right after the rain box block's last store at x10) branches here
    // (stereo_port.inc totkvr_rainbox_block, x21 = the draw context: [x21+0x10] is the camera object it was built from;
    // x25 held it too but only in the first pass of the per-layer loop, main+0x61300c reuses x25). x30 is dead there (saved in
    // the function's frame; bl main+0xfab4 follows); w1 is redefined by the replaced instruction. Returns to main+0x61300c.
    sub  sp, sp, #0x2d0
    stp  x0, x1, [sp, #0x00]
    stp  x2, x3, [sp, #0x10]
    stp  x4, x5, [sp, #0x20]
    stp  x6, x7, [sp, #0x30]
    stp  x8, x9, [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x29, [sp, #0x90]
    mrs  x0, nzcv
    mrs  x1, fpcr
    stp  x0, x1, [sp, #0xa0]
    mrs  x0, fpsr
    str  x0, [sp, #0xb0]
    stp  q0, q1, [sp, #0xc0]
    stp  q2, q3, [sp, #0xe0]
    stp  q4, q5, [sp, #0x100]
    stp  q6, q7, [sp, #0x120]
    stp  q8, q9, [sp, #0x140]
    stp  q10, q11, [sp, #0x160]
    stp  q12, q13, [sp, #0x180]
    stp  q14, q15, [sp, #0x1a0]
    stp  q16, q17, [sp, #0x1c0]
    stp  q18, q19, [sp, #0x1e0]
    stp  q20, q21, [sp, #0x200]
    stp  q22, q23, [sp, #0x220]
    stp  q24, q25, [sp, #0x240]
    stp  q26, q27, [sp, #0x260]
    stp  q28, q29, [sp, #0x280]
    stp  q30, q31, [sp, #0x2a0]
    mov  x0, x10
    mov  x1, x21
    bl   totkvr_rainbox_block
    ldp  q30, q31, [sp, #0x2a0]
    ldp  q28, q29, [sp, #0x280]
    ldp  q26, q27, [sp, #0x260]
    ldp  q24, q25, [sp, #0x240]
    ldp  q22, q23, [sp, #0x220]
    ldp  q20, q21, [sp, #0x200]
    ldp  q18, q19, [sp, #0x1e0]
    ldp  q16, q17, [sp, #0x1c0]
    ldp  q14, q15, [sp, #0x1a0]
    ldp  q12, q13, [sp, #0x180]
    ldp  q10, q11, [sp, #0x160]
    ldp  q8, q9, [sp, #0x140]
    ldp  q6, q7, [sp, #0x120]
    ldp  q4, q5, [sp, #0x100]
    ldp  q2, q3, [sp, #0xe0]
    ldp  q0, q1, [sp, #0xc0]
    ldr  x0, [sp, #0xb0]
    msr  fpsr, x0
    ldp  x0, x1, [sp, #0xa0]
    msr  nzcv, x0
    msr  fpcr, x1
    ldp  x18, x29, [sp, #0x90]
    ldp  x16, x17, [sp, #0x80]
    ldp  x14, x15, [sp, #0x70]
    ldp  x12, x13, [sp, #0x60]
    ldp  x10, x11, [sp, #0x50]
    ldp  x8, x9, [sp, #0x40]
    ldp  x6, x7, [sp, #0x30]
    ldp  x4, x5, [sp, #0x20]
    ldp  x2, x3, [sp, #0x10]
    ldp  x0, x1, [sp, #0x00]
    add  sp, sp, #0x2d0
    adrp x30, g_rainbox_return
    ldr  x30, [x30, :lo12:g_rainbox_return]
    ldrsb w1, [x20, #0x3d]  // the instruction the hook replaced
    br   x30

// Shop / talk screens (2026-11-25; main.c totkvr_scr_*, BetterVR IsShowingMenu): the first instruction of the
// MessageDialogScreen and UIShopMenuScreen constructors and destructors (x0 = the screen; x16 is free at a function's
// entry). The screen goes to g_scr_arg first: SAVE_CALL_RESTORE puts the flags in x0 before the call.
    .global totkvr_scr_dlg_made_tramp
    .hidden totkvr_scr_dlg_made_tramp
totkvr_scr_dlg_made_tramp:          // main+0xd43d6c, the dialog screen constructor's first instruction (x0 = the screen)
    adrp x16, g_scr_arg              // the screen for the handler (SAVE_CALL_RESTORE puts the flags in x0)
    str  x0, [x16, :lo12:g_scr_arg]
    SAVE_CALL_RESTORE totkvr_scr_dlg_made
    stp  x29, x30, [sp, #-0x30]!    // the instruction the hook replaced
    adrp x16, g_scr_ret
    add  x16, x16, :lo12:g_scr_ret
    ldr  x16, [x16, #0]
    br   x16

    .global totkvr_scr_shop_made_tramp
    .hidden totkvr_scr_shop_made_tramp
totkvr_scr_shop_made_tramp:         // main+0x217bb2c, the shop screen constructor's first instruction
    adrp x16, g_scr_arg
    str  x0, [x16, :lo12:g_scr_arg]
    SAVE_CALL_RESTORE totkvr_scr_shop_made
    stp  x29, x30, [sp, #-0x30]!
    adrp x16, g_scr_ret
    add  x16, x16, :lo12:g_scr_ret
    ldr  x16, [x16, #8]
    br   x16

    .global totkvr_scr_dlg_gone_tramp
    .hidden totkvr_scr_dlg_gone_tramp
totkvr_scr_dlg_gone_tramp:          // main+0x215ef54 (replaced: adrp x8, #0x372b000)
    adrp x16, g_scr_arg
    str  x0, [x16, :lo12:g_scr_arg]
    SAVE_CALL_RESTORE totkvr_scr_dlg_gone
    adrp x16, g_scr_page
    ldr  x8, [x16, :lo12:g_scr_page] // what the replaced adrp put in x8
    adrp x16, g_scr_ret
    add  x16, x16, :lo12:g_scr_ret
    ldr  x16, [x16, #16]
    br   x16

    .global totkvr_scr_shop_gone_tramp
    .hidden totkvr_scr_shop_gone_tramp
totkvr_scr_shop_gone_tramp:         // main+0x217bc20 (replaced: stp x29, x30, [sp, #-0x20]!)
    adrp x16, g_scr_arg
    str  x0, [x16, :lo12:g_scr_arg]
    SAVE_CALL_RESTORE totkvr_scr_shop_gone
    stp  x29, x30, [sp, #-0x20]!
    adrp x16, g_scr_ret
    add  x16, x16, :lo12:g_scr_ret
    ldr  x16, [x16, #24]
    br   x16
