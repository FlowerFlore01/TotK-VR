// TotK VR: the input mailbox shared between the exefs hook (guest code) and the layer.
// Must match tools/gen_patch.py (MAILBOX_*), which generates launcher/TotKVR.pchtxt.
#pragma once

#include <cstddef>
#include <cstdint>

namespace totkvr {

// Guest address main+0x2bb9f80: in the zero tail of TotK 1.4.3's text segment. Pages are 4 KiB and
// Lichii's host backing keeps the page offset, so the mailbox is always at this offset in its page.
constexpr std::size_t kMailboxPageOffset = 0xF80;
constexpr uint64_t kMailboxMainOffset = 0x2BB9F80;
// TotK 1.4.3 main segments (main-relative): .data starts here, .bss ends here.
constexpr uint64_t kMainDataStart = 0x3569000;
constexpr uint64_t kMainBssEnd = 0x3ADF000;
// The Player actor (method from beerus-qAe/totk-mod-menu, MIT): an actor whose +0x218 points at a
// "Player" string in main (both verified in the user's 1.4.3 dump) and whose vtable is in main's
// rodata..data range. Position (3 floats) at +0x2b4, rotation (3x3, row-major) at +0x2c0.
constexpr uint64_t kPlayerNameStrings[2] = {0x2C76D12, 0x365B3B0};
constexpr uint64_t kActorNamePtr = 0x218;
constexpr uint64_t kActorPosition = 0x2B4;
constexpr uint64_t kActorRotation = 0x2C0;
constexpr uint64_t kMainRodataStart = 0x2BBA000;
constexpr uint64_t kMainDataEnd = 0x3A25D60;

// Guest-writable status block written by the exefs patch: the 48 bytes between MOD0's real .bss end
// (0x3adefd0) and the end of its page. Must match tools/gen_patch.py (STATUS_AT, ST_*).
constexpr uint64_t kStatusMainOffset = 0x3ADEFD0;
struct GameStatus {
    uint32_t camera_updates; // +0x00 incremented by the game camera calc (main+0x628c14)
    uint32_t pose_seq_used;  // +0x04 mailbox pose_seq last applied by the view hook
    float game_fovy;         // +0x08 the game's own fovy (radians) at the last projection update
    uint32_t layer_mask;     // +0x0c OR of (1 << layer draw order) per drawn layer; the layer clears it
    uint32_t module_magic;   // +0x10 kModuleMagic once the subsdk9 code module initialized (module/main.c)
    uint32_t module_inits;   // +0x14 times the module's init ran (expect 1)
    uint32_t module_offset;  // +0x18 subsdk9 base - main base
    uint32_t stereo_eye1_views; // +0x1c right-eye view setups (0xb33e8 on the world renderer's view 1)
    uint32_t stereo_records;    // +0x20 frame recordings (0x74240 calls through the module)
    uint32_t stereo_setup;      // +0x24 two-layer stereo setup: bit 31 scene hook ran, bit 9 own world-scene
                                //       heap in use, bit 8 right-eye layer made (only with bit 9), bits 16-23
                                //       its step count, bits 0-7 world view count
    uint64_t cam_obj;        // +0x28 the last camera object through the view hook (sead LookAtCamera:
                             //       pos at +0x38, at at +0x44)
};
static_assert(sizeof(GameStatus) == 0x30);
constexpr uint32_t kModuleMagic = 0x444C3953; // "S9LD"
// Layer -> module control block in the module's writable data (module/main.c g_ctl), found by its
// magic in the module's RW page (module base + kModuleRwOffset, module.ld). The layer writes it.
constexpr uint64_t kModuleRwOffset = 0x2000;
constexpr char kModuleCtlMagic[8] = {'T', 'V', 'R', 'C', 'T', 'L', '0', '2'};
struct ModuleControl {
    char magic[8];       // +0x00 kModuleCtlMagic (module)
    uint64_t main_cam;   // +0x08 the main sead LookAtCamera (layer: most seen per second), 0 = none
    float eye_shift[2];  // +0x10 metres each eye's view moves right (view-space x); {-ipd/2, +ipd/2}
    uint32_t seq;        // +0x18 layer heartbeat
    uint32_t pool_kib;   // +0x1c module only: the game's texture pool size in KiB before the module's extra
                         //       (main.c totkvr_system_task); the layer reads it, never writes it
    uint32_t dbg[54];    // +0x20 module only: test-rig debug words (the layer logs them)
    float turn_rate;     // +0xf8 layer: first-person turn in degrees per second, + = right (BetterVR smooth turn)
    uint32_t turn_seq;   // +0xfc layer heartbeat for turn_rate
    // Controller grip poses (BetterVR inputs.shared.poseLocation): position x y z and orientation x y z w in the
    // same frame as the head pose sent through the mailbox (start-relative x/z, height above the floor).
    float hand[2][7];       // +0x100 left, +0x11c right
    uint32_t hand_valid[2]; // +0x138 pose active and located
    uint32_t hand_seq;      // +0x140
    uint32_t pad_144;
    // Module -> layer: what Link holds (module/held.inc): equip type | weapon type << 8 | occupied << 16.
    uint32_t held[2];       // +0x148 left hand, right hand
    uint32_t held_seq;      // +0x150 counts updates
    uint32_t pad_154;
    // Layer -> module: weapon swing from hand motion (layer/weapon_motion.h = BetterVR WeaponMotionAnalyser), per
    // hand: bit 0 = attack under way, bits 8-15 = swing power 0-255. swing_seq counts the layer's writes.
    uint32_t swing[2];      // +0x158 left, right
    uint32_t swing_seq;     // +0x160
    uint32_t pad_164;
    // Module -> layer: the attack request the game itself last issued for a button attack (held.inc): the slot
    // record's words +0x28..+0x57, the weapon type it was for, and a counter.
    uint32_t game_req[12];  // +0x168
    uint32_t game_req_type; // +0x198 held.inc weapon type (1 small sword, 2 large sword, 3 spear)
    uint32_t game_req_seq;  // +0x19c
    // Module -> layer: yaw of the first-person view minus the yaw of the game's own camera, degrees (-180..180),
    // for the world camera; yaw_err_seq counts the module's writes.
    float yaw_err;          // +0x1a0
    uint32_t yaw_err_seq;   // +0x1a4
    // BetterVR game-side stereo (module/stereo_port.inc). Layer -> module, all derived from the OpenXR views with
    // BetterVR's own maths (render_utils.h ExpandFovToAspect, CalculateFOVAndOffset; stereo_view.cpp TryGetCombinedFOV):
    uint32_t port_on;       // +0x1a8 1 = one game render (middle pose, combined FOV), per-eye values recomputed
    uint32_t port_seq;      // +0x1ac counts the layer's writes
    float eye_rel_inv[2][12]; // +0x1b0 per eye: inverse of the eye pose relative to the middle pose (3x4 rows);
                              //        eye view = eye_rel_inv * middle view
    float eye_proj[2][4];   // +0x210 per eye projection words [0] [2] [5] [6] (row 0 x, row 0 z, row 1 y, row 1 z)
    float eye_fovy[2];      // +0x230 per eye render fovY (CalculateFOVAndOffset)
    float eye_aspect[2];    // +0x238 per eye render aspect
    float comb[8];          // +0x240 combined FOV for the game projection: fovy, sin, cos, tan of fovy/2, aspect,
                            //        offset x, offset y, 0 (BetterVR ApplyProjectionFov)
    // Module -> layer: verification counters (BetterVR has no counterpart; read by the test rig only).
    uint32_t port_stat[8];  // +0x260
    // Layer -> module: the floating HUD panel relative to the middle pose the game draws from (= the game camera's
    // view space, metres), for BetterVR hook_PlaceScreenMarker (interface_hooks.cpp; module/stereo_port.inc).
    uint32_t hud_valid;     // +0x280 1 = world view with the gaze-following panel (BetterVR: in game, no menu, no bars)
    uint32_t hud_seq;       // +0x284 counts the layer's writes
    float hud_pos[3];       // +0x288 panel centre
    float hud_axis[3][3];   // +0x294 panel x (right), y (up), z (normal, toward the viewer) axes
    float hud_size[2];      // +0x2b8 width, height
    // Layer -> module: BetterVR UseMonoFrameBufferTemporarilyDuringMenusOrPictures; 1 while the menu layer is drawn
    // (pause menu, map, inventory): the game keeps its own projection (stereo_port.inc totkvr_proj_own).
    uint32_t mono_view;     // +0x2c0
    uint32_t test_flags;    // +0x2c4 TEMPORARY rig switches (TotKVR_test.txt, hex)
    uint32_t pad_2c8[2];
};
constexpr int kModuleDbgWords = 54;
static_assert(sizeof(ModuleControl) == 0x2D0);
// subsdk9 - main, which tools/gen_patch.py's hook branches assume (S9_FROM_MAIN).
constexpr uint32_t kModuleMainOffset = 0x414B000;
constexpr char kMailboxMagic[16] = {'T', 'o', 't', 'K', 'V', 'R', '.', 'I',
                                    'n', 'p', 'u', 't', 'M', 'B', 'X', '1'};

#pragma pack(push, 1)
struct InputMailbox {
    char magic[16];      // +0x00 written by the exefs patch
    uint64_t buttons;    // +0x10 nn::hid NpadButton bits, ORed into the game's pad state
    int32_t stick_l[2];  // +0x18 added to the left stick (x, y), range +-32767
    int32_t stick_r[2];  // +0x20 added to the right stick
    uint32_t active;     // +0x28 0 = hook does nothing
    uint32_t sequence;   // +0x2c layer heartbeat (not read by the guest)
    // Head tracking (read by the view hook at main+0x6289a4 and the FOV hook at main+0x628c3c).
    uint32_t head_active;     // +0x30 0 = game camera untouched
    float fov_override;       // +0x34 fovy in radians for the game camera, 0 = game's own
    float head_inv[3][4];     // +0x38 inverse head pose (3x4 rows); view' = head_inv * view
    uint32_t pose_seq;        // +0x68 copied to GameStatus::pose_seq_used when applied
    uint32_t ui_split;        // +0x6c 1 = issue the 3D/UI marker clear before the "UI 2D" layer
    // First person (BetterVR): the view hook rebuilds the view at Link, yaw only (gen_patch.py MB_FP_*).
    float fp_back;            // +0x70 eye = P - fp_back * forward (-0.15: 0.15 m ahead of Link's head)
    float fp_height;          // +0x74 eye height above Link's position (1.70)
    uint64_t fp_pos;          // +0x78 guest address of Link's position (Player actor +0x2b4); 0 = third person
};
#pragma pack(pop)
static_assert(sizeof(InputMailbox) == 0x80);
static_assert(offsetof(InputMailbox, buttons) == 0x10);
static_assert(offsetof(InputMailbox, stick_l) == 0x18);
static_assert(offsetof(InputMailbox, stick_r) == 0x20);
static_assert(offsetof(InputMailbox, active) == 0x28);

// nn::hid::NpadButton (Lichii src/hid_core/hid_types.h).
namespace npad {
constexpr uint64_t A = 1ull << 0, B = 1ull << 1, X = 1ull << 2, Y = 1ull << 3;
constexpr uint64_t StickL = 1ull << 4, StickR = 1ull << 5, L = 1ull << 6, R = 1ull << 7;
constexpr uint64_t ZL = 1ull << 8, ZR = 1ull << 9, Plus = 1ull << 10, Minus = 1ull << 11;
constexpr uint64_t Left = 1ull << 12, Up = 1ull << 13, Right = 1ull << 14, Down = 1ull << 15;
constexpr uint64_t StickLLeft = 1ull << 16, StickLUp = 1ull << 17, StickLRight = 1ull << 18,
                   StickLDown = 1ull << 19;
constexpr uint64_t StickRLeft = 1ull << 20, StickRUp = 1ull << 21, StickRRight = 1ull << 22,
                   StickRDown = 1ull << 23;
constexpr int32_t kStickMax = 0x7FFF; // HID_JOYSTICK_MAX
} // namespace npad

} // namespace totkvr
