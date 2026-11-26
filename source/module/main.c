// TotK VR code module (exefs/subsdk9). At init it finds TotK's main (the read-execute region of
// exactly main's text size, below this module: Lichii loads rtld, main, subsdk0..9, sdk at rising
// addresses), marks the status block (common/mailbox_layout.h GameStatus::module_*) and fills in
// the hook return addresses. Hooks: hooks.S trampolines, entered from main through the hook table
// in crt0.S (tools/gen_patch.py writes the branches).
#include <stdint.h>

#define MAIN_TEXT_SIZE 0x2BBA000ull    // TotK 1.4.3 main .text (rodata starts here)
#define STATUS_MAIN_OFFSET 0x3ADEFD0ull // GameStatus
#define STATUS_MODULE 0x10              // GameStatus::module_magic
#define MODULE_MAGIC 0x444C3953u        // "S9LD"
#define CAM_HOOK_AT 0x628C14ull         // gen_patch.py CAM_HOOK_AT

typedef struct {
    uint64_t addr, size;
    uint32_t state, attr, perm, ipc_refs, device_refs, pad;
} MemoryInfo;

extern char __module_start[];

// Read by hooks.S.
__attribute__((visibility("hidden"))) uint64_t g_cam_return;
__attribute__((visibility("hidden"))) uint64_t g_skelcalc_return; // main+0x284052c (hooks.S totkvr_skelcalc_tramp)
__attribute__((visibility("hidden"))) uint64_t g_anim_return; // main+0x2471b4 (hooks.S totkvr_anim_tramp)
__attribute__((visibility("hidden"))) uint64_t g_view_return; // main+0x6289a8 (hooks.S totkvr_view_tramp)
__attribute__((visibility("hidden"))) uint64_t g_proj_return; // main+0x628c90 (hooks.S totkvr_proj_tramp)
__attribute__((visibility("hidden"))) uint64_t g_vi_return;   // main+0xb638c (hooks.S totkvr_vi_tramp)
__attribute__((visibility("hidden"))) uint64_t g_vp_return;   // main+0xa5e44 (hooks.S totkvr_vp_tramp)
__attribute__((visibility("hidden"))) uint64_t g_decal_return; // main+0xcc644 (hooks.S totkvr_decal_tramp)
__attribute__((visibility("hidden"))) uint64_t g_gloom_return; // main+0x119918 (hooks.S totkvr_gloom_tramp)
// Shop / talk screens (BetterVR GameState::IsShowingMenu: MessageDialog / ShopBG_00 screens -> menu controls): hooks.S
// totkvr_scr_* return addresses, main+0x372b000 (the page the dialog screen destructor's first instruction, adrp x8, loads)
// and the screen the trampoline was entered with.
__attribute__((visibility("hidden"))) uint64_t g_scr_ret[4];
__attribute__((visibility("hidden"))) uint64_t g_scr_page;
__attribute__((visibility("hidden"))) uint64_t g_scr_arg;
__attribute__((visibility("hidden"))) uint64_t g_campos_return; // main+0x3439b4 (hooks.S totkvr_campos_tramp)
__attribute__((visibility("hidden"))) uint64_t g_vpblk_return; // main+0x5e7cbc (hooks.S totkvr_vpblk_tramp)
__attribute__((visibility("hidden"))) uint64_t g_plight2_return; // main+0x23930 (hooks.S totkvr_plight2_tramp)
__attribute__((visibility("hidden"))) uint64_t g_rainbox_return; // main+0x61300c (hooks.S totkvr_rainbox_tramp)
__attribute__((visibility("hidden"))) uint64_t g_marker_callee;
__attribute__((visibility("hidden"))) uint64_t g_g_callee;      // main+0x760fd0
__attribute__((visibility("hidden"))) uint8_t* volatile g_game_gfx; // the game's graphics manager (hooks.S)

// 3D/UI marker (was in the exefs cave): main+0x973e8 `bl 0x97fb0` draws one layer (x0 = layer,
// x1 = draw info). Layer +0x94 = draw order ("UI 2D" = 5, the first UI layer after Main_3D_0).
// Its NVN command buffer is [x1+0x58] + 0x160.
#define MARKER_HOOK_AT 0x973E8ull
#define MARKER_CALLEE 0x97FB0ull
#define LAYER_ORDER_OFF 0x94
#define UI2D_ORDER 5
#define DRAWINFO_CTX_OFF 0x58
#define CTX_CMDBUF_OFF 0x160
#define PFN_CLEAR_COLOR 0x3A26B80ull // pfn nvnCommandBufferClearColor(cmd, index, const float*, mask)
#define MAILBOX_MAIN_OFFSET 0x2BB9F80ull
#define MB_UI_SPLIT 0x6C
#define STATUS_LAYER_MASK 0x0C

static volatile uint32_t* g_status;

static uint32_t QueryMemory(MemoryInfo* out, uint64_t addr) {
    register uint64_t x0 __asm__("x0") = (uint64_t)out;
    register uint64_t x1 __asm__("x1");
    register uint64_t x2 __asm__("x2") = addr;
    __asm__ volatile("svc 0x6" : "+r"(x0), "=r"(x1) : "r"(x2) : "memory");
    return (uint32_t)x0;
}

static uint64_t FindMain(void) {
    uint64_t addr = (uint64_t)__module_start;
    for (int i = 0; i < 256; i++) {
        MemoryInfo mi;
        if (QueryMemory(&mi, addr) != 0) {
            return 0;
        }
        if (mi.perm == 5 && mi.size == MAIN_TEXT_SIZE) {
            return mi.addr;
        }
        if (mi.addr == 0) {
            return 0;
        }
        addr = mi.addr - 1;
    }
    return 0;
}

// Camera-update counter (BetterVR IsInGame: camera updated within the last 4 frames).
// Called from hooks.S with only x0-x18/x30/NZCV saved: must not touch FP/SIMD registers.
__attribute__((visibility("hidden"), target("general-regs-only"))) void totkvr_on_camera_update(void) {
    if (g_status) {
        g_status[0] += 1; // GameStatus::camera_updates
    }
}

// Stereo step 1 (BetterVR procFrame, TotK form): procFrame_ (main+0x2daa20) calls procDraw_ through
// its vtable at main+0x2dab74; gen_patch.py turns that `blr x8` into `bl` to hook-table +0x44, which
// lands here with x0 = the framework. Draw twice (eye 0, eye 1), then return to procFrame_, which runs
// procCalc_ (the game update) once. Same camera for both eyes in this step.
#define FW_PROC_DRAW 0xE8 // vtable slot of procDraw_ (0x2db40c)
// GPU sync between the eyes (BetterVR waits on the last submit before eye 1). present_ (0x2dc1e4)
// sets fw+0x1d9, then under the gfx mutex fences one of gfx's two NVNsync and flushes; the game's
// frame end (0x2db8ac) waits on the other once per frame, which is not enough for two draws.
#define FW_PRESENT_STARTED 0x1D9
#define GFX_GLOBAL 0x3ACCDE8ull     // NVN graphics object pointer
#define GFX_SYNCS 0xB8              // NVNsync* [2]
#define GFX_MUTEX 0x218
#define FN_MUTEX_LOCK 0x2BB7A60ull  // import stubs (nn::os mutex), as used by present_ / frame end
#define FN_MUTEX_UNLOCK 0x2BB7A70ull
#define PFN_SYNC_WAIT 0x3A26E58ull  // pfn nvnSyncWait(const NVNsync*, uint64_t timeout_ns)
#define SYNC_WAIT_TIMEOUT_NS 200000000ull
#define NVN_SYNC_WAIT_TIMEOUT 2     // NVNsyncWaitResult: 0 already, 1 condition satisfied, 2 timeout
// Pacing: present_ (0x2dc1e4) calls the window present ([vt+0x100] = 0x2dc2e0: nvnQueuePresentTexture,
// then nvnWindowAcquireTexture, whose sync the frame end waits on = the vsync throttle) at
// main+0x2dc2a8; gen_patch.py makes that `blr x8` a `bl` to hook-table +0x48. Eye 0's present is
// skipped there (its fence + flush still run), so the window sees one present per game frame.
// Set before eye 0's draw, consumed by that eye's present (present_ may run on the present thread;
// WaitForGpu orders it before eye 1).
#define FW_WINDOW_PRESENT 0x100
static volatile uint32_t g_skip_window_present;
__attribute__((visibility("hidden"))) volatile uint32_t g_eye;
static uint64_t g_main;
static uint8_t* volatile g_layer_r; // two-layer stereo: the right-eye gsys::Layer3D (totkvr_scene_build)
static uint8_t* volatile g_layer_l; // the world scene's own layer (Main_3D_0)

// Layer -> module control block (common/mailbox_layout.h ModuleControl), found by its magic.
typedef struct {
    char magic[8];
    uint64_t main_cam;
    float eye_shift[2];
    uint32_t seq;
    uint32_t pool_kib; // written by the module only: the game's texture pool size (KiB) before the extra
    uint32_t dbg[54];  // test rig: debug words the layer logs
    float turn_rate;   // layer: first-person turn, degrees per second, + = right
    uint32_t turn_seq;
    float hand[2][7];  // layer: controller grip poses (see common/mailbox_layout.h)
    uint32_t hand_valid[2];
    uint32_t hand_seq;
    uint32_t pad_144;
    uint32_t held[2];  // module: what Link holds per hand (held.inc)
    uint32_t held_seq;
    uint32_t pad_154;
    uint32_t swing[2]; // layer: weapon swing per hand (bit 0 attack under way, bits 8-15 power)
    uint32_t swing_seq;
    uint32_t pad_164;
    uint32_t game_req[12]; // module: the game's own last attack request (slot record +0x28..+0x57)
    uint32_t game_req_type;
    uint32_t game_req_seq;
    float yaw_err;        // module: view yaw - game camera yaw (degrees)
    uint32_t yaw_err_seq;
    uint32_t port_on;     // layer: BetterVR game-side stereo (stereo_port.inc), see common/mailbox_layout.h
    uint32_t port_seq;
    float eye_rel_inv[2][12];
    float eye_proj[2][4];
    float eye_fovy[2];
    float eye_aspect[2];
    float comb[8];
    uint32_t port_stat[8]; // module: verification counters
    uint32_t hud_valid;    // layer: floating HUD panel in the game camera's view space (common/mailbox_layout.h)
    uint32_t hud_seq;
    float hud_pos[3];
    float hud_axis[3][3];
    float hud_size[2];
    uint32_t mono_view;    // layer: menus (BetterVR UseMonoFrameBufferTemporarilyDuringMenusOrPictures)
    uint32_t test_flags;   // unused (was the rig's bisect switches); keeps the layout
    uint32_t pad_2c8[2];
} ModuleControl;
_Static_assert(sizeof(ModuleControl) == 0x2D0, "ModuleControl layout (common/mailbox_layout.h)");
__attribute__((used, aligned(8))) volatile ModuleControl g_ctl = {{'T', 'V', 'R', 'C', 'T', 'L', '0', '2'}, 0, {0.0f, 0.0f}, 0, 0, {0}, 0.0f, 0, {{0}}, {0, 0}, 0, 0, {0, 0}, 0, 0};

// Per-eye camera: eye n's 3D view moves eye_shift[n] metres right (view-space x), applied where the
// renderer copies the view (totkvr_view_set below). main_cam is no longer used by the module.

