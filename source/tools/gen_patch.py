"""Generates launcher/TotKVR.pchtxt: the TotK 1.4.3 input hook + mailbox (BetterVR-style hooked VPADRead).

Usage: python gen_patch.py <dumped main .nso>   (the dump is only read, to check the hooked instruction)

What the patch does (all addresses main-text-relative, see TOTK_VR_HANDOFF_1.md):
- main+0x47aec0 is the Switch npad device calc (sead controller device). After it has read every pad slot
  it returns through 0x47b074. We replace that instruction with a branch into the zero-filled tail of the
  text segment (0x2bb9c00..0x2bba000), which:
    if mailbox.active: for every polled slot whose style is not "none", OR mailbox.buttons into all 16
    NpadState history entries and add the mailbox sticks (clamped to +-32767), like BetterVR's
    hook_InjectXRInput ORs XR state into VPADStatus after the real VPADRead.
  then runs the replaced instruction and branches back.
- The mailbox lives in the same tail (guest only reads it). The layer finds it by its magic and writes it.
  Without the layer it stays zero, so the hook changes nothing.
Keep MAILBOX_* in sync with common/mailbox_layout.h.
"""
import os
import struct
import sys

BUILD_ID = "277178B7DBA1B6D4949A84778D4ABC58B31B34F5"
HOOK_AT = 0x47B074
HOOK_ORIGINAL = 0xA9484FF4  # ldp x20, x19, [sp, #0x80] (word read from the dump)
CAVE_AT = 0x2BB9C00
CAVE_END = 0x2BBA000
MAILBOX_AT = 0x2BB9F80
MAILBOX_MAGIC = b"TotKVR.InputMBX1"  # 16 bytes

