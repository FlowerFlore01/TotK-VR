// TotK VR code module (exefs/subsdk9): module header. The game's rtld finds MOD0 through the word at
// module start + 4, relocates the module, links its ModuleObject (__nx_module_runtime) and calls
// DT_INIT (set to totkvr_module_init by -init in build.cmd). Same layout as libnx/exlaunch.

    .section .crt0, "ax"
    .global __module_start
__module_start:
    .word 0
    .word __nx_mod0 - __module_start

    .align 2
__nx_mod0:
    .ascii "MOD0"
    .word _DYNAMIC              - __nx_mod0
    .word __bss_start__         - __nx_mod0
    .word __bss_end__           - __nx_mod0
    .word __eh_frame_hdr_start  - __nx_mod0
    .word __eh_frame_hdr_end    - __nx_mod0
    .word __nx_module_runtime   - __nx_mod0

// Hook table at fixed offsets: tools/gen_patch.py branches main's hook sites here
// (main + S9_FROM_MAIN + offset). Never move or reorder entries.
    .org 0x40
    b totkvr_cam_tramp          // +0x40: main+0x628c14 camera-update counter
    b totkvr_draw_frame         // +0x44: main+0x2dab74 procFrame_'s procDraw_ call (bl): draw per eye
    b totkvr_window_present     // +0x48: main+0x2dc2a8 present_'s window present call (bl): skip eye 0
    b totkvr_marker_tramp       // +0x4c: main+0x973e8 per-layer draw call (bl): 3D/UI marker per eye
    b totkvr_record_hook        // +0x50: main+0x3e5e8c renderer frame call 0x74240 (bl): remember args
    b totkvr_view_set           // +0x54: main+0xbea74/0xbeabc/0xbeb14 3D view setup 0xb33e8 (bl): per eye
    b totkvr_scene_build        // +0x58: main+0x8e4130 world GameScene build 0x8e4d6c (bl): add right-eye layer
    b totkvr_system_task        // +0x5c: main+0xd46ee0 gsys::SystemTask ctor 0xd471a4 (bl): texture pool size
    b totkvr_g_tramp            // +0x60: main+0x6285a4 call of 0x629790 (bl): local reflection source for both views
    b totkvr_fog_tramp          // +0x64: main+0x7a9764 call of 0x1c1e40 (bl): keep the fog texture for the second view
    b totkvr_fog_sim            // +0x68: main+0x9291c call of 0xe9390 (bl): the fog simulation runs for view 0 only
    b totkvr_hl_mask_tramp      // +0x6c: main+0x585ac8 call of 0x2830850 (bl): highlight mask also for view 1
    b totkvr_hl_param_tramp     // +0x70: main+0x585aec call of 0x283086c (bl): highlight parameters also for view 1
    b totkvr_view_tramp         // +0x74: end of the view hook cave (main+0x6289a4): first-person base yaw
    b totkvr_skin_tramp         // +0x78: main+0x28453b4 call of 0x821e0 (bl): bone world matrices before skinning
    b totkvr_skelcalc_tramp     // +0x7c: main+0x4518a4 call of the skeleton world-matrix function (blr x8): Link's pose first
    b totkvr_anim_tramp         // +0x80: main+0x2471b0 in the actor model update: Link's pose after animation
    b totkvr_dt_tramp           // +0x84: main+0x3e6818 frame interval: real elapsed time (dynamic frame rate)
    b totkvr_proj_tramp         // +0x88: main+0x628c8c render projection: combined FOV (BetterVR, stereo_port.inc)
    b totkvr_vfx_copy           // +0x8c: main+0x73a8e8 vfx2 view block copy (bl memcpy): particles per eye (BetterVR)
    b totkvr_shadow17           // +0x90: main+0x86238c camera block slot 17 copy (bl memcpy): shadow matrices per eye (BetterVR)
    b totkvr_view_copy          // +0x94: main+0xfec50 view uniform block copy (bl memcpy): camera values per eye
    b totkvr_half_copy          // +0x98: main+0x10db04 half-resolution camera block view copy (bl memcpy): per eye
    b totkvr_drawcam_copy       // +0x9c: main+0xe360c draw-time camera block view copy (bl memcpy): per eye
    b totkvr_light_copy         // +0xa0: main+0x6829f4 light system view block copy (bl memcpy): per eye
    b totkvr_vi_tramp           // +0xa4: main+0xb6388 in-place camera block (view, inverse view): per eye
    b totkvr_vp_tramp           // +0xa8: main+0xa5e40 in-place camera block (view, projection): per eye
    b totkvr_ring_copy          // +0xac: main+0xee8e0 callers (bl): per-draw uniform data with the camera, per eye
    b totkvr_ring_copy_out      // +0xb0: main+0x13ab90 callers (bl): per-draw uniform data with the camera, per eye
    b totkvr_vpblk_tramp        // +0xb4: main+0x5e7cb8 in-place view*projection block: per eye
    b totkvr_plight_set         // +0xb8: main+0x1ed30f8 point light setData (bl 0x1ecb380): per eye (BetterVR)
    b totkvr_plight2_tramp      // +0xbc: main+0x2392c light manager point light block (in place): per eye
    b totkvr_frustum_update     // +0xc0: main+0x684f98 gameplay frustum (bl 0x649ed0): eye planes (BetterVR visibility)
    b totkvr_hud_marker         // +0xc4: HUD screens' world-to-layout calls (bl 0x6dfbc0): onto the panel (BetterVR)
    b totkvr_stamina_pos        // +0xc8: stamina wheel's world-to-layout calls (bl 0x6dfbc0): fixed in first person (BetterVR)
    b totkvr_sky_copy           // +0xcc: main+0xf88f8 view constant block copy (bl memcpy): sky with the eyes' average projection (BetterVR)
    b totkvr_decal_tramp        // +0xd0: main+0xcc640 in-place camera block (view*projection, inverse view): per eye
    b totkvr_gloom_tramp        // +0xd4: main+0x119914 gloom volume block (view-space centre): per eye (BetterVR point lights)
    b totkvr_campos_tramp       // +0xd8: main+0x3439b0 camera world position block: per eye
    b totkvr_mv_copy            // +0xdc: main+0xe6308 model-view block copy (bl memcpy; the Ultrahand glue): per eye
    b totkvr_spot_done          // +0xe0: main+0x1ed1cb8 / 0x1edec24 cone light block finish (bl 0xc564d0): per eye (BetterVR spot lights)
    b totkvr_rainbox_tramp      // +0xe4: main+0x613008 camera-anchored rain box block (slot 12, 0xc0): per eye
    b totkvr_occ_map            // +0xe8: main+0x760e64 bl 0x76b0ac, the once-per-frame 192x192 / 96x96 map: mono section
    b totkvr_scr_dlg_made_tramp // +0xec: main+0xd43d6c MessageDialogScreen constructor: talk box -> menu controls (BetterVR)
    b totkvr_scr_shop_made_tramp // +0xf0: main+0x217bb2c UIShopMenuScreen constructor: shop menu -> menu controls
    b totkvr_scr_dlg_gone_tramp // +0xf4: main+0x215ef54 MessageDialogScreen destructor
    b totkvr_scr_shop_gone_tramp // +0xf8: main+0x217bc20 UIShopMenuScreen destructor

    .section .bss.~module_runtime, "aw", %nobits
    .align 3
__nx_module_runtime:
    .space 0x200