// Marker colours = tags. Keep in sync with layer/split.h kMarkerColors.
//   0: world view 0's layer (Main_3D_0) starts, 1: world view 1's layer (Main_3D_1) starts, 2: "UI 2D" starts.
// The layer labels each capture by these tags in GPU order (BetterVR-style: the image's eye comes from
// which view drew it, not from the order the layers happen to draw in).
//   3: world view 0's layer finished its last step, 4: world view 1's layer finished its last step.
static const float kMarkerColors[5][4] = {
    {0.0f, 0.123456789f, 0.987654321f, 0.5f},
    {0.0f, 0.123456789f, 0.987654321f, 0.625f},
    {0.0f, 0.123456789f, 0.987654321f, 0.75f},
    {0.0f, 0.123456789f, 0.987654321f, 0.8125f},
    {0.0f, 0.123456789f, 0.987654321f, 0.875f},
};
// The marker's red component carries the head pose this frame's camera used (GameStatus::pose_seq_used, +0x04, set by
// the view hook): ((seq & 0x7fff) + 1) / 65536, 0 = none. The layer labels the frame it captures at the marker with
// that pose. Before 2026-11-23 it took the newest pose applied at the moment the frame was presented, which is the
// pose of a later frame (the picture arrives a frame or two after its camera): the view skipped when the head turned.
static void MarkerColour(int tag, float* out) {
    for (int k = 0; k < 4; k++) {
        out[k] = kMarkerColors[tag][k];
    }
    const uint32_t seq = g_status ? g_status[1] : 0;
    if (seq) {
        out[0] = (float)((seq & 0x7FFFu) + 1u) / 65536.0f;
    }
}
#define COPY_909 0
#define OWN_TARGET 0      // 1: the right-eye layer renders into its own image
#define END_MARKERS 0
#define SERIAL_LAYERS 1   // 1: the two world layers record one after the other (never at the same time)
#define LOCK_FIRST_STEP 0 // the step at which a world layer takes the lock (0 = whole draw)
#define LAST_STEP 9       // the last step a Layer3D draws (0xb1db4, the final composition)

static uint8_t* volatile g_world_renderer; // (defined below; tentative here)