# Camera-update counter (BetterVR's IsInGame: "camera updated within the last 4 frames").
# main+0x628c14 is inside the game camera calc (writes the sead look-at matrix at +0x2b4..+0x2e0,
# then the perspective projection). x8 is reloaded by the hooked instruction and w21 is set by the
# next one (mov w21, #1), so both are free at the hook.
CAM_HOOK_AT = 0x628C14
CAM_HOOK_ORIGINAL = 0xF9400E68  # ldr x8, [x19, #0x18]
# The subsdk9 code module (module/): Lichii loads rtld, main, subsdk0..9, sdk back to back, so
# subsdk9 sits at a fixed distance from main (main and subsdk0 sizes; logged by the layer as
# "Code module (subsdk9) loaded: main+0x414b000"). Hook sites branch to its hook table
# (module/crt0.S); entries are at fixed offsets from the module start.
S9_FROM_MAIN = 0x414B000
S9_CAM_TRAMP = 0x40  # camera-update counter (CAM_HOOK_AT)
# Stereo (BetterVR procFrame, TotK form): the live framework's procFrame_ (0x2daa20, vtable
# 0x394e7a8; 0x2a710 is the unused parent's) calls procDraw_ (vtable +0xe8) with `blr x8` here; it
# becomes `bl` to the module, which draws once per eye. Same return address.
DRAW_HOOK_AT = 0x2DAB74
DRAW_HOOK_ORIGINAL = 0xD63F0100  # blr x8
S9_DRAW_FRAME = 0x44
# Pacing: present_ (0x2dc1e4) calls the window present (vtable +0x100: nvnQueuePresentTexture +
# nvnWindowAcquireTexture) with `blr x8` here; the module skips it for eye 0 (one window present
# per game frame).
PRESENT_HOOK_AT = 0x2DC2A8
PRESENT_HOOK_ORIGINAL = 0xD63F0100  # blr x8
S9_WINDOW_PRESENT = 0x48
S9_MARKER = 0x4C  # 3D/UI marker per eye (MARKER_HOOK_AT `bl 0x97fb0` becomes `bl` here)
# Two-layer stereo (one recording, two views) replaces the double draw: the draw and window-present
# hooks stay unpatched (original instructions) unless this is set.
DOUBLE_DRAW = False
# Per-eye recording (BetterVR calcDraw per eye): call sites whose `bl` is redirected to the module
# (which calls the original target itself). (site, original target, hook-table offset)
S9_CALL_HOOKS = (
    (0x8E4130, 0x8E4D6C, 0x58), # world GameScene build: the module adds a right-eye layer (2 views)
    (0x3E5E8C, 0x74240, 0x50),  # ModuleSystem job -> agl::lyr renderer frame (record): camera copy
    (0xBEA74, 0xB33E8, 0x54),   # 3D view setup, view 0: per-eye view
    (0xBEABC, 0xB33E8, 0x54),   # view 1
    (0xBEB14, 0xB33E8, 0x54),   # view 2
    (0xD46EE0, 0xD471A4, 0x5C), # gsys::SystemTask ctor: texture pool size + room for the right eye's own image
    (0x6285A4, 0x629790, 0x60), # area code sets the local reflection source for the main view only: also view 1
    (0x7A9764, 0x1C1E40, 0x64), # fog simulation texture released after the first view: keep it for view 1
    (0x9291C, 0xE9390, 0x68),   # fog simulation: view 0 only (its request flag can arrive between the two views)
    (0x585AC8, 0x2830850, 0x6C), # ability highlight: mask byte written for view 0 only: also view 1
    (0x585AEC, 0x283086C, 0x70), # ability highlight: parameters written for view 0 only: also view 1
    (0x28453B4, 0x821E0, 0x78), # model unit: skeleton world matrices -> skinning block (Link's body pose goes in before it)
    (0x7DA64, 0x821E0, 0x78),    # the same call from the model unit's other update paths
    (0x104F574, 0x821E0, 0x78),
    (0x73A8E8, 0x2BB7BD0, 0x8C), # vfx2 view block copy (memcpy 0xc80): particles per eye (BetterVR updateParticles.cpp)
    (0x73A9A8, 0x2BB7BD0, 0x8C), # the same 0xc80 view struct copied into a second block ([obj+0x98], bound slot 14): per eye
    (0x86238C, 0x2BB7BD0, 0x90), # camera block slot 17 copy (memcpy 0x40): shadow matrices per eye (BetterVR updateShadows.cpp)
    (0xFEC50, 0x2BB7BD0, 0x94),  # world view uniform block copy (memcpy 0x300): camera values per eye
    (0x10DB04, 0x2BB7BD0, 0x98), # half-resolution camera block, view copy (memcpy 0x30): per eye
    (0xE360C, 0x2BB7BD0, 0x9C),  # draw-time camera block, view copy (memcpy 0x30): per eye
    (0xE6308, 0x2BB7BD0, 0xDC),  # model-view block copy (memcpy 0x90; the Ultrahand glue): view * model per eye
    (0x1ED1CB8, 0xC564D0, 0xE0),  # cone light writer 1: block finish (every row stored): per eye (BetterVR spot lights)
    (0x1EDEC24, 0xC564D0, 0xE0),  # cone light writer 2
    (0x760E64, 0x76B0AC, 0xE8),  # once-per-frame 192x192 / 96x96 map: mono section (BetterVR mono_drawDepthShadow)
    (0xF8784, 0x2BB7BD0, 0x8C),  # second vfx view block copy (memcpy 0x250, bound slot 8): particles per eye
    (0xF88F8, 0x2BB7BD0, 0xCC),  # sky ray parameters: the eyes' average projection (BetterVR hook_getStereoProjection)
    (0x6DE94C, 0x6DFBC0, 0xC8), (0x6DEBF8, 0x6DFBC0, 0xC8),  # stamina wheel fixed in first person (BetterVR)
    (0x21363F8, 0x6DFBC0, 0xC4), (0x2136F84, 0x6DFBC0, 0xC4),  # HUD markers onto the panel (BetterVR hook_PlaceScreenMarker)
    (0x213B5B4, 0x6DFBC0, 0xC4), (0x213B8E0, 0x6DFBC0, 0xC4), (0x214B05C, 0x6DFBC0, 0xC4),
    (0x214B1AC, 0x6DFBC0, 0xC4), (0x217B144, 0x6DFBC0, 0xC4),
    (0x684F98, 0x649ED0, 0xC0),  # gameplay frustum: the eyes' planes, pulled back 1 m (BetterVR CheckIfCameraCanSeePos)
    (0x1ED30F8, 0x1ECB380, 0xB8),  # point light block setData: rows 5-6 per eye (BetterVR updateLightUniforms)
    (0x1ECBF68, 0x1ECB380, 0xB8),
    (0x1ECD010, 0x1ECB380, 0xB8),
    (0x1ECDE70, 0x1ECB380, 0xB8),
    (0x1ECDEB0, 0x1ECB380, 0xB8),
    (0x1ECF530, 0x1ECB380, 0xB8),
    (0x1ECF570, 0x1ECB380, 0xB8),
    (0x1ED0110, 0x1ECB380, 0xB8),
    (0x1ED0150, 0x1ECB380, 0xB8),
    (0x1ED0DA8, 0x1ECB380, 0xB8),
    (0x1ED0DE8, 0x1ECB380, 0xB8),
    (0x1ED1B10, 0x1ECB380, 0xB8),
    (0x1ED26A0, 0x1ECB380, 0xB8),
    (0x1ED41D4, 0x1ECB380, 0xB8),
    (0x1ED4214, 0x1ECB380, 0xB8),
    (0x1EDAB98, 0x1ECB380, 0xB8),
    (0x1EDABD8, 0x1ECB380, 0xB8),
    (0x1EDEB40, 0x1ECB380, 0xB8),  # the light module's other setData calls (content-gated)
    (0x815BC, 0x1ECB380, 0xB8),
    (0xAE960, 0x1ECB380, 0xB8),
    (0xD1D88, 0x1ECB380, 0xB8),
    (0xD1DD4, 0x1ECB380, 0xB8),
    (0xD1E14, 0x1ECB380, 0xB8),
    (0xD1E60, 0x1ECB380, 0xB8),
    (0x5A7030, 0x1ECB380, 0xB8),
    (0x682200, 0x1ECB380, 0xB8),
    (0x682248, 0x1ECB380, 0xB8),
    (0x682290, 0x1ECB380, 0xB8),
    (0x8F1B74, 0x1ECB380, 0xB8),
    (0x9D7998, 0x1ECB380, 0xB8),
    (0x28208E4, 0x1ECB380, 0xB8),
    (0x2820B6C, 0x1ECB380, 0xB8),
    (0x2821664, 0x1ECB380, 0xB8),
    (0x2821928, 0x1ECB380, 0xB8),
    (0x2821AA8, 0x1ECB380, 0xB8),
    (0x284AAF8, 0x1ECB380, 0xB8),
    (0x285699C, 0x1ECB380, 0xB8),
    (0x285E114, 0x1ECB380, 0xB8),
    (0x285E154, 0x1ECB380, 0xB8),
    (0x285E194, 0x1ECB380, 0xB8),
    (0x285ECE4, 0x1ECB380, 0xB8),
    (0x285ED24, 0x1ECB380, 0xB8),
    (0x285ED64, 0x1ECB380, 0xB8),
    (0x286A24C, 0x1ECB380, 0xB8),
    (0x286A564, 0x1ECB380, 0xB8),
    (0x286A5B0, 0x1ECB380, 0xB8),
    (0x286D26C, 0x1ECB380, 0xB8),
    (0x286D2B4, 0x1ECB380, 0xB8),
    (0x286D2FC, 0x1ECB380, 0xB8),  # every other setData call (content-gated)
    (0xEC5B8, 0xEE8E0, 0xAC),  # per-draw uniform data into command memory: camera rows per eye (BetterVR setUniformNVN)
    (0x9A32D4, 0xEE8E0, 0xAC),
    (0x9A3364, 0xEE8E0, 0xAC),
    (0x1EC80C8, 0xEE8E0, 0xAC),
    (0x1EEABE0, 0xEE8E0, 0xAC),
    (0x1EEAC68, 0xEE8E0, 0xAC),
    (0x1EEB3DC, 0xEE8E0, 0xAC),
    (0xA9718, 0x13AB90, 0xB0),  # per-draw uniform data, out-parameter form (63 callers)
    (0xD71C4, 0x13AB90, 0xB0),
    (0xE752C, 0x13AB90, 0xB0),
    (0xE84D8, 0x13AB90, 0xB0),
    (0xE87E4, 0x13AB90, 0xB0),
    (0xEBCD4, 0x13AB90, 0xB0),
    (0xEF7D8, 0x13AB90, 0xB0),
    (0x1126E8, 0x13AB90, 0xB0),
    (0x119168, 0x13AB90, 0xB0),
    (0x11A050, 0x13AB90, 0xB0),
    (0x11AB20, 0x13AB90, 0xB0),
    (0x135DDC, 0x13AB90, 0xB0),
    (0x137838, 0x13AB90, 0xB0),
    (0x137C0C, 0x13AB90, 0xB0),
    (0x139814, 0x13AB90, 0xB0),
    (0x139C8C, 0x13AB90, 0xB0),
    (0x13A648, 0x13AB90, 0xB0),
    (0x41A20C, 0x13AB90, 0xB0),
    (0x63D990, 0x13AB90, 0xB0),
    (0x70BC6C, 0x13AB90, 0xB0),
    (0x768220, 0x13AB90, 0xB0),
    (0x76AC2C, 0x13AB90, 0xB0),
    (0x76D2C0, 0x13AB90, 0xB0),
    (0x7AA5B8, 0x13AB90, 0xB0),
    (0x7AB4F4, 0x13AB90, 0xB0),
    (0x88BE54, 0x13AB90, 0xB0),
    (0x927988, 0x13AB90, 0xB0),
    (0xA56B84, 0x13AB90, 0xB0),
    (0xA56F58, 0x13AB90, 0xB0),
    (0xA57FF4, 0x13AB90, 0xB0),
    (0xD87830, 0x13AB90, 0xB0),
    (0x10485A4, 0x13AB90, 0xB0),
    (0x104865C, 0x13AB90, 0xB0),
    (0x18C6D8C, 0x13AB90, 0xB0),
    (0x18C6EC8, 0x13AB90, 0xB0),
    (0x1BE95CC, 0x13AB90, 0xB0),
    (0x1BE9928, 0x13AB90, 0xB0),
    (0x1BE9AC4, 0x13AB90, 0xB0),
    (0x1EC43D8, 0x13AB90, 0xB0),
    (0x1EEBA2C, 0x13AB90, 0xB0),
    (0x1EEBB0C, 0x13AB90, 0xB0),
    (0x27E61A8, 0x13AB90, 0xB0),
    (0x27E6528, 0x13AB90, 0xB0),
    (0x27E6820, 0x13AB90, 0xB0),
    (0x27E6DC8, 0x13AB90, 0xB0),
    (0x27E729C, 0x13AB90, 0xB0),
    (0x27E8104, 0x13AB90, 0xB0),
    (0x27E8274, 0x13AB90, 0xB0),
    (0x27E8460, 0x13AB90, 0xB0),
    (0x27E85DC, 0x13AB90, 0xB0),
    (0x27E8840, 0x13AB90, 0xB0),
    (0x27E89AC, 0x13AB90, 0xB0),
    (0x27E8DF0, 0x13AB90, 0xB0),
    (0x27E9104, 0x13AB90, 0xB0),
    (0x27E9324, 0x13AB90, 0xB0),
    (0x27E974C, 0x13AB90, 0xB0),
    (0x27E9B20, 0x13AB90, 0xB0),
    (0x27EAFE0, 0x13AB90, 0xB0),
    (0x27EB15C, 0x13AB90, 0xB0),
    (0x27EB4C8, 0x13AB90, 0xB0),
    (0x27EB63C, 0x13AB90, 0xB0),
    (0x28515F8, 0x13AB90, 0xB0),
    (0x285195C, 0x13AB90, 0xB0),
    (0x6829F4, 0x2BB7BD0, 0xA0), # light system view block, view*projection copy (memcpy 0x40): per eye
)
# Single-instruction fixes to game code paths that only run with 2+ world views. (site, original, new)
INSN_PATCHES = (
    # Actor model update (0x245034, x19 = actor): after the animation result is in the skeleton, before the
    # attachment update at 0x2471b4. `ldr x0, [sp, #0xe0]` becomes a branch to hook-table +0x80 (totkvr_anim_tramp).
    (0x2471B0, 0xF94073E0, 0x14FC0FB4),
    # Model unit skeleton update (0x45171c): `blr x8` calls the skeleton world-matrix variant picked from the table at
    # main+0x3909e00 (0x2840528 and five siblings: world[i] = world[parent] * local[i]). It becomes `bl` to hook-table
    # +0x7c (hooks.S totkvr_skelcalc_tramp): Link's local bone matrices are posed first, then the variant runs.
    (0x4518A4, 0xD63F0100, 0x94F3E5F6),
    # Per-view GPU buffer setup (0xb86bc4 loop, views 1..n-1; object vt 0x36b7768): the game calls
    # layout-copy 0xb8720c(buf[i], buf[i]) - from itself - so view 1's buffer gets no layout (+0x10/+0x40),
    # 0x1545e4 allocates nothing and the draw (0x6822f0 -> memcpy at 0x6829f4) writes through null.
    # `mov x1, x0` -> `ldr x1, [x19, #0x238]`: copy the layout from buf[0], as 0xb86abc does for +0x248.
    (0xB86BE4, 0xAA0003E1, 0xF9400000 | (0x238 // 8) << 10 | 19 << 5 | 1),
    # Drawable per-view state (handoff "VIEW AUDIT"): the renderer draws every drawable for every view
    # (view mask +8 = 0xffffffff), but each sizes its per-view blocks/container/items from its own count.
    # Family 1: initializer 0xa99c58 stores w2 at +0xc0 (vt+0x228 0x1946f74; layout 0xa99e80):
    (0xA99C74, 0x2A0203F7, 0x52800057),  # mov w23, w2 -> mov w23, #2
    # Family 2: setup 0x1ed7bc reads the count [x1+8] twice - descriptor (-> +0xf0) and memory layout:
    (0x1ED8C8, 0xB9400AC8, 0x52800048),  # ldr w8, [x22, #8] -> mov w8, #2
    (0x1ED920, 0xB9800AC9, 0xD2800049),  # ldrsw x9, [x22, #8] -> mov x9, #2
    # Creation counts hard-coded to 1, also used directly for side arrays / child objects:
    (0xA996AC, 0xB20003E8, 0xD2000508),  # forest ModelCallback: mov x8,#0x100000001 -> eor x8,x8,#0x300000003
    (0x9A95D8, 0xB20003EA, 0xB260014A),  # 0x9a8b60 system: mov x10,#0x100000001 -> orr x10,x10,#0x100000000
    # Dynamic resolution off (the left/right eyes resized out of step). The controller 0x584300
    # (x0 = [R+0x9f0], called once per frame from 0x581968; R+0xccc = scale * R+0xcc4 / R+0xcc0) tests
    # bit 0 of +0x148; clear = the game's own "off" path 0x584c3c: scale 1.0, level (+0x134) unchanged,
    # no measuring. `tbz w8, #0, #0x584c3c` -> `b #0x584c3c`: always take it.
    (0x5843E0, 0x360042E8, 0x14000217),
    # Per-screen camera distance (G's table [[G+0xa20]+0x10], 0x28 per screen: +4 target, +0 in use).
    # The game stores the target for screen 0 only (0x626d64/0x626d6c: [array+0]+4), so screen 1 kept
    # 1.0 and the right eye got a different shadow cascade projection and view+0xc70 (live:
    # gdb_eye_sample_out.txt, gdb_screen_value_test_out.txt). In the per-screen update 0x582474,
    # `ldr s0, [x8, #4]` (this screen's target) -> `ldr s0, [x21, #4]` (screen 0's; x21 = array base,
    # set at 0x5824a8). With one screen this is unchanged. UNTESTED as of 2026-11-17.
    (0x5824F8, 0xBD400500, 0xBD4006A0),
    # Camera-facing (billboard) shapes in the right eye: the moon. When a shape is bound for a view other
    # than view 0 (draw context byte +0x30 != 0) and its draw item has flag +0x47 bit 2, 0x88868 binds
    # the constants block at [shape record +0x20] + ([record+0xf] * view + n) * 0x48 with no check that
    # the model has blocks for that view (records: [drawable+0x118], 0x70 each, +0xd = per-view flag).
    # The moon's model has blocks for one view only, so view 1 bound memory past its array and the moon
    # (one 96-index instanced draw, issued for both eyes) drew nothing in the right eye. For view 0 this
    # path is never taken; `cbnz w8, #0x88868` -> nop makes every view keep the constants view 0 uses
    # (the blocks are world-space matrices, so the right eye's own view still applies).
    # Measured 2026-11-18: moon in the left eye only -> in both eyes at the same sky position.
    (0x877F0, 0x350083C8, 0xD503201F),
    # Model visibility mask ([drawable+8], one bit per view; draw test 0x7a46c/0x7a470). The direct
    # setter 0x1bbec10 writes the whole mask (sbfx at 0x1bbec9c), but the deferred sync paths 0x615040
    # and 0xb9e22c copy the unit's visible flag (+0x82 bit 0) into bit 0 only, so a hidden model kept
    # bit 1 and was still drawn in the right eye (live mask 0xfffffffe; far-LOD stand-ins in the eye
    # dumps). bfxil -> sbfx: mask = flag ? 0xffffffff : 0, as the direct setter. UNTESTED 2026-11-17.
    (0x6152F4, 0x33000109, 0x13000109),  # bfxil w9, w8, #0, #1 -> sbfx w9, w8, #0, #1
    (0x61540C, 0x33000109, 0x13000109),  # bfxil w9, w8, #0, #1 -> sbfx w9, w8, #0, #1
    (0xB9E37C, 0x33000132, 0x13000132),  # bfxil w18, w9, #0, #1 -> sbfx w18, w9, #0, #1
    (0x6154E4, 0x32000108, 0x12800008),  # orr w8, w8, #1 -> mov w8, #-1 (re-show in every view)
    # BetterVR render projection (stereo_view.cpp hook_GetRenderProjection): main+0x628c8c `ldr x8, [x19, #0x10]`,
    # right after the camera's near/far/fovy/aspect/offset were copied into the projection object x20, becomes a
    # branch to hook-table +0x88 (hooks.S totkvr_proj_tramp -> stereo_port.inc totkvr_proj_own: combined FOV).
    (0x628C8C, 0xF9400A68, 0x14000000 | (((0x414B000 + 0x88 - 0x628C8C) >> 2) & 0x3FFFFFF)),
    # In-place camera blocks (stereo_port.inc PortInplaceBlocks): right after the stores, branch to hook-table +0xa4 /
    # +0xa8 (hooks.S totkvr_vi_tramp / totkvr_vp_tramp), which keep the block address and run the replaced instruction.
    (0xB6388, 0xF85A03A8, 0x14000000 | (((0x414B000 + 0xA4 - 0xB6388) >> 2) & 0x3FFFFFF)),
    (0xA5E40, 0xF9400268, 0x14000000 | (((0x414B000 + 0xA8 - 0xA5E40) >> 2) & 0x3FFFFFF)),
    (0xCC640, 0xF9400288, 0x14000000 | (((0x414B000 + 0xD0 - 0xCC640) >> 2) & 0x3FFFFFF)),  # ground decal camera block
    (0x119914, 0x5280002C, 0x14000000 | (((0x414B000 + 0xD4 - 0x119914) >> 2) & 0x3FFFFFF)),  # gloom volume block
    (0x3439B0, 0xB9004D09, 0x14000000 | (((0x414B000 + 0xD8 - 0x3439B0) >> 2) & 0x3FFFFFF)),  # camera position block
    (0x5E7CB8, 0xF9400E68, 0x14000000 | (((0x414B000 + 0xB4 - 0x5E7CB8) >> 2) & 0x3FFFFFF)),  # view*projection block
    (0x2392C, 0xF9403268, 0x14000000 | (((0x414B000 + 0xBC - 0x2392C) >> 2) & 0x3FFFFFF)),  # light manager point light block
    (0x613008, 0x39C0F681, 0x14000000 | (((0x414B000 + 0xE4 - 0x613008) >> 2) & 0x3FFFFFF)),  # rain box block (slot 12, 0xc0)
    # Shop / talk screens (2026-11-25; hooks.S totkvr_scr_*): constructors and destructors -> menu controls (BetterVR IsShowingMenu)
    (0xD43D6C, 0xA9BD7BFD, 0x14000000 | (((0x414B000 + 0xEC - 0xD43D6C) >> 2) & 0x3FFFFFF)),  # dialog screen constructor
    (0x217BB2C, 0xA9BD7BFD, 0x14000000 | (((0x414B000 + 0xF0 - 0x217BB2C) >> 2) & 0x3FFFFFF)),  # shop screen constructor
    (0x215EF54, 0xB000AE68, 0x14000000 | (((0x414B000 + 0xF4 - 0x215EF54) >> 2) & 0x3FFFFFF)),  # dialog screen destructor
    (0x217BC20, 0xA9BE7BFD, 0x14000000 | (((0x414B000 + 0xF8 - 0x217BC20) >> 2) & 0x3FFFFFF)),  # shop screen destructor
)
# 60 fps, static (flabanabba8/totk-60fps-1.4.3 legacy-static 1.4.3.pchtxt): present interval 1 tick.
# NOT applied (2026-11-15): fixed timestep, so below 60 fps the game slows down; with stereo it reached
# only 32-35 fps. Kept for reference until a dynamic (real-time) FPS patch exists for 1.4.3.
FPS60_STATIC_PATCHES = (
    (0x2DB2DC, 0x12001EA1, 0x52800021),  # and w1, w21, #0xff -> mov w1, #1
    (0xBE1BF4, 0x12001C21, 0x52800021),  # and w1, w1, #0xff -> mov w1, #1
    (0x2DB21C, 0x2A0903F5, 0x52800035),  # mov w21, w9 -> mov w21, #1
    (0x2DB364, 0x2A0A03F5, 0x52800035),  # mov w21, w10 -> mov w21, #1
)
# Dynamic frame rate (flabanabba8/totk-60fps-1.4.3 "dynamic" v0.2.0, MIT: build_dynamic.py CAP + HOOK). The four
# cap patches set the present interval to 1 tick (60 presents/s at 100 % emulator speed). main+0x3e6818
# `fmul s1, s0, s2` (s0 = the frame interval in 1/60 s units, x0 = the timing object; s1 goes to [x0+0x10])
# branches to the module (slot +0x84, hooks.S totkvr_dt_tramp), which replaces s0 by the real elapsed time * 60
# (bounded to 1/240 .. 1/20 s; 1/60 on the first call, another timing object, or a pause of 1 s or more).
FPS_DYNAMIC = True
FPS_DYNAMIC_PATCHES = FPS60_STATIC_PATCHES + (
    (0x3E6818, 0x1E220801, 0x14000000 | (((S9_FROM_MAIN + 0x84 - 0x3E6818) >> 2) & 0x3FFFFFF)),
)
# Guest-writable status block: the 48 bytes between MOD0's real .bss end (0x3adefd0) and the end of
# its page (0x3adf000). Never used by the game; zero at boot. Keep in sync with common/mailbox_layout.h.
STATUS_AT = 0x3ADEFD0
ST_CAMERA_UPDATES = 0x0
ST_POSE_SEQ_USED = 0x4   # mailbox pose_seq copied when the head pose is applied
ST_GAME_FOVY = 0x8       # the game's own fovy (radians) seen at the projection update
ST_LAYER_MASK = 0xC      # OR of (1 << layer draw order) for every layer drawn; the layer clears it

# Head tracking (BetterVR third person: view' = inverse(head) * view_game).
# main+0x6289a4 follows the last store of the sead LookAtCamera view matrix (x20+0x08..+0x38, 3x4
# row-major); the pos==at shortcut also branches here. The hooked instruction reloads x8.
VIEW_HOOK_AT = 0x6289A4
VIEW_HOOK_ORIGINAL = 0xF9401268  # ldr x8, [x19, #0x20]
CAM_MTX = 0x08
CAM_POS = 0x38   # sead LookAtCamera: pos (+0x38), at (+0x44), up (+0x50)
ST_CAM_POS = 0x10  # status: pos[3], at[3] (24 bytes)
ST_CAM_OBJ = 0x28  # status: camera object address (8 bytes)
# Projection: main+0x628c3c loads the camera's fovy (x19+0x13c) before sin/cos/tan are derived.
# s2 is unused until the sinf call that follows, and x8 is redefined at 0x628c6c.
FOV_HOOK_AT = 0x628C3C
FOV_HOOK_ORIGINAL = 0xBD413E60  # ldr s0, [x19, #0x13c]
# Mailbox head fields (offsets from MAILBOX_AT)
MB_HEAD_ACTIVE, MB_FOV_OVERRIDE, MB_HEAD_INV, MB_POSE_SEQ = 0x30, 0x34, 0x38, 0x68
MB_UI_SPLIT = 0x6C  # layer sets 1 while head tracking: issue the 3D/UI marker clear
# First person (BetterVR): replace the view with one at Link (look-at point minus MB_FP_BACK along the
# camera's horizontal direction, plus MB_FP_HEIGHT), yaw only; the head pose is applied after.
MB_FP_BACK, MB_FP_HEIGHT, MB_FP_POS = 0x70, 0x74, 0x78  # floats; u64 address of Link's position (0 = off)

# 3D/UI split marker (BetterVR's magic clear, TotK version). main+0x973e8 is `bl 0x97fb0`, the
# per-layer draw (x0 = layer, x1 = draw info; 0x97fb0 reads only those). Layer +0x94 is its draw
# order: "UI 2D" = 5, the first UI layer after "Main_3D_0" (1). Its NVN command buffer is
# [[x1+0x58]] + 0x160 (draw context), matched against a SetRenderTargets trace. When the mailbox
# asks for it, the hook calls the game's own nvnCommandBufferClearColor (pfn at main+0x3a26b80)
# with the marker colour on that buffer, then draws the layer as normal.
MARKER_HOOK_AT = 0x973E8
MARKER_CALLEE = 0x97FB0
LAYER_ORDER_OFF, UI2D_ORDER = 0x94, 5
DRAWINFO_CTX_OFF, CTX_CMDBUF_OFF = 0x58, 0x160
PFN_CLEAR_COLOR = 0x3A26B80
# Marker colours per eye now live in module/main.c kMarkerColors (keep in sync with layer/split.h).
# Mailbox layout (offsets from MAILBOX_AT)
MB_BUTTONS, MB_STICK_L, MB_STICK_R, MB_ACTIVE = 0x10, 0x18, 0x20, 0x28

# npad device object layout (from the disassembly of main+0x47aec0)
DEV_COUNT, DEV_STYLE, DEV_SLOTS, SLOT_STRIDE, STYLE_NONE = 0x28, 0x30, 0x58, 0xE98, 5
STATE_SIZE, STATE_COUNT, ST_BUTTONS, ST_LX = 0x28, 16, 0x08, 0x10

COND = {"eq": 0, "ne": 1, "hs": 2, "lo": 3, "lt": 0xB, "gt": 0xC, "le": 0xD}


class Asm:
    def __init__(self, base):
        self.base, self.words, self.labels, self.fixups = base, [], {}, []

    @property
    def pc(self):
        return self.base + 4 * len(self.words)

    def label(self, name):
        self.labels[name] = self.pc

    def emit(self, w):
        self.words.append(w & 0xFFFFFFFF)

    def ref(self, kind, name, w):
        self.fixups.append((len(self.words), kind, name))
        self.emit(w)

    # --- encoders (only what the hook needs) ---
    def adr(self, rd, target):
        self.ref("adr", target, 0x10000000 | rd)

    def adrp(self, rd, target):
        self.ref("adrp", target, 0x90000000 | rd)

    def ldr_w(self, rt, rn, imm):
        assert imm % 4 == 0
        self.emit(0xB9400000 | (imm // 4) << 10 | rn << 5 | rt)

    def str_w(self, rt, rn, imm):
        assert imm % 4 == 0
        self.emit(0xB9000000 | (imm // 4) << 10 | rn << 5 | rt)

    def ldr_x(self, rt, rn, imm):
        assert imm % 8 == 0
        self.emit(0xF9400000 | (imm // 8) << 10 | rn << 5 | rt)

    def str_x(self, rt, rn, imm):
        assert imm % 8 == 0
        self.emit(0xF9000000 | (imm // 8) << 10 | rn << 5 | rt)

    def ldp_w(self, rt, rt2, rn, imm):
        assert imm % 4 == 0 and 0 <= imm // 4 < 64
        self.emit(0x29400000 | (imm // 4) << 15 | rt2 << 10 | rn << 5 | rt)

    def movz_w(self, rd, imm):
        self.emit(0x52800000 | imm << 5 | rd)

    def movn_w(self, rd, imm):
        self.emit(0x12800000 | imm << 5 | rd)

    def cmp_wi(self, rn, imm):
        self.emit(0x7100001F | imm << 10 | rn << 5)

    def cmp_ww(self, rn, rm):
        self.emit(0x6B00001F | rm << 16 | rn << 5)

    def add_wi(self, rd, rn, imm):
        self.emit(0x11000000 | imm << 10 | rn << 5 | rd)

    def sub_wi(self, rd, rn, imm):
        self.emit(0x51000000 | imm << 10 | rn << 5 | rd)

    def add_xi(self, rd, rn, imm):
        self.emit(0x91000000 | imm << 10 | rn << 5 | rd)

    def add_ww(self, rd, rn, rm):
        self.emit(0x0B000000 | rm << 16 | rn << 5 | rd)

    def add_xx_lsl(self, rd, rn, rm, sh):
        self.emit(0x8B000000 | rm << 16 | sh << 10 | rn << 5 | rd)

    def orr_xx(self, rd, rn, rm):
        self.emit(0xAA000000 | rm << 16 | rn << 5 | rd)

    def umaddl(self, rd, rn, rm, ra):
        self.emit(0x9BA00000 | rm << 16 | ra << 10 | rn << 5 | rd)

    def csel_w(self, rd, rn, rm, cond):
        self.emit(0x1A800000 | rm << 16 | COND[cond] << 12 | rn << 5 | rd)

    def b(self, target):
        self.ref("b", target, 0x14000000)

    def bcond(self, cond, target):
        self.ref("bcond", target, 0x54000000 | COND[cond])

    def cbz_w(self, rt, target):
        self.ref("cb", target, 0x34000000 | rt)

    def cbnz_w(self, rt, target):
        self.ref("cb", target, 0x35000000 | rt)

    # --- floating point (single) ---
    def ldr_s(self, rt, rn, imm):
        assert imm % 4 == 0
        self.emit(0xBD400000 | (imm // 4) << 10 | rn << 5 | rt)

    def str_s(self, rt, rn, imm):
        assert imm % 4 == 0
        self.emit(0xBD000000 | (imm // 4) << 10 | rn << 5 | rt)

    def ldp_s(self, rt, rt2, rn, imm):
        assert imm % 4 == 0 and 0 <= imm // 4 < 64
        self.emit(0x2D400000 | (imm // 4) << 15 | rt2 << 10 | rn << 5 | rt)

    def stp_q(self, rt, rt2, rn, imm):
        assert imm % 16 == 0 and 0 <= imm // 16 < 64
        self.emit(0xAD000000 | (imm // 16) << 15 | rt2 << 10 | rn << 5 | rt)

    def ldp_q(self, rt, rt2, rn, imm):
        assert imm % 16 == 0 and 0 <= imm // 16 < 64
        self.emit(0xAD400000 | (imm // 16) << 15 | rt2 << 10 | rn << 5 | rt)

    def fmul_s(self, rd, rn, rm):
        self.emit(0x1E200800 | rm << 16 | rn << 5 | rd)

    def fadd_s(self, rd, rn, rm):
        self.emit(0x1E202800 | rm << 16 | rn << 5 | rd)

    def fmadd_s(self, rd, rn, rm, ra):  # rd = ra + rn * rm
        self.emit(0x1F000000 | rm << 16 | ra << 10 | rn << 5 | rd)

    def cmp_xx(self, rn, rm):  # subs xzr, xn, xm
        self.emit(0xEB000000 | rm << 16 | rn << 5 | 31)

    def cbz_x(self, rt, target):
        self.ref("cb", target, 0xB4000000 | rt)

    def fsub_s(self, rd, rn, rm):
        self.emit(0x1E203800 | rm << 16 | rn << 5 | rd)

    def fdiv_s(self, rd, rn, rm):
        self.emit(0x1E201800 | rm << 16 | rn << 5 | rd)

    def fmsub_s(self, rd, rn, rm, ra):  # rd = ra - rn * rm
        self.emit(0x1F008000 | rm << 16 | ra << 10 | rn << 5 | rd)

    def fsqrt_s(self, rd, rn):
        self.emit(0x1E21C000 | rn << 5 | rd)

    def fneg_s(self, rd, rn):
        self.emit(0x1E214000 | rn << 5 | rd)

    def fmov_s(self, rd, rn):
        self.emit(0x1E204000 | rn << 5 | rd)

    def fmov_s_zero(self, rd):  # fmov sd, wzr
        self.emit(0x1E2703E0 | rd)

    def fmov_s_one(self, rd):  # fmov sd, #1.0
        self.emit(0x1E201000 | 0x70 << 13 | rd)

    def fcmp_s_zero(self, rn):
        self.emit(0x1E202008 | rn << 5)

    def fcsel_s(self, rd, rn, rm, cond):
        self.emit(0x1E200C00 | rm << 16 | COND[cond] << 12 | rn << 5 | rd)

    def stp_x(self, rt, rt2, rn, imm):
        assert imm % 8 == 0 and 0 <= imm // 8 < 64
        self.emit(0xA9000000 | (imm // 8) << 15 | rt2 << 10 | rn << 5 | rt)

    def ldp_x(self, rt, rt2, rn, imm):
        assert imm % 8 == 0 and 0 <= imm // 8 < 64
        self.emit(0xA9400000 | (imm // 8) << 15 | rt2 << 10 | rn << 5 | rt)

    def lslv_w(self, rd, rn, rm):
        self.emit(0x1AC02000 | rm << 16 | rn << 5 | rd)

    def orr_ww(self, rd, rn, rm):
        self.emit(0x2A000000 | rm << 16 | rn << 5 | rd)

    def blr(self, rn):
        self.emit(0xD63F0000 | rn << 5)

    def bl(self, target):
        self.ref("b", target, 0x94000000)

    def word(self, w):
        self.emit(w)

    def sub_sp(self, imm):
        self.emit(0xD1000000 | imm << 10 | 31 << 5 | 31)

    def add_sp(self, imm):
        self.emit(0x91000000 | imm << 10 | 31 << 5 | 31)

    def raw(self, w):
        self.emit(w)

    def assemble(self):
        for idx, kind, name in self.fixups:
            here = self.base + 4 * idx
            tgt = self.labels[name] if isinstance(name, str) else name
            off = tgt - here
            w = self.words[idx]
            if kind == "b":
                assert -(1 << 27) <= off < (1 << 27)
                w |= (off >> 2) & 0x3FFFFFF
            elif kind in ("bcond", "cb"):
                assert -(1 << 20) <= off < (1 << 20)
                w |= ((off >> 2) & 0x7FFFF) << 5
            elif kind == "adr":
                assert -(1 << 20) <= off < (1 << 20)
                w |= (off & 3) << 29 | ((off >> 2) & 0x7FFFF) << 5
            elif kind == "adrp":
                pages = (tgt >> 12) - (here >> 12)
                assert -(1 << 20) <= pages < (1 << 20)
                w |= (pages & 3) << 29 | ((pages >> 2) & 0x7FFFF) << 5
            self.words[idx] = w
        return b"".join(struct.pack("<I", w) for w in self.words)


def build_cave():
    a = Asm(CAVE_AT)
    X19 = 19
    a.adr(9, MAILBOX_AT)
    a.ldr_w(10, 9, MB_ACTIVE)
    a.cbz_w(10, "done")
    a.ldr_x(10, 9, MB_BUTTONS)
    a.ldp_w(11, 12, 9, MB_STICK_L)
    a.ldp_w(13, 14, 9, MB_STICK_R)
    a.ldr_w(15, X19, DEV_COUNT)
    a.movz_w(6, 0x7FFF)          # +32767
    a.movn_w(7, 0x7FFE)          # -32767
    a.movz_w(8, 0)               # slot = 0
    a.label("slot_loop")
    a.cmp_wi(8, 8)
    a.bcond("eq", "check")       # slot 8 (handheld) is always polled
    a.cmp_ww(8, 15)
    a.bcond("hs", "next_slot")   # slots 0..count-1 are polled
    a.label("check")
    a.add_xx_lsl(16, X19, 8, 2)
    a.ldr_w(17, 16, DEV_STYLE)
    a.cmp_wi(17, STYLE_NONE)
    a.bcond("eq", "next_slot")
    a.movz_w(17, SLOT_STRIDE)
    a.umaddl(16, 8, 17, X19)
    a.add_xi(16, 16, DEV_SLOTS)
    a.movz_w(5, STATE_COUNT)
    a.label("entry_loop")
    a.ldr_x(17, 16, ST_BUTTONS)
    a.orr_xx(17, 17, 10)
    a.str_x(17, 16, ST_BUTTONS)
    for i, reg in enumerate((11, 12, 13, 14)):
        off = ST_LX + 4 * i
        a.ldr_w(17, 16, off)
        a.add_ww(17, 17, reg)
        a.cmp_ww(17, 6)
        a.csel_w(17, 6, 17, "gt")
        a.cmp_ww(17, 7)
        a.csel_w(17, 7, 17, "lt")
        a.str_w(17, 16, off)
    a.add_xi(16, 16, STATE_SIZE)
    a.sub_wi(5, 5, 1)
    a.cbnz_w(5, "entry_loop")
    a.label("next_slot")
    a.add_wi(8, 8, 1)
    a.cmp_wi(8, 9)
    a.bcond("lo", "slot_loop")
    a.label("done")
    a.raw(HOOK_ORIGINAL)
    a.b(HOOK_AT + 4)

    # Camera-update counter: moved to the subsdk9 code module (module/hooks.S totkvr_cam_tramp).
    ST_PAGE_OFF = STATUS_AT & 0xFFF        # status fields addressed as [page + offset]: one adrp only

    # Head pose: view' = H * view, H = inverse(head pose) as 3x4 rows from the mailbox.
    X20 = 20
    a.label("view_hook")
    # Record the camera object (the layer reads its pos/at itself; step 1 found "at" sits 0.52 m
    # behind Link along the camera's horizontal direction). Several cameras pass through here.
    a.adrp(8, STATUS_AT)
    a.str_x(X20, 8, ST_PAGE_OFF + ST_CAM_OBJ)
    a.adr(8, MAILBOX_AT)
    a.ldr_w(8, 8, MB_HEAD_ACTIVE)
    a.cbz_w(8, "view_out")
    a.sub_sp(0x120)  # save full 128-bit v0-v3, v16-v29 (s-register writes clear the upper bits)
    a.stp_q(0, 1, 31, 0x00)
    a.stp_q(2, 3, 31, 0x20)
    for i, r in enumerate(range(16, 30, 2)):
        a.stp_q(r, r + 1, 31, 0x40 + 0x20 * i)
    for i in range(6):  # M rows into s16..s27 (s16 + row*4 + col)
        a.ldp_s(16 + 2 * i, 17 + 2 * i, X20, CAM_MTX + 8 * i)
    # First person (BetterVR): replace M by a yaw-only view at Link. The game's row 0 is the camera's
    # right vector, horizontal and unit (lookAt with up = +y): r = (m00, 0, m02).
    # New rows: (m00, 0, m02, -(r.E)), (0, 1, 0, -Ey), (-m02, 0, m00, -(row2.E)).
    # Registers only (s16..s27 = M); the cave is nearly full, so this is kept short.
    # Eye E = P - back * f + (0, height, 0): P = Link's position (the Player actor's +0x2b4, found
    # by the layer in the resident actor list, as MacNativeGames' world_survey.c does for 1.4.3),
    # f = (m02, 0, -m00) the camera's horizontal forward. back = -0.15 puts the eye 0.15 m ahead so
    # his own head stays behind the near plane; height 1.70 m. fp_pos = 0: third person.
    a.adr(8, MAILBOX_AT)
    a.ldp_s(0, 1, 8, MB_FP_BACK)           # s0 = back, s1 = height
    a.ldr_x(8, 8, MB_FP_POS)               # guest address of Link's position
    a.cbz_x(8, "fp_skip")
    a.ldr_s(2, 8, 0)                       # P.x
    a.ldr_s(3, 8, 4)                       # P.y
    a.ldr_s(28, 8, 8)                      # P.z
    a.fmsub_s(29, 18, 0, 2)                # Ex = P.x - m02 * back
    a.fmadd_s(28, 16, 0, 28)               # Ez = P.z + m00 * back
    a.fadd_s(1, 3, 1)                      # Ey = P.y + height
    a.fmul_s(19, 16, 29)
    a.fmadd_s(19, 18, 28, 19)
    a.fneg_s(19, 19)                       # m03 = -(m00*Ex + m02*Ez)   (m01 is already 0)
    a.fmov_s_zero(20)
    a.fmov_s_one(21)
    a.fmov_s_zero(22)
    a.fneg_s(23, 1)                        # m13 = -Ey
    a.fneg_s(24, 18)                       # m20 = -m02
    a.fmov_s_zero(25)
    a.fmov_s(26, 16)                       # m22 = m00
    a.fmul_s(27, 18, 29)
    a.fmsub_s(27, 16, 28, 27)              # m23 = m02*Ex - m00*Ez
    a.label("fp_skip")
    a.adr(8, MAILBOX_AT)
    for r in range(3):
        a.ldp_s(0, 1, 8, MB_HEAD_INV + 16 * r)
        a.ldp_s(2, 3, 8, MB_HEAD_INV + 16 * r + 8)
        for c in range(4):
            a.fmul_s(28, 0, 16 + c)
            a.fmadd_s(28, 1, 20 + c, 28)
            a.fmadd_s(28, 2, 24 + c, 28)
            if c == 3:
                a.fadd_s(28, 28, 3)
            a.str_s(28, X20, CAM_MTX + 4 * (r * 4 + c))
    a.ldr_s(0, 8, MB_POSE_SEQ)        # copy the pose sequence (raw bits) to the status block
    a.adrp(8, STATUS_AT)
    a.str_s(0, 8, ST_PAGE_OFF + ST_POSE_SEQ_USED)
    a.ldp_q(0, 1, 31, 0x00)
    a.ldp_q(2, 3, 31, 0x20)
    for i, r in enumerate(range(16, 30, 2)):
        a.ldp_q(r, r + 1, 31, 0x40 + 0x20 * i)
    a.add_sp(0x120)
    a.label("view_out")
    # the module finishes the hook: base yaw (main.c totkvr_view_own), the replaced instruction, return
    a.b(S9_FROM_MAIN + 0x74)

    # FOV: record the game's fovy, then use the headset's when the layer provides one (> 0).
    a.label("fov_hook")
    a.raw(FOV_HOOK_ORIGINAL)
    a.adrp(8, STATUS_AT)
    a.str_s(0, 8, ST_PAGE_OFF + ST_GAME_FOVY)
    a.adr(8, MAILBOX_AT)
    a.ldr_s(2, 8, MB_FOV_OVERRIDE)
    a.fcmp_s_zero(2)
    a.fcsel_s(0, 2, 0, "gt")
    a.b(FOV_HOOK_AT + 4)

    # 3D/UI split marker: moved to the subsdk9 code module (module/hooks.S totkvr_marker_tramp,
    # main.c totkvr_marker), which knows the eye being drawn.

    code = a.assemble()
    build_cave.view_hook = a.labels["view_hook"]
    build_cave.fov_hook = a.labels["fov_hook"]
    assert CAVE_AT + len(code) <= MAILBOX_AT, "cave code overlaps the mailbox"
    return code


def main(nso_path):
    raw = open(nso_path, "rb").read()
    img = raw[0x100:]
    for at, want in ((HOOK_AT, HOOK_ORIGINAL), (CAM_HOOK_AT, CAM_HOOK_ORIGINAL),
                     (VIEW_HOOK_AT, VIEW_HOOK_ORIGINAL), (FOV_HOOK_AT, FOV_HOOK_ORIGINAL),
                     (DRAW_HOOK_AT, DRAW_HOOK_ORIGINAL), (PRESENT_HOOK_AT, PRESENT_HOOK_ORIGINAL),
                     (MARKER_HOOK_AT, 0x94000000 | ((MARKER_CALLEE - MARKER_HOOK_AT) >> 2))):
        orig = struct.unpack_from("<I", img, at)[0]
        if orig != want:
            sys.exit(f"main+{at:#x} is {orig:#010x}, expected {want:#010x}")
    call_hooks = []
    for at, target, off in S9_CALL_HOOKS:
        want = 0x94000000 | (((target - at) >> 2) & 0x3FFFFFF)
        orig = struct.unpack_from("<I", img, at)[0]
        if orig != want:
            sys.exit(f"main+{at:#x} is {orig:#010x}, expected bl {target:#x} ({want:#010x})")
        h = Asm(at)
        h.ref("b", S9_FROM_MAIN + off, 0x94000000)  # bl
        call_hooks.append((at, h.assemble()))
    for at, want, new in INSN_PATCHES + (FPS_DYNAMIC_PATCHES if FPS_DYNAMIC else ()):
        orig = struct.unpack_from("<I", img, at)[0]
        if orig != want:
            sys.exit(f"main+{at:#x} is {orig:#010x}, expected {want:#010x}")
        call_hooks.append((at, struct.pack("<I", new)))
    if any(img[CAVE_AT:CAVE_END]):
        sys.exit("cave is not zero in this dump")

    cave = build_cave()
    hook = Asm(HOOK_AT)
    hook.b(CAVE_AT)
    hook_bytes = hook.assemble()
    cam = Asm(CAM_HOOK_AT)
    cam.b(S9_FROM_MAIN + S9_CAM_TRAMP)
    cam_bytes = cam.assemble()
    draw = Asm(DRAW_HOOK_AT)
    draw.ref("b", S9_FROM_MAIN + S9_DRAW_FRAME, 0x94000000)  # bl
    draw_bytes = draw.assemble()
    pres = Asm(PRESENT_HOOK_AT)
    pres.ref("b", S9_FROM_MAIN + S9_WINDOW_PRESENT, 0x94000000)  # bl
    pres_bytes = pres.assemble()
    view = Asm(VIEW_HOOK_AT)
    view.b(build_cave.view_hook)
    view_bytes = view.assemble()
    fov = Asm(FOV_HOOK_AT)
    fov.b(build_cave.fov_hook)
    fov_bytes = fov.assemble()
    mk = Asm(MARKER_HOOK_AT)
    mk.ref("b", S9_FROM_MAIN + S9_MARKER, 0x94000000)  # bl: the module tail-calls 0x97fb0
    marker_bytes = mk.assemble()

    lines = [
        "// TotK VR - input hook for TotK 1.4.3. Generated by tools/gen_patch.py; do not edit by hand.",
        "// Harmless without the TotK VR layer: the mailbox stays zero and the hook adds nothing.",
        "// Uncheck 'TotK VR' in Lichii's Add-ons tab to turn it off.",
        f"@nsobid-{BUILD_ID}",
        "@flag offset_shift 0x100",
        "@enabled",
        f"{CAM_HOOK_AT:08X} {cam_bytes.hex().upper()}",
        *([f"{DRAW_HOOK_AT:08X} {draw_bytes.hex().upper()}",
           f"{PRESENT_HOOK_AT:08X} {pres_bytes.hex().upper()}"] if DOUBLE_DRAW else []),
        *[f"{at:08X} {b.hex().upper()}" for at, b in call_hooks],
        f"{VIEW_HOOK_AT:08X} {view_bytes.hex().upper()}",
        f"{FOV_HOOK_AT:08X} {fov_bytes.hex().upper()}",
        f"{MARKER_HOOK_AT:08X} {marker_bytes.hex().upper()}",
        f"{HOOK_AT:08X} {hook_bytes.hex().upper()}",
        f"{CAVE_AT:08X} {cave.hex().upper()}",
        f"{MAILBOX_AT:08X} {MAILBOX_MAGIC.hex().upper()}",
        "@stop",
        "",
    ]
    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "launcher", "TotKVR.pchtxt")
    with open(out, "w", newline="\r\n") as f:
        f.write("\n".join(lines))
    print(f"wrote {os.path.normpath(out)}: hook {len(hook_bytes)} bytes, cave {len(cave)} bytes "
          f"({CAVE_AT:#x}-{CAVE_AT + len(cave):#x}), mailbox at {MAILBOX_AT:#x}")

    # Verify: apply to a copy of the image and disassemble the patched parts.
    try:
        import capstone
    except ImportError:
        print("capstone not available; skipped disassembly check")
        return
    patched = bytearray(img)
    patched[HOOK_AT:HOOK_AT + 4] = hook_bytes
    patched[CAM_HOOK_AT:CAM_HOOK_AT + 4] = cam_bytes
    if DOUBLE_DRAW:
        patched[DRAW_HOOK_AT:DRAW_HOOK_AT + 4] = draw_bytes
        patched[PRESENT_HOOK_AT:PRESENT_HOOK_AT + 4] = pres_bytes
    for at, b in call_hooks:
        patched[at:at + 4] = b
    patched[VIEW_HOOK_AT:VIEW_HOOK_AT + 4] = view_bytes
    patched[FOV_HOOK_AT:FOV_HOOK_AT + 4] = fov_bytes
    patched[MARKER_HOOK_AT:MARKER_HOOK_AT + 4] = marker_bytes
    patched[CAVE_AT:CAVE_AT + len(cave)] = cave
    md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
    code_end = CAVE_AT + len(cave)
    for start, end in ((HOOK_AT - 4, HOOK_AT + 8), (CAM_HOOK_AT - 4, CAM_HOOK_AT + 8),
                       (DRAW_HOOK_AT - 4, DRAW_HOOK_AT + 8), (PRESENT_HOOK_AT - 4, PRESENT_HOOK_AT + 8),
                       *[(at - 4, at + 8) for at, _ in call_hooks],
                       (VIEW_HOOK_AT - 4, VIEW_HOOK_AT + 8), (FOV_HOOK_AT - 4, FOV_HOOK_AT + 8),
                       (MARKER_HOOK_AT - 4, MARKER_HOOK_AT + 8), (CAVE_AT, code_end)):
        n = 0
        for ins in md.disasm(bytes(patched[start:end]), start):
            print(f"{ins.address:8x}: {ins.mnemonic:8s} {ins.op_str}")
            n += 1
        assert n == (end - start) // 4, f"capstone could not decode every word in {start:#x}-{end:#x}"
        print()


if __name__ == "__main__":
    main(sys.argv[1])