static void SleepThread(uint64_t ns);
static uint32_t g_layer_lock; // 0 free, 1 = Main_3D_0 recording, 2 = Main_3D_1 recording
static void LayerLock(uint8_t* layer, uint8_t* info) {
    if (!SERIAL_LAYERS || !g_layer_r || (layer != g_layer_r && layer != g_layer_l) ||
        *(volatile uint32_t*)info != LOCK_FIRST_STEP) {
        return;
    }
    const uint32_t id = layer == g_layer_l ? 1 : 2;
    for (int i = 0; i < 4000; i++) { // up to ~200 ms, then take it anyway
        uint32_t free = 0;
        if (__atomic_compare_exchange_n(&g_layer_lock, &free, id, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            return;
        }
        if (free == id) {
            return; // this layer already holds it (its last draw never reached the last step)
        }
        if (i == 0) {
        }
        SleepThread(50000);
    }
    __atomic_store_n(&g_layer_lock, id, __ATOMIC_SEQ_CST);
}
static void LayerUnlock(uint8_t* layer, uint8_t* info) {
    if (!SERIAL_LAYERS || !g_layer_r || (layer != g_layer_r && layer != g_layer_l) ||
        *(volatile uint32_t*)info != LAST_STEP) {
        return;
    }
    uint32_t id = layer == g_layer_l ? 1 : 2;
    __atomic_compare_exchange_n(&g_layer_lock, &id, 0, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

// Bloom scale for the right eye. The game's pass callbacks (main+0x89c84 and main+0x77834c) compute
// 720 / (render height of display d) for each display d but store it at [[renderer+0x1db0]+0x5c8]+0x914
// and +0x918 without the display index: always the first bloom entry (stride 0x928, one per display).
// The second entry kept its default 1.0, so the right eye's bloom was built with another scale.
// Before the right layer draws, its entry gets the first entry's two values (same render height).
#define BLOOM_FIX 1
#define HOLD_MIXED_FRAMES 0
#define RENDERER_VIEWS 0x138
#define VIEW_STRIDE 0x2920
#define BLOOM_PARAM_SIZE 0x590
// A 64-bit field that holds an address (heap or module: upper half 1..0xff, lower half not a small number).
static int IsGuestPointer(uint64_t v) {
    const uint32_t hi = (uint32_t)(v >> 32);
    return hi >= 1 && hi <= 0xFF && (uint32_t)v >= 0x10000;
}
static void BloomScaleFix(uint8_t* layer, uint8_t* info) {
    if (!BLOOM_FIX || layer != g_layer_r || *(volatile uint32_t*)info != 0) {
        return;
    }
    uint8_t* renderer = *(uint8_t**)(layer + 0x8A8);
    uint8_t* bloom = renderer ? *(uint8_t**)(renderer + 0x1DB0) : 0;
    if (!bloom || *(volatile uint32_t*)(bloom + 0x5C0) < 2) {
        return;
    }
    uint8_t* entries = *(uint8_t**)(bloom + 0x5C8);
    if (entries) {
        *(volatile uint64_t*)(entries + 0x928 + 0x914) = *(volatile uint64_t*)(entries + 0x914);
    }
    // Bloom parameters for the right eye. The bloom object keeps one parameter block per display
    // ([bloom+0x5d8] pointers, count +0x5d0): display 0's is the block embedded at bloom+0x30 (0x590
    // bytes, 0x8ed2a8), further displays get their own blocks built with the engine defaults
    // (0x8ed300..0x8ed3a8, constructor 0xba726c). The game writes the area's bloom settings into the
    // embedded block only, so the right eye's bloom ran with the defaults (threshold 2.0 against 0.75,
    // strength 0.10 against 0.15 in the test scene) and came out about a third as strong.
    // Every value of block 0 is copied to block 1; the blocks' own pointers stay as they are.
    uint8_t** params = *(uint8_t***)(bloom + 0x5D8);
    if (params && *(volatile uint32_t*)(bloom + 0x5D0) >= 2 && params[0] && params[1] && params[0] != params[1]) {
        for (uint32_t off = 0; off < BLOOM_PARAM_SIZE; off += 8) {
            const uint64_t a = *(volatile uint64_t*)(params[0] + off);
            const uint64_t b = *(volatile uint64_t*)(params[1] + off);
            if (a == b || IsGuestPointer(a) || IsGuestPointer(b)) {
                continue;
            }
            *(volatile uint64_t*)(params[1] + off) = a;
        }
    }
}

// Light culling for the right eye. The light manager [G+0xa38] (G = [[[main+0x395dc78]]+0x128]) keeps
// its lights in up to 17 lists (manager+0x60+i*8, enabled by bit i of manager+0x48). Per light:
// +0x41 enable mask per view, +0x42 copy of it, +0x58 "passed culling" mask per view, [+0x50] one
// 16-byte entry per view {query object, detail flags}, count +0x48.
// The per-frame update (0x6822f0) is skipped for every view but 0 (0x682358 cbnz), and the per-light
// update it runs (0x2348c) sets +0x58 to 0xff and then decides only the bit of its own view. So bit 1
// stayed set for every light: the right eye drew all of them (68 in the test scene against 1 in the
// left eye), which shows as light the left eye does not have. The draw side reads the masks and the
// entry by view index in several places (0x23108, 0x33130, 0x1ecb82c, 0x1ecb8d0), so the data is
// fixed instead: before the right eye is recorded, view 1 gets view 0's culling bit and detail flags,
// and its query pointer is cleared the way the update clears view 0's (0x23528).
// The lists are walked with the game's own for-each (list vtable +0x20 = 0x22f60, takes the list lock).
#define LIGHT_CULL_FIX 1
static uint32_t g_light_seen, g_light_culled;
static void LightCullItem(void* visitor, uint8_t* item) {
    (void)visitor;
    if (!item) {
        return;
    }
    g_light_seen++;
    const uint8_t m = *(volatile uint8_t*)(item + 0x58);
    const uint8_t want = (uint8_t)((m & ~2u) | ((m & 1u) << 1));
    if (want != m) {
        *(volatile uint8_t*)(item + 0x58) = want;
        g_light_culled++;
    }
    uint8_t* entries = *(uint8_t**)(item + 0x50);
    if (entries && *(volatile uint32_t*)(item + 0x48) >= 2) {
        *(volatile uint64_t*)(entries + 0x10) = 0;
        *(volatile uint8_t*)(entries + 0x18) = *(volatile uint8_t*)(entries + 8);
    }
}
static void LightCullFix(uint8_t* layer, uint8_t* info) {
    if (!LIGHT_CULL_FIX || layer != g_layer_r || *(volatile uint32_t*)info != 0 || !g_main) {
        return;
    }
    uint8_t** gp = *(uint8_t***)(g_main + 0x395DC78ull);
    uint8_t* G = gp && *gp ? *(uint8_t**)(*gp + 0x128) : 0;
    uint8_t* mgr = G ? *(uint8_t**)(G + 0xA38) : 0;
    if (!mgr) {
        return;
    }
    static void* vtable[4];
    vtable[0] = (void*)LightCullItem;
    struct { void** vt; } visitor = { vtable };
    const uint32_t enabled = *(volatile uint32_t*)(mgr + 0x48);
    uint32_t skipped = 0;
    g_light_seen = 0;
    g_light_culled = 0;
    for (uint32_t i = 0; i < 17; i++) {
        if (!(enabled & (1u << i))) {
            continue;
        }
        uint8_t* list = *(uint8_t**)(mgr + 0x60 + i * 8);
        if (!list || !IsGuestPointer((uint64_t)list)) {
            continue;
        }
        uint64_t* vt = *(uint64_t**)list;
        if (!vt || vt[4] != g_main + 0x22F60ull) { // only the list type whose for-each was read
            skipped++;
            continue;
        }
        ((void (*)(uint8_t*, void*))vt[4])(list, &visitor);
    }
}

// Ground fog in both eyes. The fog simulation of [G+0xa18] (0xe9390, called from the scene step at 0x9291c for
// every view) runs when flag bits 0 and 3 of +0x808 are set, and clears bit 3. It renders into a temporary pool
// texture (seven passes: one 32x25, six 256x256) and stores it at +0x1410; while that field is set, the step
// gives the view the fog texture object +0x1308 (0x92924..0x92938), otherwise a fallback. The per-view
// callback 0x7a910c (case at 0x7a917c) then releases the texture and clears the field (0x7a9764 / 0x7a9768):
// after the first view that used it. So the second view found the field empty and its fog mesh (3456
// indices) sampled a 4x4 placeholder: fog in one eye only. All uniforms of that draw are equal in both eyes;
// only the two texture slots differed (measured).
// Two more facts (measured): the request bit is set by the graphics update (0xaa168, 0x779c90), which is not
// synchronised with the eye recordings (in about 14 % of frames it arrived between the two eyes), and the two
// world layers are recorded in either order (the right one first in about 10 % of frames).
// So, per frame (totkvr_record_hook = frame start):
//  - only the first eye recorded in a frame may run the simulation (the game's own test of the request bit
//    decides); a request that arrives after it waits for the next frame;
//  - the first release of the frame is held back (hook slot +0x64, hooks.S totkvr_fog_tramp); the other eye
//    gets the texture put back into the field just before the game reads it (hook slot +0x68), and the game's
//    own release for that eye frees it;
//  - a texture still held at the next frame start is released there.
#define FOG_TEX_FIX 1
#define FOG_FIELD 0x1410
#define FOG_FLAGS 0x808
static uint8_t* volatile g_fog_kept;
static void* volatile g_fog_pool;
static volatile uint32_t g_fog_ran;
static uint8_t* FogObject(void) {
    if (!g_main) return 0;
    uint8_t* g = *(uint8_t**)(**(uint8_t***)(g_main + 0x395DC78ull) + 0x128);
    return g ? *(uint8_t**)(g + 0xA18) : 0;
}
static void FogFrameStart(void) {
    uint8_t* o = FogObject();
    if (!FOG_TEX_FIX || !o) return;
    uint8_t* tex = g_fog_kept;
    if (tex) { // the second eye never released it
        if (*(volatile uint64_t*)(o + FOG_FIELD) == (uint64_t)tex) *(volatile uint64_t*)(o + FOG_FIELD) = 0;
        g_fog_kept = 0;
        ((void (*)(void*, void*))(g_main + 0x1C1E40ull))(g_fog_pool, tex);
    }
    if (g_fog_ran) { g_fog_ran = 0; } // a frame's eye recordings lie between two calls
}
__attribute__((visibility("hidden"))) void totkvr_fog_release(void* pool, uint8_t* tex, uint64_t view) {
    (void)view;
    if (FOG_TEX_FIX && g_layer_r && tex && !g_fog_kept) {
        g_fog_kept = tex; // first release of the frame: held for the other eye (the caller clears the field)
        g_fog_pool = pool;
        return;
    }
    if (tex == g_fog_kept) g_fog_kept = 0;
    ((void (*)(void*, void*))(g_main + 0x1C1E40ull))(pool, tex);
}
__attribute__((visibility("hidden"))) void totkvr_fog_sim(uint8_t* sim, void* cmd, uint32_t view, void* info) {
    if (!FOG_TEX_FIX || !g_layer_r || view > 1) {
        ((void (*)(void*, void*, uint32_t, void*))(g_main + 0xE9390ull))(sim, cmd, view, info);
        return;
    }
    if (!__atomic_exchange_n(&g_fog_ran, 1, __ATOMIC_SEQ_CST)) { // first eye of the frame: the game decides (request flag)
        ((void (*)(void*, void*, uint32_t, void*))(g_main + 0xE9390ull))(sim, cmd, view, info);
 // first eye without a texture
        return;
    }
    // No simulation in this call. The caller reads the texture field next (0x92924).
    uint8_t* o = sim - 8;
    uint8_t* tex = g_fog_kept;
    if (tex && *(volatile uint64_t*)(o + FOG_FIELD) == 0) {
        *(volatile uint64_t*)(o + FOG_FIELD) = (uint64_t)tex;
    }
 // eye without a texture
}


// Ability highlight (glowing outline of usable objects) in both eyes. With the ability on, each view draws a
// material-mask pass (0xfb940, type 3, from 0x28308e8) into a temporary depth texture; its shader variant and
// mask come from the view's own record: Q + 0x15a8 + type * 0x14 = {mask byte (0xff = no mask), mode byte,
// flag byte, pad, 16 bytes of parameters}, Q = [view record + 0x3c40], view records = [renderer + 0x1ec8]
// (+8 count, +0x10 array, stride 0x3ce0). The highlight setup 0x585a30 (mode, renderer) writes that record
// through the setters 0x2830850 (0x585ac8) and 0x283086c (0x585aec), both times for [array + 0x3c40]: view 0
// only. View 1 kept mask 0xff and zero parameters, so nothing was outlined in the right eye (measured: left
// pipeline with the mask test and block word 7 = 0xd8, right without and 0xff).
// Both calls are repeated for view 1 (hooks.S passes the view list, x21 at both sites).
#define HIGHLIGHT_FIX 1
static uint8_t* HighlightView1(const uint8_t* views, const uint8_t* q0) {
    if (!HIGHLIGHT_FIX || !g_layer_r || !views || *(volatile uint32_t*)(views + 8) < 2) return 0;
    const uint8_t* recs = *(uint8_t* const*)(views + 0x10);
    if (!recs || *(uint8_t* const*)(recs + 0x3C40) != q0) return 0; // not the call this was written for
    uint8_t* q1 = *(uint8_t* const*)(recs + 0x3CE0 + 0x3C40);
    return q1 != q0 ? q1 : 0;
}
__attribute__((visibility("hidden"))) void totkvr_hl_mask(uint8_t* q, uint32_t type, uint32_t mode, uint32_t mask,
                                                         const uint8_t* views) {
    void (*set)(uint8_t*, uint32_t, uint32_t, uint32_t) = (void (*)(uint8_t*, uint32_t, uint32_t, uint32_t))(g_main + 0x2830850ull);
    set(q, type, mode, mask);
    uint8_t* q1 = HighlightView1(views, q);
    if (q1) set(q1, type, mode, mask);
}
__attribute__((visibility("hidden"))) void totkvr_hl_param(uint8_t* q, uint32_t type, const void* param,
                                                          const uint8_t* views) {
    void (*set)(uint8_t*, uint32_t, const void*) = (void (*)(uint8_t*, uint32_t, const void*))(g_main + 0x283086Cull);
    set(q, type, param);
    uint8_t* q1 = HighlightView1(views, q);
    if (q1) set(q1, type, param);
}

// Link's head in first person (BetterVR: player/head_visibility.cpp). BetterVR hides the head MATERIALS of
// Link's model through the model unit's own setMaterialVisible, and shows them again outside first person.
// TotK has the same mechanism; the game uses it itself at main+0x4598d0..0x4599e8:
//   model M = [[[actor+0x228]+8]+0x28] (wrapper vtable main+0x394bad0);
//   handle = 0x459e38(M, &name): low 16 bits = unit index, high 16 bits = material index, 0xffff.. = none;
//   unit = [[M+0x28][unit index]] (vtable main+0x390a0f8); vtable+0x1d0 isMaterialVisible(unit, index),
//   vtable+0x1c8 setMaterialVisible(unit, index, visible) (0x284444c: a bit in [unit+0xe8], and a
//   refresh when it changes).
// Link's model in 1.4.3 (logged by the layer, tools/rig/patch_matdump.py): one unit, materials Mt_Belt_A,
// Mt_Belt_C, Mt_Earring, Mt_Eyeball_L, Mt_Eyeball_R, Mt_Eyelashes, Mt_Face, Mt_Head, Mt_Lower_Skin,
// Mt_Underwear, Mt_Upper_Skin. Hidden: BetterVR's five names plus Mt_Earring (BotW's Link has none).
// First person = the layer sends head tracking and Link's position (mailbox +0x30 and +0x78 = actor+0x2b4).
#define HEAD_HIDE 1
#define MB_HEAD_ACTIVE 0x30
#define MB_FP_POS 0x78
#define ACTOR_POS 0x2B4
#define ACTOR_NAME 0x218
static uint8_t* LinkModel(uint8_t* actor) {
    if (!IsGuestPointer((uint64_t)actor)) return 0;
    const volatile char* name = *(const volatile char**)(actor + ACTOR_NAME); // the actor's name string
    if (!IsGuestPointer((uint64_t)name)) return 0;
    static const char player[7] = "Player";
    for (int i = 0; i < 7; i++) if (name[i] != player[i]) return 0;
    uint8_t* comp = *(uint8_t**)(actor + 0x228);
    if (!IsGuestPointer((uint64_t)comp)) return 0;
    uint8_t* wrap = *(uint8_t**)(comp + 8);
    if (!IsGuestPointer((uint64_t)wrap) || *(volatile uint64_t*)wrap != g_main + 0x394BAD0ull) return 0;
    uint8_t* model = *(uint8_t**)(wrap + 0x28);
    return IsGuestPointer((uint64_t)model) ? model : 0;
}
static void SetLinkHeadVisible(uint8_t* actor, int visible) {
    static const char* const names[] = {"Mt_Eyeball_L", "Mt_Eyeball_R", "Mt_Eyelashes", "Mt_Face", "Mt_Head", "Mt_Earring"};
    uint8_t* model = LinkModel(actor);
    if (!model) return;
    const int32_t units = *(volatile int32_t*)(model + 0x20);
    uint8_t** holders = *(uint8_t***)(model + 0x28);
    if (units <= 0 || !IsGuestPointer((uint64_t)holders)) return;
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        const char* name = names[i];
        const uint32_t handle = ((uint32_t (*)(void*, const char**))(g_main + 0x459E38ull))(model, &name);
        const uint32_t unit_index = handle & 0xFFFF, material = handle >> 16;
        if (unit_index == 0xFFFF || material == 0xFFFF || (int32_t)unit_index >= units) continue;
        uint8_t** holder = (uint8_t**)holders[unit_index];
        uint8_t* unit = IsGuestPointer((uint64_t)holder) ? *holder : 0;
        if (!IsGuestPointer((uint64_t)unit) || *(volatile uint64_t*)unit != g_main + 0x390A0F8ull) continue;
        const uint32_t* bits = *(uint32_t**)(unit + 0xE8);
        if (!IsGuestPointer((uint64_t)bits)) continue;
        const int now = (bits[material >> 5] >> (material & 31)) & 1;
        if (now == (visible != 0)) continue;
        ((void (*)(void*, uint32_t, uint32_t))(g_main + 0x284444Cull))(unit, material, visible ? 1 : 0);
    }
}
// The head piece is its own actor: "Armor_999_Head" (bare head: the hair, material Mt_Hair_999) or the worn
// headgear "Armor_<n>_Head". Found through the game's actor slot table: [actor+0x1a8] = the actor's own slot,
// slots are 0x60 bytes: +0x00 = 0x101 when in use, +0x40 = actor, +0x48 = id (measured: Player, arrows,
// armour and field actors all sit in one contiguous table). The piece Link wears is the one at his position.
#define SLOT_STRIDE 0x60
#define SLOT_ACTOR 0x40
#define ACTOR_SLOT 0x1A8
static int IsHeadPieceName(const volatile char* n) {
    static const char pre[6] = "Armor_";
    for (int i = 0; i < 6; i++) if (n[i] != pre[i]) return 0;
    int i = 6;
    while (i < 20 && n[i] && n[i] != '_') i++;
    return n[i] == '_' && n[i + 1] == 'H' && n[i + 2] == 'e' && n[i + 3] == 'a' && n[i + 4] == 'd' && n[i + 5] == 0;
}
static uint8_t* HeadPieceAt(uint8_t* slot, const uint8_t* link) {
    if (*(volatile uint64_t*)slot != 0x101) return 0;
    uint8_t* actor = *(uint8_t**)(slot + SLOT_ACTOR);
    if (!IsGuestPointer((uint64_t)actor) || actor == link || *(uint8_t**)(actor + ACTOR_SLOT) != slot) return 0;
    const volatile char* name = *(const volatile char**)(actor + ACTOR_NAME);
    if (!IsGuestPointer((uint64_t)name) || !IsHeadPieceName(name)) return 0;
    const volatile float* a = (const volatile float*)(actor + ACTOR_POS);
    const volatile float* b = (const volatile float*)(link + ACTOR_POS);
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return dx * dx + dy * dy + dz * dz < 9.0f ? actor : 0;
}
static uint8_t* FindHeadPiece(uint8_t* link) {
    static uint8_t* cached_slot;
    static uint32_t wait;
    uint8_t* own = *(uint8_t**)(link + ACTOR_SLOT);
    if (!IsGuestPointer((uint64_t)own) || *(uint8_t**)(own + SLOT_ACTOR) != link) return 0;
    if (cached_slot) {
        uint8_t* actor = HeadPieceAt(cached_slot, link);
        if (actor) return actor;
        cached_slot = 0;
    }
    if (wait) { wait--; return 0; }
    wait = 30; // not found: look again in 30 frames
    MemoryInfo mi;
    if (QueryMemory(&mi, (uint64_t)own) != 0) return 0;
    const uint64_t lo = mi.addr, hi = mi.addr + mi.size;
    for (int64_t i = -4096; i < 8192; i++) {
        uint8_t* slot = own + i * SLOT_STRIDE;
        if ((uint64_t)slot < lo || (uint64_t)slot + SLOT_STRIDE > hi) continue;
        if (HeadPieceAt(slot, link)) { cached_slot = slot; wait = 0; return *(uint8_t**)(slot + SLOT_ACTOR); }
    }
    return 0;
}
// Every material of every unit of an actor's model (unit: res = [[unit+0xd8]+0x60], dictionary
// [[res+0x10]+0x40], count at +4; the lookup 0x459e38 walks the same fields).
static void SetActorModelVisible(uint8_t* actor, int visible) {
    if (!IsGuestPointer((uint64_t)actor)) return;
    uint8_t* comp = *(uint8_t**)(actor + 0x228);
    uint8_t* wrap = IsGuestPointer((uint64_t)comp) ? *(uint8_t**)(comp + 8) : 0;
    if (!IsGuestPointer((uint64_t)wrap) || *(volatile uint64_t*)wrap != g_main + 0x394BAD0ull) return;
    uint8_t* model = *(uint8_t**)(wrap + 0x28);
    if (!IsGuestPointer((uint64_t)model)) return;
    const int32_t units = *(volatile int32_t*)(model + 0x20);
    uint8_t** holders = *(uint8_t***)(model + 0x28);
    if (units <= 0 || units > 16 || !IsGuestPointer((uint64_t)holders)) return;
    for (int32_t u = 0; u < units; u++) {
        uint8_t** holder = (uint8_t**)holders[u];
        uint8_t* unit = IsGuestPointer((uint64_t)holder) ? *holder : 0;
        if (!IsGuestPointer((uint64_t)unit) || *(volatile uint64_t*)unit != g_main + 0x390A0F8ull) continue;
        uint8_t* r0 = *(uint8_t**)(unit + 0xD8);
        uint8_t* res = IsGuestPointer((uint64_t)r0) ? *(uint8_t**)(r0 + 0x60) : 0;
        uint8_t* r1 = IsGuestPointer((uint64_t)res) ? *(uint8_t**)(res + 0x10) : 0;
        uint8_t* dict = IsGuestPointer((uint64_t)r1) ? *(uint8_t**)(r1 + 0x40) : 0;
        const uint32_t* bits = *(uint32_t**)(unit + 0xE8);
        if (!IsGuestPointer((uint64_t)dict) || !IsGuestPointer((uint64_t)bits)) continue;
        const int32_t count = *(volatile int32_t*)(dict + 4);
        for (int32_t i = 0; i < count && i < 64; i++) {
            const int now = (bits[i >> 5] >> (i & 31)) & 1;
            if (now == (visible != 0)) continue;
            ((void (*)(void*, uint32_t, uint32_t))(g_main + 0x284444Cull))(unit, (uint32_t)i, visible ? 1 : 0);
        }
    }
}
// First-person turning (BetterVR camera/camera.cpp). BetterVR keeps its own "base yaw" in first person: it
// takes the game camera's yaw only when first person starts, afterwards only the player's turn input changes
// it, and every frame it writes that yaw back into the game's chase camera so the game's "camera forward"
// (walking direction, aiming) equals the view. The game camera's own automatic rotation never reaches the view.
// TotK: the main camera object C (sead LookAtCamera: pos +0x38, at +0x44; the layer sends it as main_cam)
// lies inside one camera allocation; the chase state object is at C - 0x12148 (vtable main+0x367aa08) with
// pivot position +0x890, distance +0x89c and yaw +0x8a4 in degrees = camera yaw + 180, camera yaw =
// atan2(at.x - pos.x, at.z - pos.z). Found by tools/rig/patch_yawfind.py (one float in memory follows the yaw).
#define YAW_OWN 1
#define CHASE_FROM_CAM 0x12148
#define CHASE_VTABLE 0x367AA08ull
#define CHASE_YAW 0x8A4
static volatile float g_base_yaw;   // degrees, camera yaw convention
static uint8_t* volatile g_world_cam; // the camera object whose view the world renderer's views use
static volatile uint32_t g_has_base_yaw;
// Port mode: the camera object whose view the world renderer's view 0 gets (totkvr_view_set), and that camera's own
// direction as the game set it (row 2 of its look-at view = normalize(pos - at), taken at the view hook before anything
// of ours): the particle view block's +0x1c0 gets it (PortParticles). The vfx sprites (ground clouds, shader e053a28c and
// its family) turn by atan(+0x1c0.x, +0x1c0.z); with each eye's head-rotated row 2 there they turned with the head.
static uint8_t* volatile g_port_world_cam;
static volatile float g_port_game_row2[3];
static volatile uint32_t g_port_game_row2_ok;
static float NormDeg(float d) {
    while (d > 180.0f) d -= 360.0f;
    while (d <= -180.0f) d += 360.0f;
    return d;
}
static void SinCosDeg(float deg, float* s, float* c) {
    float x = NormDeg(deg) * 0.017453292519943295f;
    float sign = 1.0f;
    if (x > 1.5707963267948966f) { x = 3.14159265358979f - x; sign = -1.0f; }
    else if (x < -1.5707963267948966f) { x = -3.14159265358979f - x; sign = -1.0f; }
    const float x2 = x * x;
    *s = x * (1.0f + x2 * (-1.0f / 6 + x2 * (1.0f / 120 + x2 * (-1.0f / 5040 + x2 * (1.0f / 362880 + x2 * (-1.0f / 39916800))))));
    *c = sign * (1.0f + x2 * (-0.5f + x2 * (1.0f / 24 + x2 * (-1.0f / 720 + x2 * (1.0f / 40320 + x2 * (-1.0f / 3628800 + x2 * (1.0f / 479001600)))))));
}
static float Atan2Deg(float y, float x) { // max error about 0.01 degrees
    const float ay = y < 0 ? -y : y, ax = x < 0 ? -x : x;
    if (ax + ay == 0.0f) return 0.0f;
    const float a = ay < ax ? ay / ax : ax / ay;
    const float s = a * a;
    float r = a * (0.99997726f + s * (-0.33262347f + s * (0.19354346f + s * (-0.11643287f + s * (0.05265332f + s * -0.01172120f)))));
    if (ay > ax) r = 1.57079637f - r;
    if (x < 0) r = 3.14159274f - r;
    if (y < 0) r = -r;
    return r * 57.29577951f;
}
static uint64_t Ticks(void) { uint64_t t; __asm__ volatile("mrs %0, cntpct_el0" : "=r"(t)); return t; }
static uint64_t TickHz(void) { uint64_t t; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(t)); return t; }
static volatile float* ChaseYawField(void) {
    uint8_t* cam = (uint8_t*)g_ctl.main_cam;
    if (!IsGuestPointer((uint64_t)cam)) return 0;
    uint8_t* chase = cam - CHASE_FROM_CAM;
    if (*(volatile uint64_t*)chase != g_main + CHASE_VTABLE) return 0;
    volatile float* f = (volatile float*)(chase + CHASE_YAW);
    const float v = *f;
    return (v >= -360.0f && v <= 360.0f) ? f : 0;
}
static int FirstPersonNow(void) {
    const uint8_t* mb = (const uint8_t*)(g_main + MAILBOX_MAIN_OFFSET);
    return *(volatile uint32_t*)(mb + 0x30) != 0 && *(volatile uint64_t*)(mb + 0x78) != 0;
}
static void YawOwnTick(void) {
    static uint64_t last;
    if (!YAW_OWN || !g_main) return;
    const uint64_t now = Ticks();
    const uint64_t hz = TickHz();
    float dt = last && hz ? (float)(now - last) / (float)hz : 0.0f;
    last = now;
    if (dt < 0.0f || dt > 0.2f) dt = 0.0f;
    volatile float* f = ChaseYawField();
    if (!f || !FirstPersonNow()) { g_has_base_yaw = 0; return; } // the game camera's yaw is adopted again later
    const float game = NormDeg(*f - 180.0f);
    if (!g_has_base_yaw) { g_base_yaw = game; g_has_base_yaw = 1; }
    const float turn = g_ctl.turn_rate;
    if (turn > -720.0f && turn < 720.0f) g_base_yaw = NormDeg(g_base_yaw - turn * dt); // + = right = yaw down
    *f = NormDeg(g_base_yaw + 180.0f); // the game camera follows the view
}
// The world views are rebuilt for the base yaw: the view hook (pchtxt cave) made V_in = H * Vg from the game
// camera's yaw g and the eye Eg = P - back * fg + (0, height, 0); the same with yaw b is V_in * W,
// W = Vg^-1 * Vb = [Rg^T Rb | Eg - Rg^T Rb Eb] (H, the head pose, stays the one the hook used).
static int YawOwnView(const uint8_t* cam, const float* in, float* out) {
    if (!YAW_OWN || !g_has_base_yaw || !FirstPersonNow()) return 0;
    const uint8_t* mb = (const uint8_t*)(g_main + MAILBOX_MAIN_OFFSET);
    const volatile float* pa = (const volatile float*)(cam + 0x38);
    const float dx = pa[3] - pa[0], dz = pa[5] - pa[2];
    float len2 = dx * dx + dz * dz;
    if (!(len2 > 1e-8f)) return 0;
    float inv = 1.0f; // 1/sqrt by Newton
    { float y = len2 > 1.0f ? 1.0f / len2 : 1.0f; for (int i = 0; i < 24; i++) y = y * (1.5f - 0.5f * len2 * y * y); inv = y; }
    const float sg = dx * inv, cg = dz * inv; // sin, cos of the game yaw
    float sb, cb;
    SinCosDeg(g_base_yaw, &sb, &cb);
    const float back = *(volatile float*)(mb + 0x70), height = *(volatile float*)(mb + 0x74);
    const volatile float* P = *(const volatile float**)(mb + 0x78);
    const float px = P[0], py = P[1], pz = P[2];
    // forward f = (sin, 0, cos); eye = P - back * f + (0, height, 0)
    const float egx = px - back * sg, egz = pz - back * cg, ebx = px - back * sb, ebz = pz - back * cb, ey = py + height;
    // view rows for yaw t: r = (-cos, 0, sin), u = (0, 1, 0), k = (-sin, 0, -cos); R_t = rows [r; u; k]
    // D = Rg^T * Rb
    const float d00 = cg * cb + sg * sb, d02 = -cg * sb + sg * cb; // rotation about y by (g - b)
    const float d20 = -d02, d22 = d00;
    // t = Eg - D * Eb
    const float tx = egx - (d00 * ebx + d02 * ebz), ty = ey - ey, tz = egz - (d20 * ebx + d22 * ebz);
    for (int r = 0; r < 3; r++) {
        const float a = in[r * 4 + 0], b = in[r * 4 + 1], c = in[r * 4 + 2];
        out[r * 4 + 0] = a * d00 + c * d20;
        out[r * 4 + 1] = b;
        out[r * 4 + 2] = a * d02 + c * d22;
        out[r * 4 + 3] = a * tx + b * ty + c * tz + in[r * 4 + 3];
    }
    return 1;
}
// Camera hook (hooks.S totkvr_view_tramp): `cam` is the camera whose view matrix (cam+8, 3x4) the view hook
// has just written as H * (first-person view for the game camera's yaw). For the gameplay camera (the one
// with the chase state in front of it) the matrix is re-expressed for the base yaw, in place, before the game
// uses it: view, culling and walking direction all follow. The base yaw is written into the chase camera.
// dbg[53] counts the calls that owned the yaw (the layer withholds the right stick only while it runs).
// The camera's own position and look-at point (cam+0x38, cam+0x44) follow the first-person view, as in BetterVR,
// which moves the game's camera itself. Measured 2026-11-19 (STEREO_PORT_MAP section 16): with only the view
// matrix replaced, the moon's light-shaft effect stayed centred on the game's third-person camera
// (emitter matrix 397.06 1520.12 1589.01 against the drawn eye 402.99 1520.19 1587.56) and showed as a
// half-screen sheet of light. The eye is taken from the final view matrix.
#define CAM_POS_OWN 1
#define CAM_DIR_OWN 1 // 0 = only the position is moved, the look-at point is left to the game
static void CameraPosOwn(uint8_t* cam) {
    if (!CAM_POS_OWN) return;
    const volatile float* v = (const volatile float*)(cam + 8);
    volatile float* pa = (volatile float*)(cam + 0x38);
    const float r0[4] = {v[0], v[1], v[2], v[3]}, r1[4] = {v[4], v[5], v[6], v[7]}, r2[4] = {v[8], v[9], v[10], v[11]};
    // eye = -R^T * t
    const float ex = -(r0[0] * r0[3] + r1[0] * r1[3] + r2[0] * r2[3]);
    const float ey = -(r0[1] * r0[3] + r1[1] * r1[3] + r2[1] * r2[3]);
    const float ez = -(r0[2] * r0[3] + r1[2] * r1[3] + r2[2] * r2[3]);
    if (!(ex == ex && ey == ey && ez == ez)) return;
    // dbg[27] / dbg[28]: calls that found the game had rewritten the two points since our last write / had not.
    {
        static uint8_t* seen_cam[4];
        static float seen[4][6];
        int slot = -1;
        for (int i = 0; i < 4; i++) if (seen_cam[i] == cam) slot = i;
        if (slot < 0) { static int next; slot = next++ & 3; seen_cam[slot] = cam; for (int k = 0; k < 6; k++) seen[slot][k] = 0.0f; }
        int same = 1;
        for (int k = 0; k < 6; k++) if (pa[k] != seen[slot][k]) same = 0;
        // The look-at point is put 10 m ahead along the view's forward (-row 2), as BetterVR puts the real
        // headset camera into the game's camera: what the game aims by its camera (Ultrahand) follows the turn.
        // The view hook and YawOwnView read the game's yaw from these points on every call; both read the same
        // values and the result is always re-expressed for the base yaw, so a value we wrote is not applied twice.
        pa[0] = ex; pa[1] = ey; pa[2] = ez;
        if (CAM_DIR_OWN) { pa[3] = ex - r2[0] * 10.0f; pa[4] = ey - r2[1] * 10.0f; pa[5] = ez - r2[2] * 10.0f; }
        else { const float ox = ex - seen[slot][0], oy = ey - seen[slot][1], oz = ez - seen[slot][2]; (void)ox; (void)oy; (void)oz; }
        for (int k = 0; k < 6; k++) seen[slot][k] = pa[k];
    }
}
__attribute__((visibility("hidden"))) void totkvr_view_own(uint8_t* cam) {
    static uint64_t last;
    if (g_main && cam && cam == g_port_world_cam) { // the game camera's own direction (g_port_game_row2)
        const volatile float* p = (const volatile float*)(cam + 0x38); // pos +0x38, at +0x44
        const float dx = p[0] - p[3], dy = p[1] - p[4], dz = p[2] - p[5];
        const float l2 = dx * dx + dy * dy + dz * dz;
        if (l2 > 1e-8f) {
            float inv = 1.0f; // 1/sqrt by Newton (no libm here)
            { float y = l2 > 1.0f ? 1.0f / l2 : 1.0f; for (int i = 0; i < 24; i++) y = y * (1.5f - 0.5f * l2 * y * y); inv = y; }
            g_port_game_row2[0] = dx * inv;
            g_port_game_row2[1] = dy * inv;
            g_port_game_row2[2] = dz * inv;
            g_port_game_row2_ok = 1;
        }
    }
    if (!YAW_OWN || !g_main || !IsGuestPointer((uint64_t)cam)) return;
    if (!FirstPersonNow()) { g_has_base_yaw = 0; last = 0; return; }
    const volatile float* pa = (const volatile float*)(cam + 0x38); // this camera's pos, at
    { // BetterVR takes the game's facing again after a load or warp (camera.cpp: a new CameraChase instance
      // resets s_hasBaseYaw). Here: a different Link actor, or Link's position jumping more than 30 m.
        static uint64_t last_link;
        static float lx, ly, lz;
        const uint64_t link_pos = *(volatile uint64_t*)((const uint8_t*)(g_main + MAILBOX_MAIN_OFFSET) + 0x78);
        const volatile float* P = (const volatile float*)link_pos;
        const float dx = P[0] - lx, dy = P[1] - ly, dz = P[2] - lz;
        if (link_pos != last_link || dx * dx + dy * dy + dz * dz > 900.0f) { g_has_base_yaw = 0; last = 0; }
        last_link = link_pos; lx = P[0]; ly = P[1]; lz = P[2];
    }
    if (!g_has_base_yaw) {
        // BetterVR adopts the game camera's yaw when first person starts: taken from the main camera (the
        // one the layer sees most; any camera if it has not picked one yet).
        // The camera that draws the world is the one whose view matrix (camera + 8) the renderer hands to
        // the world views (totkvr_view_set records it): its yaw is the game's camera yaw BetterVR adopts.
        if (!g_world_cam || g_world_cam != cam) return;
        const float dx = pa[3] - pa[0], dz = pa[5] - pa[2];
        if (!(dx * dx + dz * dz > 1e-8f)) return;
        g_base_yaw = Atan2Deg(dx, dz);
        g_has_base_yaw = 1;
        last = 0;
    }
    // The turn is integrated over real time, whichever camera call this is.
    const uint64_t now = Ticks();
    const uint64_t hz = TickHz();
    float dt = last && hz ? (float)(now - last) / (float)hz : 0.0f;
    last = now;
    if (dt < 0.0f || dt > 0.2f) dt = 0.0f;
    const float turn = g_ctl.turn_rate;
    if (turn > -720.0f && turn < 720.0f) g_base_yaw = NormDeg(g_base_yaw - turn * dt); // + = right
    g_ctl.dbg[53] += 1; // the layer withholds the right stick only while this counts
    // Every camera through the hook got the first-person view for ITS game yaw; each is re-expressed for
    // the base yaw, like the head pose is applied to each.
    // The game camera's own yaw (the game rewrites pos / at before every call), before they are replaced below.
    const float gdx = pa[3] - pa[0], gdz = pa[5] - pa[2];
    const int game_yaw_ok = cam == g_world_cam && gdx * gdx + gdz * gdz > 1e-8f;
    const float game_yaw = game_yaw_ok ? Atan2Deg(gdx, gdz) : 0.0f;
    float out[12];
    if (YawOwnView(cam, (const float*)(cam + 8), out)) {
        for (int i = 0; i < 12; i++) ((volatile float*)(cam + 8))[i] = out[i];
    }
    CameraPosOwn(cam);
    if (game_yaw_ok && CAM_POS_OWN && CAM_DIR_OWN) { // pos / at now hold the view: its yaw against the game camera's
        const float vdx = pa[3] - pa[0], vdz = pa[5] - pa[2];
        if (vdx * vdx + vdz * vdz > 1e-4f) {
            g_ctl.yaw_err = NormDeg(Atan2Deg(vdx, vdz) - game_yaw);
            g_ctl.yaw_err_seq += 1;
        }
    }
}
// Bone world matrices just before they become skinning data. The model unit's update (vtable +0x310,
// 0x2845378) calls 0x821e0(skeleton object, buffer index), which multiplies each bone's world matrix
// ([skeleton+0x20], 4x4 column-major floats, 0x40 bytes each, translation in floats 12..14; count u16 at
// +0x48) with its inverse bind matrix into the GPU block. BetterVR poses its bow string at the same stage
// (bow.cpp hook_PoseBowString: "after its world matrices are final and before CalcMtxBlock").
// Test rig (SKIN_LIFT_TEST): Link's bones are drawn 0.5 m higher.
#define SKIN_LIFT_TEST 0
static uint8_t* LinkUnit(void) {
    if (!g_main || !FirstPersonNow()) return 0;
    const uint8_t* mb = (const uint8_t*)(g_main + MAILBOX_MAIN_OFFSET);
    uint8_t* model = LinkModel((uint8_t*)(*(volatile uint64_t*)(mb + MB_FP_POS) - ACTOR_POS));
    if (!model) return 0;
    uint8_t** holders = *(uint8_t***)(model + 0x28);
    uint8_t** holder = IsGuestPointer((uint64_t)holders) ? (uint8_t**)holders[0] : 0;
    uint8_t* unit = IsGuestPointer((uint64_t)holder) ? *holder : 0;
    return IsGuestPointer((uint64_t)unit) && *(volatile uint64_t*)unit == g_main + 0x390A0F8ull ? unit : 0;
}
static void ArmorPose(uint8_t* skel);
__attribute__((visibility("hidden"))) void totkvr_skin(uint8_t* skel, uint32_t buffer, uint8_t* unit) {
    void (*calc)(uint8_t*, uint32_t) = (void (*)(uint8_t*, uint32_t))(g_main + 0x821E0ull);
    if (IsGuestPointer((uint64_t)skel)) ArmorPose(skel);
    uint8_t* link_unit = LinkUnit(); (void)unit;
    if (SKIN_LIFT_TEST && link_unit && IsGuestPointer((uint64_t)skel) && *(uint8_t**)(link_unit + 0x110) == skel) {
        volatile float* world = *(volatile float**)(skel + 0x20);
        const uint32_t count = *(volatile uint16_t*)(skel + 0x48);
        if (IsGuestPointer((uint64_t)world) && count && count <= 256) {
            for (uint32_t i = 0; i < count; i++) world[i * 16 + 13] += 1.0f;
            calc(skel, buffer);
            if (SKIN_LIFT_TEST == 1) for (uint32_t i = 0; i < count; i++) world[i * 16 + 13] -= 0.5f; // 1: leave the game's data as it was; 2: keep the change
            return;
        }
    }
    calc(skel, buffer);
}
// Skeleton world matrices (main+0x2840528(skeleton object, base matrix)): world[0] = base * local[0], then
// world[i] = world[parent] * local[i] for every bone (parent = u16 at bone resource + 0x7a, bone resources
// 0x60 bytes at [res+0x10], count u16 at [res+0x38]). Local entries are 0x60 bytes at [skeleton+0x18]: flags
// at +0 (both bits of 0x0c000000 set = identity, the game then copies the parent), 4x4 column-major matrix at
// +0x20 (translation in floats 12..14). World entries are 0x40 bytes at [skeleton+0x20].
// BetterVR changes Link's LOCAL bone matrices before the pose is used (skeleton.cpp hook_ModifyBoneMatrix);
// this is the same place in TotK's pipeline. Test rig (SKEL_LIFT_TEST): Skl_Root (bone 1) raised 0.5 m.
#define SKEL_LIFT_TEST 0
__attribute__((visibility("hidden"))) void totkvr_skel_pose(uint8_t* skel, const float* base, uint8_t* caller_unit) {
    (void)base;
    if (!SKEL_LIFT_TEST) return;
    uint8_t* unit = LinkUnit();
    if (!unit || unit != caller_unit || *(uint8_t**)(unit + 0x110) != skel) return;
    uint8_t* local = *(uint8_t**)(skel + 0x18);
    if (!IsGuestPointer((uint64_t)local)) return;
    volatile uint32_t* flags = (volatile uint32_t*)(local + 1 * 0x60);
    volatile float* mtx = (volatile float*)(local + 1 * 0x60 + 0x20);
    *flags &= ~0x0C000000u;
    mtx[13] += 0.5f;
}
// Actor model update hook (main+0x2471b0 in 0x245034, x19 = actor). Test rig (ANIM_LIFT_TEST): Link's bone
// world matrices are raised 0.5 m here and left so, to see whether the body AND what is attached follow.
#define ANIM_LIFT_TEST 0
#include "body.inc"
#include "armor.inc"
#include "held.inc"
__attribute__((visibility("hidden"))) void totkvr_actor_pose(uint8_t* actor) {
    if (!BODY_POSE || !g_main || !FirstPersonNow()) return;
    const uint8_t* mb = (const uint8_t*)(g_main + MAILBOX_MAIN_OFFSET);
    if (actor != (uint8_t*)(*(volatile uint64_t*)(mb + MB_FP_POS) - ACTOR_POS)) { ArmorActorPose(actor); return; }
    uint8_t* unit = LinkUnit();
    if (unit) { PoseLinkSkeleton(unit); if (g_link_skel) ArmorRefresh(actor, unit); HeldUpdate(actor); SwingUpdate(actor); }
}
static void HeadVisibility(void) {
    static uint8_t* hidden_actor;
    if (!HEAD_HIDE || !g_main) return;
    const uint8_t* mb = (const uint8_t*)(g_main + MAILBOX_MAIN_OFFSET);
    const uint64_t pos = *(volatile uint64_t*)(mb + MB_FP_POS);
    const int first_person = *(volatile uint32_t*)(mb + MB_HEAD_ACTIVE) != 0 && pos != 0;
    uint8_t* actor = first_person ? (uint8_t*)(pos - ACTOR_POS) : 0;
    if (hidden_actor && hidden_actor != actor) {
        SetLinkHeadVisible(hidden_actor, 1); // left first person (or Link changed): show the head again
        if (LinkModel(hidden_actor)) SetActorModelVisible(FindHeadPiece(hidden_actor), 1);
        hidden_actor = 0;
    }
    if (actor) {
        SetLinkHeadVisible(actor, 0); // every frame: the game re-shows materials when equipment changes
        if (LinkModel(actor)) SetActorModelVisible(FindHeadPiece(actor), 0);
        hidden_actor = actor;
    }
}

// Scene colour clear for the right eye. The scene step 0xf30d8 builds the clear of the scene target from the
// layer: depth always, colour only when (layer+0x92 & 3) != 0 (0xf3120..0xf3180; the clear itself is issued at
// 0xfe290 with the colour from layer+0x9c). The game sets +0x92 = 1 on Main_3D_0 only (0x581be0), and the
// module keeps the right layer's at 0, because the same byte makes the layer draw clear and bind the shared
// final image at its start (0x97260). So the right eye never cleared the scene colour: its scene target began
// with the left eye's finished picture, which stays wherever the lighting passes write nothing (edge pixels).
// The byte is set here, at the right layer's step 0: after this frame's draw-start test, before the scene
// step. totkvr_record_hook puts it back to 0 before the next frame's draw.
#define SCENE_CLEAR_FIX 1
static void SceneClearFix(uint8_t* layer, uint8_t* info) {
    uint8_t* l = g_layer_l;
    if (!SCENE_CLEAR_FIX || OWN_TARGET || !l || layer != g_layer_r || *(volatile uint32_t*)info != 0) {
        return;
    }
    *(volatile uint64_t*)(layer + 0x9C) = *(volatile uint64_t*)(l + 0x9C);
    *(volatile uint64_t*)(layer + 0x9C + 8) = *(volatile uint64_t*)(l + 0x9C + 8);
    *(volatile uint8_t*)(layer + 0x92) = *(volatile uint8_t*)(l + 0x92);
}

#include "stereo_port.inc"

// Shop / talk screens (2026-11-25). BetterVR switches to its menu controls while BotW's MessageDialog or ShopBG_00 screen is up
// (game_state.cpp IsShowingMenu); TotK keeps the game camera running in a talk or a shop, so the camera rule alone left
// the gameplay buttons on (B = jump: the talk box and the shop menu could not be left with B). TotK's screens: the
// MessageDialogScreen (factory main+0xd43d3c, 0x6c0 bytes, vtable main+0x372bbe8) is made once at load and never deleted;
// its byte +0x16e is 0 while no talk box is up and 2 (3 while closing) while one is (measured at the user's shop save:
// talk, choice list, shop menu, bye). The UIShopMenuScreen (factory main+0x2180d04, 0x320 bytes, vtable main+0x37304f0)
// exists only while a shop menu is open. Published for the layer (theater.cpp ScreenMenu): dbg[44] / dbg[45] = the dialog
// screen (low / high 32 bits), dbg[46] = shop menu screens that exist.
__attribute__((visibility("hidden"), target("general-regs-only"))) void totkvr_scr_dlg_made(void) {
    g_ctl.dbg[44] = (uint32_t)g_scr_arg;
    g_ctl.dbg[45] = (uint32_t)(g_scr_arg >> 32);
}
__attribute__((visibility("hidden"), target("general-regs-only"))) void totkvr_scr_dlg_gone(void) {
    if (g_ctl.dbg[44] == (uint32_t)g_scr_arg && g_ctl.dbg[45] == (uint32_t)(g_scr_arg >> 32)) {
        g_ctl.dbg[44] = 0;
        g_ctl.dbg[45] = 0;
    }
}
__attribute__((visibility("hidden"), target("general-regs-only"))) void totkvr_scr_shop_made(void) {
    g_ctl.dbg[46] = g_ctl.dbg[46] + 1;
}
__attribute__((visibility("hidden"), target("general-regs-only"))) void totkvr_scr_shop_gone(void) {
    if (g_ctl.dbg[46] != 0) {
        g_ctl.dbg[46] = g_ctl.dbg[46] - 1;
    }
}

__attribute__((visibility("hidden"))) void totkvr_marker(uint8_t* layer, uint8_t* info) {
    LayerLock(layer, info);
    BloomScaleFix(layer, info);
    LightCullFix(layer, info);
    SceneClearFix(layer, info);
    const uint32_t order = *(volatile uint32_t*)(layer + LAYER_ORDER_OFF);
    if (g_status) {
        g_status[STATUS_LAYER_MASK / 4] |= 1u << (order & 31); // which layers drew (menus/loading)
    }
    if (!g_main || !*(volatile uint32_t*)(g_main + MAILBOX_MAIN_OFFSET + MB_UI_SPLIT)) {
        return;
    }
    if (PortOn()) {
        // BetterVR game-side stereo (stereo_port.inc): one world layer; tag 0 and the per-eye camera blocks at its
        // first step, tags 1 and 2 before "UI 2D".
        uint8_t* ctx = *(uint8_t**)(info + DRAWINFO_CTX_OFF);
        if (layer == g_layer_l && *(volatile uint32_t*)info == 0) {
            PortFrameStart(ctx + CTX_CMDBUF_OFF);
        }
        // No marker at the world layer's other steps: the step-log markers (tag 10 + step) sent here until
        // 2026-11-21 zeroed the game's occlusion query results (constructs and other actors appeared only close
        // up; measured: construct query 0 with them, 0x204 without, same run and spot).
        if (order == UI2D_ORDER) {
            PortUiStart(ctx + CTX_CMDBUF_OFF);
        }
        return;
    }
    // Two-layer stereo: a tagged marker at the first step (drawinfo +0 = step index) of each world layer
    // and before "UI 2D". The capture at "view X starts" holds the view drawn before X; the one at
    // "UI 2D" holds the last view drawn. Without the right-eye layer only the UI marker is issued (mono).
    uint32_t eye;
    if (g_layer_r && (layer == g_layer_r || layer == g_layer_l)) {
        if (*(volatile uint32_t*)info != 0) {
            return;
        }
        eye = layer == g_layer_l ? 0 : 1;
    } else if (order == UI2D_ORDER) {
        eye = 2;
    } else {
        return;
    }
    // Transition frames (a menu opening or closing): for a frame or a few the two world views are set
    // up differently (their flag words at view+0x2914 differ in more than the primary bit 2), and the
    // eyes then do not show one moment (measured: left = previous right when a menu opens, left = right
    // for 2-3 frames when it closes). No marker is issued in such a frame, so the Vulkan layer keeps
    // showing the last good pair.
    if (HOLD_MIXED_FRAMES && g_layer_r && g_world_renderer) {
        uint8_t* views = *(uint8_t**)(g_world_renderer + RENDERER_VIEWS);
        if (views) {
            const uint32_t f0 = *(volatile uint16_t*)(views + 0x2914);
            const uint32_t f1 = *(volatile uint16_t*)(views + VIEW_STRIDE + 0x2914);
            if ((f0 ^ f1) & 0xFFFBu) {
                return;
            }
        }
    }
    void (*clear)(void*, int, const float*, int) =
        *(void (**)(void*, int, const float*, int))(g_main + PFN_CLEAR_COLOR);
    if (!clear) {
        return;
    }
    uint8_t* ctx = *(uint8_t**)(info + DRAWINFO_CTX_OFF);
    float colour[4];
    MarkerColour(eye, colour);
    clear(ctx + CTX_CMDBUF_OFF, 0, colour, 0xF);
}

__attribute__((visibility("hidden"))) void totkvr_window_present(void* fw) {
    if (g_skip_window_present) {
        g_skip_window_present = 0;
        return;
    }
    void (*window_present)(void*) = (*(void (***)(void*))fw)[FW_WINDOW_PRESENT / 8];
    window_present(fw);
}

static void SleepThread(uint64_t ns) {
    register uint64_t x0 __asm__("x0") = ns;
    __asm__ volatile("svc 0xB" : "+r"(x0) : : "x1", "memory");
}

// Wait until the GPU finished everything submitted so far (eye 0 included). Every wait is bounded.
static void WaitForGpu(void* fw) {
    if (!g_main) {
        return;
    }
    volatile uint8_t* started = (volatile uint8_t*)fw + FW_PRESENT_STARTED;
    for (int i = 0; i < 500 && !*started; i++) { // present thread: up to 50 ms
        SleepThread(100000);
    }
    void* gfx = *(void**)(g_main + GFX_GLOBAL);
    if (!gfx) {
        return;
    }
    void (*lock)(void*) = (void (*)(void*))(g_main + FN_MUTEX_LOCK);
    void (*unlock)(void*) = (void (*)(void*))(g_main + FN_MUTEX_UNLOCK);
    int (*sync_wait)(void*, uint64_t) = *(int (**)(void*, uint64_t))(g_main + PFN_SYNC_WAIT);
    void* mutex = (char*)gfx + GFX_MUTEX;
    lock(mutex); // present_ holds it through the fence and flush
    unlock(mutex);
    for (int k = 0; k < 2; k++) {
        void* sync = ((void**)((char*)gfx + GFX_SYNCS))[k];
        if (sync && sync_wait && sync_wait(sync, SYNC_WAIT_TIMEOUT_NS) == NVN_SYNC_WAIT_TIMEOUT && g_status) {
            g_status[0x24 / 4] += 1; // GameStatus::stereo_wait_timeouts
        }
    }
}

// --- Per-eye recording (BetterVR calcDraw per eye, TotK form) ---
// TotK records the 3D frame in the game update: a ModuleSystem::moduleCalc_ job calls the agl::lyr
// renderer frame function 0x74240(renderer, ctx) at main+0x3e5e8c; procDraw_ only submits the
// recording. gen_patch.py makes that `bl` a `bl` to hook-table +0x50 (totkvr_record_hook), which
// remembers the arguments. Between the two draws, totkvr_draw_frame calls 0x74240 once more for eye 1.
// The 3D view setup inside it (0xb33e8 called from 0xbea74/0xbeabc/0xbeb14, views 0/1/2; x2 = the
// camera's 3x4 view) goes through hook-table +0x54 (totkvr_view_set), which passes a copy of the view
// moved for the eye being recorded. The game update records eye 0, the extra call eye 1.
// The second 0x74240 call hangs (it waits on ModuleSystem LightEvents that fire once per frame); off.
#define TOTKVR_RERECORD 0
#define RECORD_FN 0x74240ull
#define VIEW_SET_FN 0xB33E8ull
static void* volatile g_rec_renderer;
static void* volatile g_rec_ctx;
static volatile uint32_t g_record_eye;

// --- Two-layer stereo (one recording, two views; see the handoff "PLAN: stereo by a second world layer") ---
// TotK's gsys renderer makes one view per layer handed to its GameScene build (0x8e4d6c: cfg+8 layer
// count, cfg+0xd0 layer list) and records every view in the same calc pass (0xbe5b0 loops renderer+0x130
// views at +0x138, stride 0x2920; each view's layer camera [layer+0x78] / projection [layer+0x80]).
// main+0x8e4130 (the world scene build) goes through hook-table +0x58: make a second gsys::Layer3D "R" in
// the free slot 1 the way 0x8e4750 makes one (0x8e48b8..0x8e4980), add it as the world scene's second layer.
#define SCENE_BUILD_FN 0x8E4D6Cull
#define LAYER3D_CREATE_FN 0x8E4A7Cull
#define GOT_LAYER3D_MGR 0x395EEA8ull  // [[GOT]] + 0x28 = the 3D layer creator's manager
#define GOT_LAYER_CFG0 0x395DC78ull   // [[GOT]] + 0x148 = cfg+0
#define GOT_LAYER_TYPES 0x395F410ull  // [GOT] + 0x60 + type*8 = type name ("Main" = 0)
#define SCENE_MGR 0x3ADADE8ull        // [main+..] = scene manager; +0x48 = slots (stride 0x60), slot+0 = renderer
#define RIGHT_LAYER_SLOT 1            // gdb_layers.py: slots 1-4 free between Main_3D_0 (0) and UI 2D (5)
#define LAYER_CAMERA 0x78
#define LAYER_PROJECTION 0x80
#define LAYER_STEPS 0xB0
#define LAYER_FLAGS 0x88             // u16: bit 0 visible, bit 1 enabled (layer init 0x6eedb8)
#define LAYER_SET_VISIBLE_FN 0x89FA24ull // agl layer setVisible(layer, bool)
#define LAYER_OWN_TARGET 0x1FA       // u8: != 0 = the layer renders into its own image (layer+0x380)
#define LAYER_CLEAR_FLAGS 0x92       // u8: != 0 = clear and bind the layer's target at draw start (0x97260)
#define LAYER_CLEAR_COLOR 0x9C       // 16 bytes: the clear colour (0x97744)
#define RENDERER_VIEW_COUNT 0x130
#define STATUS_EYE1_VIEWS 0x1C // GameStatus::stereo_eye1_views
#define STATUS_RECORDS 0x20    // GameStatus::stereo_records
#define STATUS_SETUP 0x24      // GameStatus::stereo_setup
static uint8_t* volatile g_world_renderer;
static const char kRightLayerName[] = "Main_3D_1";

static uint8_t* CreateRightLayer(void) {
    uint8_t* mgr = *(uint8_t**)(**(uint8_t***)(g_main + GOT_LAYER3D_MGR) + 0x28);
    if (!mgr) {
        return 0;
    }
    uint64_t sub[0x100 / 8];
    for (int i = 0; i < 0x100 / 8; i++) {
        sub[i] = 0;
    }
    sub[0] = *(uint64_t*)(*(uint8_t**)(g_main + GOT_LAYER_TYPES) + 0x60); // type 0 "Main"
    uint64_t cfg[6] = {0, 0, 0, 0, 0, 0};
    cfg[0] = *(uint64_t*)(**(uint8_t***)(g_main + GOT_LAYER_CFG0) + 0x148);
    cfg[1] = (uint64_t)sub;
    cfg[2] = 1;                         // +0x10 = 1, +0x13..+0x16 = 0
    cfg[3] = (uint64_t)kRightLayerName; // +0x18 name
    ((uint8_t*)cfg)[0x20] = RIGHT_LAYER_SLOT;
    uint8_t* layer = ((uint8_t * (*)(void*, void*, uint32_t, uint32_t))(g_main + LAYER3D_CREATE_FN))(mgr, cfg, 0, 0xF);
    if (!layer) {
        return 0;
    }
    layer[0x92] = 0;
    // Own render target (2026-11-17). With layer+0x1fa != 0 the engine gives the layer its own image
    // (0xd57c4 -> 0x13b074, a pool texture, remade each frame), binds it in the layer draw (0x98858..,
    // 0x97724) and makes it the display's output (0xe1f50). Every reader only tests != 0; the game
    // itself uses 2 for the 3D-UI layer (0x8983a8). Without it this layer drew its final picture into
    // the same image as Main_3D_0. Size and format follow the shared image (+0x8a4 bits 8 and 7).
    layer[LAYER_OWN_TARGET] = OWN_TARGET ? 2 : 0;
    volatile uint16_t* flags = (volatile uint16_t*)(layer + 0x88);
    if (*flags & 1) {
        void* lock = *(uint8_t**)(layer + 0x20) + 0x460;
        ((void (*)(void*))(g_main + FN_MUTEX_LOCK))(lock);
        *flags &= 0xFFFE;
        ((void (*)(void*))(g_main + FN_MUTEX_UNLOCK))(lock);
    }
    return layer;
}

// The world scene's own heap. cfg+0 of both scene builds is the 33 MB "CreateModelScene" heap, the rest of
// the fixed 558 MB graphics heap; the world renderer's second view used up the room the 3D UI scene needs.
// So the world scene gets its own sead ExpHeap from the ModuleSystem heap (CreateModelScene -> graphics ->
// ModuleSystem via ExpHeap +0x38 parent), made the way 0xcc83d4 makes CreateModelScene:
// 0x1d1ed0(size, &name, parent, align 8, 1, 0). Made once, reused if the scene is rebuilt.
#define HEAP_CREATE_FN 0x1D1ED0ull
#define HEAP_PARENT 0x38
#define HEAP_NAME 0x20
static uint8_t* volatile g_stereo_heap;
static const char kStereoHeapName[] = "TotKVR_StereoScene";

static uint8_t* StereoHeap(uint8_t* model_scene_heap) {
    if (g_stereo_heap || !model_scene_heap) {
        return g_stereo_heap;
    }
    uint8_t* gfx = *(uint8_t**)(model_scene_heap + HEAP_PARENT);
    uint8_t* module_heap = gfx ? *(uint8_t**)(gfx + HEAP_PARENT) : 0;
    if (!module_heap) {
        return 0;
    }
    const uint64_t sizes[2] = {128ull << 20, 64ull << 20};
    for (int i = 0; i < 2 && !g_stereo_heap; i++) {
        uint64_t name[2] = {(uint64_t)kStereoHeapName, 0};
        g_stereo_heap = ((uint8_t * (*)(uint64_t, void*, void*, uint32_t, uint32_t, uint32_t))(
            g_main + HEAP_CREATE_FN))(sizes[i], name, module_heap, 8, 1, 0);
    }
    return g_stereo_heap;
}

__attribute__((visibility("hidden"))) void totkvr_scene_build(void* scene_mgr, uint8_t* cfg) {
    uint32_t setup = 0x80000000u; // hook ran
    if (g_main && *(volatile uint32_t*)(cfg + 8) == 1) {
        uint8_t* heap = StereoHeap(*(uint8_t**)cfg);
        if (heap) {
            *(uint8_t**)cfg = heap;
            setup |= 0x200u; // own heap in use
        }
        g_layer_l = *(uint8_t**)(cfg + 0xD0);
        uint8_t* r = (heap && !STEREO_PORT) ? CreateRightLayer() : 0; // no own heap: keep one view (the UI scene needs the room)
        if (r) {
            g_layer_r = r;
            *(volatile uint32_t*)(cfg + 8) = 2;
            *(uint8_t**)(cfg + 0xD8) = r;
            setup |= 0x100u | ((*(volatile uint32_t*)(r + LAYER_STEPS) & 0xFF) << 16);
        }
    }
    ((void (*)(void*, void*))(g_main + SCENE_BUILD_FN))(scene_mgr, cfg);
    uint8_t* slots = *(uint8_t**)((uint8_t*)scene_mgr + 0x48);
    uint8_t* renderer = slots ? *(uint8_t**)(slots + 0) : 0; // world scene = slot 0
    if (renderer) {
        g_world_renderer = renderer;
        setup |= *(volatile uint32_t*)(renderer + RENDERER_VIEW_COUNT) & 0xFF;
    }
    if (g_status) {
        g_status[STATUS_SETUP / 4] = setup;
    }
}

// Room in the temporary-texture pool for the right eye's own image. The pool ([main+0x3acd698], init
// 0x8cfc9c) is one fixed heap; its size is the game-data value "DynamicTextureAllocatorMem", looked up
// at 0xd46e48 and stored in the graphics task's settings block at +0x28 (0xd46ec0). main+0xd46ee0
// (`bl 0xd471a4`, the gsys::SystemTask constructor: x0 object, x1 settings, x2) goes through hook-table
// +0x5c. A layer's own image is one screen-size pool texture (0x13b104), 8.3 MiB at 1920x1080.
#define SYSTEM_TASK_CTOR_FN 0xD471A4ull
#define SETTINGS_TEXTURE_POOL 0x28
// 12 MiB extra failed at boot (2026-11-17 22:51: the graphics heap had no room left for a heap created
// later, 0x6f5110 -> null). The game's own value is 111 MiB; nothing is added now, the hook only reports it.
#define TEXTURE_POOL_EXTRA 0ull
__attribute__((visibility("hidden"))) void* totkvr_system_task(void* task, uint8_t* settings, void* a2) {
    volatile uint64_t* size = (volatile uint64_t*)(settings + SETTINGS_TEXTURE_POOL);
    g_ctl.pool_kib = (uint32_t)(*size >> 10); // the game's own value, for the layer's log
    *size += TEXTURE_POOL_EXTRA;
    return ((void* (*)(void*, void*, void*))(g_main + SYSTEM_TASK_CTOR_FN))(task, settings, a2);
}

// Every frame before the recording: the right-eye layer uses the main layer's camera and projection.
__attribute__((visibility("hidden"))) void totkvr_record_hook(void* renderer, void* ctx) {
    FogFrameStart();
    HeadVisibility();
    g_rec_renderer = renderer;
    g_rec_ctx = ctx;
    uint8_t* l = g_layer_l;
    uint8_t* r = g_layer_r;
    if (l && r) {
        *(volatile uint64_t*)(r + LAYER_CAMERA) = *(volatile uint64_t*)(l + LAYER_CAMERA);
        *(volatile uint64_t*)(r + LAYER_PROJECTION) = *(volatile uint64_t*)(l + LAYER_PROJECTION);
        // Same clear flags and clear colour as Main_3D_0 (the game sets those on its own layer only,
        // 0x581be0). With the flags set, the layer draw clears and binds R's own image before step 0,
        // so the step-0 marker lands on that image and the Vulkan layer learns which image it is.
        r[LAYER_CLEAR_FLAGS] = OWN_TARGET ? l[LAYER_CLEAR_FLAGS] : 0;
        if (COPY_909) { // experiment: the right layer gets the left layer's flag byte +0x909 bits COPY_909
            r[0x909] = (uint8_t)((r[0x909] & ~COPY_909) | (l[0x909] & COPY_909));
        }
        *(volatile uint64_t*)(r + LAYER_CLEAR_COLOR) = *(volatile uint64_t*)(l + LAYER_CLEAR_COLOR);
        *(volatile uint64_t*)(r + LAYER_CLEAR_COLOR + 8) = *(volatile uint64_t*)(l + LAYER_CLEAR_COLOR + 8);
        // R is shown and hidden with L, through the game's setVisible (0x89fa24: under [layer+0x20]+0x460,
        // +0x88 bit 0 = visible). The layer pass (0xd3988, loop 0xd3f70) adds a layer to its display and
        // sets +0x91 (displays mask) only if +0x88 has bits 0 and 1; 0xbe5b0 sets a view up only if its
        // layer's +0x91 != 0. Main creation (0x8e4750) hides a new layer (as CreateRightLayer does).
        const uint16_t visible = *(volatile uint16_t*)(l + LAYER_FLAGS) & 1;
        if ((*(volatile uint16_t*)(r + LAYER_FLAGS) & 1) != visible) {
            ((void (*)(void*, uint32_t))(g_main + LAYER_SET_VISIBLE_FN))(r, visible);
        }
    }
    if (g_status) {
        g_status[STATUS_RECORDS / 4] += 1;
    }
    ((void (*)(void*, void*))(g_main + RECORD_FN))(renderer, ctx);
}

// Which eye a 3D view belongs to: the world renderer's view 0 = left, view 1 = right; -1 = other views.
static int ViewEye(const void* view) {
    uint8_t* renderer = g_world_renderer;
    if (!renderer || !g_layer_r) {
        return -1;
    }
    uint8_t* views = *(uint8_t**)(renderer + RENDERER_VIEWS);
    if (view == views) {
        return 0;
    }
    if (view == views + VIEW_STRIDE) {
        return 1;
    }
    return -1;
}

// Crouch / riding for the first-person eye height (BetterVR camera.cpp ResolvePlayerHeightAdjustment: crouching and riding
// lower the camera; Link's posed body hangs from the camera). TotK, Link's actor = his position (mailbox +0x78) - 0x2b4.
// Both come from the same player object, [[actor+0x48]+0x5a0]:
//  - crouch: word +0x160, bit 0x20000 (found 2026-11-26 with player dumps standing / crouched in two rig sessions, each
//    state confirmed by a picture from behind Link, then the live chain run): standing 0x401, crouched 0x20401;
//  - riding: word +0x17c == 1. Found 2026-11-26 the same way: player dumps standing / mounted (lookaround/mountdump1), then
//    live chain runs at the user's horse saves (lookaround/ridejump, ridejump2): 1 on the horse (picture), 0 standing,
//    after getting off, and in mid-air on foot. NOT bit 0x400 of +0x160: it also clears in every jump (user: the view
//    dropped when jumping); not +0x3e4 (0x21 stays after getting off). Jumping while on the horse not recorded.
// Called from the view hook once a frame. dbg[47] = riding, dbg[48] = crouching, for the layer (theater.cpp StanceOffset).
static void PlayerStance(void) {
    uint32_t riding = 0, crouching = 0, climbing = 0, wall_words[6] = {0, 0, 0, 0, 0, 0};
    const uint64_t pos = *(volatile uint64_t*)((const uint8_t*)(g_main + MAILBOX_MAIN_OFFSET) + 0x78);
    if (IsGuestPointer(pos)) {
        const uint8_t* actor = (const uint8_t*)(pos - 0x2b4);
        const uint64_t p1 = *(volatile uint64_t*)(actor + 0x48);
        if (IsGuestPointer(p1)) {
            const uint64_t p2 = *(volatile uint64_t*)(p1 + 0x5a0);
            if (IsGuestPointer(p2)) {
                const uint32_t state = *(volatile uint32_t*)(p2 + 0x160);
                crouching = (state & 0x20000u) != 0;
                riding = *(volatile uint32_t*)(p2 + 0x17c) == 1u;
            }
            // Climbing wall (BetterVR camera.cpp hook_CaptureClimbWallSurface: the climb's wall state, normal +0x54 and
            // contact point +0x60 in BotW). TotK, found 2026-11-26 with player dumps (lookaround/climbdump1) and confirmed in
            // a second session by the chain run (lookaround/climbchain): the player's state name text at
            // [[actor+0x48]+0x590] + 0x174 ("ClimbMove" / "ClimbWait" on the wall, "Wait" / "Move" off it); the wall
            // probe [[actor+0x48]+0x570]: normal +0x204, contact point +0x270 (Link 0.35 m off the wall along the normal
            // while climbing). Off the wall the point stays where it was and the normal becomes the ground's, so the
            // layer uses them only while the state text says Climb.
            const uint64_t st = *(volatile uint64_t*)(p1 + 0x590);
            const uint64_t wall = *(volatile uint64_t*)(p1 + 0x570);
            if (IsGuestPointer(st) && IsGuestPointer(wall)) {
                climbing = *(volatile uint32_t*)(st + 0x174) == 0x6d696c43u && *(volatile uint8_t*)(st + 0x178) == 'b'; // "Climb"
                for (int i = 0; i < 3; i++) {
                    wall_words[i] = *(volatile uint32_t*)(wall + 0x204 + 4 * i);
                    wall_words[3 + i] = *(volatile uint32_t*)(wall + 0x270 + 4 * i);
                }
            }
        }
    }
    g_ctl.dbg[47] = riding;
    g_ctl.dbg[48] = crouching;
    // dbg[37] climbing, dbg[38..40] wall normal, dbg[41..43] wall contact point (float bits); dbg[49] the yaw the
    // first-person view is built with (float bits, degrees, YawOwnView's convention): the base yaw while YawOwnView applies
    // it, else the game camera's own yaw (the pchtxt view hook builds the view from it; g_port_game_row2 = pos - at);
    // dbg[50] = 1 base yaw, 2 game camera yaw, 0 none. Layer: ClimbWallOffset.
    for (int i = 0; i < 6; i++) g_ctl.dbg[38 + i] = wall_words[i];
    g_ctl.dbg[37] = climbing;
    {
        union { float f; uint32_t u; } yaw;
        uint32_t which = 0;
        yaw.f = 0.0f;
        if (FirstPersonNow()) {
            if (YAW_OWN && g_has_base_yaw) { yaw.f = g_base_yaw; which = 1; }
            else if (g_port_game_row2_ok) { yaw.f = Atan2Deg(-g_port_game_row2[0], -g_port_game_row2[2]); which = 2; }
        }
        g_ctl.dbg[49] = yaw.u;
        g_ctl.dbg[50] = which;
    }
}

__attribute__((visibility("hidden"))) void totkvr_view_set(void* views, uint32_t index, const float* view,
                                                           void* a3, void* a4) {
    void (*set)(void*, uint32_t, const float*, void*, void*) =
        (void (*)(void*, uint32_t, const float*, void*, void*))(g_main + VIEW_SET_FN);
    const int eye = ViewEye(views);
    if (eye == 1 && g_status) {
        g_status[STATUS_EYE1_VIEWS / 4] += 1;
    }
    if (eye >= 0 && view) { g_world_cam = (uint8_t*)view - 8;  }
    if (view && index == 0 && g_world_renderer && views == *(void**)(g_world_renderer + RENDERER_VIEWS)) {
        g_port_world_cam = (uint8_t*)view - 8; // the camera whose view this is (camera + 8)
        PlayerStance(); // crouch / riding for the eye height, once a frame
    }
    const float shift = eye < 0 ? 0.0f : g_ctl.eye_shift[eye];
    float moved[12];
    const int turned = 0; // the base yaw is applied in the camera itself (totkvr_view_own)
    if ((shift == 0.0f && !turned) || !view) {
        set(views, index, view, a3, a4);
        return;
    }
    if (!turned) {
        for (int i = 0; i < 12; i++) {
            moved[i] = view[i];
        }
    }
    moved[3] -= shift; // row 0 translation (view-space x): the eye moves `shift` metres right
    set(views, index, moved, a3, a4);
}

__attribute__((visibility("hidden"))) void totkvr_draw_frame(void* fw) {
    void (*proc_draw)(void*) = (*(void (***)(void*))fw)[FW_PROC_DRAW / 8];
    const int stereo = g_main && g_rec_renderer && (g_ctl.eye_shift[0] != 0.0f || g_ctl.eye_shift[1] != 0.0f);
    if (g_status) {
        g_status[0x20 / 4] += 1; // GameStatus::stereo_frames
    }
    for (uint32_t eye = 0; eye < 2; eye++) {
        if (eye == 1) {
            WaitForGpu(fw);
            if (stereo && TOTKVR_RERECORD) {
                // Record eye 1 (the game update recorded eye 0 for the draw just done).
                g_record_eye = 1;
                ((void (*)(void*, void*))(g_main + RECORD_FN))(g_rec_renderer, g_rec_ctx);
                g_record_eye = 0; // the next game update records eye 0
            }
        }
        g_eye = eye;
        g_skip_window_present = (eye == 0);
        proc_draw(fw);
        if (g_status) {
            g_status[0x1C / 4] += 1; // GameStatus::stereo_draws
        }
    }
    // g_eye stays 1 until the next frame's eye 0: the "UI 2D" layer (the marker) is recorded on a
    // worker thread after its procDraw_ returns, so eye 1's marker reads g_eye after we get here.
}

__attribute__((used)) void totkvr_module_init(void) {
    const uint64_t main = FindMain();
    if (!main) {
        return;
    }
    g_main = main;
    g_cam_return = main + CAM_HOOK_AT + 4;
    g_view_return = main + 0x6289A8ull;
    g_proj_return = main + 0x628C90ull;
    g_vi_return = main + 0xB638Cull;
    g_vp_return = main + 0xA5E44ull;
    g_decal_return = main + 0xCC644ull;
    g_gloom_return = main + 0x119918ull;
    g_scr_ret[0] = main + 0xd43d70ull;  // MessageDialogScreen constructor, after its first instruction
    g_scr_ret[1] = main + 0x217bb30ull; // UIShopMenuScreen constructor, after its first instruction
    g_scr_ret[2] = main + 0x215ef58ull; // MessageDialogScreen destructor, after its first instruction
    g_scr_ret[3] = main + 0x217bc24ull; // UIShopMenuScreen destructor, after its first instruction
    g_scr_page = main + 0x372b000ull;
    g_campos_return = main + 0x3439B4ull;
    g_vpblk_return = main + 0x5E7CBCull;
    g_plight2_return = main + 0x23930ull;
    g_rainbox_return = main + 0x61300Cull;
    g_anim_return = main + 0x2471B4ull;
    g_skelcalc_return = main + 0x284052Cull;
    g_marker_callee = main + MARKER_CALLEE;
    g_g_callee = main + 0x629790ull; // set local reflection source (hooks.S totkvr_g_tramp)
    volatile uint32_t* st = (volatile uint32_t*)(main + STATUS_MAIN_OFFSET);
    g_status = st;
    volatile uint32_t* mod = st + STATUS_MODULE / 4;
    mod[1] += 1;                                           // module_inits
    mod[2] = (uint32_t)((uint64_t)__module_start - main);  // module_offset
    mod[0] = MODULE_MAGIC;                                 // module_magic
}

// After a world layer's step returned (hooks.S): when it was the last step, a tagged marker on the
// target that step left bound = the image holding this eye's finished picture.
__attribute__((visibility("hidden"))) void totkvr_marker_end(uint8_t* layer, uint8_t* info) {
    LayerUnlock(layer, info);
    if (!g_main || !g_layer_r || (layer != g_layer_r && layer != g_layer_l)) {
        return;
    }
    if (!END_MARKERS || *(volatile uint32_t*)info != LAST_STEP ||
        !*(volatile uint32_t*)(g_main + MAILBOX_MAIN_OFFSET + MB_UI_SPLIT)) {
        return;
    }
    void (*clear)(void*, int, const float*, int) =
        *(void (**)(void*, int, const float*, int))(g_main + PFN_CLEAR_COLOR);
    if (!clear) {
        return;
    }
    uint8_t* ctx = *(uint8_t**)(info + DRAWINFO_CTX_OFF);
    clear(ctx + CTX_CMDBUF_OFF, 0, kMarkerColors[layer == g_layer_l ? 3 : 4], 0xF);
}
