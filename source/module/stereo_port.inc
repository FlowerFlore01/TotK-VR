// BetterVR game-side stereo, TotK form (2026-11-20). Included by main.c.
//
// BetterVR (reference/BotW-BetterVR, resources/BreathOfTheWild_BetterVR/src and src/game/botw/camera/stereo_view.cpp):
//  - the game draws ONE frame from the middle pose between the eyes (hook_GetRenderCamera, Camera::BuildMiddlePose)
//    with the union of both eyes' render FOVs (hook_GetRenderProjection, TryGetCombinedFOV, ApplyProjectionFov),
//    near 0.1 and far 25000 (mod_settings.h GetZNear/GetZFar);
//  - before each eye's issue, hook_recalcGpuView (updateUniforms.cpp) rewrites the main camera block with that eye's
//    view, view*proj, proj, inverse view, aspect, fovy and its own previous-frame slots (writePreviousViewSlots);
//  - the left eye's words go to memory, the right eye's are right-view writes (gpuWrites.cpp IT_HLE_VIEW_MEM_WRITE)
//    that only the right eye's draws see: Cemu builds the right block as the block's memory with those words over it
//    (LatteView.cpp LatteView_GetRightUniformBlock).
// TotK: the game's own picture is the left eye; the emulator (totkvr_stereo.h) replays the left part into the
// right-eye images. The right words go in the command stream at the world layer's first step, between marker tags 5
// and 6, each run as one nvnCommandBufferUpdateUniformBuffer payload {magic, address low, address high, count, words}
// (the emulator keeps them and writes nothing).
//
// TotK's camera block (traced in the 1.4.3 dump, STEREO_PORT_MAP section 19):
//  - a view (world renderer +0x138, stride 0x2920) has records of 0x480 bytes at [view+0x18], count [view+0x10];
//    0xb33e8 stores the record's view (3x4 rows) at rec+0x00. Records 0-2 are the main camera at full, half and
//    quarter resolution (0xbea74 / 0xbeabc / 0xbeb14; 0xc2330 scales records 1 and 2 by 0.5 and 0.25).
//  - the record's uniform block: memory [rec+0x3e8], slot entries [[rec+0x3e0]] (12 bytes: +4 offset, +0xa row type),
//    row words = byte main+0x2d52734 + type*4 + (rec+0x41b bit 3 ? 3 : 2). The writer 0xc10e4 fills:
//    slot 0 view (3 rows), 1 proj*view, 2 proj, 3 inverse view (3 rows), 4 {n, f, n/f, 1-n/f},
//    5 {1/(f-n), n/(f-n), aspect, 1/aspect}, 6 {f-n, 1/(1-n/f), 0, 0}, 7 {aspect*p, p, fovy, 0} (p = params +0x1dc);
//    with its last argument 0 it first copies slots 0-3 to the previous-frame slots 11-14 (0xc188c).
//  - the projection object (sead PerspectiveProjection layout): near +0x98, far +0x9c, fovy +0xa0, sin/cos/tan of
//    fovy/2 +0xa4/+0xa8/+0xac, aspect +0xb0, offset +0xb4/+0xb8, dirty +0x08. Its matrix (0xc4710) is BetterVR's
//    CalculateProjectionMatrix for the FOV that CalculateFOVAndOffset turns into these fields (checked term by term).
#define STEREO_PORT 1
#define PFN_UPDATE_UNIFORM 0x3A26CE0ull // nvnCommandBufferUpdateUniformBuffer (stored at main+0xbe4f28, as ClearColor at 0xbe4a58)
#define VIEW_RECORD_COUNT 0x10
#define VIEW_RECORDS 0x18
#define RECORD_STRIDE 0x480
#define REC_SLOT_TABLE 0x3E0
#define REC_BLOCK_MEM 0x3E8
#define REC_BLOCK_FLAGS 0x41B
#define SLOT_ROW_TABLE 0x2D52734ull
#define PORT_RECORDS 3
#define RIGHT_MAGIC 0x57525654u // "TVRW"
#define SUBST_MAGIC 0x53525654u // "TVRS": {the game's slot-17 matrix, left, right}, 48 words (emulator subst_table)
#define RIGHT_DUMMY_ADDR 0x10000ull
#define RIGHT_DUMMY_SIZE 0x10000ull
#define RUN_WORDS 64 // BetterVR VIEW_MEM_WRITE_MAX_WORDS
#define PROJ_NEAR 0x98
#define PROJ_DIRTY 0x08
#define MARKER_RIGHT_BEGIN 5
#define MARKER_RIGHT_END 6
// port_stat words (verification only)
#define PS_RECALC 0       // camera records given per-eye values
#define PS_CURRENT 1      // ... whose block held a view the game wrote for this frame
#define PS_NOT_CURRENT 2  // ... whose block still held our last left view (the stored middle view used again)
#define PS_REFUSED 3      // records skipped: no block, or rows not 4 words
#define PS_RUNS 4         // right-word runs sent
#define PS_KEPT 5         // gloom blocks given per-eye values: low 16 bits sphere volumes, high 16 bits box volumes
#define PS_LOST 6         // gloom volume blocks left alone: low 16 bits another camera, bits 16-23 rewritten, 24+ no room
#define PS_PROJ 7         // projection hook calls that applied the combined FOV

static int PortOn(void) {
    return STEREO_PORT && g_main && g_ctl.port_on && !g_layer_r;
}

// --- projection: BetterVR hook_GetRenderProjection (near/far from the settings, combined FOV) ---
// main+0x628c8c (after the camera's projection fields were copied to the projection object x20) goes through
// hook-table +0x88 (hooks.S totkvr_proj_tramp).
__attribute__((visibility("hidden"))) void totkvr_proj_own(uint8_t* proj) {
    if (!PortOn() || !proj) {
        return;
    }
    // BetterVR hook_GetRenderProjection: during menus and pictures (UseMonoFrameBufferTemporarilyDuringMenusOrPictures)
    // the projection is CreateSymmetricFov(the game's own fovy, the picture's aspect) and the game's near/far stay;
    // TotK's own projection is exactly that (its fovy, its image aspect, no offset), so it is left as the game made it.
    if (g_ctl.mono_view) {
        return;
    }
    const float fovy = g_ctl.comb[0];
    const float aspect = g_ctl.comb[4];
    if (!(fovy > 0.0f) || !(aspect > 0.0f)) {
        return;
    }
    volatile float* p = (volatile float*)(proj + PROJ_NEAR);
    p[0] = 0.1f;     // +0x98 near (GetZNear)
    p[1] = 25000.0f; // +0x9c far (GetZFar)
    p[2] = fovy;     // +0xa0
    p[3] = g_ctl.comb[1]; // +0xa4 sin(fovy/2)
    p[4] = g_ctl.comb[2]; // +0xa8 cos
    p[5] = g_ctl.comb[3]; // +0xac tan
    p[6] = aspect;        // +0xb0
    p[7] = g_ctl.comb[5]; // +0xb4 offset x
    p[8] = g_ctl.comb[6]; // +0xb8 offset y
    *(volatile uint8_t*)(proj + PROJ_DIRTY) = 1;
}

// --- camera block slots ---
static float* PortSlot(uint8_t* rec, uint32_t slot) {
    uint8_t* table = *(uint8_t**)(rec + REC_SLOT_TABLE);
    uint8_t* mem = *(uint8_t**)(rec + REC_BLOCK_MEM);
    if (!table || !mem) {
        return 0;
    }
    uint8_t* entries = *(uint8_t**)table;
    if (!entries) {
        return 0;
    }
    const uint8_t type = entries[slot * 12 + 0xA];
    const uint32_t column = (rec[REC_BLOCK_FLAGS] & 8) ? 3 : 2;
    const uint8_t words = *(const uint8_t*)(g_main + SLOT_ROW_TABLE + type * 4u + column);
    if (words != 4) {
        return 0; // rows not packed as 4 words: the game uses its strided copy (0x27f7fe4) there
    }
    return (float*)(mem + *(uint32_t*)(entries + slot * 12 + 4));
}

// out(3x4) = a(3x4) * b(3x4), both affine
static void Mul34(const float* a, const float* b, float* out) {
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 4; c++) {
            float v = a[r * 4 + 0] * b[0 * 4 + c] + a[r * 4 + 1] * b[1 * 4 + c] + a[r * 4 + 2] * b[2 * 4 + c];
            if (c == 3) {
                v += a[r * 4 + 3];
            }
            out[r * 4 + c] = v;
        }
    }
}

// out(4x4) = p(4x4) * [v(3x4); 0 0 0 1] (BetterVR mulProjView)
static void MulProjView(const float* p, const float* v, float* out) {
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            float x = p[r * 4 + 0] * v[0 * 4 + c] + p[r * 4 + 1] * v[1 * 4 + c] + p[r * 4 + 2] * v[2 * 4 + c];
            if (c == 3) {
                x += p[r * 4 + 3];
            }
            out[r * 4 + c] = x;
        }
    }
}

// inverse of an affine 3x4 (BetterVR gameMTXInverse); returns 0 if singular
static int Inverse34(const float* m, float* out) {
    const float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
    const float A = e * i - f * h, B = f * g - d * i, C = d * h - e * g;
    const float det = a * A + b * B + c * C;
    if (det == 0.0f) {
        return 0;
    }
    const float s = 1.0f / det;
    out[0] = A * s;
    out[1] = (c * h - b * i) * s;
    out[2] = (b * f - c * e) * s;
    out[4] = B * s;
    out[5] = (a * i - c * g) * s;
    out[6] = (c * d - a * f) * s;
    out[8] = C * s;
    out[9] = (b * g - a * h) * s;
    out[10] = (a * e - b * d) * s;
    for (int r = 0; r < 3; r++) {
        out[r * 4 + 3] = -(out[r * 4 + 0] * m[3] + out[r * 4 + 1] * m[7] + out[r * 4 + 2] * m[11]);
    }
    return 1;
}

typedef struct {
    float view[12];
    float view_proj[16];
    float proj[16];
    float inv_view[12];
    float slot5[4];
    float slot7[4];
} EyeSlots;

// BetterVR PreviousViewSlots, per record and eye
typedef struct {
    uint32_t valid;
    float view[12];
    float view_proj[16];
    float proj[16];
    float inv_view[12];
} PrevSlots;
static PrevSlots g_prev[PORT_RECORDS][2];
static float g_mono[PORT_RECORDS][12];         // the middle view each block was last given
static float g_mono_proj[16];                  // record 0's projection as the game wrote it (upload gates)
static volatile uint32_t g_mono_proj_ok;
enum {
    PORT_STEP_CAMERA, PORT_STEP_PARTICLES, PORT_STEP_SHADOWS, PORT_STEP_VIEW, PORT_STEP_HALF, PORT_STEP_DRAWCAM,
    PORT_STEP_LIGHTBLOCKS, PORT_STEP_INPLACE, PORT_STEP_RING, PORT_STEP_POINTLIGHTS, PORT_STEP_GLOOM, PORT_STEP_CAMPOS,
    PORT_STEP_RESEND, PORT_STEP_COUNT
};
static uint32_t g_port_step; // the port step running (under the submit lock)
static float g_left_written[PORT_RECORDS][12]; // the left view put into each block (checked at the UI marker)
static uint8_t* g_left_block[PORT_RECORDS];

static int EyeValues(int eye, const float* mono_view, const float* mono_proj, const float* slot5, const float* slot7,
                     EyeSlots* out) {
    float rel[12];
    for (int k = 0; k < 12; k++) {
        rel[k] = g_ctl.eye_rel_inv[eye][k];
    }
    Mul34(rel, mono_view, out->view);
    for (int k = 0; k < 16; k++) {
        out->proj[k] = mono_proj[k];
    }
    // rows 0 and 1 from the eye's FOV; rows 2 and 3 (depth) stay the block's own (BetterVR updateParticles /
    // hook_recalcCloudUniforms take proj[0] [2] [5] [6] from the eye the same way)
    out->proj[0] = g_ctl.eye_proj[eye][0];
    out->proj[2] = g_ctl.eye_proj[eye][1];
    out->proj[5] = g_ctl.eye_proj[eye][2];
    out->proj[6] = g_ctl.eye_proj[eye][3];
    MulProjView(out->proj, out->view, out->view_proj);
    if (!Inverse34(out->view, out->inv_view)) {
        return 0;
    }
    const float aspect = g_ctl.eye_aspect[eye];
    out->slot5[0] = slot5[0];
    out->slot5[1] = slot5[1];
    out->slot5[2] = aspect;
    out->slot5[3] = 1.0f / aspect;
    out->slot7[0] = aspect * slot7[1];
    out->slot7[1] = slot7[1];
    out->slot7[2] = g_ctl.eye_fovy[eye];
    out->slot7[3] = slot7[3];
    return 1;
}

// right-word runs collected for this marker, sent in one go
typedef struct {
    uint64_t addr;
    uint32_t count;
    uint32_t magic; // RIGHT_MAGIC, or SUBST_MAGIC (no address)
    uint32_t words[RUN_WORDS];
} RightRun;
// The right words of one prologue = this prologue's blocks + every kept block sent again (ResendPersist). The emulator
// drops every right word when the next frame's set begins, so a block with no entry is drawn by the right eye with the
// LEFT eye's values. With 768 entries and 512 kept blocks the lists were too small by the lights of the 2026-11-23
// lantern save: counted there, 400 (standing) to 1400 (turning) entries past 768 in every frame, and the kept list
// full. Both lists dropped silently and the newest blocks went first (the right eye's picture jumping by the lights;
// user 2026-11-24: raising the limits fixed it, at a cost in frame rate). These are the sizes of that build.
#define MAX_RIGHT_RUNS 3072
static RightRun g_runs[MAX_RIGHT_RUNS];
static uint32_t g_run_count;

static void CopyWords(void* dst, const void* src, uint32_t words) { // the module has no libc memcpy
    for (uint32_t k = 0; k < words; k++) {
        ((uint32_t*)dst)[k] = ((const uint32_t*)src)[k];
    }
}

static void AddRight(const float* dst, const float* src, uint32_t count) {
    while (count > 0 && g_run_count < MAX_RIGHT_RUNS) {
        RightRun* r = &g_runs[g_run_count++];
        const uint32_t n = count < RUN_WORDS ? count : RUN_WORDS;
        r->addr = (uint64_t)dst;
        r->count = n;
        r->magic = RIGHT_MAGIC;
        CopyWords(r->words, src, n);
        dst += n;
        src += n;
        count -= n;
    }
}

static void Put(float* dst, const float* src, uint32_t count) {
    for (uint32_t k = 0; k < count; k++) {
        ((volatile float*)dst)[k] = src[k];
    }
}

// Blocks given per-eye values keep them until the game rewrites them; BetterVR re-issues its right-view writes with
// every stereo issue, so each prologue sends the right words again for every block whose memory still holds the
// left values written to it (and forgets the block once the game has written it again).
// 3072: with the dead blocks of the gloom step leaving (ResendPersist) the list is small while standing, but during
// steps and turns in the rain a 1536 list was still full in 9-25 of 256 frames (up to 29 blocks refused in one).
// The size costs nothing while the list is short: only the entries in use are compared and sent again.
#define MAX_PERSIST 3072
#define PERSIST_FRAME_AGE 16u // prologues; see ResendPersist
#define PERSIST_WORDS 160
typedef struct {
    float* dst;
    uint32_t count;
    uint32_t stamp; // prologue that last wrote it
    uint32_t step;  // the port step that wrote it
    float left[PERSIST_WORDS];
    float right[PERSIST_WORDS];
} Persist;
static Persist g_persist[MAX_PERSIST];
static uint32_t g_persist_n;
static uint32_t g_prologue_stamp;

static void AddRight(const float* dst, const float* src, uint32_t count);
static void Emit(float* dst, const float* left, const float* right, uint32_t count) {
    AddRight(dst, right, count);
    Put(dst, left, count);
    if (count > PERSIST_WORDS) {
        return;
    }
    Persist* p = 0;
    for (uint32_t i = 0; i < g_persist_n && !p; i++) {
        if (g_persist[i].dst == dst) {
            p = &g_persist[i];
        }
    }
    if (!p && g_persist_n < MAX_PERSIST) {
        p = &g_persist[g_persist_n++];
    }
    if (!p) {
        return;
    }
    p->dst = dst;
    p->count = count;
    p->stamp = g_prologue_stamp;
    p->step = g_port_step;
    for (uint32_t k = 0; k < count; k++) {
        p->left[k] = left[k];
        p->right[k] = right[k];
    }
}

static void ResendPersist(void) {
    uint32_t keep = 0;
    for (uint32_t i = 0; i < g_persist_n; i++) {
        Persist* p = &g_persist[i];
        int same = 1;
        for (uint32_t k = 0; k < p->count && same; k++) {
            same = ((volatile uint32_t*)p->dst)[k] == ((const uint32_t*)p->left)[k];
        }
        if (!same) {
            continue; // the game wrote it again: captured afresh when it copies it
        }
        // The volume blocks of the gloom step (gloom spheres and boxes, decal boxes; in rain 39 volumes a frame with
        // no gloom in sight) are built into the frame's own uniform memory, at a new address every frame, and the game
        // does not overwrite that memory for a long time. Counted 2026-11-24 with a tally by step: 920-960 kept blocks
        // at the lantern save and 855-1258 in the rain were of this step and last written 16 prologues ago or longer
        // (every other step 0, apart from 52 point lights the game writes once and keeps using). They filled the list
        // (1536), which then refused 10 new blocks a frame at the lanterns and 51 in the rain; a refused block built
        // ahead of its frame has no right-eye values when it is drawn. A block of this step that has not been written
        // again for PERSIST_FRAME_AGE prologues leaves the list.
        if (p->step == PORT_STEP_GLOOM && g_prologue_stamp - p->stamp >= PERSIST_FRAME_AGE) {
            continue;
        }
        if (p->stamp != g_prologue_stamp) {
            AddRight(p->dst, p->right, p->count);
        }
        if (keep != i) {
            for (uint32_t k = 0; k < sizeof(Persist) / 4; k++) { // the module has no libc memcpy
                ((volatile uint32_t*)&g_persist[keep])[k] = ((const uint32_t*)p)[k];
            }
        }
        keep++;
    }
    g_persist_n = keep;
}

static void PortRecord(uint32_t index, uint8_t* rec) {
    float* s0 = PortSlot(rec, 0);
    float* s1 = PortSlot(rec, 1);
    float* s2 = PortSlot(rec, 2);
    float* s3 = PortSlot(rec, 3);
    float* s5 = PortSlot(rec, 5);
    float* s7 = PortSlot(rec, 7);
    float* p11 = PortSlot(rec, 11);
    float* p12 = PortSlot(rec, 12);
    float* p13 = PortSlot(rec, 13);
    float* p14 = PortSlot(rec, 14);
    if (!s0 || !s1 || !s2 || !s3 || !s5 || !s7 || !p11 || !p12 || !p13 || !p14) {
        return;
    }
    // The frame's own view = the block's slot 0 as the game wrote it for this frame (measured 2026-11-20: rec+0x00 holds
    // the same camera from another update, 0.3-0.6 units apart). If the game did not rewrite the block since our last
    // write, slot 0 still holds our left view: the middle view stored then is used again.
    float mono_view[12], mono_proj[16], slot5[4], slot7[4];
    int ours = g_prev[index][0].valid;
    for (int k = 0; k < 12; k++) {
        mono_view[k] = ((volatile float*)s0)[k];
        if (((volatile uint32_t*)s0)[k] != ((const uint32_t*)g_prev[index][0].view)[k]) {
            ours = 0;
        }
    }
    if (ours) {
        CopyWords(mono_view, g_mono[index], 12);
    } else {
        CopyWords(g_mono[index], mono_view, 12);
    }
    for (int k = 0; k < 16; k++) {
        mono_proj[k] = ((volatile float*)s2)[k];
    }
    if (index == 0 && !ours) {
        CopyWords(g_mono_proj, mono_proj, 16);
        g_mono_proj_ok = 1;
    }
    for (int k = 0; k < 4; k++) {
        slot5[k] = ((volatile float*)s5)[k];
        slot7[k] = ((volatile float*)s7)[k];
    }
    EyeSlots eye[2];
    if (!EyeValues(0, mono_view, mono_proj, slot5, slot7, &eye[0]) ||
        !EyeValues(1, mono_view, mono_proj, slot5, slot7, &eye[1])) {
        return;
    }
    // right eye first (words for the emulator), then the left eye into memory
    PrevSlots* pr = &g_prev[index][1];
    AddRight(s0, eye[1].view, 12);
    AddRight(s1, eye[1].view_proj, 16);
    AddRight(s2, eye[1].proj, 16);
    AddRight(s3, eye[1].inv_view, 12);
    AddRight(s5, eye[1].slot5, 4);
    AddRight(s7, eye[1].slot7, 4);
    if (pr->valid) {
        AddRight(p11, pr->view, 12);
        AddRight(p12, pr->view_proj, 16);
        AddRight(p13, pr->proj, 16);
        AddRight(p14, pr->inv_view, 12);
    }
    PrevSlots* pl = &g_prev[index][0];
    {
    Put(s0, eye[0].view, 12);
    Put(s1, eye[0].view_proj, 16);
    Put(s2, eye[0].proj, 16);
    Put(s3, eye[0].inv_view, 12);
    Put(s5, eye[0].slot5, 4);
    Put(s7, eye[0].slot7, 4);
    if (pl->valid) {
        Put(p11, pl->view, 12);
        Put(p12, pl->view_proj, 16);
        Put(p13, pl->proj, 16);
        Put(p14, pl->inv_view, 12);
    }
    }
    (void)pl;
    for (int e = 0; e < 2; e++) {
        PrevSlots* p = &g_prev[index][e];
        CopyWords(p->view, eye[e].view, sizeof(p->view) / 4);
        CopyWords(p->view_proj, eye[e].view_proj, sizeof(p->view_proj) / 4);
        CopyWords(p->proj, eye[e].proj, sizeof(p->proj) / 4);
        CopyWords(p->inv_view, eye[e].inv_view, sizeof(p->inv_view) / 4);
        p->valid = 1;
    }
    CopyWords(g_left_written[index], eye[0].view, sizeof(g_left_written[index]) / 4);
    g_left_block[index] = (uint8_t*)s0;
}

static void PortMarker(void* cmd, int tag) {
    void (*clear)(void*, int, const float*, int) =
        *(void (**)(void*, int, const float*, int))(g_main + PFN_CLEAR_COLOR);
    if (!clear) {
        return;
    }
    float colour[4] = {0.0f, 0.123456789f, 0.987654321f, 0.5f + 0.125f * (float)tag};
    const uint32_t seq = g_status ? g_status[1] : 0; // the head pose this frame's camera used (main.c MarkerColour)
    if (seq) {
        colour[0] = (float)((seq & 0x7FFFu) + 1u) / 65536.0f;
    }
    clear(cmd, 0, colour, 0xF);
}

// --- particles: BetterVR updateParticles.cpp (hook_captureParticleBuf / hook_recalcParticleUniforms) ---
// BetterVR captures each nw::eft view block where the game finalizes it (bl sub_3B684D8 at 0x3B66F38) and, per eye,
// writes view (+0x00, 12 words), the eye's projection rows 0-1 (+0x40, 8 words) and view*projection (+0x80, 16 words).
// TotK (nn::vfx2, "NnVfx2ViewParam", bound as a 0x1f0-byte block): the block is the first 0x200 bytes of a 0xc80-byte
// struct that main+0x739e80 builds on the stack and copies into a uniform block's memory with the memcpy at
// main+0x73a8e8 (found 2026-11-20 with the emulator's write log on the bound block: every byte of it written by that
// copy). gen_patch.py turns that bl into a bl to hook-table +0x8c (totkvr_vfx_copy), which makes the copy and keeps
// the destination. Layout read from the bound block: +0x00 view (4 rows), +0x40 projection, +0x80 view*projection.
// TotK's block holds more camera fields than BotW's nw::eft block (BetterVR writes the three above, all its block has):
// +0xc0 inverse view (3 rows), +0x100 inverse projection, +0x140 inverse view*projection, +0x180 the view's rotation
// transposed (no translation), +0x1c0 the view's row 2, +0x1d0 the camera position (each checked against the game's own
// values in a traced frame, 2026-11-21: 0x140 = inverse view * inverse projection to 1e-4, the others exact). They stayed
// the middle camera's in both eyes; the night sky and the stars (vfx2 effects, shader 9b4f68c1 / Pa_Star_00) build their
// view directions from 0x100 and 0x180, so the right eye's sky was the left eye's pixel for pixel (runs sky*). They get
// each eye's values the same way (BetterVR's rule for a block made for one eye: every camera value per eye).
#define FN_MEMCPY 0x2BB7BD0ull
static int BakedRef(float* view, float* proj); // below
static float AbsF(float v);                    // below
static int BakedIsView(const float* p, const float* v); // below (camera matrix gates)
static int BakedIsInvView(const float* rows, const float* inv_main); // below
#define VFX_COPY_SIZE 0xC80
// The bound slot-8 blocks (0x1e0/0x1f0/0x200, stage 0 and 4) are filled by a second copy: main+0xf84d0 builds a
// 0x250-byte view block on the stack (same layout) and the memcpy at main+0xf8784 puts it into the uniform ring
// (found 2026-11-20 with the census, 100% mono, and the write log on the bound block). Same hook, same values.
#define VFX_COPY_SIZE2 0x250
#define MAX_VFX_BLOCKS 108 // BetterVR MAX_PARTICLE_BUFS
static float* volatile g_vfx_blocks[MAX_VFX_BLOCKS];
static volatile uint8_t g_vfx_ring[MAX_VFX_BLOCKS]; // copied into the per-draw uniform ring: written fresh every frame
static volatile uint32_t g_vfx_count;
static volatile uint32_t g_vfx_since_start; // copies since the last frame-start marker (timing check)
static const int g_vfx_full = 1; // the extra camera fields above (0 = BetterVR's three only, for comparison builds)
__attribute__((visibility("hidden"))) void* totkvr_vfx_copy(void* dst, const void* src, uint64_t size) {
    void* r = ((void* (*)(void*, const void*, uint64_t))(g_main + FN_MEMCPY))(dst, src, size);
    __atomic_fetch_add(&g_vfx_since_start, 1, __ATOMIC_RELAXED);
    if (PortOn() && (size == VFX_COPY_SIZE || size == VFX_COPY_SIZE2)) {
        const uint32_t i = __atomic_fetch_add(&g_vfx_count, 1, __ATOMIC_RELAXED);
        if (i < MAX_VFX_BLOCKS) {
            g_vfx_blocks[i] = (float*)dst;
            g_vfx_ring[i] = size == VFX_COPY_SIZE2;
        }
    }
    return r;
}

// --- the other 0xc80 struct of the same copies (bound as stage 0 slot 14, 0x790 bytes: the G-buffer particles and the
// grass / terrain draws read it) ---
// BetterVR's rule for a block made for one view: every camera value per eye (updateParticles, recalcGpuView). Layout
// classified 2026-11-22 from a full dump (lookaround/pond790.txt, tools/rig/classify790.py) against the view and
// projection the struct holds itself. Word indices (offset / 4):
//   0..2 camera position, 4..7 view row 0, 16..19 projection row 0, 64..67 inverse projection row 0,
//   96/100/104 position and 97/101/105 view row 0 as columns, 274..297 eight frustum corners (xyz),
//   370..381 view 3x4, 382..393 inverse view 3x4, 406..408 view translation, 410..425 projection 4x4,
//   426..441 inverse projection 4x4, 442/443 near/far, 451..474 six world frustum planes {nx, ny, nz, d}.
// The eyes share the rotation and the vertical FOV, so only translations, the horizontal projection terms, the corners and
// the planes change. Each part is written only where the struct's own middle values are reproduced first (content gate,
// as BetterVR's bakedRegScan); the grass draws read the same struct, so nothing is guessed.
#define GS_WORDS 484
static float GsLen3(const float* v) {
    return Sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}
static void GsPlanes(const float* vp, float out[6][4]) { // rows 3 +/- 0, 1, 2 of view*projection, normalized
    for (int k = 0; k < 6; k++) {
        const int r = k / 2;
        const float s = (k & 1) ? -1.0f : 1.0f;
        for (int c = 0; c < 4; c++) {
            out[k][c] = vp[12 + c] + s * vp[r * 4 + c];
        }
        const float l = GsLen3(out[k]);
        if (l > 0.0f) {
            for (int c = 0; c < 4; c++) {
                out[k][c] /= l;
            }
        }
    }
}
static void GsCorners(const float* iv, const float* p, float n, float f, float out[8][3]) { // near then far, sx/sy -,+
    for (int k = 0; k < 8; k++) {
        const float d = k < 4 ? n : f;
        const float sx = (k & 1) ? 1.0f : -1.0f, sy = (k & 2) ? 1.0f : -1.0f;
        const float x = d * (sx + p[2]) / p[0], y = d * (sy + p[6]) / p[5], z = -d;
        for (int r = 0; r < 3; r++) {
            out[k][r] = iv[r * 4 + 0] * x + iv[r * 4 + 1] * y + iv[r * 4 + 2] * z + iv[r * 4 + 3];
        }
    }
}
static int PortGridStruct(float* b); // below (after the camera gates)

static void PortParticles(void) {
    uint32_t count = __atomic_exchange_n(&g_vfx_count, 0, __ATOMIC_RELAXED);
    if (count > MAX_VFX_BLOCKS) {
        count = MAX_VFX_BLOCKS;
    }
    for (uint32_t i = 0; i < count; i++) {
        float* b = g_vfx_blocks[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_vfx_blocks[j] == b;
        }
        if (!b || dup) {
            continue;
        }
        float mono_view[12], proj_rows23[8], inv_rows23[8];
        for (int k = 0; k < 12; k++) {
            mono_view[k] = ((volatile float*)b)[k];
        }
        // BetterVR updateParticles: particle view blocks only. Most 0xc80 copies at main+0x73a8e8 / 0x73a9a8 are another
        // struct (camera position +0x00, view row 0 +0x10, terrain grid 1420/1100/1100 +0x20: the grass / terrain
        // block; 4258 of 4798 copies, run grasshdr1); the particle layout was written over it (2026-11-21).
        {
            float ref_view[12], ref_proj[16];
            if (!BakedRef(ref_view, ref_proj) || !BakedIsView(mono_view, ref_view)) {
                if (!g_vfx_ring[i] && PortGridStruct(b)) {
                    continue;
                }
                continue;
            }
        }
        for (int k = 0; k < 8; k++) {
            proj_rows23[k] = ((volatile float*)b)[16 + 8 + k];
            inv_rows23[k] = ((volatile float*)b)[64 + 8 + k]; // +0x120: the inverse projection's depth rows
        }
        float view[2][12], proj[2][16], vp[2][16], rel[12];
        float iview[2][12], iproj[2][16], ivp[2][16], rot[2][12], fwd[2][4], pos[2][4];
        int extra = g_vfx_full;
        for (int e = 0; e < 2; e++) {
            for (int k = 0; k < 12; k++) {
                rel[k] = g_ctl.eye_rel_inv[e][k];
            }
            Mul34(rel, mono_view, view[e]);
            // BetterVR: proj[0..7] = the eye's (per-eye FOV and frustum offset), proj[8..15] = the block's own
            proj[e][0] = g_ctl.eye_proj[e][0];
            proj[e][1] = 0.0f;
            proj[e][2] = g_ctl.eye_proj[e][1];
            proj[e][3] = 0.0f;
            proj[e][4] = 0.0f;
            proj[e][5] = g_ctl.eye_proj[e][2];
            proj[e][6] = g_ctl.eye_proj[e][3];
            proj[e][7] = 0.0f;
            for (int k = 0; k < 8; k++) {
                proj[e][8 + k] = proj_rows23[k];
            }
            MulProjView(proj[e], view[e], vp[e]);
            if (!extra || !Inverse34(view[e], iview[e]) || !(proj[e][0] > 0.0f) || !(proj[e][5] > 0.0f)) {
                extra = 0;
                continue;
            }
            // inverse projection: BetterVR buildInvProj44 (rows 0-1 from the eye), depth rows the block's own
            const float p0 = proj[e][0], p2 = proj[e][2], p5 = proj[e][5], p6 = proj[e][6];
            iproj[e][0] = 1.0f / p0; iproj[e][1] = 0.0f; iproj[e][2] = 0.0f; iproj[e][3] = p2 / p0;
            iproj[e][4] = 0.0f; iproj[e][5] = 1.0f / p5; iproj[e][6] = 0.0f; iproj[e][7] = p6 / p5;
            for (int k = 0; k < 8; k++) {
                iproj[e][8 + k] = inv_rows23[k];
            }
            // inverse view*projection = [inverse view; 0 0 0 1] * inverse projection
            for (int r = 0; r < 4; r++) {
                for (int c = 0; c < 4; c++) {
                    if (r == 3) {
                        ivp[e][12 + c] = iproj[e][12 + c];
                    } else {
                        ivp[e][r * 4 + c] = iview[e][r * 4 + 0] * iproj[e][0 * 4 + c] + iview[e][r * 4 + 1] * iproj[e][1 * 4 + c] +
                                            iview[e][r * 4 + 2] * iproj[e][2 * 4 + c] + iview[e][r * 4 + 3] * iproj[e][3 * 4 + c];
                    }
                }
            }
            for (int r = 0; r < 3; r++) { // rotation transposed, no translation
                for (int c = 0; c < 3; c++) {
                    rot[e][r * 4 + c] = view[e][c * 4 + r];
                }
                rot[e][r * 4 + 3] = 0.0f;
            }
            fwd[e][0] = view[e][8]; fwd[e][1] = view[e][9]; fwd[e][2] = view[e][10]; fwd[e][3] = 0.0f;
            if (g_port_game_row2_ok) { // the game camera's own direction, as the flat game has it (main.c g_port_game_row2)
                fwd[e][0] = g_port_game_row2[0];
                fwd[e][1] = g_port_game_row2[1];
                fwd[e][2] = g_port_game_row2[2];
            }
            pos[e][0] = iview[e][3]; pos[e][1] = iview[e][7]; pos[e][2] = iview[e][11]; pos[e][3] = 0.0f;
        }
        if (g_vfx_ring[i]) { // BetterVR: this frame's blocks only (s_bufCount is reset every frame)
            AddRight(b, view[1], 12);
            AddRight(b + 16, proj[1], 8);
            AddRight(b + 32, vp[1], 16);
            Put(b, view[0], 12);
            Put(b + 16, proj[0], 8);
            Put(b + 32, vp[0], 16);
            if (extra) {
                AddRight(b + 48, iview[1], 12);
                AddRight(b + 64, iproj[1], 8);
                AddRight(b + 80, ivp[1], 16);
                AddRight(b + 96, rot[1], 12);
                AddRight(b + 112, fwd[1], 4);
                AddRight(b + 116, pos[1], 4);
                Put(b + 48, iview[0], 12);
                Put(b + 64, iproj[0], 8);
                Put(b + 80, ivp[0], 16);
                Put(b + 96, rot[0], 12);
                Put(b + 112, fwd[0], 4);
                Put(b + 116, pos[0], 4);
            }
            continue;
        }
        Emit(b, view[0], view[1], 12);
        Emit(b + 16, proj[0], proj[1], 8);
        Emit(b + 32, vp[0], vp[1], 16);
        if (extra) {
            Emit(b + 48, iview[0], iview[1], 12);
            Emit(b + 64, iproj[0], iproj[1], 8);
            Emit(b + 80, ivp[0], ivp[1], 16);
            Emit(b + 96, rot[0], rot[1], 12);
            Emit(b + 112, fwd[0], fwd[1], 4);
            Emit(b + 116, pos[0], pos[1], 4);
        }
    }
    g_vfx_since_start = 0;
}

// --- the prologue: BetterVR stereoCallDisplayList / hook_beginStereoIssue (updateSharedMemory.cpp) ---
// BetterVR applies every eye's values after the frame is recorded and before it is issued: the left eye's prologue
// writes them to memory, the right eye's sends them as right-view writes. TotK records into NVN command buffers and
// hands them to nvnQueueSubmitCommands (pfn main+0x3a26050, every submit site calls through it). The module puts its
// own wrapper in that slot: before the game's command buffers are submitted (all their recording done, none executed),
// it gives the frame's camera records and captured vfx2 blocks their per-eye values (left into memory) and puts a
// command buffer of its own first in the same submit, holding the right words as constant-buffer uploads to the
// dummy address (the emulator keeps them; totkvr_stereo.h). Its NVN objects are made the way the game makes its own
// (main+0xbe1514.., 0x97030..): pool builder 0x40 bytes, pool 0x100, flags 0x12, 0x1000-aligned storage, command
// buffer 0xa0, initialized with the game's device ([main+0x3accde8]+0x168).
#define PFN_QUEUE_SUBMIT 0x3A26050ull
#define PFN_CMD_INIT 0x3A26990ull
#define PFN_CMD_ADD_COMMAND_MEMORY 0x3A269C8ull
#define PFN_CMD_ADD_CONTROL_MEMORY 0x3A269D0ull
#define PFN_CMD_BEGIN 0x3A26A08ull
#define PFN_CMD_END 0x3A26A10ull
#define PFN_POOL_INIT 0x3A261A8ull
#define PFN_POOL_SET_DEFAULTS 0x3A26170ull
#define PFN_POOL_SET_DEVICE 0x3A26168ull
#define PFN_POOL_SET_STORAGE 0x3A26178ull
#define PFN_POOL_SET_FLAGS 0x3A26180ull
#define GFX_DEVICE 0x168
#define POOL_FLAGS 0x12
#define PROLOGUE_SLOTS 8
#define PROLOGUE_CMD_SIZE 0x100000 // MAX_RIGHT_RUNS x (16 + RUN_WORDS * 4 bytes + the upload command's own words)
#define PROLOGUE_CTRL_SIZE 0x4000
#define RIGHT_BEGIN_MAGIC 0x42525654u // "TVRB": a frame's right words begin (word 1 = frame id)
static uint8_t g_pro_storage[PROLOGUE_SLOTS * PROLOGUE_CMD_SIZE] __attribute__((aligned(0x1000)));
static uint8_t g_pro_ctrl[PROLOGUE_SLOTS][PROLOGUE_CTRL_SIZE] __attribute__((aligned(8)));
static uint8_t g_pro_builder[0x40] __attribute__((aligned(8)));
static uint8_t g_pro_pool[0x100] __attribute__((aligned(8)));
static uint8_t g_pro_cmd[0xA0] __attribute__((aligned(8)));
static volatile uint32_t g_pro_state; // 0 not made, 1 ready, 2 failed
static uint32_t g_pro_slot;
static uint64_t g_submit_orig;
static void PortRingBlocks(void); // per-draw uniform data with the camera (below)
static void PortPointLights(void);
static void PortCapsules(void); // below (capsule lights)
static void PortSpots(void);    // below (cone lights)
static void PortGloom(void);
static void PortCamPos(void); // below (camera world position block)
static void PortRainBoxes(void); // below (camera-anchored rain / particle boxes)
static int BakedRef(float* view, float* proj);
static int BakedEye(int kind, int eye, const float* p, const float* ref_view, const float* ref_proj, float* out);
static uint64_t g_update_orig; // the game's nvnCommandBufferUpdateUniformBuffer (the slot holds the module's wrapper)
static volatile uint32_t g_port_frame, g_cam_frame_done;
static volatile uint32_t g_submit_lock;

static int ProloguePrepare(void) {
    if (g_pro_state) {
        return g_pro_state == 1;
    }
    uint8_t* gfx = *(uint8_t**)(g_main + GFX_GLOBAL);
    void* device = gfx ? *(void**)(gfx + GFX_DEVICE) : 0;
    if (!device) {
        return 0;
    }
    ((void (*)(void*))(*(uint64_t*)(g_main + PFN_POOL_SET_DEFAULTS)))(g_pro_builder);
    ((void (*)(void*, void*))(*(uint64_t*)(g_main + PFN_POOL_SET_DEVICE)))(g_pro_builder, device);
    ((void (*)(void*, int))(*(uint64_t*)(g_main + PFN_POOL_SET_FLAGS)))(g_pro_builder, POOL_FLAGS);
    ((void (*)(void*, void*, uint64_t))(*(uint64_t*)(g_main + PFN_POOL_SET_STORAGE)))(g_pro_builder, g_pro_storage,
                                                                                    sizeof(g_pro_storage));
    const int pool_ok = ((int (*)(void*, void*))(*(uint64_t*)(g_main + PFN_POOL_INIT)))(g_pro_pool, g_pro_builder) & 0xFF;
    const int cmd_ok = pool_ok && (((int (*)(void*, void*))(*(uint64_t*)(g_main + PFN_CMD_INIT)))(g_pro_cmd, device) & 0xFF);
    g_pro_state = cmd_ok ? 1 : 2;
    return cmd_ok;
}

// --- shadows: BetterVR updateShadows.cpp (hook_captureDepthShadowProj / recalcShadowUniforms) ---
// BetterVR captures camera block slot 17 "DepthShadowProj[cascade]" (view space -> shadow map, the camera baked in) where
// the game writes it (bl 0x3A0AA90 at 0x39DF234) and per eye writes M * C, C = monoView * inverse(eyeView).
// TotK: main+0x8620b8 writes slot 17 of the camera record for cascades 0-3 with the memcpy at main+0x86238c (0x40
// bytes, rows cascade*4; found 2026-11-20 with the emulator's write log on record 0's slot 17). gen_patch.py makes that
// bl a bl to hook-table +0x90 (totkvr_shadow17). C = monoView * inverse(rel_inv * monoView) = inverse(rel_inv): the
// eye's pose relative to the middle. Slot 20 (memcpy at main+0x862170) held zeros in the test scene; slots 18/19 are
// scalars (BetterVR leaves those).
#define MAX_SHADOW_MATS 24 // BetterVR MAX_SHADOW_MATS
typedef struct {
    float* dst;
    float m[16];
} ShadowMat;
static ShadowMat g_shadow[MAX_SHADOW_MATS];
static volatile uint32_t g_shadow_count;
// The latest four captured cascade matrices (the game's values), kept for the uniform uploads that copy them (the
// quarter-resolution shadow pass's 0x200 block: {400, 224, ..} + cascades at +0xa0, uploaded with UpdateUniformBuffer).
static float g_s17_recent[4][16];
static volatile uint32_t g_s17_recent_n;
static float AbsF(float v); // below
// a cascade matrix of the main camera: within 1e-4 (relative) of one of the latest captured ones (the game rebuilds
// some copies with its own float rounding, so they are not bit-for-bit copies)
static int S17Near(const float* p, const float* m) {
    for (int w = 0; w < 16; w++) {
        const float a = AbsF(m[w]);
        if (AbsF(p[w] - m[w]) > 1e-4f * (a > 1.0f ? a : 1.0f)) {
            return 0;
        }
    }
    return 1;
}
__attribute__((visibility("hidden"))) void* totkvr_shadow17(void* dst, const void* src, uint64_t size) {
    void* r = ((void* (*)(void*, const void*, uint64_t))(g_main + FN_MEMCPY))(dst, src, size);
    if (PortOn() && size == 0x40) {
        const uint32_t i = __atomic_fetch_add(&g_shadow_count, 1, __ATOMIC_RELAXED);
        if (i < MAX_SHADOW_MATS) {
            g_shadow[i].dst = (float*)dst;
            CopyWords(g_shadow[i].m, src, 16);
            const uint32_t j = __atomic_fetch_add(&g_s17_recent_n, 1, __ATOMIC_RELAXED) & 3;
            CopyWords(g_s17_recent[j], src, 16);
        }
    }
    return r;
}

// The game copies record 0's slot 17 into the other camera records (the half- and quarter-resolution shadow passes bind
// them: 400x224 passes vs 0115c7db / 3fcb6fd2, 800x448 passes) while it records the frame, before the prologue gives
// record 0 its per-eye values; those copies kept the middle camera in both eyes (frame dump 2026-11-22, lookaround/
// fdump_cloud: record 0 slot 17 row 0 w 7.212 = corrected, the other records 7.205 = the game's). BetterVR corrects every
// slot-17 matrix the game writes; here every record's slot 17 cascade that is an exact copy of a captured matrix gets
// the same per-eye value.
static float g_shadow_eye[MAX_SHADOW_MATS][2][16];
#define SHADOW_MAX_VIEWS 4
#define SHADOW_MAX_RECORDS 64
static void ShadowCopies(uint32_t count) {
    uint8_t* renderer = g_world_renderer;
    uint8_t* views = renderer ? *(uint8_t**)(renderer + RENDERER_VIEWS) : 0;
    if (!views || count == 0 || !IsGuestPointer((uint64_t)views)) {
        return;
    }
    uint32_t nviews = *(volatile uint32_t*)(renderer + 0x130);
    if (nviews > SHADOW_MAX_VIEWS) {
        nviews = SHADOW_MAX_VIEWS;
    }
    uint32_t copies = 0;
    for (uint32_t v = 0; v < nviews; v++) {
        uint8_t* view = views + v * VIEW_STRIDE;
        uint8_t* recs = *(uint8_t**)(view + VIEW_RECORDS);
        uint32_t nrec = *(volatile uint32_t*)(view + VIEW_RECORD_COUNT);
        if (!recs || !IsGuestPointer((uint64_t)recs)) {
            continue;
        }
        if (nrec > SHADOW_MAX_RECORDS) {
            nrec = SHADOW_MAX_RECORDS;
        }
        for (uint32_t r = 0; r < nrec; r++) {
            float* s17 = PortSlot(recs + r * RECORD_STRIDE, 17);
            if (!s17 || !IsGuestPointer((uint64_t)s17)) {
                continue;
            }
            for (uint32_t cas = 0; cas < 4; cas++) {
                float* p = s17 + cas * 16;
                for (uint32_t i = 0; i < count; i++) {
                    if (p == g_shadow[i].dst) {
                        break;
                    }
                    int same = 1;
                    for (int k = 0; k < 16 && same; k++) {
                        same = ((volatile uint32_t*)p)[k] == ((const uint32_t*)g_shadow[i].m)[k];
                    }
                    if (same) {
                        Emit(p, g_shadow_eye[i][0], g_shadow_eye[i][1], 16);
                        copies++;
                        break;
                    }
                }
            }
        }
    }
}

static void PortShadows(void) {
    uint32_t count = __atomic_exchange_n(&g_shadow_count, 0, __ATOMIC_RELAXED);
    if (count > MAX_SHADOW_MATS) {
        count = MAX_SHADOW_MATS;
    }
    float c[2][12], rel[12];
    for (int e = 0; e < 2; e++) {
        for (int k = 0; k < 12; k++) {
            rel[k] = g_ctl.eye_rel_inv[e][k];
        }
        if (!Inverse34(rel, c[e])) {
            return;
        }
    }
    for (uint32_t i = 0; i < count; i++) {
        const float* s = g_shadow[i].m;
        float o[2][16];
        for (int e = 0; e < 2; e++) {
            const float* C = c[e];
            for (int row = 0; row < 4; row++) { // BetterVR: o = s(row) * C
                const float s0 = s[row * 4 + 0], s1 = s[row * 4 + 1], s2 = s[row * 4 + 2], s3 = s[row * 4 + 3];
                o[e][row * 4 + 0] = s0 * C[0] + s1 * C[4] + s2 * C[8];
                o[e][row * 4 + 1] = s0 * C[1] + s1 * C[5] + s2 * C[9];
                o[e][row * 4 + 2] = s0 * C[2] + s1 * C[6] + s2 * C[10];
                o[e][row * 4 + 3] = s0 * C[3] + s1 * C[7] + s2 * C[11] + s3;
            }
        }
        Emit(g_shadow[i].dst, o[0], o[1], 16);
        CopyWords(g_shadow_eye[i][0], o[0], 16);
        CopyWords(g_shadow_eye[i][1], o[1], 16);
        // The quarter-resolution shadow pass's block gets the cascades as constant-buffer data in the command stream,
        // with no upload call the module sees: the emulator gives every exact copy there the eyes' values from this
        // table {the game's matrix, left, right} (BetterVR recalcShadowUniforms on every slot-17 matrix).
        int dup = 0;
        for (uint32_t j = 0; j < i && !dup; j++) {
            dup = 1;
            for (int k = 0; k < 16 && dup; k++) {
                dup = ((const uint32_t*)g_shadow[j].m)[k] == ((const uint32_t*)s)[k];
            }
        }
        if (!dup && g_run_count < MAX_RIGHT_RUNS) {
            RightRun* r = &g_runs[g_run_count++];
            r->addr = 0;
            r->count = 48;
            r->magic = SUBST_MAGIC;
            CopyWords(r->words, s, 16);
            CopyWords(r->words + 16, o[0], 16);
            CopyWords(r->words + 32, o[1], 16);
        }
    }
    ShadowCopies(count);
}

// --- the world view's uniform block (bound stage 0/4 slot 3, 0x270): BetterVR's register-uniform / env-row camera values
// in TotK's form. main+0xfe8ec builds it on the stack from the view object and copies 0x300 bytes into the view's
// uniform block memory (view+0x2230) with the memcpy at main+0xfec50 (hook-table +0x94, totkvr_view_copy). Every
// camera-dependent field was matched against the game's own mono values in a snapshot (2026-11-20; p = projection):
//   +0x08 p5/p0 | +0x10 p2/2, p6/2 | +0x30 1/p0, 1/p5, 2*atan(1/p5) | +0x40 view (3 rows) | +0x70 inverse view (3 rows)
//   +0xa0 projection | +0xe0 inverse projection | +0x120 near corners, +0x160 far corners: (n*(x+p2)/p0, n*(y+p6)/p5,
//   -n, 0) for (x, y) = (-1,-1) (-1,1) (1,1) (1,-1) | +0x1a0 -2/p0, 2/p5, 1/p0, 1/p5 | +0x1b0 view | +0x1e0 projection
//   | +0x220 frame-to-frame view delta (3 rows; per eye rel * D * inverse(rel)). Near/far and screen sizes stay.
#define VIEW_COPY_SIZE 0x300
#define MAX_VIEW_BLOCKS 8
static float* volatile g_viewblk[MAX_VIEW_BLOCKS];
static volatile uint32_t g_viewblk_count;
__attribute__((visibility("hidden"))) void* totkvr_view_copy(void* dst, const void* src, uint64_t size) {
    void* r = ((void* (*)(void*, const void*, uint64_t))(g_main + FN_MEMCPY))(dst, src, size);
    if (PortOn() && size == VIEW_COPY_SIZE) {
        const uint32_t i = __atomic_fetch_add(&g_viewblk_count, 1, __ATOMIC_RELAXED);
        if (i < MAX_VIEW_BLOCKS) {
            g_viewblk[i] = (float*)dst;
        }
    }
    return r;
}

static void ViewBlockEye(const float* m, int e, float* o) { // o = the whole block (0x270 bytes) for eye e
    for (int k = 0; k < 0x270 / 4; k++) {
        o[k] = m[k];
    }
    float rel[12], relinv[12];
    for (int k = 0; k < 12; k++) {
        rel[k] = g_ctl.eye_rel_inv[e][k];
    }
    Inverse34(rel, relinv);
    const float p0 = g_ctl.eye_proj[e][0], p2 = g_ctl.eye_proj[e][1], p5 = g_ctl.eye_proj[e][2], p6 = g_ctl.eye_proj[e][3];
    const float n = m[0], f = m[1], A = m[0xa0 / 4 + 10], B = m[0xa0 / 4 + 11];
    float view[12], inv[12], tmp[12];
    Mul34(rel, m + 0x40 / 4, view);
    Inverse34(view, inv);
    o[2] = p5 / p0;
    o[4] = p2 * 0.5f;
    o[5] = p6 * 0.5f;
    o[0x30 / 4 + 0] = 1.0f / p0;
    o[0x30 / 4 + 1] = 1.0f / p5;
    o[0x30 / 4 + 2] = g_ctl.eye_fovy[e];
    for (int k = 0; k < 12; k++) {
        o[0x40 / 4 + k] = view[k];
        o[0x70 / 4 + k] = inv[k];
        o[0x1b0 / 4 + k] = view[k];
    }
    float* pr = o + 0xa0 / 4;
    pr[0] = p0;
    pr[1] = 0.0f;
    pr[2] = p2;
    pr[3] = 0.0f;
    pr[4] = 0.0f;
    pr[5] = p5;
    pr[6] = p6;
    pr[7] = 0.0f;
    for (int k = 0; k < 16; k++) {
        o[0x1e0 / 4 + k] = pr[k];
    }
    float* ip = o + 0xe0 / 4;
    const float ipv[16] = {1.0f / p0, 0.0f, 0.0f, p2 / p0, 0.0f, 1.0f / p5, 0.0f, p6 / p5,
                           0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 1.0f / B, A / B};
    for (int k = 0; k < 16; k++) {
        ip[k] = ipv[k];
    }
    const float cx[4] = {-1.0f, -1.0f, 1.0f, 1.0f}, cy[4] = {-1.0f, 1.0f, 1.0f, -1.0f};
    for (int c = 0; c < 4; c++) {
        float* nc = o + 0x120 / 4 + c * 4;
        float* fc = o + 0x160 / 4 + c * 4;
        nc[0] = n * (cx[c] + p2) / p0;
        nc[1] = n * (cy[c] + p6) / p5;
        nc[2] = -n;
        nc[3] = 0.0f;
        fc[0] = f * (cx[c] + p2) / p0;
        fc[1] = f * (cy[c] + p6) / p5;
        fc[2] = -f;
        fc[3] = 0.0f;
    }
    o[0x1a0 / 4 + 0] = -2.0f / p0;
    o[0x1a0 / 4 + 1] = 2.0f / p5;
    o[0x1a0 / 4 + 2] = 1.0f / p0;
    o[0x1a0 / 4 + 3] = 1.0f / p5;
    Mul34(rel, m + 0x220 / 4, tmp); // rel * D * inverse(rel)
    Mul34(tmp, relinv, o + 0x220 / 4);
}

static void PortViewBlocks(void) {
    uint32_t count = __atomic_exchange_n(&g_viewblk_count, 0, __ATOMIC_RELAXED);
    if (count > MAX_VIEW_BLOCKS) {
        count = MAX_VIEW_BLOCKS;
    }
    for (uint32_t i = 0; i < count; i++) {
        float* b = g_viewblk[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_viewblk[j] == b;
        }
        if (!b || dup) {
            continue;
        }
        float mono[0x270 / 4], left[0x270 / 4], right[0x270 / 4];
        for (int k = 0; k < 0x270 / 4; k++) {
            mono[k] = ((volatile float*)b)[k];
        }
        ViewBlockEye(mono, 0, left);
        ViewBlockEye(mono, 1, right);
        Emit(b, left, right, 0x270 / 4);
    }
}

// --- the half-resolution camera block (bound stage 0 slot 4, 0xd0; 800x448 passes) ---
// Written by main+0x10c720 into its uniform block: slot 0 view (memcpy 0x30 at main+0x10db04, hook-table +0x98,
// totkvr_half_copy, which keeps the block base), slot 1 projection, slot 2 inverse view, slot 3 {1/p0, 1/p5, 0, 0},
// slot 4 {f-n, n, 1-n/f, 0}, slot 5 half screen size (layout and values from a snapshot, 2026-11-20).
#define MAX_HALF_BLOCKS 8
static float* volatile g_half[MAX_HALF_BLOCKS];
static volatile uint32_t g_half_count;
__attribute__((visibility("hidden"))) void* totkvr_half_copy(void* dst, const void* src, uint64_t size) {
    void* r = ((void* (*)(void*, const void*, uint64_t))(g_main + FN_MEMCPY))(dst, src, size);
    if (PortOn() && size == 0x30) {
        const uint32_t i = __atomic_fetch_add(&g_half_count, 1, __ATOMIC_RELAXED);
        if (i < MAX_HALF_BLOCKS) {
            g_half[i] = (float*)dst;
        }
    }
    return r;
}

static void PortHalfBlocks(void) {
    uint32_t count = __atomic_exchange_n(&g_half_count, 0, __ATOMIC_RELAXED);
    if (count > MAX_HALF_BLOCKS) {
        count = MAX_HALF_BLOCKS;
    }
    for (uint32_t i = 0; i < count; i++) {
        float* b = g_half[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_half[j] == b;
        }
        if (!b || dup) {
            continue;
        }
        float mono[0xb0 / 4], eye[2][0xb0 / 4], rel[12];
        for (int k = 0; k < 0xb0 / 4; k++) {
            mono[k] = ((volatile float*)b)[k];
        }
        for (int e = 0; e < 2; e++) {
            float* o = eye[e];
            for (int k = 0; k < 0xb0 / 4; k++) {
                o[k] = mono[k];
            }
            for (int k = 0; k < 12; k++) {
                rel[k] = g_ctl.eye_rel_inv[e][k];
            }
            Mul34(rel, mono, o);                  // +0x00 view
            Inverse34(o, o + 0x70 / 4);          // +0x70 inverse view
            o[0x30 / 4 + 0] = g_ctl.eye_proj[e][0]; // +0x30 projection rows 0 and 1
            o[0x30 / 4 + 1] = 0.0f;
            o[0x30 / 4 + 2] = g_ctl.eye_proj[e][1];
            o[0x30 / 4 + 3] = 0.0f;
            o[0x30 / 4 + 4] = 0.0f;
            o[0x30 / 4 + 5] = g_ctl.eye_proj[e][2];
            o[0x30 / 4 + 6] = g_ctl.eye_proj[e][3];
            o[0x30 / 4 + 7] = 0.0f;
            o[0xa0 / 4 + 0] = 1.0f / g_ctl.eye_proj[e][0];
            o[0xa0 / 4 + 1] = 1.0f / g_ctl.eye_proj[e][2];
        }
        Emit(b, eye[0], eye[1], 0xb0 / 4);
    }
}

// --- camera blocks the game writes in place from the camera parameter record (bound stage 4 slot 3) ---
// Two functions of the world view's pass list (frames main+0x788e4 / 0x78494) store the parameter record's camera
// values (params +0xa8 view 3x4, +0xd8 inverse view 3x4, +0x148 projection, +0x1c8 near, +0x1cc far, +0x1d0 fovy)
// straight into a uniform block's memory (found 2026-11-20: census 100% mono, write log on the bound block):
//   main+0xb6344.. (block "VI"): +0x00 view, +0x30 inverse view, +0x60 {near, far, far-near}, +0x70 {fovy, ..}
//   main+0xa5e10.. (block "VP"): +0x00 view, +0x30 projection, +0x70 {w, h, 1/w, 1/h} of an 80x44 buffer
// hooks.S totkvr_vi_tramp (main+0xb6388) / totkvr_vp_tramp (main+0xa5e40) keep the block address right after the
// stores. Per eye as the camera record (BetterVR writeAllSlots): view = rel * view, its inverse, projection rows 0-1
// and fovy from the eye; the rest stays the game's.
#define MAX_INPLACE_BLOCKS 32
static float* volatile g_inplace[MAX_INPLACE_BLOCKS];
static volatile uint8_t g_inplace_kind[MAX_INPLACE_BLOCKS];
static volatile uint32_t g_inplace_count;
static void InplaceAdd(float* b, int kind) {
    if (!PortOn() || !b) {
        return;
    }
    const uint32_t i = __atomic_fetch_add(&g_inplace_count, 1, __ATOMIC_RELAXED);
    if (i < MAX_INPLACE_BLOCKS) {
        g_inplace[i] = b;
        g_inplace_kind[i] = (uint8_t)kind;
    }
}
__attribute__((visibility("hidden"))) void totkvr_vi_block(float* b) {
    InplaceAdd(b, 0);
}
__attribute__((visibility("hidden"))) void totkvr_vp_block(float* b) {
    InplaceAdd(b, 1);
}
// main+0x5e7ab0 (block object, flag, camera record): the record's view (+0x00) times its projection (+0x1a8) stored
// as 4 rows into the block's slot (main+0x5e7ca8 / 0x5e7cb4; census: stage 0 slot 3 0x40, view*projection, 100% mono;
// found 2026-11-20 with a 64 KiB write watch). hooks.S totkvr_vpblk_tramp (main+0x5e7cb8) keeps the row address.
__attribute__((visibility("hidden"))) void totkvr_vpblk_block(float* b) {
    InplaceAdd(b, 2);
}
// main+0xcc5d0..0xcc63c stores a 0x80+ block field by field (census at the dirt-patch save 2026-11-22: stage 0 slot 4 0x80
// and stage 4 slot 4 0xa0, 100% mono; snapshot + write watch, run snap_decal): +0x00 view*projection (4 rows), +0x40
// inverse view (3 rows), +0x70 {1/p0, 1/p5, near, 1 - near/far}. The ground decals (the dirt patch at a rock's base)
// read it. hooks.S totkvr_decal_tramp (main+0xcc640) keeps the block address; per eye in PortInplaceBlocks (kind 3).
__attribute__((visibility("hidden"))) void totkvr_decal_block(float* b) {
    InplaceAdd(b, 3);
}

static void PortInplaceBlocks(void) {
    uint32_t count = __atomic_exchange_n(&g_inplace_count, 0, __ATOMIC_RELAXED);
    if (count > MAX_INPLACE_BLOCKS) {
        count = MAX_INPLACE_BLOCKS;
    }
    for (uint32_t i = 0; i < count; i++) {
        float* b = g_inplace[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_inplace[j] == b;
        }
        if (!b || dup) {
            continue;
        }
        const int kind = g_inplace_kind[i];
        if (kind == 3) {
            float ref_view[12], ref_proj[16], ref_inv[12], mono[32], l[32], r[32];
            for (int k = 0; k < 32; k++) {
                mono[k] = ((volatile float*)b)[k];
            }
            if (!BakedRef(ref_view, ref_proj) || !Inverse34(ref_view, ref_inv) || !BakedIsInvView(mono + 16, ref_inv)) {
                continue; // not the main camera's
            }
            CopyWords(l, mono, 32);
            CopyWords(r, mono, 32);
            if (!BakedEye(5 /* BAKED_VIEWPROJ44 */, 0, mono, ref_view, ref_proj, l) ||
                !BakedEye(5 /* BAKED_VIEWPROJ44 */, 1, mono, ref_view, ref_proj, r) ||
                !BakedEye(2 /* BAKED_INVVIEW34 */, 0, mono + 16, ref_view, ref_proj, l + 16) ||
                !BakedEye(2 /* BAKED_INVVIEW34 */, 1, mono + 16, ref_view, ref_proj, r + 16)) {
                continue;
            }
            l[28] = 1.0f / g_ctl.eye_proj[0][0]; // +0x70 1/p0, 1/p5
            l[29] = 1.0f / g_ctl.eye_proj[0][2];
            r[28] = 1.0f / g_ctl.eye_proj[1][0];
            r[29] = 1.0f / g_ctl.eye_proj[1][2];
            Emit(b, l, r, 30);
            continue;
        }
        if (kind == 3) {
            continue;
        }
        if (kind == 2) { // view*projection: as the camera record's slot 1 (writeAllSlots), from the middle camera
            float ref_view[12], ref_proj[16], mono[16], l[16], r[16];
            for (int k = 0; k < 16; k++) {
                mono[k] = ((volatile float*)b)[k];
            }
            if (BakedRef(ref_view, ref_proj) && BakedEye(5 /* BAKED_VIEWPROJ44 */, 0, mono, ref_view, ref_proj, l) &&
                BakedEye(5 /* BAKED_VIEWPROJ44 */, 1, mono, ref_view, ref_proj, r)) {
                Emit(b, l, r, 16);
            }
            continue;
        }
        const uint32_t words = kind == 0 ? 0x74 / 4 : 0x70 / 4;
        float mono[0x74 / 4], eye[2][0x74 / 4], rel[12];
        for (uint32_t k = 0; k < words; k++) {
            mono[k] = ((volatile float*)b)[k];
        }
        int ok = 1;
        for (int e = 0; e < 2; e++) {
            float* o = eye[e];
            for (uint32_t k = 0; k < words; k++) {
                o[k] = mono[k];
            }
            for (int k = 0; k < 12; k++) {
                rel[k] = g_ctl.eye_rel_inv[e][k];
            }
            Mul34(rel, mono, o); // +0x00 view
            if (kind == 0) {
                ok &= Inverse34(o, o + 0x30 / 4); // +0x30 inverse view
                o[0x70 / 4] = g_ctl.eye_fovy[e];  // +0x70 fovy
            } else {
                o[0x30 / 4 + 0] = g_ctl.eye_proj[e][0]; // +0x30 projection rows 0 and 1
                o[0x30 / 4 + 1] = 0.0f;
                o[0x30 / 4 + 2] = g_ctl.eye_proj[e][1];
                o[0x30 / 4 + 3] = 0.0f;
                o[0x30 / 4 + 4] = 0.0f;
                o[0x30 / 4 + 5] = g_ctl.eye_proj[e][2];
                o[0x30 / 4 + 6] = g_ctl.eye_proj[e][3];
                o[0x30 / 4 + 7] = 0.0f;
            }
        }
        if (!ok) {
            continue;
        }
        Emit(b, eye[0], eye[1], words);
    }
}

// --- the draw-time camera block (bound stage 0 slot 4, 0xb0) ---
// main+0xe31d4 copies a camera record's view (slot 0, memcpy 0x30 at main+0xe360c: hook-table +0x9c,
// totkvr_drawcam_copy, which keeps the block base), projection (slot 2, 0xe3684) and view*projection (slot 1, 0xe36f0)
// into its own block: +0x00 view, +0x30 view*projection, +0x70 projection (snapshot, 2026-11-20). Per eye as the
// camera record: view = rel * the copied view (the stored middle view if the copy already holds record 0's left view),
// projection rows 0-1 from the eye, view*projection from those.
static int BakedIsView(const float* p, const float* v); // below (camera matrix gates)
#define MAX_DRAWCAM_BLOCKS 16
static float* volatile g_drawcam[MAX_DRAWCAM_BLOCKS];
static volatile uint32_t g_drawcam_count;
__attribute__((visibility("hidden"))) void* totkvr_drawcam_copy(void* dst, const void* src, uint64_t size) {
    void* r = ((void* (*)(void*, const void*, uint64_t))(g_main + FN_MEMCPY))(dst, src, size);
    if (PortOn() && size == 0x30) {
        const uint32_t i = __atomic_fetch_add(&g_drawcam_count, 1, __ATOMIC_RELAXED);
        if (i < MAX_DRAWCAM_BLOCKS) {
            g_drawcam[i] = (float*)dst;
        }
    }
    return r;
}

// --- model-view blocks (the Ultrahand glue; stage 0/4 slot 3, 0x90 bytes) ---
// main+0xe5f50.. builds a 0x90-byte block on its stack and copies it into its uniform block with the memcpy at
// main+0xe6308 (hook-table +0xdc, totkvr_mv_copy): +0x00 view * model (3 rows, computed on the CPU from the camera
// handed to it), +0x30 that camera's projection (4 rows), +0x70 object parameters. The same function serves other
// cameras (the shadow cascades draw the glue with an orthographic projection). Found 2026-11-23: the glue's one draw
// (vs 57fa317e, fs 4749c7e6) had no other camera block and no right version, so both eyes drew it from the middle
// camera - the same place on screen in both eyes (frame capture lookaround/gluerl3; the writer by the module-located
// block address + the emulator's write watch).
// Per eye, BetterVR's rule for a block made for one view: view = rel * view, so view * model = rel * (view * model);
// projection rows 0-1 from the eye. The main camera only: the block's projection must be the reference's.
static int BakedIsProj(const float* p, const float* q); // below
#define MAX_MV_BLOCKS 64
static float* volatile g_mvblk[MAX_MV_BLOCKS];
static volatile uint32_t g_mvblk_count;
__attribute__((visibility("hidden"))) void* totkvr_mv_copy(void* dst, const void* src, uint64_t size) {
    void* r = ((void* (*)(void*, const void*, uint64_t))(g_main + FN_MEMCPY))(dst, src, size);
    if (PortOn() && size == 0x90) {
        const uint32_t i = __atomic_fetch_add(&g_mvblk_count, 1, __ATOMIC_RELAXED);
        if (i < MAX_MV_BLOCKS) {
            g_mvblk[i] = (float*)dst;
        }
    }
    return r;
}
static void PortMvBlocks(void) {
    uint32_t count = __atomic_exchange_n(&g_mvblk_count, 0, __ATOMIC_RELAXED);
    if (count > MAX_MV_BLOCKS) {
        count = MAX_MV_BLOCKS;
    }
    float ref_view[12], ref_proj[16];
    if (count == 0 || !BakedRef(ref_view, ref_proj)) {
        return;
    }
    for (uint32_t i = 0; i < count; i++) {
        float* b = g_mvblk[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_mvblk[j] == b;
        }
        if (!b || dup) {
            continue;
        }
        float mono[28], o[2][20], rel[12];
        for (int k = 0; k < 28; k++) {
            mono[k] = ((volatile float*)b)[k];
        }
        if (!BakedIsProj(mono + 12, ref_proj)) {
            continue; // another camera's (shadow cascade, capture)
        }
        for (int e = 0; e < 2; e++) {
            for (int k = 0; k < 12; k++) {
                rel[k] = g_ctl.eye_rel_inv[e][k];
            }
            Mul34(rel, mono, o[e]); // +0x00 view * model
            o[e][12] = g_ctl.eye_proj[e][0]; // +0x30 projection rows 0 and 1
            o[e][13] = 0.0f;
            o[e][14] = g_ctl.eye_proj[e][1];
            o[e][15] = 0.0f;
            o[e][16] = 0.0f;
            o[e][17] = g_ctl.eye_proj[e][2];
            o[e][18] = g_ctl.eye_proj[e][3];
            o[e][19] = 0.0f;
        }
        Emit(b, o[0], o[1], 20);
    }
}

static void PortDrawCamBlocks(void) {
    uint32_t count = __atomic_exchange_n(&g_drawcam_count, 0, __ATOMIC_RELAXED);
    if (count > MAX_DRAWCAM_BLOCKS) {
        count = MAX_DRAWCAM_BLOCKS;
    }
    for (uint32_t i = 0; i < count; i++) {
        float* b = g_drawcam[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_drawcam[j] == b;
        }
        if (!b || dup) {
            continue;
        }
        float mono[12], rows23[8];
        int left_already = g_prev[0][0].valid;
        for (int k = 0; k < 12; k++) {
            mono[k] = ((volatile float*)b)[k];
            if (((volatile uint32_t*)b)[k] != ((const uint32_t*)g_prev[0][0].view)[k]) {
                left_already = 0;
            }
        }
        if (left_already) {
            CopyWords(mono, g_mono[0], 12);
        }
        // BetterVR recalcGpuView: the main camera only. main+0xe31d4 makes this block for every camera record it draws
        // with (shadow cascades, captures too); those keep their own camera (2026-11-21: the four cascade blocks had the
        // eye's offset in their light view, 0.0338 at the normal separation and 0 at zero, and the eye's projection).
        {
            float ref_view[12], ref_proj[16];
            if (!BakedRef(ref_view, ref_proj) || !BakedIsView(mono, ref_view)) {
                continue;
            }
        }
        for (int k = 0; k < 8; k++) {
            rows23[k] = ((volatile float*)b)[0x70 / 4 + 8 + k];
        }
        float o[2][0xb0 / 4], rel[12];
        for (int e = 0; e < 2; e++) {
            for (int k = 0; k < 12; k++) {
                rel[k] = g_ctl.eye_rel_inv[e][k];
            }
            float* view = o[e];
            float* vp = o[e] + 0x30 / 4;
            float* proj = o[e] + 0x70 / 4;
            Mul34(rel, mono, view);
            const float p[8] = {g_ctl.eye_proj[e][0], 0.0f, g_ctl.eye_proj[e][1], 0.0f,
                                0.0f, g_ctl.eye_proj[e][2], g_ctl.eye_proj[e][3], 0.0f};
            for (int k = 0; k < 8; k++) {
                proj[k] = p[k];
                proj[8 + k] = rows23[k];
            }
            MulProjView(proj, view, vp);
        }
        Emit(b, o[0], o[1], 0xb0 / 4);
    }
}

// --- the light system's per-view block (bound stage 0 slot 3, 0xe0): BetterVR's light items in TotK's form ---
// The light manager's per-frame update main+0x6822f0 writes its view block: slot 0 view*projection (memcpy 0x40 at
// main+0x6829f4: hook-table +0xa0, totkvr_light_copy, which keeps the block base), slot 1 view (+0x40), slot 2
// inverse view (+0x70), slot 3 its own tile parameters (+0xa0/+0xb0, not camera values), slot 4 {n, f-n} (+0xc0),
// {tan*aspect, -tan, tan*aspect*2*offX, tan*2*offY} (+0xd0, from the projection: 0x682bc0..0x682c40)
// = {1/p0, -1/p5, p2/p0, p6/p5}. Per eye: view, inverse view, view*projection, the +0xd0 terms.
#define MAX_LIGHT_BLOCKS 8
static float* volatile g_lightblk[MAX_LIGHT_BLOCKS];
static volatile uint32_t g_lightblk_count;
__attribute__((visibility("hidden"))) void* totkvr_light_copy(void* dst, const void* src, uint64_t size) {
    void* r = ((void* (*)(void*, const void*, uint64_t))(g_main + FN_MEMCPY))(dst, src, size);
    if (PortOn() && size == 0x40) {
        const uint32_t i = __atomic_fetch_add(&g_lightblk_count, 1, __ATOMIC_RELAXED);
        if (i < MAX_LIGHT_BLOCKS) {
            g_lightblk[i] = (float*)dst;
        }
    }
    return r;
}

static void PortLightBlocks(void) {
    uint32_t count = __atomic_exchange_n(&g_lightblk_count, 0, __ATOMIC_RELAXED);
    if (count > MAX_LIGHT_BLOCKS) {
        count = MAX_LIGHT_BLOCKS;
    }
    for (uint32_t i = 0; i < count; i++) {
        float* b = g_lightblk[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_lightblk[j] == b;
        }
        if (!b || dup) {
            continue;
        }
        float m[0xe0 / 4];
        for (int k = 0; k < 0xe0 / 4; k++) {
            m[k] = ((volatile float*)b)[k];
        }
        const float n = m[0xc0 / 4], f = n + m[0xc0 / 4 + 1];
        const float A = -(f + n) / (f - n), B = -2.0f * f * n / (f - n);
        float o[2][0xe0 / 4], rel[12];
        for (int e = 0; e < 2; e++) {
            for (int k = 0; k < 0xe0 / 4; k++) {
                o[e][k] = m[k];
            }
            for (int k = 0; k < 12; k++) {
                rel[k] = g_ctl.eye_rel_inv[e][k];
            }
            const float p0 = g_ctl.eye_proj[e][0], p2 = g_ctl.eye_proj[e][1], p5 = g_ctl.eye_proj[e][2], p6 = g_ctl.eye_proj[e][3];
            float* view = o[e] + 0x40 / 4;
            Mul34(rel, m + 0x40 / 4, view);
            Inverse34(view, o[e] + 0x70 / 4);
            const float proj[16] = {p0, 0.0f, p2, 0.0f, 0.0f, p5, p6, 0.0f, 0.0f, 0.0f, A, B, 0.0f, 0.0f, -1.0f, 0.0f};
            MulProjView(proj, view, o[e]);
            o[e][0xd0 / 4 + 0] = 1.0f / p0;
            o[e][0xd0 / 4 + 1] = -1.0f / p5;
            o[e][0xd0 / 4 + 2] = p2 / p0;
            o[e][0xd0 / 4 + 3] = p6 / p5;
        }
        Emit(b, o[0], o[1], 0xe0 / 4);
    }
}

static void PortCamera(void) {
    uint8_t* renderer = g_world_renderer;
    uint8_t* views = renderer ? *(uint8_t**)(renderer + RENDERER_VIEWS) : 0;
    if (!views || *(volatile uint32_t*)(renderer + 0x130) == 0) { // renderer+0x130 = view count
        return;
    }
    uint8_t* recs = *(uint8_t**)(views + VIEW_RECORDS);
    const uint32_t count = *(volatile uint32_t*)(views + VIEW_RECORD_COUNT);
    if (!recs) {
        return;
    }
    for (uint32_t i = 0; i < PORT_RECORDS && i < count; i++) {
        PortRecord(i, recs + i * RECORD_STRIDE);
    }
}

// the game's submit, through the module: the frame's per-eye values, then the right words first in the submit
__attribute__((visibility("hidden"))) void totkvr_submit(void* queue, int count, const uint64_t* handles) {
    void (*submit)(void*, int, const uint64_t*) = (void (*)(void*, int, const uint64_t*))g_submit_orig;
    if (!PortOn() || count <= 0 || count > 62) {
        submit(queue, count, handles);
        return;
    }
    while (__atomic_exchange_n(&g_submit_lock, 1, __ATOMIC_ACQUIRE)) {
    }
    const uint32_t frame = g_port_frame;
    g_run_count = 0;
    g_prologue_stamp++;
    if (g_cam_frame_done != frame) { // once per frame (each eye keeps its own previous-frame slots)
        g_cam_frame_done = frame;
        g_port_step = PORT_STEP_CAMERA;
        PortCamera();
    }
    g_port_step = PORT_STEP_PARTICLES;
    PortParticles();
    g_port_step = PORT_STEP_SHADOWS;
    PortShadows();
    g_port_step = PORT_STEP_VIEW;
    PortViewBlocks();
    g_port_step = PORT_STEP_HALF;
    PortHalfBlocks();
    g_port_step = PORT_STEP_DRAWCAM;
    PortDrawCamBlocks();
    PortMvBlocks();
    g_port_step = PORT_STEP_LIGHTBLOCKS;
    PortLightBlocks();
    g_port_step = PORT_STEP_INPLACE;
    PortInplaceBlocks();
    g_port_step = PORT_STEP_RING;
    PortRingBlocks();
    g_port_step = PORT_STEP_POINTLIGHTS;
    PortPointLights();
    PortCapsules();
    PortSpots();
    g_port_step = PORT_STEP_GLOOM;
    PortGloom();
    g_port_step = PORT_STEP_CAMPOS;
    PortCamPos();
    PortRainBoxes();
    g_port_step = PORT_STEP_RESEND;
    ResendPersist();
    uint64_t list[64];
    int n = 0;
    if (g_run_count && ProloguePrepare()) {
        void (*update)(void*, uint64_t, uint64_t, int64_t, uint64_t, const void*) =
            g_update_orig ? (void (*)(void*, uint64_t, uint64_t, int64_t, uint64_t, const void*))g_update_orig
                          : *(void (**)(void*, uint64_t, uint64_t, int64_t, uint64_t, const void*))(g_main + PFN_UPDATE_UNIFORM);
        const uint32_t slot = g_pro_slot++ % PROLOGUE_SLOTS;
        ((void (*)(void*, void*, int64_t, uint64_t))(*(uint64_t*)(g_main + PFN_CMD_ADD_COMMAND_MEMORY)))(
            g_pro_cmd, g_pro_pool, (int64_t)slot * PROLOGUE_CMD_SIZE, PROLOGUE_CMD_SIZE);
        ((void (*)(void*, void*, uint64_t))(*(uint64_t*)(g_main + PFN_CMD_ADD_CONTROL_MEMORY)))(
            g_pro_cmd, g_pro_ctrl[slot], PROLOGUE_CTRL_SIZE);
        ((void (*)(void*))(*(uint64_t*)(g_main + PFN_CMD_BEGIN)))(g_pro_cmd);
        const uint32_t begin[2] = {RIGHT_BEGIN_MAGIC, frame};
        update(g_pro_cmd, RIGHT_DUMMY_ADDR, RIGHT_DUMMY_SIZE, 0, sizeof(begin), begin);
        for (uint32_t r = 0; r < g_run_count; r++) {
            uint32_t payload[4 + RUN_WORDS];
            payload[0] = g_runs[r].magic;
            payload[1] = (uint32_t)g_runs[r].addr;
            payload[2] = (uint32_t)(g_runs[r].addr >> 32);
            payload[3] = g_runs[r].count;
            CopyWords(&payload[4], g_runs[r].words, g_runs[r].count);
            update(g_pro_cmd, RIGHT_DUMMY_ADDR, RIGHT_DUMMY_SIZE, 0, (4 + g_runs[r].count) * 4, payload);
        }
        list[n++] = ((uint64_t (*)(void*))(*(uint64_t*)(g_main + PFN_CMD_END)))(g_pro_cmd);
    }
    __atomic_store_n(&g_submit_lock, 0, __ATOMIC_RELEASE);
    for (int i = 0; i < count; i++) {
        list[n++] = handles[i];
    }
    submit(queue, n, list);
}


// --- the game's own uniform uploads: BetterVR updateRegisterUniforms.cpp (hook_setUniformNVNFull, bakedRegScan) ---
// BetterVR replaces agl::UniformLocation::setUniformNVN, the one function every register uniform goes through, and
// after each upload that holds the main camera's view, projection, inverse view, inverse projection or yaw frame
// (content gates bakedLooksLike*) puts the eye's values into the display list (IT_HLE_VIEW_ALU_CONST). TotK has no
// register uniforms; its counterpart is nvnCommandBufferUpdateUniformBuffer (pfn main+0x3a26ce0, called through that
// slot from 25 game sites), whose words go into the command buffer and land in the block when the GPU runs them
// (the write log finds no CPU writer for those blocks). The module puts its wrapper in that slot: an upload whose
// words hold one of those matrices is made with the left eye's values, and right after it the right eye's follow in
// the same command buffer as "TVRG" words at the block's GPU address (the emulator keeps them for the replay and
// drops right words wherever the game uploads again: totkvr_stereo.h RightErase).
#define RIGHT_GPU_MAGIC 0x47525654u // "TVRG"
#define BAKED_VIEW34 0
#define BAKED_PROJ44 1
#define BAKED_INVVIEW34 2
#define BAKED_INVPROJ44 3
#define BAKED_YAWVIEW34 4
#define BAKED_VIEWPROJ44 5 // TotK: blocks with only the camera's view*projection (as writeAllSlots slot 1)
#define BAKED_SCAN_BYTES 0x4000 // uploads scanned (larger ones are counted, dbg[52])
#define BAKED_LEFT_BYTES 0x800 // uploads remade with the left eye's values (on the caller's stack)
#define BAKED_MAX_FOUND 16
typedef void (*UpdateUniformFn)(void*, uint64_t, uint64_t, int64_t, uint64_t, const void*);

static float AbsF(float v) {
    return v < 0.0f ? -v : v;
}

// the middle camera of this frame: record 0's slot 0 / 2 as the game wrote them, or the stored middle values once
// the prologue has put the left eye's there
static int BakedRef(float* view, float* proj) {
    uint8_t* renderer = g_world_renderer;
    uint8_t* views = renderer ? *(uint8_t**)(renderer + RENDERER_VIEWS) : 0;
    uint8_t* recs = views ? *(uint8_t**)(views + VIEW_RECORDS) : 0;
    if (!recs || *(volatile uint32_t*)(views + VIEW_RECORD_COUNT) == 0) {
        return 0;
    }
    float* s0 = PortSlot(recs, 0);
    float* s2 = PortSlot(recs, 2);
    if (!s0 || !s2) {
        return 0;
    }
    int ours = g_prev[0][0].valid;
    for (int k = 0; k < 12; k++) {
        view[k] = ((volatile float*)s0)[k];
        if (((volatile uint32_t*)s0)[k] != ((const uint32_t*)g_prev[0][0].view)[k]) {
            ours = 0;
        }
    }
    if (ours) {
        if (!g_mono_proj_ok) {
            return 0;
        }
        CopyWords(view, g_mono[0], 12);
        CopyWords(proj, g_mono_proj, 16);
    } else {
        for (int k = 0; k < 16; k++) {
            proj[k] = ((volatile float*)s2)[k];
        }
    }
    return proj[0] != 0.0f && proj[5] != 0.0f;
}

// BetterVR bakedBuildYawFrame: the camera's inverse with only the yaw left
static void BakedYawFrame(const float* inv_view, float* out) {
    float bx = inv_view[2];
    float bz = inv_view[10];
    const float l = bx * bx + bz * bz;
    if (l > 0.0f) {
        float s; // the module has no libm
        __asm__("fsqrt %s0, %s1" : "=w"(s) : "w"(l));
        const float n = 1.0f / s;
        bx *= n;
        bz *= n;
    }
    out[0] = bz;   out[1] = 0.0f; out[2] = bx;   out[3] = inv_view[3];
    out[4] = 0.0f; out[5] = 1.0f; out[6] = 0.0f; out[7] = inv_view[7];
    out[8] = -bx;  out[9] = 0.0f; out[10] = bz;  out[11] = inv_view[11];
}

// BetterVR checks the view and projection bit for bit against the VFC the upload was made from; TotK's uploads are
// made from the camera parameter record, which can be a camera update apart from record 0 (0.3-0.6 units, measured
// 2026-11-20), so the view gets BetterVR's inverse-view tolerance (rotation, 1 unit).
static int BakedIsView(const float* p, const float* v) {
    static const int rot[9] = {0, 1, 2, 4, 5, 6, 8, 9, 10};
    for (int i = 0; i < 9; i++) {
        if (AbsF(p[rot[i]] - v[rot[i]]) > 1e-3f) {
            return 0;
        }
    }
    return AbsF(p[3] - v[3]) < 1.0f && AbsF(p[7] - v[7]) < 1.0f && AbsF(p[11] - v[11]) < 1.0f;
}

static int BakedIsProj(const float* p, const float* q) {
    for (int k = 0; k < 16; k++) {
        const float m = AbsF(q[k]) > 1.0f ? AbsF(q[k]) : 1.0f;
        if (AbsF(p[k] - q[k]) > 1e-5f * m) {
            return 0;
        }
    }
    return 1;
}

// BetterVR bakedLooksLikeInvMainView
static int BakedIsInvView(const float* rows, const float* inv_main) {
    const float n0 = rows[0] * rows[0] + rows[1] * rows[1] + rows[2] * rows[2];
    if (n0 < 0.98f || n0 > 1.02f) {
        return 0;
    }
    const float dot = rows[0] * inv_main[0] + rows[1] * inv_main[1] + rows[2] * inv_main[2];
    if (dot < 0.999f) {
        return 0;
    }
    return AbsF(rows[3] - inv_main[3]) < 1.0f && AbsF(rows[7] - inv_main[7]) < 1.0f &&
           AbsF(rows[11] - inv_main[11]) < 1.0f;
}

// BetterVR bakedLooksLikeYawFrame
static int BakedIsYaw(const float* rows, const float* inv_main) {
    if (AbsF(rows[5] - 1.0f) > 0.001f) {
        return 0;
    }
    if (AbsF(rows[1]) > 0.001f || AbsF(rows[4]) > 0.001f || AbsF(rows[6]) > 0.001f || AbsF(rows[9]) > 0.001f) {
        return 0;
    }
    if (AbsF(rows[0] - rows[10]) > 0.005f || AbsF(rows[2] + rows[8]) > 0.05f) {
        return 0;
    }
    const float n0 = rows[0] * rows[0] + rows[1] * rows[1] + rows[2] * rows[2];
    if (n0 < 0.90f || n0 > 1.10f) {
        return 0;
    }
    float expect[12];
    BakedYawFrame(inv_main, expect);
    for (int i = 0; i < 12; i += 4) {
        if (AbsF(rows[i] - expect[i]) > 1.2f || AbsF(rows[i + 2] - expect[i + 2]) > 1.2f ||
            AbsF(rows[i + 3] - expect[i + 3]) > 3.0f) {
            return 0;
        }
    }
    return 1;
}

// BetterVR bakedLooksLikeInvMainProj
static int BakedIsInvProj(const float* rows, const float* proj) {
    if (proj[0] <= 0.0f || proj[5] <= 0.0f || rows[0] <= 0.0f || rows[5] <= 0.0f) {
        return 0;
    }
    if (rows[1] != 0.0f || rows[4] != 0.0f) {
        return 0;
    }
    const float e0 = 1.0f / proj[0];
    if (AbsF(rows[0] - e0) > e0 * 0.01f) {
        return 0;
    }
    const float e5 = 1.0f / proj[5];
    return AbsF(rows[5] - e5) < e5 * 0.01f;
}

static const uint32_t g_baked_words[6] = {12, 16, 12, 16, 12, 16};

// view*projection: the view under it (the projection undone with the middle projection's rows) must pass the view gate
// and the depth rows must be the middle projection's (BetterVR's writeAllSlots writes view*proj per eye, slot 1)
static int BakedViewOfViewProj(const float* vp, const float* proj, float* view) {
    const float p0 = proj[0], p2 = proj[2], p5 = proj[5], p6 = proj[6], A = proj[10], B = proj[11];
    if (p0 == 0.0f || p5 == 0.0f || AbsF(proj[14] + 1.0f) > 1e-4f) {
        return 0;
    }
    for (int k = 0; k < 4; k++) {
        view[8 + k] = -vp[12 + k];
        view[0 + k] = (vp[0 + k] - p2 * view[8 + k]) / p0;
        view[4 + k] = (vp[4 + k] - p6 * view[8 + k]) / p5;
        const float want = A * view[8 + k] + (k == 3 ? B : 0.0f);
        if (AbsF(vp[8 + k] - want) > 1e-3f * (AbsF(want) > 1.0f ? AbsF(want) : 1.0f)) {
            return 0;
        }
    }
    return 1;
}

// the eye's version of a found matrix (BetterVR bakedBuildEyeValues; view-dependent ones from the matrix itself)
static int BakedEye(int kind, int eye, const float* p, const float* ref_view, const float* ref_proj, float* out) {
    float rel[12], v[12], iv[12];
    for (int k = 0; k < 12; k++) {
        rel[k] = g_ctl.eye_rel_inv[eye][k];
    }
    const float p0 = g_ctl.eye_proj[eye][0], p2 = g_ctl.eye_proj[eye][1];
    const float p5 = g_ctl.eye_proj[eye][2], p6 = g_ctl.eye_proj[eye][3];
    switch (kind) {
    case BAKED_VIEW34:
        Mul34(rel, p, out);
        return 1;
    case BAKED_INVVIEW34:
        if (!Inverse34(p, iv)) {
            return 0;
        }
        Mul34(rel, iv, v);
        return Inverse34(v, out);
    case BAKED_YAWVIEW34:
        Mul34(rel, ref_view, v);
        if (!Inverse34(v, iv)) {
            return 0;
        }
        BakedYawFrame(iv, out);
        return 1;
    case BAKED_PROJ44:
        CopyWords(out, p, 16);
        out[0] = p0; out[1] = 0.0f; out[2] = p2; out[3] = 0.0f;
        out[4] = 0.0f; out[5] = p5; out[6] = p6; out[7] = 0.0f;
        return 1;
    case BAKED_INVPROJ44: // BetterVR buildInvProj44, depth rows the block's own
        CopyWords(out, p, 16);
        out[0] = 1.0f / p0; out[1] = 0.0f; out[2] = 0.0f; out[3] = p2 / p0;
        out[4] = 0.0f; out[5] = 1.0f / p5; out[6] = 0.0f; out[7] = p6 / p5;
        return 1;
    case BAKED_VIEWPROJ44: {
        float pr[16];
        if (!BakedViewOfViewProj(p, ref_proj, iv)) {
            return 0;
        }
        Mul34(rel, iv, v);
        CopyWords(pr, ref_proj, 16);
        pr[0] = p0; pr[1] = 0.0f; pr[2] = p2; pr[3] = 0.0f;
        pr[4] = 0.0f; pr[5] = p5; pr[6] = p6; pr[7] = 0.0f;
        MulProjView(pr, v, out);
        return 1;
    }
    }
    return 0;
}

// BetterVR bakedRegScan: rows holding the main camera's view, projection, yaw frame, inverse view or inverse projection
static uint32_t BakedScan(const float* d, uint64_t size, const float* ref_view, const float* ref_proj, const float* ref_inv,
                          uint32_t* found_row, uint8_t* found_kind, uint64_t lr) {
    const uint32_t rows = (uint32_t)(size / 16);
    uint32_t found = 0;
    for (uint32_t r = 0; r < rows && found < BAKED_MAX_FOUND; r++) {
        const float* p = d + r * 4;
        const uint32_t rem = (rows - r) * 4;
        int kind = -1;
        if (rem >= 12 && BakedIsView(p, ref_view)) {
            kind = BAKED_VIEW34;
        } else if (rem >= 16 && BakedIsProj(p, ref_proj)) {
            kind = BAKED_PROJ44;
        } else if (rem >= 12 && BakedIsYaw(p, ref_inv)) {
            kind = BAKED_YAWVIEW34;
        } else if (rem >= 12 && BakedIsInvView(p, ref_inv)) {
            kind = BAKED_INVVIEW34;
        } else if (rem >= 16 && BakedIsInvProj(p, ref_proj)) {
            kind = BAKED_INVPROJ44;
        } else if (rem >= 16) {
            float v[12];
            if (BakedViewOfViewProj(p, ref_proj, v) && BakedIsView(v, ref_view)) {
                kind = BAKED_VIEWPROJ44;
            }
        }
        if (kind < 0) {
            continue;
        }
        found_row[found] = r;
        found_kind[found] = (uint8_t)kind;
        found++;
        r += g_baked_words[kind] / 4 - 1;
    }
    return found;
}

static void UpdateUniformInner(void* cmd, uint64_t buffer, uint64_t buffer_size, int64_t offset, uint64_t size,
                               const void* data);
// Copies of the captured slot-17 cascade matrices in a uniform upload of any size (the quarter-resolution shadow pass's
// 0x200 block {400, 224, ..} with the cascades at +0xa0 is part of a larger upload: frame dumps 2026-11-22, device
// 0x22516000, not GPU-written, no CPU write at its guest alias): after the game's upload, a 64-byte upload of the left
// eye's matrix at the same place, then the right eye's words for it (BetterVR recalcShadowUniforms on every
// DepthShadowProj matrix; the uploads' eye values follow the upload as in bakedFound).
#define S17_SCAN_BYTES 0x40000
static void S17UploadPatch(void* cmd, uint64_t buffer, uint64_t buffer_size, int64_t offset, uint64_t size,
                           const float* d) {
    const UpdateUniformFn orig = (UpdateUniformFn)g_update_orig;
    if (size < 64 || size > S17_SCAN_BYTES) {
        return;
    }
    const uint32_t rows = (uint32_t)(size / 16);
    uint32_t hits = 0;
    for (uint32_t r = 0; r + 4 <= rows && hits < 8; r++) {
        const float* p = d + r * 4;
        for (uint32_t k = 0; k < 4; k++) {
            if (AbsF(p[0] - g_s17_recent[k][0]) > 1e-3f || !S17Near(p, g_s17_recent[k])) {
                continue;
            }
            float c[2][12], rel[12], o[2][16];
            int ok = 1;
            for (int e = 0; e < 2 && ok; e++) {
                for (int q = 0; q < 12; q++) {
                    rel[q] = g_ctl.eye_rel_inv[e][q];
                }
                ok = Inverse34(rel, c[e]);
            }
            if (!ok) {
                return;
            }
            for (int e = 0; e < 2; e++) {
                const float* C = c[e];
                for (int row = 0; row < 4; row++) {
                    const float s0 = p[row * 4 + 0], s1 = p[row * 4 + 1], s2 = p[row * 4 + 2], s3 = p[row * 4 + 3];
                    o[e][row * 4 + 0] = s0 * C[0] + s1 * C[4] + s2 * C[8];
                    o[e][row * 4 + 1] = s0 * C[1] + s1 * C[5] + s2 * C[9];
                    o[e][row * 4 + 2] = s0 * C[2] + s1 * C[6] + s2 * C[10];
                    o[e][row * 4 + 3] = s0 * C[3] + s1 * C[7] + s2 * C[11] + s3;
                }
            }
            orig(cmd, buffer, buffer_size, offset + (int64_t)r * 16, 64, o[0]);
            const uint64_t at = buffer + (uint64_t)offset + r * 16ull;
            uint32_t payload[4 + 16];
            payload[0] = RIGHT_GPU_MAGIC;
            payload[1] = (uint32_t)at;
            payload[2] = (uint32_t)(at >> 32);
            payload[3] = 16;
            CopyWords(&payload[4], o[1], 16);
            orig(cmd, RIGHT_DUMMY_ADDR, RIGHT_DUMMY_SIZE, 0, (4 + 16) * 4, payload);
            hits++;
            r += 3;
            break;
        }
    }
}
__attribute__((visibility("hidden"))) void totkvr_update_uniform(void* cmd, uint64_t buffer, uint64_t buffer_size,
                                                                 int64_t offset, uint64_t size, const void* data) {
    UpdateUniformInner(cmd, buffer, buffer_size, offset, size, data);
    if (PortOn() && data && !(size & 3) && buffer != RIGHT_DUMMY_ADDR) {
        S17UploadPatch(cmd, buffer, buffer_size, offset, size, (const float*)data);
    }
}
static void UpdateUniformInner(void* cmd, uint64_t buffer, uint64_t buffer_size, int64_t offset, uint64_t size,
                               const void* data) {
    const UpdateUniformFn orig = (UpdateUniformFn)g_update_orig;
    if (!PortOn() || !data || size < 48 || (size & 3) || buffer == RIGHT_DUMMY_ADDR) {
        orig(cmd, buffer, buffer_size, offset, size, data);
        return;
    }
    if (size > BAKED_SCAN_BYTES) {
        orig(cmd, buffer, buffer_size, offset, size, data);
        return;
    }
    float ref_view[12], ref_proj[16], ref_inv[12];
    if (!BakedRef(ref_view, ref_proj) || !Inverse34(ref_view, ref_inv)) {
        orig(cmd, buffer, buffer_size, offset, size, data);
        return;
    }
    const float* d = (const float*)data;
    uint32_t found_row[BAKED_MAX_FOUND];
    uint8_t found_kind[BAKED_MAX_FOUND];
    const uint32_t found = BakedScan(d, size, ref_view, ref_proj, ref_inv, found_row, found_kind,
                                     (uint64_t)__builtin_return_address(0));
    // copies of the captured slot-17 cascade matrices (exact, vec4 rows): per eye as PortShadows (BetterVR
    // recalcShadowUniforms for every DepthShadowProj matrix), left in the remade upload, right as words after it
    uint32_t s17_row[4], s17_k[4], s17n = 0;
    if (0) { // replaced by S17UploadPatch (every upload size), 2026-11-22
        const uint32_t rows = (uint32_t)(size / 16);
        for (uint32_t r = 0; r + 4 <= rows && s17n < 4; r++) {
            for (uint32_t k = 0; k < 4; k++) {
                if (S17Near(d + r * 4, g_s17_recent[k])) {
                    s17_row[s17n] = r;
                    s17_k[s17n++] = k;
                    r += 3;
                    break;
                }
            }
        }
    }
    if (found == 0 && s17n == 0) {
        orig(cmd, buffer, buffer_size, offset, size, data);
        return;
    }
    if (size > BAKED_LEFT_BYTES) {
        orig(cmd, buffer, buffer_size, offset, size, data);
        return;
    }
    uint32_t left[BAKED_LEFT_BYTES / 4];
    uint32_t right[BAKED_MAX_FOUND][16];
    CopyWords(left, data, (uint32_t)(size / 4));
    uint32_t ok_mask = 0;
    for (uint32_t i = 0; i < found; i++) {
        const float* p = d + found_row[i] * 4;
        float l[16], rr[16];
        if (!BakedEye(found_kind[i], 0, p, ref_view, ref_proj, l) || !BakedEye(found_kind[i], 1, p, ref_view, ref_proj, rr)) {
            continue;
        }
        CopyWords(&left[found_row[i] * 4], l, g_baked_words[found_kind[i]]);
        CopyWords(right[i], rr, g_baked_words[found_kind[i]]);
        ok_mask |= 1u << i;
    }
    float s17_right[4][16];
    for (uint32_t i = 0; i < s17n; i++) {
        float c[2][12], rel[12];
        int ok = 1;
        for (int e = 0; e < 2 && ok; e++) {
            for (int k = 0; k < 12; k++) {
                rel[k] = g_ctl.eye_rel_inv[e][k];
            }
            ok = Inverse34(rel, c[e]);
        }
        if (!ok) {
            s17_row[i] = 0xFFFFFFFFu;
            continue;
        }
        float m[16];
        CopyWords(m, d + s17_row[i] * 4, 16); // the matrix the upload holds (BetterVR: the captured matrix itself)
        for (int e = 0; e < 2; e++) {
            const float* C = c[e];
            float* o = e ? s17_right[i] : (float*)&left[s17_row[i] * 4];
            for (int row = 0; row < 4; row++) {
                const float s0 = m[row * 4 + 0], s1 = m[row * 4 + 1], s2 = m[row * 4 + 2], s3 = m[row * 4 + 3];
                o[row * 4 + 0] = s0 * C[0] + s1 * C[4] + s2 * C[8];
                o[row * 4 + 1] = s0 * C[1] + s1 * C[5] + s2 * C[9];
                o[row * 4 + 2] = s0 * C[2] + s1 * C[6] + s2 * C[10];
                o[row * 4 + 3] = s0 * C[3] + s1 * C[7] + s2 * C[11] + s3;
            }
        }
    }
    orig(cmd, buffer, buffer_size, offset, size, left);
    for (uint32_t i = 0; i < s17n; i++) {
        if (s17_row[i] == 0xFFFFFFFFu) {
            continue;
        }
        const uint64_t at = buffer + (uint64_t)offset + s17_row[i] * 16ull;
        uint32_t payload[4 + 16];
        payload[0] = RIGHT_GPU_MAGIC;
        payload[1] = (uint32_t)at;
        payload[2] = (uint32_t)(at >> 32);
        payload[3] = 16;
        CopyWords(&payload[4], s17_right[i], 16);
        orig(cmd, RIGHT_DUMMY_ADDR, RIGHT_DUMMY_SIZE, 0, (4 + 16) * 4, payload);
    }
    for (uint32_t i = 0; i < found; i++) { // the eye's values follow the upload (BetterVR bakedFound)
        if (!(ok_mask & (1u << i))) {
            continue;
        }
        const uint32_t n = g_baked_words[found_kind[i]];
        const uint64_t at = buffer + (uint64_t)offset + found_row[i] * 16ull;
        uint32_t payload[4 + 16];
        payload[0] = RIGHT_GPU_MAGIC;
        payload[1] = (uint32_t)at;
        payload[2] = (uint32_t)(at >> 32);
        payload[3] = n;
        CopyWords(&payload[4], right[i], n);
        orig(cmd, RIGHT_DUMMY_ADDR, RIGHT_DUMMY_SIZE, 0, (4 + n) * 4, payload);
    }
}

#define GS_SCAN_WORDS (VFX_COPY_SIZE / 4)
// The structs are copied into the frame's own memory (0x100-aligned slots 0xd00 apart, new each frame): this frame's
// right words only, nothing kept for later prologues (BetterVR updateParticles, s_bufCount reset every frame)
static void GsPut(float* dst, const float* l, const float* r, uint32_t n) {
    AddRight(dst, r, n);
    Put(dst, l, n);
}
static int PortGridStruct(float* b) {
    float ref_view[12], ref_proj[16], ref_inv[12];
    static float w[GS_SCAN_WORDS]; // static: off the game thread's stack (one caller, the prologue)
    if (!BakedRef(ref_view, ref_proj) || !Inverse34(ref_view, ref_inv)) {
        return 0;
    }
    for (uint32_t k = 0; k < GS_SCAN_WORDS; k++) {
        w[k] = ((volatile float*)b)[k];
    }
    // the common header: +0x00 camera position, +0x10 view row 0 (the main camera's, a camera update apart at most)
    for (int r = 0; r < 3; r++) {
        if (AbsF(w[r] - ref_inv[r * 4 + 3]) > 1.0f || AbsF(w[4 + r] - ref_view[r]) > 1e-3f) {
            return 0;
        }
    }
    if (AbsF(w[7] - ref_view[3]) > 1.0f) {
        return 0;
    }
    uint32_t mask = 1; // TEMPORARY (dbg[14]): bit 0 header, 1+kind matrices, 7 columns, 8.. planes, 12.. corners
    float own_view[12], own_proj[16];
    int have_view = 0, have_proj = 0;
    uint32_t matrices = 0;
    // BetterVR bakedRegScan gates and per-eye values (BakedEye), at every 8 bytes: the struct is packed, not in vec4 rows
    for (uint32_t o = 12; o + 12 <= GS_SCAN_WORDS; o += 2) {
        const float* p = &w[o];
        const uint32_t rem = GS_SCAN_WORDS - o;
        int kind = -1;
        if (BakedIsView(p, ref_view)) {
            kind = BAKED_VIEW34;
        } else if (rem >= 16 && BakedIsProj(p, ref_proj)) {
            kind = BAKED_PROJ44;
        } else if (BakedIsYaw(p, ref_inv)) {
            kind = BAKED_YAWVIEW34;
        } else if (BakedIsInvView(p, ref_inv)) {
            kind = BAKED_INVVIEW34;
        } else if (rem >= 16 && BakedIsInvProj(p, ref_proj)) {
            kind = BAKED_INVPROJ44;
        } else if (rem >= 16) {
            float v[12];
            if (BakedViewOfViewProj(p, ref_proj, v) && BakedIsView(v, ref_view)) {
                kind = BAKED_VIEWPROJ44;
            }
        }
        if (kind < 0) {
            continue;
        }
        const uint32_t n = g_baked_words[kind];
        float l[16], r[16];
        if (BakedEye(kind, 0, p, ref_view, ref_proj, l) && BakedEye(kind, 1, p, ref_view, ref_proj, r)) {
            GsPut(b + o, l, r, n);
            matrices++;
            mask |= 2u << kind;
            if (kind == BAKED_VIEW34 && !have_view) {
                CopyWords(own_view, p, 12);
                have_view = 1;
            }
            if (kind == BAKED_PROJ44 && !have_proj) {
                CopyWords(own_proj, p, 16);
                have_proj = 1;
            }
        }
        o += n - 2;
    }
    const float* base = have_view ? own_view : ref_view;
    const float* bproj = have_proj ? own_proj : ref_proj;
    float ibase[12], ve[2][12], ive[2][12], pe[2][16];
    if (!Inverse34(base, ibase)) {
        return 0;
    }
    for (int e = 0; e < 2; e++) {
        float rel[12];
        for (int k = 0; k < 12; k++) {
            rel[k] = g_ctl.eye_rel_inv[e][k];
        }
        Mul34(rel, base, ve[e]);
        if (!Inverse34(ve[e], ive[e])) {
            return 0;
        }
        CopyWords(pe[e], bproj, 16);
        pe[e][0] = g_ctl.eye_proj[e][0];
        pe[e][2] = g_ctl.eye_proj[e][1];
        pe[e][5] = g_ctl.eye_proj[e][2];
        pe[e][6] = g_ctl.eye_proj[e][3];
    }
    float h[2][8];
    { // header: the eye's offset from the struct's camera added to the struct's own values
        for (int e = 0; e < 2; e++) {
            for (int r = 0; r < 3; r++) {
                h[e][r] = w[r] + (ive[e][r * 4 + 3] - ibase[r * 4 + 3]);
            }
            h[e][3] = w[3];
            for (int k = 0; k < 4; k++) {
                h[e][4 + k] = w[4 + k] + (ve[e][k] - base[k]);
            }
        }
        GsPut(b, h[0], h[1], 8);
        // the same two as columns ({pos.x, row0.x, ..}, {pos.y, row0.y, ..}, {pos.z, row0.z, ..}): exact copies only
        for (uint32_t o = 8; o + 10 <= GS_SCAN_WORDS; o++) {
            if (w[o] == w[0] && w[o + 4] == w[1] && w[o + 8] == w[2] && w[o + 1] == w[4] && w[o + 5] == w[5] &&
                w[o + 9] == w[6]) {
                float c[2][10];
                for (int e = 0; e < 2; e++) {
                    CopyWords(c[e], &w[o], 10);
                    for (int r = 0; r < 3; r++) {
                        c[e][r * 4] = h[e][r];
                        c[e][r * 4 + 1] = h[e][4 + r];
                    }
                }
                GsPut(b + o, c[0], c[1], 10);
                mask |= 1u << 7;
                o += 9;
            }
        }
    }
    // frustum planes and corners of the struct's camera (only with its own view: exact values)
    uint32_t planes = 0, corners = 0;
    if (have_view) {
        float vpm[16], plm[6][4], vp[2][16], pl[2][6][4];
        MulProjView(bproj, base, vpm);
        GsPlanes(vpm, plm);
        for (int e = 0; e < 2; e++) {
            MulProjView(pe[e], ve[e], vp[e]);
            GsPlanes(vp[e], pl[e]);
        }
        for (uint32_t o = 8; o + 4 <= GS_SCAN_WORDS; o++) {
            const float* s = &w[o];
            int hit = 0;
            for (int k = 0; k < 6 && !hit; k++) {
                for (int sg = 0; sg < 2 && !hit; sg++) {
                    const float m = sg ? -1.0f : 1.0f;
                    if (AbsF(s[0] - m * plm[k][0]) < 2e-3f && AbsF(s[1] - m * plm[k][1]) < 2e-3f &&
                        AbsF(s[2] - m * plm[k][2]) < 2e-3f && AbsF(s[3] - m * plm[k][3]) < 0.05f + 1e-5f * AbsF(s[3])) {
                        float l[4], r[4];
                        for (int c = 0; c < 4; c++) {
                            l[c] = m * pl[0][k][c];
                            r[c] = m * pl[1][k][c];
                        }
                        GsPut(b + o, l, r, 4);
                        planes++;
                        hit = 1;
                    }
                }
            }
            if (hit) {
                o += 3;
            }
        }
        const float A = bproj[10], B = bproj[11];
        const float nearz = AbsF(A - 1.0f) > 0.0f ? B / (A - 1.0f) : 0.0f;
        if (AbsF(nearz - 0.1f) < 1e-3f) { // the module's own near / far (projection hook); far not from A, B (precision)
            float crm[8][3], cr[2][8][3];
            GsCorners(ibase, bproj, 0.1f, 25000.0f, crm);
            for (int e = 0; e < 2; e++) {
                GsCorners(ive[e], pe[e], 0.1f, 25000.0f, cr[e]);
            }
            for (uint32_t o = 8; o + 3 <= GS_SCAN_WORDS; o++) {
                for (int k = 0; k < 8; k++) {
                    const float t = k < 4 ? 5e-3f : 0.5f;
                    if (AbsF(w[o] - crm[k][0]) < t && AbsF(w[o + 1] - crm[k][1]) < t && AbsF(w[o + 2] - crm[k][2]) < t) {
                        GsPut(b + o, cr[0][k], cr[1][k], 3);
                        corners++;
                        o += 2;
                        break;
                    }
                }
            }
        }
    }
    mask |= (planes > 15 ? 15 : planes) << 8 | (corners > 15 ? 15 : corners) << 12;
    (void)mask;
    (void)matrices;
    return 1;
}


// --- per-draw uniform data copied into the frame's command memory (main+0xee8e0) ---
// main+0xee8e0(ring, source, size) takes 0x100-aligned room from a ring in command memory, copies the words in and
// returns a uniform block object (memory at +0x18, as the camera block). Its 7 callers (gen_patch.py, hook-table +0xac)
// give draws their per-draw blocks this way; the census found one of them holding the camera's inverse view, mono in
// every frame (2026-11-20: a new 0x100-aligned address each frame, no CPU writer at a fixed address, not GPU-written).
// Same as the uploads above (BetterVR setUniformNVN): the copy is made from the left eye's version of the source, and
// the right eye's words for the copy go out with the next prologue (the ring is the frame's own, so nothing persists).
#define FN_RING_COPY 0xEE8E0ull
#define RING_SCAN_BYTES 0x40000
#define MAX_RING_WORDS 1024
typedef struct {
    float* dst;
    uint32_t count;
    float right[16];
} RingRight;
static RingRight g_ring_right[MAX_RING_WORDS];
static volatile uint32_t g_ring_right_n;

// the copy is the frame's own memory: it is scanned and given the left eye's values in place after the game's copy
static void RingScan(void* obj, uint64_t size, uint64_t lr) {
    if (!PortOn() || !obj || size < 48 || (size & 3)) {
        return;
    }
    if (size > RING_SCAN_BYTES) {
        return;
    }
    float* dst = *(float**)((uint8_t*)obj + 0x18);
    float ref_view[12], ref_proj[16], ref_inv[12];
    if (!dst || !BakedRef(ref_view, ref_proj) || !Inverse34(ref_view, ref_inv)) {
        return;
    }
    const uint32_t rows = (uint32_t)(size / 16);
    uint32_t any = 0;
    for (uint32_t r = 0; r < rows; r++) { // BetterVR bakedRegScan order and gates
        float* p = dst + r * 4;
        const uint32_t rem = (rows - r) * 4;
        int kind = -1;
        if (rem >= 12 && BakedIsView(p, ref_view)) {
            kind = BAKED_VIEW34;
        } else if (rem >= 16 && BakedIsProj(p, ref_proj)) {
            kind = BAKED_PROJ44;
        } else if (rem >= 12 && BakedIsYaw(p, ref_inv)) {
            kind = BAKED_YAWVIEW34;
        } else if (rem >= 12 && BakedIsInvView(p, ref_inv)) {
            kind = BAKED_INVVIEW34;
        } else if (rem >= 16 && BakedIsInvProj(p, ref_proj)) {
            kind = BAKED_INVPROJ44;
        } else if (rem >= 16) {
            float v[12];
            if (BakedViewOfViewProj(p, ref_proj, v) && BakedIsView(v, ref_view)) {
                kind = BAKED_VIEWPROJ44;
            }
        }
        if (kind < 0) {
            continue;
        }
        const uint32_t n = g_baked_words[kind];
        float l[16], rr[16];
        if (BakedEye(kind, 0, p, ref_view, ref_proj, l) && BakedEye(kind, 1, p, ref_view, ref_proj, rr)) {
            const uint32_t k = __atomic_fetch_add(&g_ring_right_n, 1, __ATOMIC_RELAXED);
            if (k >= MAX_RING_WORDS) {
                break;
            }
            RingRight* e = &g_ring_right[k];
            e->dst = p;
            e->count = n;
            CopyWords(e->right, rr, n);
            Put(p, l, n);
            any = 1;
        }
        r += n / 4 - 1;
    }
    // copies of the captured slot-17 cascade matrices (the quarter-resolution shadow pass's 0x200 block: {400, 224, ..},
    // cascades at +0xa0, the game's values; frame dump lookaround/fdump_cloud pass 79): per eye as PortShadows
    for (uint32_t r = 0; r + 4 <= rows; r++) {
        float* p = dst + r * 4;
        for (uint32_t k = 0; k < 4; k++) {
            float pm[16];
            for (int w = 0; w < 16; w++) {
                pm[w] = ((volatile float*)p)[w];
            }
            if (!S17Near(pm, g_s17_recent[k])) {
                continue;
            }
            float c[2][12], rel[12], o[2][16];
            int ok = 1;
            for (int e = 0; e < 2 && ok; e++) {
                for (int q = 0; q < 12; q++) {
                    rel[q] = g_ctl.eye_rel_inv[e][q];
                }
                ok = Inverse34(rel, c[e]);
            }
            if (!ok) {
                break;
            }
            const float* m = pm; // the matrix the copy holds
            for (int e = 0; e < 2; e++) {
                const float* C = c[e];
                for (int row = 0; row < 4; row++) {
                    const float s0 = m[row * 4 + 0], s1 = m[row * 4 + 1], s2 = m[row * 4 + 2], s3 = m[row * 4 + 3];
                    o[e][row * 4 + 0] = s0 * C[0] + s1 * C[4] + s2 * C[8];
                    o[e][row * 4 + 1] = s0 * C[1] + s1 * C[5] + s2 * C[9];
                    o[e][row * 4 + 2] = s0 * C[2] + s1 * C[6] + s2 * C[10];
                    o[e][row * 4 + 3] = s0 * C[3] + s1 * C[7] + s2 * C[11] + s3;
                }
            }
            const uint32_t q = __atomic_fetch_add(&g_ring_right_n, 1, __ATOMIC_RELAXED);
            if (q >= MAX_RING_WORDS) {
                return;
            }
            RingRight* e1 = &g_ring_right[q];
            e1->dst = p;
            e1->count = 16;
            CopyWords(e1->right, o[1], 16);
            Put(p, o[0], 16);
            r += 3;
            break;
        }
    }
}

__attribute__((visibility("hidden"))) void* totkvr_ring_copy(void* ring, const void* src, uint64_t size) {
    void* (*orig)(void*, const void*, uint64_t) = (void* (*)(void*, const void*, uint64_t))(g_main + FN_RING_COPY);
    void* obj = orig(ring, src, size);
    if (src) {
        RingScan(obj, size, (uint64_t)__builtin_return_address(0));
    }
    return obj;
}

// main+0x13ab90(out, source, size): the same ring and copy, the block object stored to *out; 63 callers (hook-table
// +0xb0), among them main+0xebb40's 0xe0-byte block whose +0x40 is the camera's inverse view (the census's last two
// mono bindings, stage 0 slot 4 0xb0 / stage 4 slot 3 0xe0; found 2026-11-20 with a 64 KiB write watch).
#define FN_RING_COPY_OUT 0x13AB90ull
// --- screen centre: BetterVR hook_ModifyPixelUniformBlockData (stereo_view.cpp, patch_CTRL_FixScreenChecks.asm) ---
// BotW: the 0x20-byte pixel block "used to test the screen position (normally centered) for the magnesis target";
// BetterVR sets its x, y to 0.5 - offsetX, 0.5 + offsetY of CalculateFOVAndOffset of the render FOV ("the center is
// on the opposite side of the projection offset"). TotK: main+0x76ac2c uploads one 0x20-byte block per screen-point
// query, {x, y (query +0x0c), query +0x14, 0, 1/width, 1/height, ...}; with Ultrahand out one of them is the centre
// (0.5, 0.5; found 2026-11-21, rig run lock1). The game renders with the combined FOV, whose CalculateFOVAndOffset
// offsets are comb[5], comb[6] (totkvr_proj_own), so the centre query moves to 0.5 - comb[5], 0.5 + comb[6]. The
// changed copy is what is uploaded; the game's query keeps its own values. Other query positions are left as they are.
#define CENTRE_BLOCK_RET 0x76AC30ull
static const void* CentreBlock(const void* src, uint64_t size, uint64_t lr, uint32_t tmp[8]) {
    if (!PortOn() || g_ctl.mono_view || !src || size != 0x20 || lr - g_main != CENTRE_BLOCK_RET) {
        return src; // BetterVR: not during menus and pictures
    }
    if (!(g_ctl.comb[0] > 0.0f) || !(g_ctl.comb[4] > 0.0f)) {
        return src;
    }
    const uint32_t* w = (const uint32_t*)src;
    if (w[0] != 0x3F000000u || w[1] != 0x3F000000u) {
        return src;
    }
    for (int k = 0; k < 8; k++) {
        tmp[k] = w[k];
    }
    float* f = (float*)tmp;
    f[0] = 0.5f - g_ctl.comb[5];
    f[1] = 0.5f + g_ctl.comb[6];
    return tmp;
}

static void GloomBoxCapture(float* dst, const float* src); // gloom box volumes (below, with PortGloom)
static int NearMainView(const float* v, const float* ref); // below
#define GLOOM_BOX_RET 0x11A054ull // return address of the box volume block's ring copy (main+0x11a050)
// The same function builds a second box volume block the same way (main+0x11aa40..0x11ab1c: +0x00 the model matrix,
// +0x30 inverse(M) * inverse(camera view), +0x60 parameters; 0x70 bytes, ring copy at main+0x11ab20). Bound as stage 4
// slot 5 size 0x70 with fragment shader 391af0f8 (three volumes on the cliff at the sky-island save, 2026-11-23: the
// block held the middle camera's inverse in both eyes and the gloom's pattern jumped between two states).
#define GLOOM_BOX2_RET 0x11AB24ull
// Decal volumes (camera audit 2026-11-22, night stable: 14 draws, vs 8928c0c0 + fs ac8507dc, stage 4 slot 3 size 0xd0):
// main+0xef6fc..0xef7d8 builds the block on its stack per decal: +0x00 the decal's matrix M (object +8), +0x30
// inverse(M) * the view record's inverse view = inverse(view * M) (inverse by main+0x450c84), +0x60 parameters,
// +0x70.. object data without the camera. The shaders rebuild the position the same way as the gloom volumes'
// (shader dump lookaround/shdump: the vertex shader passes the view ray -ndc * {1/p00, 1/p11}, words 28 / 29 of its
// camera block; the fragment shader takes z * ray and multiplies it by +0x30), so the same per-eye value applies:
// inverse(eye view * M) with the off-centre term (PortGloomBoxes).
#define DECAL_BOX_RET 0xEF7DCull // return address of the decal volume block's ring copy (main+0xef7d8)

__attribute__((visibility("hidden"))) void totkvr_ring_copy_out(void** out, const void* src, uint64_t size) {
    uint32_t centre[8];
    const void* up = CentreBlock(src, size, (uint64_t)__builtin_return_address(0), centre);
    ((void (*)(void**, const void*, uint64_t))(g_main + FN_RING_COPY_OUT))(out, up, size);
    if (out && src) {
        RingScan(*out, size, (uint64_t)__builtin_return_address(0));
        if (*out && ((size == 0x80 && (uint64_t)__builtin_return_address(0) - g_main == GLOOM_BOX_RET) ||
                     (size == 0x70 && (uint64_t)__builtin_return_address(0) - g_main == GLOOM_BOX2_RET) ||
                     (size == 0xD0 && (uint64_t)__builtin_return_address(0) - g_main == DECAL_BOX_RET))) {
            GloomBoxCapture(*(float**)((uint8_t*)*out + 0x18), (const float*)src);
        }
    }
}

static void PortRingBlocks(void) {
    uint32_t n = __atomic_exchange_n(&g_ring_right_n, 0, __ATOMIC_RELAXED);
    if (n > MAX_RING_WORDS) {
        n = MAX_RING_WORDS;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (g_ring_right[i].dst) {
            AddRight(g_ring_right[i].dst, g_ring_right[i].right, g_ring_right[i].count);
        }
    }
}

// --- point lights: BetterVR updateLightUniforms.cpp (hook_capturePointLightUBO / hook_recalcPointLightUniforms) ---
// BotW PointLightMgr::updateUBO stores per light: +0x40 world position, +0x50 view-space position, +0x60 projected
// centre {x, y, viewZ^2/r^2}; BetterVR rebuilds rows 5 and 6 per eye from the world position. TotK has the same block
// (census 2026-11-20: stage 4 slot 4, 0x80 bytes, +0x50 = middle view * +0x40, 100% mono): the light update at
// main+0x1ed2f..0x1ed30f8 fills it on the stack and stores it with main+0x1ecb380(block, memory, slot, staging, 0, 8 rows),
// TotK's setData. That call goes through hook-table +0xb8 (totkvr_plight_set), which keeps the block, the world position
// and the middle row 6.
#define FN_SET_DATA 0x1ECB380ull
// BetterVR MAX_LIGHT_BLOCKS is 48 ("usually ~10 per frame" in BotW); TotK's night stable with torches all around
// updates 121 blocks between two submits, 148 at most (counted 2026-11-23): with 48 the rest kept the middle values
#define MAX_PLIGHTS 256
typedef struct {
    float* dst; // the block's row 0 in memory
    float world[3];
    float mono6[3];
} PointLight;
static PointLight g_plight[MAX_PLIGHTS];
static volatile uint32_t g_plight_n;

// a point light block in memory (row 0 at dst): kept when row 5 is the middle view times row 4 (BetterVR's capture
// takes rows 4 and 6 from the staging; here the rows just stored)
#define PLIGHT_SET_RET 0x1ED30FCull   // return address of the light update's setData call (bl at main+0x1ed30f8)
#define PLIGHT_BLOCK_RET 0x2392Cull   // the light manager's in-place update (totkvr_plight_block)
// The light module's second 8-row writer (main+0x1ed22d8, setData at main+0x1ed26a0): read 2026-11-24, it builds the
// same rows at the same places - +0x40 the light's world position (object +0xe8), +0x50 view * that position (w 10.0),
// +0x60 the projected centre and z^2 / r^2 (w 20.0). BetterVR: "sub_38BB194, the glow point-light variant, has the same
// updateUBO as PointLightMgr" and is hooked like the first.
#define PLIGHT_TWIN_RET 0x1ED26A4ull
// The light module's 10-row writer at main+0x1eccc84 (setData at main+0x1ecd010, return 0x1ECD014) is a point light too
// (read 2026-11-25; the fire under the cooking pot at the user's fire save, the light buffer pass's fs 15f37cc2): staging
// at sp+0x20 - row 0 radius, 1/r^2, 20, flag | rows 1-2 world box | row 3 colour | row 4 world position (object +0xe8) |
// row 5 camera view * that position | row 6 its projected centre (x/z, y/z) and z^2/r^2 | row 7 light-system settings;
// rows 8-9 are not written. Only rows 5 and 6 come from the camera: the point light rows. It had been taken for a capsule
// light writer, so its block never got eye values (both eyes lit the ground around the fire from the middle camera).
#define PLIGHT_TEN_RET 0x1ECD014ull
static void PlightCapture(float* dst, uint64_t lr) {
    if (!PortOn() || !dst) {
        return;
    }
    float row[12];
    for (int k = 0; k < 12; k++) {
        row[k] = ((volatile float*)dst)[16 + k];
    }
    float ref_view[12], ref_proj[16];
    if (!BakedRef(ref_view, ref_proj)) {
        return;
    }
    const float wl = AbsF(row[0]) + AbsF(row[1]) + AbsF(row[2]);
    if (!(wl > 2.0f && wl < 1e6f)) {
        return;
    }
    // BetterVR hooks the point light update's own setData (PointLightMgr::updateUBO) and takes every block it stores:
    // no camera test, the eye values come from the world position. TotK's two writers of this block are known call
    // sites: the light update's setData at main+0x1ed30f8 and the light manager's in-place update (main+0x2392c).
    // A block from one of them IS a point light block. The content test (row 5 = reference view * row 4) is only how
    // a point light block is recognised among the OTHER setData calls. Applied to these two it failed whenever the
    // camera had moved since the reference: in a frame captured in the middle of a turn (lookaround/light3/TURN,
    // 2026-11-23, tools/rig/audit/lightlist.py) all 58 point lights had no right-eye version and held the middle
    // camera's position (left off by 0.0338 m = half the eye distance); standing, all 36 were exact.
    const uint64_t site = lr - g_main;
    const int known = site == PLIGHT_SET_RET || site == PLIGHT_BLOCK_RET || site == PLIGHT_TWIN_RET || site == PLIGHT_TEN_RET;
    if (!known) {
        // Another setData call (the light module has a second 8-row writer at main+0x1ed26a0; BetterVR hooks the "glow"
        // twin of the point light update the same way): a point light block when its rows fit the layout - row 6 =
        // (x / z, +-y / z, ..) of row 5, and row 5 as far from the eye as row 4 is from the camera (0.5 m). Neither
        // needs the camera's rotation, so a turn does not make the test fail (the test here before compared row 5
        // with the reference view * row 4 and failed whenever the camera had turned since the reference).
        const float x = row[4], y = row[5], z = row[6];
        float inv[12];
        int fits = z != 0.0f && Inverse34(ref_view, inv);
        if (fits) {
            const float qx = x / z, qy = y / z;
            fits = AbsF(row[8] - qx) <= 1e-3f * (1.0f + AbsF(qx)) &&
                   (AbsF(row[9] - qy) <= 1e-3f * (1.0f + AbsF(qy)) || AbsF(row[9] + qy) <= 1e-3f * (1.0f + AbsF(qy)));
        }
        if (fits) {
            const float dx = row[0] - inv[3], dy = row[1] - inv[7], dz = row[2] - inv[11];
            const float dw = __builtin_sqrtf(dx * dx + dy * dy + dz * dz), dv = __builtin_sqrtf(x * x + y * y + z * z);
            fits = AbsF(dw - dv) <= 0.5f + 1e-3f * dv;
        }
        if (!fits) {
            return;
        }
    }
    uint32_t have = __atomic_load_n(&g_plight_n, __ATOMIC_RELAXED);
    if (have > MAX_PLIGHTS) {
        have = MAX_PLIGHTS;
    }
    PointLight* e = 0;
    for (uint32_t j = 0; j < have && !e; j++) { // a block written again before the next submit keeps its one entry
        if (g_plight[j].dst == dst) {
            e = &g_plight[j];
        }
    }
    if (!e) {
        const uint32_t i = __atomic_fetch_add(&g_plight_n, 1, __ATOMIC_RELAXED);
        if (i >= MAX_PLIGHTS) {
            return;
        }
        e = &g_plight[i];
    }
    e->dst = dst;
    for (int k = 0; k < 3; k++) {
        e->world[k] = row[k];
        e->mono6[k] = row[8 + k];
    }
}

// --- shadow pre-pass: BetterVR hook_capturePrePassShadow (updateShadows.cpp; BotW: the ShadowPrePass builder 0x3B1BFD4,
// bl 0x3B1C1CC = setData of block slot 0 with 3 matrices at once) ---
// TotK: the ShadowPrePass code (name referenced at main+0x286bcd0) uploads per entry (0x15f0 bytes) slot 0 = 12 rows
// from entry+0x131c, the only setData call with slot 0 and 12 rows (main+0x286d26c, returns to 0x286d270), then slots 1-3.
// Same as BetterVR: the three 4x4 matrices of slot 0 go into the shadow matrix list and get M * C per eye (PortShadows,
// C = monoView * inverse(eyeView)), the same recalc as the camera record's slot 17. The stored rows must equal the
// source (4 words per row, BetterVR's wordsPerRow == 4 check).
#define PREPASS_SET_RET 0x286D270ull
static void PrePassCapture(float* dst, const float* src, uint32_t slot, uint32_t rows) {
    if (slot != 0 || rows != 12) {
        return;
    }
    for (int k = 0; k < 48; k++) {
        if (((volatile uint32_t*)dst)[k] != ((const uint32_t*)src)[k]) {
            return;
        }
    }
    for (int m = 0; m < 3; m++) {
        const uint32_t i = __atomic_fetch_add(&g_shadow_count, 1, __ATOMIC_RELAXED);
        if (i >= MAX_SHADOW_MATS) {
            return;
        }
        g_shadow[i].dst = dst + m * 16;
        CopyWords(g_shadow[i].m, src + m * 16, 16);
    }
}

// Copies of the captured slot-17 cascade matrices stored with setData (the quarter-resolution shadow pass's 0x200 block
// {400, 224, ..}: cascades at +0xa0): into the shadow list, per eye in PortShadows as slot 17. Returns 1 when any matched.
static int S17SetData(float* dst, const float* staging, uint32_t rows) {
    if ((rows & 3) != 0) {
        return 0;
    }
    int any = 0;
    for (uint32_t g = 0; g + 4 <= rows; g += 4) {
        for (uint32_t k = 0; k < 4; k++) {
            if (AbsF(staging[g * 4] - g_s17_recent[k][0]) > 1e-3f || !S17Near(staging + g * 4, g_s17_recent[k])) {
                continue;
            }
            const uint32_t i2 = __atomic_fetch_add(&g_shadow_count, 1, __ATOMIC_RELAXED);
            if (i2 < MAX_SHADOW_MATS) {
                g_shadow[i2].dst = dst + g * 4;
                CopyWords(g_shadow[i2].m, staging + g * 4, 16);
            }
            any = 1;
            break;
        }
    }
    return any;
}
// --- capsule lights: BetterVR updateLightUniforms.cpp (hook_captureCapsuleLightUBO; "like the bright core of a fire") ---
// TotK's block (0x120 bytes; bound stage 0 slot 4 size 0x120 and stage 4 slot 4 size 0x80, vs adeb543c / fs 7b8c813a in
// the light pass; decoded 2026-11-23 from lookaround/turnsamp/STILL pass 82, a 400 m pillar of light), every value in
// the view space of the camera the game built it with:
//   +0x00 end A (xyz) | +0x10 axis vector A -> B (xyz), w = its length squared | +0x30 radius r, 1 / r^2
//   +0x40 (Ax / Az, Ay / Az, Az^2 / r^2) | +0x50 the same for B = A + axis
//   +0xa0 projection * view * model of the cylinder (4 rows) | +0xe0 the same for the caps
// The first ten rows are stored by a 10-row setData (main+0x1ecbf68 or main+0x1ecd010), the two matrices by 4-row calls
// after it. No block had a right-eye version: both eyes drew the light from the middle camera. Per eye, as the model-view
// blocks: every view-space value is the eye's relative pose applied to the middle one (no reference camera is needed),
// the projected rows are rebuilt from it, and the matrices are the eye's projection * (rel * view * model).
// The block is only touched when its rows fit that layout exactly.
#define CAPSULE_SET_RET_A 0x1ECBF6Cull
// (main+0x1ecd010, once listed here as the second capsule writer, stores point light blocks: PLIGHT_TEN_RET)
#define MAX_CAPSULES 32
static float* volatile g_capsule[MAX_CAPSULES];
static volatile uint32_t g_capsule_n;
static void CapsuleCapture(float* dst) {
    const uint32_t i = __atomic_fetch_add(&g_capsule_n, 1, __ATOMIC_RELAXED);
    if (i < MAX_CAPSULES) {
        g_capsule[i] = dst;
    }
}
static int CapsuleRowFits(const float* row, const float* p, float r) {
    if (p[2] == 0.0f || r <= 0.0f) {
        return 0;
    }
    const float qx = p[0] / p[2], qy = p[1] / p[2], qz = p[2] * p[2] / (r * r);
    return AbsF(row[0] - qx) <= 1e-3f * (1.0f + AbsF(qx)) && AbsF(row[1] - qy) <= 1e-3f * (1.0f + AbsF(qy)) &&
           AbsF(row[2] - qz) <= 1e-3f * (1.0f + AbsF(qz));
}
static void PortCapsules(void) {
    uint32_t n = __atomic_exchange_n(&g_capsule_n, 0, __ATOMIC_RELAXED);
    if (n > MAX_CAPSULES) {
        n = MAX_CAPSULES;
    }
    float ref_view[12], P[16];
    if (n == 0 || !BakedRef(ref_view, P) || P[0] == 0.0f || P[5] == 0.0f) {
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        float* dst = g_capsule[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_capsule[j] == dst;
        }
        if (!dst || dup) {
            continue;
        }
        float m[72];
        for (int k = 0; k < 72; k++) {
            m[k] = ((volatile float*)dst)[k];
        }
        const float* A = m;
        const float B[3] = {m[0] + m[4], m[1] + m[5], m[2] + m[6]};
        const float r = m[12];
        int fits = CapsuleRowFits(m + 16, A, r) && CapsuleRowFits(m + 20, B, r);
        for (int q = 0; q < 2 && fits; q++) { // the two matrices: clip z row = -P[10] * (the w row) in xyz
            const float* c = m + 40 + q * 16;
            for (int k = 0; k < 3; k++) {
                fits &= AbsF(c[8 + k] + P[10] * c[12 + k]) <= 1e-3f * (1.0f + AbsF(c[12 + k]));
            }
        }
        if (!fits) {
            continue;
        }
        float rows[2][4][3], mvp[2][2][16];
        for (int e = 0; e < 2; e++) {
            float rel[12];
            for (int k = 0; k < 12; k++) {
                rel[k] = g_ctl.eye_rel_inv[e][k];
            }
            float a[3], ax[3], b[3];
            for (int k = 0; k < 3; k++) {
                a[k] = rel[k * 4] * A[0] + rel[k * 4 + 1] * A[1] + rel[k * 4 + 2] * A[2] + rel[k * 4 + 3];
                ax[k] = rel[k * 4] * m[4] + rel[k * 4 + 1] * m[5] + rel[k * 4 + 2] * m[6];
            }
            for (int k = 0; k < 3; k++) {
                b[k] = a[k] + ax[k];
                rows[e][0][k] = a[k];
                rows[e][1][k] = ax[k];
            }
            if (a[2] == 0.0f || b[2] == 0.0f) {
                fits = 0;
                break;
            }
            rows[e][2][0] = a[0] / a[2];
            rows[e][2][1] = a[1] / a[2];
            rows[e][2][2] = a[2] * a[2] / (r * r);
            rows[e][3][0] = b[0] / b[2];
            rows[e][3][1] = b[1] / b[2];
            rows[e][3][2] = b[2] * b[2] / (r * r);
            const float p0 = g_ctl.eye_proj[e][0], p2 = g_ctl.eye_proj[e][1], p5 = g_ctl.eye_proj[e][2], p6 = g_ctl.eye_proj[e][3];
            for (int q = 0; q < 2; q++) {
                const float* c = m + 40 + q * 16;
                float vm[12], ev[12];
                for (int k = 0; k < 4; k++) { // view * model of the middle camera: the game's projection taken off
                    vm[8 + k] = -c[12 + k];
                    vm[k] = (c[k] - P[2] * vm[8 + k]) / P[0];
                    vm[4 + k] = (c[4 + k] - P[6] * vm[8 + k]) / P[5];
                }
                Mul34(rel, vm, ev);
                float* o = mvp[e][q];
                for (int k = 0; k < 4; k++) {
                    o[k] = p0 * ev[k] + p2 * ev[8 + k];
                    o[4 + k] = p5 * ev[4 + k] + p6 * ev[8 + k];
                    o[8 + k] = P[10] * ev[8 + k] + (k == 3 ? P[11] : 0.0f);
                    o[12 + k] = -ev[8 + k];
                }
            }
        }
        if (!fits) {
            continue;
        }
        Emit(dst + 0, rows[0][0], rows[1][0], 3);
        Emit(dst + 4, rows[0][1], rows[1][1], 3);
        Emit(dst + 16, rows[0][2], rows[1][2], 3);
        Emit(dst + 20, rows[0][3], rows[1][3], 3);
        Emit(dst + 40, mvp[0][0], mvp[1][0], 16);
        Emit(dst + 56, mvp[0][1], mvp[1][1], 16);
    }
}

// --- cone (spot) lights: BetterVR updateLightUniforms.cpp (hook_captureSpotLightUBO / RecalcSpotLightUniforms: the
// light's projection * view * model, its view-space position and its view-space direction, per eye) ---
// TotK has two cone writers in the light module (read 2026-11-24; both take tanf / cosf of the light's angle and the
// camera's projection from main+0xc4710). x0 = the light, x1 = the view context ([x1] the view rows at +8); the light's
// block object is light+0x60, its world position light+0xe8, its direction light+0xf4.
//   main+0x1ed1498: slot 0 = projection * view * model (4 rows, setData at 0x1ed1b10); slot 1 by single rows
//     (main+0x7a7d9c): row 2 = view * (position - direction * length), the cone's tip; row 3 = the view-space direction;
//     row 5 = view * position; rows 0, 1, 4, 6, 7, 8 hold no camera value (sizes, colour, angle terms).
//   main+0x1ede4fc: slot 0 the same matrix (setData at 0x1edeb40); slot 1 row 2 = view * position, row 3 = the
//     view-space direction; rows 0 and 5 hold no camera value.
// Both end with the block's finish call (bl main+0xc564d0 at 0x1ed1cb8 / 0x1edec24), which goes through hook-table
// +0xe0: every row is stored by then, so the middle camera's values are taken there. Per eye as the capsule and
// model-view blocks: the eye's relative pose applied to the middle values, the matrix rebuilt with the eye's projection.
// A block is left alone when its matrix was not built with the frame's projection or its light is not as far from the
// frame's camera as its view-space position says (BetterVR's spot hook has the same kind of test against the record
// camera: drift > 0.01 -> not taken; here by distance, which a turn of the camera does not change).
#define FN_BLOCK_DONE 0xC564D0ull
#define CONE1_DONE_RET 0x1ED1CBCull
#define CONE2_DONE_RET 0x1EDEC28ull
#define MAX_SPOTS 32
typedef struct {
    float* s0; // slot 0 in the block's memory
    float* s1; // slot 1
    uint32_t kind;
    float mvp[16];
    float row[6][4];
    float world[3];
} SpotLight;
static SpotLight g_spot[MAX_SPOTS];
static volatile uint32_t g_spot_n;
// where a slot of a block object starts in its memory (as main+0x7a7d9c / 0x1ecb380 work it out); only 4-word rows
static int BlockSlot(const uint8_t* block, uint32_t slot, float** out) {
    const uint8_t* table = *(uint8_t* const*)(block + 0x10);
    table = table ? *(const uint8_t* const*)table : 0;
    uint8_t* mem = *(uint8_t* const*)(block + 0x18);
    if (!table || !mem) {
        return 0;
    }
    const uint8_t* ent = table + slot * 12;
    const uint8_t words = *(const uint8_t*)(g_main + SLOT_ROW_TABLE + ent[0xa] * 4 + ((block[0x4b] & 8) ? 3 : 2));
    if (words != 4) {
        return 0;
    }
    *out = (float*)(mem + *(const uint32_t*)(ent + 4));
    return 1;
}
__attribute__((visibility("hidden"))) uint64_t totkvr_spot_done(uint8_t* block, uint32_t index) {
    const uint64_t r = ((uint64_t (*)(uint8_t*, uint32_t))(g_main + FN_BLOCK_DONE))(block, index);
    if (!PortOn() || !block) {
        return r;
    }
    const uint64_t site = (uint64_t)__builtin_return_address(0) - g_main;
    const uint32_t kind = site == CONE1_DONE_RET ? 1 : site == CONE2_DONE_RET ? 2 : 0;
    float *s0, *s1;
    if (!kind || !BlockSlot(block, 0, &s0) || !BlockSlot(block, 1, &s1)) {
        return r;
    }
    const uint32_t i = __atomic_fetch_add(&g_spot_n, 1, __ATOMIC_RELAXED);
    if (i < MAX_SPOTS) {
        SpotLight* e = &g_spot[i];
        e->s0 = s0;
        e->s1 = s1;
        e->kind = kind;
        for (int k = 0; k < 16; k++) {
            e->mvp[k] = ((volatile float*)s0)[k];
        }
        for (int k = 0; k < 24; k++) {
            e->row[k / 4][k % 4] = ((volatile float*)s1)[k];
        }
        for (int k = 0; k < 3; k++) {
            e->world[k] = ((const volatile float*)(block + 0x88))[k]; // light + 0xe8
        }
    }
    return r;
}
static void PortSpots(void) {
    uint32_t n = __atomic_exchange_n(&g_spot_n, 0, __ATOMIC_RELAXED);
    if (n > MAX_SPOTS) {
        n = MAX_SPOTS;
    }
    float ref_view[12], inv[12], P[16];
    if (n == 0 || !BakedRef(ref_view, P) || P[0] == 0.0f || P[5] == 0.0f || !Inverse34(ref_view, inv)) {
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        const SpotLight* e = &g_spot[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_spot[j].s0 == e->s0;
        }
        if (!e->s0 || dup) {
            continue;
        }
        const float* c = e->mvp;
        const float* pos = e->kind == 1 ? e->row[5] : e->row[2]; // view * the light's position
        const float* dir = e->row[3];
        int fits = 1;
        for (int k = 0; k < 3; k++) { // clip z row = -P[10] * (the w row) in xyz: built with the frame's projection
            fits &= AbsF(c[8 + k] + P[10] * c[12 + k]) <= 1e-3f * (1.0f + AbsF(c[12 + k]));
        }
        {
            const float dx = e->world[0] - inv[3], dy = e->world[1] - inv[7], dz = e->world[2] - inv[11];
            const float dw = __builtin_sqrtf(dx * dx + dy * dy + dz * dz);
            const float dv = __builtin_sqrtf(pos[0] * pos[0] + pos[1] * pos[1] + pos[2] * pos[2]);
            const float dl = dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2];
            fits &= AbsF(dw - dv) <= 0.5f + 1e-3f * dv && dl > 0.98f && dl < 1.02f;
        }
        if (!fits) {
            continue;
        }
        float vm[12], mvp[2][16], tip[2][3], d[2][3], p[2][3];
        for (int k = 0; k < 4; k++) { // view * model of the middle camera: the game's projection taken off
            vm[8 + k] = -c[12 + k];
            vm[k] = (c[k] - P[2] * vm[8 + k]) / P[0];
            vm[4 + k] = (c[4 + k] - P[6] * vm[8 + k]) / P[5];
        }
        for (int eye = 0; eye < 2; eye++) {
            float rel[12], ev[12];
            for (int k = 0; k < 12; k++) {
                rel[k] = g_ctl.eye_rel_inv[eye][k];
            }
            Mul34(rel, vm, ev);
            const float p0 = g_ctl.eye_proj[eye][0], p2 = g_ctl.eye_proj[eye][1], p5 = g_ctl.eye_proj[eye][2],
                        p6 = g_ctl.eye_proj[eye][3];
            float* o = mvp[eye];
            for (int k = 0; k < 4; k++) {
                o[k] = p0 * ev[k] + p2 * ev[8 + k];
                o[4 + k] = p5 * ev[4 + k] + p6 * ev[8 + k];
                o[8 + k] = P[10] * ev[8 + k] + (k == 3 ? P[11] : 0.0f);
                o[12 + k] = -ev[8 + k];
            }
            const float* a = e->row[2];
            const float* b = e->row[5];
            for (int k = 0; k < 3; k++) {
                tip[eye][k] = rel[k * 4] * a[0] + rel[k * 4 + 1] * a[1] + rel[k * 4 + 2] * a[2] + rel[k * 4 + 3];
                d[eye][k] = rel[k * 4] * dir[0] + rel[k * 4 + 1] * dir[1] + rel[k * 4 + 2] * dir[2];
                p[eye][k] = rel[k * 4] * b[0] + rel[k * 4 + 1] * b[1] + rel[k * 4 + 2] * b[2] + rel[k * 4 + 3];
            }
        }
        Emit(e->s0, mvp[0], mvp[1], 16);
        Emit(e->s1 + 8, tip[0], tip[1], 3);  // row 2: a view-space point (the tip / the position)
        Emit(e->s1 + 12, d[0], d[1], 3);     // row 3: the view-space direction
        if (e->kind == 1) {
            Emit(e->s1 + 20, p[0], p[1], 3); // row 5: view * position
        }
    }
}

__attribute__((visibility("hidden"))) void totkvr_plight_set(void* block, uint8_t* mem, uint32_t slot, const float* staging,
                                                             uint32_t w4, uint32_t rows) {
    ((void (*)(void*, uint8_t*, uint32_t, const float*, uint32_t, uint32_t))(g_main + FN_SET_DATA))(block, mem, slot, staging,
                                                                                                    w4, rows);
    if (!PortOn() || !block || !mem || !staging || rows < 4) {
        return;
    }
    const uint8_t* table = *(uint8_t**)((uint8_t*)block + 0x10);
    table = table ? *(const uint8_t**)table : 0;
    if (!table) {
        return;
    }
    float* dst = (float*)(mem + *(const uint32_t*)(table + slot * 12 + 4));
    if (rows < 7) { // only slot-17 copies below (point lights and the pre-pass upload 7 rows or more)
        S17SetData(dst, staging, rows);
        return;
    }
    if (S17SetData(dst, staging, rows)) {
        return;
    }
    if ((uint64_t)__builtin_return_address(0) - g_main == PREPASS_SET_RET) {
        PrePassCapture(dst, staging, slot, rows);
        return;
    }
    {
        const uint64_t site = (uint64_t)__builtin_return_address(0) - g_main;
        if (rows == 10 && site == CAPSULE_SET_RET_A) { // (main+0x1ecd010's blocks are point lights: PLIGHT_TEN_RET)
            CapsuleCapture(dst);
            return;
        }
    }
    for (int k = 0; k < 12; k++) { // the stored rows must be the staging's (4 words per row)
        if (((volatile uint32_t*)dst)[16 + k] != ((const uint32_t*)staging)[16 + k]) {
            return;
        }
    }
    PlightCapture(dst, (uint64_t)__builtin_return_address(0));
}

// the light manager's per-light update (main+0x2348c) stores the same rows straight into the block's memory
// (main+0x23890..0x23928, x10); hooks.S totkvr_plight2_tramp (main+0x2392c) passes x10 (found 2026-11-20 with a write
// watch on a census-mono light block: stage 4 slot 4 0x80, +0x50 = middle view * +0x40)
__attribute__((visibility("hidden"))) void totkvr_plight_block(float* dst) {
    PlightCapture(dst, g_main + 0x2392Cull);
}

#ifndef PORT_POINT_LIGHTS
#define PORT_POINT_LIGHTS 1
#endif
static void PortPointLights(void) {
    uint32_t n = __atomic_exchange_n(&g_plight_n, 0, __ATOMIC_RELAXED);
    if (!PORT_POINT_LIGHTS) {
        return;
    }
    if (n > MAX_PLIGHTS) {
        n = MAX_PLIGHTS;
    }
    float mono_view[12], ref_proj[16];
    if (n == 0 || !BakedRef(mono_view, ref_proj)) {
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        const PointLight* e = &g_plight[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_plight[j].dst == e->dst;
        }
        if (!e->dst || dup) {
            continue;
        }
        float m[3], out5[2][3], out6[2][3];
        for (int k = 0; k < 3; k++) {
            m[k] = mono_view[k * 4] * e->world[0] + mono_view[k * 4 + 1] * e->world[1] + mono_view[k * 4 + 2] * e->world[2] +
                   mono_view[k * 4 + 3];
        }
        int ok6 = m[2] != 0.0f;
        for (int eye = 0; eye < 2; eye++) {
            float rel[12], ev[12], v[3];
            for (int k = 0; k < 12; k++) {
                rel[k] = g_ctl.eye_rel_inv[eye][k];
            }
            Mul34(rel, mono_view, ev);
            for (int k = 0; k < 3; k++) {
                v[k] = ev[k * 4] * e->world[0] + ev[k * 4 + 1] * e->world[1] + ev[k * 4 + 2] * e->world[2] + ev[k * 4 + 3];
                out5[eye][k] = v[k]; // row 5: view-space position
            }
            if (v[2] == 0.0f) {
                ok6 = 0;
                continue;
            }
            // row 6 as a difference on top of the middle values (BetterVR, sign of y from the middle row)
            const float ray_my = m[1] / m[2];
            const float dpos = AbsF(e->mono6[1] - ray_my), dneg = AbsF(e->mono6[1] + ray_my);
            const float sy = dpos <= dneg ? 1.0f : -1.0f;
            out6[eye][0] = e->mono6[0] + (v[0] / v[2] - m[0] / m[2]);
            out6[eye][1] = e->mono6[1] + sy * (v[1] / v[2] - ray_my);
            out6[eye][2] = e->mono6[2] * (v[2] * v[2]) / (m[2] * m[2]);
        }
        Emit(e->dst + 20, out5[0], out5[1], 3);
        if (ok6) {
            Emit(e->dst + 24, out6[0], out6[1], 3);
        }
    }
}

// --- gloom volumes: BetterVR's point light rule (hook_recalcPointLightUniforms) for TotK's gloom ---
// The gloom mask pass (800x448, one draw per gloom volume, 13 at the gloom save) binds a 0x50-byte block per volume
// that main+0x119550 builds straight into the uniform ring (main+0x1198e8..0x119910, x12 = block): +0x00 the volume's
// world matrix (3 rows), +0x30 its centre in view space = camera view (camera object +0x118) * world position (+0x0c,
// +0x1c, +0x2c), +0x3c radius, +0x40 parameters (frame dump fdump_gloom and 64 KiB write watch, 2026-11-22). As
// BetterVR rebuilds a point light's view-space position per eye from its world position, +0x30 gets each eye's view
// times the world position. hooks.S totkvr_gloom_tramp (main+0x119914, after the stores) keeps the block when +0x30 is
// the middle view's (the main camera only, as PlightCapture).
#define MAX_GLOOM 64
typedef struct {
    float* dst;
    float world[3];
} GloomVolume;
static GloomVolume g_gloom[MAX_GLOOM];
static volatile uint32_t g_gloom_n;
// 1 when the 3x4 view `v` is the main camera's of this frame or the frame before: its camera within 0.5 m of the
// reference view's and turned by less than 20 degrees from it (other cameras - cube faces, shadow, map - are not).
static int NearMainView(const float* v, const float* ref) {
    float pv[3], pr[3], tr = 0.0f;
    for (int k = 0; k < 3; k++) { // camera position = -R^T t
        pv[k] = -(v[k] * v[3] + v[4 + k] * v[7] + v[8 + k] * v[11]);
        pr[k] = -(ref[k] * ref[3] + ref[4 + k] * ref[7] + ref[8 + k] * ref[11]);
        tr += v[k * 4] * ref[k * 4] + v[k * 4 + 1] * ref[k * 4 + 1] + v[k * 4 + 2] * ref[k * 4 + 2];
    }
    const float d2 = (pv[0] - pr[0]) * (pv[0] - pr[0]) + (pv[1] - pr[1]) * (pv[1] - pr[1]) + (pv[2] - pr[2]) * (pv[2] - pr[2]);
    return d2 < 0.25f && tr > 2.879f; // trace(R Rref^T) = 1 + 2 cos(angle)
}

__attribute__((visibility("hidden"))) void totkvr_gloom_block(float* dst, const uint8_t* ctx) {
    if (!PortOn() || !dst) {
        return;
    }
    float w[16];
    for (int k = 0; k < 16; k++) {
        w[k] = ((volatile float*)dst)[k];
    }
    const float world[3] = {w[3], w[7], w[11]};
    float ref_view[12], ref_proj[16];
    if (!BakedRef(ref_view, ref_proj)) {
        return;
    }
    // The main camera only. The builder took its view from the object at [ctx+0x20] (+0x118, 3 rows): when that view
    // gives the stored centre, the camera itself is compared with the reference. Comparing the stored centre with the
    // reference view (as before 2026-11-23) left far volumes out whenever the head had moved: the reference is the
    // frame before's until the game rewrites the record's block, the volumes kept the middle values in those frames
    // and the gloom's pattern jumped (13-30 % of 9 volumes rejected per frame at the sky-island cliff).
    const uint8_t* cam = ctx && ((uint64_t)ctx & 7) == 0 ? *(const uint8_t* const*)(ctx + 0x20) : 0;
    int by_camera = 0;
    if (cam && ((uint64_t)cam & 3) == 0) {
        float bv[12];
        for (int k = 0; k < 12; k++) {
            bv[k] = ((const volatile float*)(cam + 0x118))[k];
        }
        int own = 1; // the stored centre is this view's
        for (int k = 0; k < 3 && own; k++) {
            const float v = bv[k * 4] * world[0] + bv[k * 4 + 1] * world[1] + bv[k * 4 + 2] * world[2] + bv[k * 4 + 3];
            own = AbsF(w[12 + k] - v) <= 1e-3f + 1e-5f * AbsF(v);
        }
        if (own) {
            if (!NearMainView(bv, ref_view)) {
                return;
            }
            by_camera = 1;
        }
    }
    if (!by_camera) {
        for (int k = 0; k < 3; k++) {
            const float v = ref_view[k * 4] * world[0] + ref_view[k * 4 + 1] * world[1] + ref_view[k * 4 + 2] * world[2] +
                            ref_view[k * 4 + 3];
            if (AbsF(w[12 + k] - v) > 0.05f + 1e-3f * AbsF(v)) {
                return;
            }
        }
    }
    const uint32_t i = __atomic_fetch_add(&g_gloom_n, 1, __ATOMIC_RELAXED);
    if (i >= MAX_GLOOM) {
        return;
    }
    g_gloom[i].dst = dst;
    for (int k = 0; k < 3; k++) {
        g_gloom[i].world[k] = world[k];
    }
}

// Box-shaped gloom volumes (the large one over the chasm at the gloom save; fragment shader a265ec0a): the same
// function builds a 0x80-byte block on its stack (main+0x119f0c..0x11a04c) and hands it to the ring copy at
// main+0x11a050: +0x00 the volume model matrix M (from x20), +0x30 inverse(M) * inverse(camera view) =
// inverse(view * M) (both inverses by main+0x450c84), +0x60 parameters. This is the malice volume of BetterVR
// (updateLightUniforms.cpp hook_captureLightProxyMVP at the renderer setData call, RecalcGrudgeUniforms): per eye
// inverse(eye view * M) from the model matrix, and "the malice shader expects a centered projection, so the eye's
// off-center part goes into the inverse view instead": inverse[r][2] -= inverse[r][0] * p02/p00 + inverse[r][1] *
// p12/p11. The gloom shaders of TotK are the same case (frame dump fdump_gloom_sh, vs 3428bf13): the vertex shader
// passes the view ray as -ndc * {1/p00, 1/p11} (camera block +0xa0) and the fragment shaders rebuild the position as
// z * ray, i.e. x' = x + (p02/p00) z, y' = y + (p12/p11) z, then test it against the volume. The centre of a sphere
// volume (+0x30 of the 0x50 block) is moved into the same space: x += (p02/p00) z, y += (p12/p11) z.
// Captured at the block's own ring copy (totkvr_ring_copy_out, return address main+0x11a054) when +0x30 is the middle
// view's (the main camera only).
#define MAX_GLOOM_BOX 128 // gloom boxes and decal volumes of one frame
typedef struct {
    float* dst;
    float model[12];
    uint32_t inv[12]; // the middle inverse as stored (the block must still hold it at the prologue)
} GloomBox;
static GloomBox g_gloom_box[MAX_GLOOM_BOX];
static volatile uint32_t g_gloom_box_n;
static void GloomBoxCapture(float* dst, const float* src) {
    if (!PortOn() || !dst) {
        return;
    }
    float model[12];
    CopyWords(model, src, 12);
    // No camera test: this is only called for the three known builders (totkvr_ring_copy_out, by return address and
    // size), and the eye values are built from the block's world matrix, as BetterVR takes every malice volume at its
    // setData call and rebuilds inverse(eye view * M) from the proxy's world matrix (hook_captureLightProxyMVP /
    // RecalcGrudgeUniforms). The test that was here (the stored inverse must take the REFERENCE view's position of the
    // origin back to 0, within 0.02) failed whenever the camera had moved since the reference: frames captured in the
    // middle of a turn (lookaround/light3/TURN, light4/TURN, 2026-11-23) had 0 of 3 and 0 of 4 decal blocks and 0 of 3
    // and 0 of 2 gloom boxes with a right-eye version, against 8 of 8 and 1 of 1 standing.
    const uint32_t i = __atomic_fetch_add(&g_gloom_box_n, 1, __ATOMIC_RELAXED);
    if (i >= MAX_GLOOM_BOX) {
        return;
    }
    g_gloom_box[i].dst = dst;
    CopyWords(g_gloom_box[i].model, model, 12);
    CopyWords(g_gloom_box[i].inv, src + 12, 12);
}

static void PortGloomBoxes(float ev[2][12]) {
    uint32_t n = __atomic_exchange_n(&g_gloom_box_n, 0, __ATOMIC_RELAXED);
    if (n > MAX_GLOOM_BOX) {
        n = MAX_GLOOM_BOX;
    }
    for (uint32_t i = 0; i < n; i++) {
        const GloomBox* e = &g_gloom_box[i];
        int same = e->dst != 0;
        for (uint32_t j = 0; j < i; j++) {
            same &= g_gloom_box[j].dst != e->dst;
        }
        for (int k = 0; k < 12 && same; k++) {
            same = ((volatile uint32_t*)e->dst)[12 + k] == e->inv[k];
        }
        if (!same) {
            continue;
        }
        float out[2][12];
        int ok = 1;
        for (int eye = 0; eye < 2 && ok; eye++) {
            float vm[12];
            Mul34(ev[eye], e->model, vm);
            ok = Inverse34(vm, out[eye]);
            const float kx = g_ctl.eye_proj[eye][1] / g_ctl.eye_proj[eye][0]; // p02 / p00
            const float ky = g_ctl.eye_proj[eye][3] / g_ctl.eye_proj[eye][2]; // p12 / p11
            for (int r = 0; r < 3; r++) {
                out[eye][r * 4 + 2] -= out[eye][r * 4] * kx + out[eye][r * 4 + 1] * ky;
            }
        }
        if (!ok) {
            continue;
        }
        Emit(e->dst + 12, out[0], out[1], 12);
    }
}

// --- camera world position block ---
// main+0x343890 (called for each view record from the loop at main+0x343584) fills a 0x50-byte uniform block in place:
// +0x00 and +0x10 the camera's world position (the view record's +0x10 and +0x28), +0x20.. constants. Bound as stage 0
// and stage 4 slot 14 (camera audit 2026-11-22 at the night stable: follows the camera, no per-eye value; the writer
// found with the write watch, stores at main+0x34397c..0x3439b0). Per eye, as BetterVR's inverse view per eye: each
// row that holds the middle camera's position gets the eye's own world position (the translation of inverse(eye view)).
// hooks.S totkvr_campos_tramp (main+0x3439b0, the block's last store) hands the block over.
#define MAX_CAMPOS 32
static float* g_campos[MAX_CAMPOS];
static volatile uint32_t g_campos_n;
__attribute__((visibility("hidden"))) void totkvr_campos_block(float* dst) {
    if (!PortOn() || !dst) {
        return;
    }
    const uint32_t i = __atomic_fetch_add(&g_campos_n, 1, __ATOMIC_RELAXED);
    if (i < MAX_CAMPOS) {
        g_campos[i] = dst;
    }
}
static void PortCamPos(void) {
    uint32_t n = __atomic_exchange_n(&g_campos_n, 0, __ATOMIC_RELAXED);
    if (n > MAX_CAMPOS) {
        n = MAX_CAMPOS;
    }
    float mono_view[12], ref_proj[16], inv[12];
    if (n == 0 || !BakedRef(mono_view, ref_proj) || !Inverse34(mono_view, inv)) {
        return;
    }
    const float mid[3] = {inv[3], inv[7], inv[11]};
    float pos[2][3];
    for (int eye = 0; eye < 2; eye++) {
        float rel[12], ev[12], ie[12];
        for (int k = 0; k < 12; k++) {
            rel[k] = g_ctl.eye_rel_inv[eye][k];
        }
        Mul34(rel, mono_view, ev);
        if (!Inverse34(ev, ie)) {
            return;
        }
        pos[eye][0] = ie[3];
        pos[eye][1] = ie[7];
        pos[eye][2] = ie[11];
    }
    for (uint32_t i = 0; i < n; i++) {
        float* dst = g_campos[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_campos[j] == dst;
        }
        if (!dst || dup) {
            continue;
        }
        for (int row = 0; row < 2; row++) {
            volatile float* p = (volatile float*)dst + row * 4;
            int same = 1;
            for (int k = 0; k < 3; k++) {
                same &= AbsF(p[k] - mid[k]) <= 0.05f + 1e-3f * AbsF(mid[k]);
            }
            if (same) { // the main camera's position (another camera's block is left as the game wrote it)
                Emit(dst + row * 4, pos[0], pos[1], 3);
            }
        }
    }
}

// --- camera-anchored boxes (rain): per eye as the game's own two views make them ---
// Found 2026-11-24 (rain save by the wooden ramps) with the reference the port build started from (STEREO_PORT_MAP
// 2026-11-19 section 6): a module built with STEREO_PORT 0, the game drawing both views itself (frame dump
// lookaround/tworef1, tools/rig/audit/viewpairs.py + portcover.py). Of every block family the game makes different
// between its two views, this was the only uniform one with no right version in port mode: stage 0 slot 12, 0xc0,
// drawn by the rain / particle passes (shaders 3ca157f3, 75d2503b, eb34ed50, 292523b9). Layout (column-major):
// +0x00 per-layer parameters | +0x20..+0x4f identity rotation | +0x50 the box centre (w 1) | +0x60..+0x8f identity |
// +0x90 minus the centre (w 1) | +0xb0 the box size (5 x 4 x 5, 13 x 5 x 13, 80 x 64 x 80 m).
// The game's own views: every box centre differs between the eyes by exactly the camera position difference
// (-0.05237, 0.00737, 0.04224 for all three), i.e. centre = camera position + an offset of its own.
// Builder main+0x612b1c (a per-draw callback, from the draw set-up at main+0xdf1c): the block is allocated in the
// frame's uniform memory (main+0x612f2c), filled through x10 (last store main+0x613004) from the camera object x25
// (position at +0x1d0), bound with main+0xfab4 (size 0xc0, main+0x613028). main+0x613008 branches to hooks.S
// totkvr_rainbox_tramp with x10 and x21 (the draw context; camera object = [x21+0x10]). Per eye: centre + (eye position - the middle camera's position), the inverse's
// translation the negative, only when x25's position is the middle camera's (0.05 m, as the camera position block)
// and the block has this layout.
#define MAX_RAINBOX 64
typedef struct {
    float* dst;
    float cam[3];
} RainBox;
static RainBox g_rainbox[MAX_RAINBOX];
static volatile uint32_t g_rainbox_n;
__attribute__((visibility("hidden"))) void totkvr_rainbox_block(float* dst, const uint8_t* ctx) {
    // ctx = x21, the draw context; the builder took its camera object from [ctx+0x10] (main+0x612bcc). x25 held the
    // camera only in the first pass of the per-layer loop (main+0x61300c reuses it): measured 2026-11-24, layers 2 and 3
    // of each box then failed the camera test and kept the middle camera's centre.
    const uint8_t* camera = ctx ? *(const uint8_t* const volatile*)(ctx + 0x10) : 0;
    if (!PortOn() || !dst || !camera) {
        return;
    }
    const uint32_t i = __atomic_fetch_add(&g_rainbox_n, 1, __ATOMIC_RELAXED);
    if (i < MAX_RAINBOX) {
        g_rainbox[i].dst = dst;
        for (int k = 0; k < 3; k++) {
            g_rainbox[i].cam[k] = ((const volatile float*)(camera + 0x1d0))[k];
        }
    }
}
static void PortRainBoxes(void) {
    uint32_t n = __atomic_exchange_n(&g_rainbox_n, 0, __ATOMIC_RELAXED);
    if (n > MAX_RAINBOX) {
        n = MAX_RAINBOX;
    }
    float mono_view[12], ref_proj[16], inv[12];
    if (n == 0 || !BakedRef(mono_view, ref_proj) || !Inverse34(mono_view, inv)) {
        return;
    }
    const float mid[3] = {inv[3], inv[7], inv[11]};
    float delta[2][3];
    for (int eye = 0; eye < 2; eye++) {
        float rel[12], ev[12], ie[12];
        for (int k = 0; k < 12; k++) {
            rel[k] = g_ctl.eye_rel_inv[eye][k];
        }
        Mul34(rel, mono_view, ev);
        if (!Inverse34(ev, ie)) {
            return;
        }
        delta[eye][0] = ie[3] - mid[0];
        delta[eye][1] = ie[7] - mid[1];
        delta[eye][2] = ie[11] - mid[2];
    }
    for (uint32_t i = 0; i < n; i++) {
        const RainBox* e = &g_rainbox[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_rainbox[j].dst == e->dst;
        }
        if (!e->dst || dup) {
            continue;
        }
        float b[48];
        for (int k = 0; k < 48; k++) {
            b[k] = ((volatile float*)e->dst)[k];
        }
        int fits = 1;
        for (int k = 0; k < 3; k++) { // the main camera built it
            fits &= AbsF(e->cam[k] - mid[k]) <= 0.05f + 1e-3f * AbsF(mid[k]);
        }
        for (int c = 0; c < 3 && fits; c++) { // identity rotation in the matrix and in its inverse
            for (int r = 0; r < 4; r++) {
                const float want = r == c ? 1.0f : 0.0f;
                fits &= AbsF(b[8 + c * 4 + r] - want) <= 1e-4f && AbsF(b[24 + c * 4 + r] - want) <= 1e-4f;
            }
        }
        for (int k = 0; k < 3 && fits; k++) { // +0x90 = -(+0x50)
            fits &= AbsF(b[36 + k] + b[20 + k]) <= 1e-3f * (1.0f + AbsF(b[20 + k]));
        }
        if (!fits) {
            continue;
        }
        float t[2][3], ti[2][3];
        for (int eye = 0; eye < 2; eye++) {
            for (int k = 0; k < 3; k++) {
                t[eye][k] = b[20 + k] + delta[eye][k];
                ti[eye][k] = -t[eye][k];
            }
        }
        Emit(e->dst + 20, t[0], t[1], 3);
        Emit(e->dst + 36, ti[0], ti[1], 3);
    }
}

static void PortGloom(void) {
    uint32_t n = __atomic_exchange_n(&g_gloom_n, 0, __ATOMIC_RELAXED);
    if (n > MAX_GLOOM) {
        n = MAX_GLOOM;
    }
    float mono_view[12], ref_proj[16];
    if (!BakedRef(mono_view, ref_proj)) {
        g_gloom_box_n = 0;
        return;
    }
    float ev[2][12];
    for (int eye = 0; eye < 2; eye++) {
        float rel[12];
        for (int k = 0; k < 12; k++) {
            rel[k] = g_ctl.eye_rel_inv[eye][k];
        }
        Mul34(rel, mono_view, ev[eye]);
    }
    PortGloomBoxes(ev);
    for (uint32_t i = 0; i < n; i++) {
        const GloomVolume* e = &g_gloom[i];
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) {
            dup |= g_gloom[j].dst == e->dst;
        }
        if (!e->dst || dup) {
            continue;
        }
        // the block must still hold this volume (ring memory): its world position unchanged
        if (((volatile float*)e->dst)[3] != e->world[0] || ((volatile float*)e->dst)[7] != e->world[1] ||
            ((volatile float*)e->dst)[11] != e->world[2]) {
            continue;
        }
        float out[2][3];
        for (int eye = 0; eye < 2; eye++) {
            for (int k = 0; k < 3; k++) {
                out[eye][k] = ev[eye][k * 4] * e->world[0] + ev[eye][k * 4 + 1] * e->world[1] +
                              ev[eye][k * 4 + 2] * e->world[2] + ev[eye][k * 4 + 3];
            }
            // into the space the shader rebuilds positions in (centred ray): x' = x + (p02/p00) z, y' = y + (p12/p11) z
            out[eye][0] += g_ctl.eye_proj[eye][1] / g_ctl.eye_proj[eye][0] * out[eye][2];
            out[eye][1] += g_ctl.eye_proj[eye][3] / g_ctl.eye_proj[eye][2] * out[eye][2];
        }
        Emit(e->dst + 12, out[0], out[1], 3);
    }
}

// --- gameplay visibility: BetterVR hook_CheckIfCameraCanSeePos (stereo_view.cpp, patch_FixVisibilityChecks.asm) ---
// BotW builds a frustum per call; BetterVR answers "seen" when the sphere is in either eye's frustum, each eye's own
// render FOV and pose, the eye pulled back 1 m (third-person game, bigger area). TotK keeps one frustum for gameplay,
// a camera record at G+0x42d8 (G = **(main+0x395e090)), rebuilt each frame by main+0x649ed0(record, camera view,
// projection) from main+0x684f98; QueryActorIsInScreen (main+0x25bfbdc) and about 25 inline copies test a sphere
// against it: view (+0x108), near/far (+0x1c8/+0x1cc) and four side planes at +0x08, in view space, (n, d) with
// "outside when n.v - d > radius" (the test takes the largest of the four, so their order does not matter).
// Port: after the game builds it, the four side planes become the eyes' own planes through the pulled-back eye
// positions: on each side the wider eye's plane, moved out to the outer pulled-back eye (the smallest four-plane
// frustum holding both of BetterVR's; it also takes in thin slivers next to the eyes that neither of them holds).
// View, near and far stay the game's (near is measured from the camera, not from the pulled-back eyes).
#define FN_FRUSTUM_UPDATE 0x649ED0ull
#define FRUSTUM_GLOBAL 0x395E090ull
#define FRUSTUM_RECORD 0x42D8u

static void EyePlanes(int eye, float planes[4][4], float apex[3]) {
    const float* m = g_ctl.eye_rel_inv[eye]; // middle view -> eye view: p_e = R p_m + t
    // eye position in middle view space (-R^T t), pulled back 1 m along the eye's +z (R^T (0,0,1))
    for (int k = 0; k < 3; k++) {
        apex[k] = -(m[0 * 4 + k] * m[3] + m[1 * 4 + k] * m[7] + m[2 * 4 + k] * m[11]) + m[2 * 4 + k] * 1.0f;
    }
    const float* pr = g_ctl.eye_proj[eye];
    const float tr = (pr[1] + 1.0f) / pr[0], tl = (pr[1] - 1.0f) / pr[0];
    const float tu = (pr[3] + 1.0f) / pr[2], td = (pr[3] - 1.0f) / pr[2];
    // outward normals in eye space (looking down -z): left, right, top, bottom
    const float ne[4][3] = {{-1.0f, 0.0f, -tl}, {1.0f, 0.0f, tr}, {0.0f, 1.0f, tu}, {0.0f, -1.0f, -td}};
    for (int i = 0; i < 4; i++) {
        float n[3];
        for (int k = 0; k < 3; k++) { // R^T n_e
            n[k] = m[0 * 4 + k] * ne[i][0] + m[1 * 4 + k] * ne[i][1] + m[2 * 4 + k] * ne[i][2];
        }
        float l2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2], len;
        __asm__("fsqrt %s0, %s1" : "=w"(len) : "w"(l2));
        for (int k = 0; k < 3; k++) {
            planes[i][k] = n[k] / len;
        }
        planes[i][3] = planes[i][0] * apex[0] + planes[i][1] * apex[1] + planes[i][2] * apex[2];
    }
}

__attribute__((visibility("hidden"))) void totkvr_frustum_update(uint8_t* rec, const float* view, void* proj) {
    ((void (*)(uint8_t*, const float*, void*))(g_main + FN_FRUSTUM_UPDATE))(rec, view, proj);
    if (!PortOn() || !rec) {
        return;
    }
    uint64_t* gp = *(uint64_t**)(g_main + FRUSTUM_GLOBAL);
    if (!gp || (uint8_t*)*gp + FRUSTUM_RECORD != rec) {
        return;
    }
    if (!(g_ctl.eye_proj[0][0] > 0.0f) || !(g_ctl.eye_proj[1][0] > 0.0f) || !(g_ctl.eye_proj[0][2] > 0.0f) ||
        !(g_ctl.eye_proj[1][2] > 0.0f)) {
        return;
    }
    float pl[2][4][4], ap[2][3];
    EyePlanes(0, pl[0], ap[0]);
    EyePlanes(1, pl[1], ap[1]);
    volatile float* dst = (volatile float*)(rec + 0x08);
    for (int i = 0; i < 4; i++) {
        // one plane holding both eyes' frustums on this side: the wider of the two (its normal leans further back,
        // +z, as the view looks down -z), moved out to whichever pulled-back eye lies further out
        const float* w = pl[0][i][2] >= pl[1][i][2] ? pl[0][i] : pl[1][i];
        float o[4] = {w[0], w[1], w[2], 0.0f};
        const float d0 = o[0] * ap[0][0] + o[1] * ap[0][1] + o[2] * ap[0][2];
        const float d1 = o[0] * ap[1][0] + o[1] * ap[1][1] + o[2] * ap[1][2];
        o[3] = d0 > d1 ? d0 : d1;
        for (int k = 0; k < 4; k++) {
            dst[i * 4 + k] = o[k];
        }
    }
}

// --- HUD markers: BetterVR hook_PlaceScreenMarker (interface_hooks.cpp, patch_ImproveGUI.asm) ---
// BotW: sead::Projection::cameraPosToScreenPos for five HUD callers (return-address filter); "the game places name
// labels and markers for its own flat screen, but the headset shows the HUD on a smaller floating panel, so they go
// where the line from the eyes to the spot crosses that panel instead". TotK: the HUD screens place world points with
// main+0x6dfbc0(out, world, depth): the game camera's view and projection (camera = *(*(*(main+0x3acd808) + 0x28)),
// projection = *(camera + 0x80) or the object at main+0x3acd6e8, or *(*(camera + 0x1f0) + 0x160) in its other mode),
// returns 0 behind the camera, else out = NDC * (960, 540) and *depth = -z. Its HUD calls (hook-table +0xc4):
// UIAttentionBalloonScreen 0x21363f8, UIAttentionLockOnScreen 0x2136f84, UIBalloonMessageScreen 0x213b5b4/0x213b8e0,
// UIEnemyInfoScreen 0x214b05c/0x214b1ac, UIReverseRecorderGaugeScreen 0x217b144 (found 2026-11-21; the lock-on call
// runs once per frame with ZL held). Not hooked: 0x1f871c8 (an on-screen test, not a placement) and
// UIPlayerStatus3DScreen 0x6de94c/0x6debf8 (the stamina wheel: BetterVR pins it in first person with its own hook,
// hook_FixStaminaGaugeScreenPosition, not ported yet). The camera-space point comes back from the game's own result
// (NDC, depth and the same projection matrix); the game camera is the middle pose, the layer's head pose, so the
// panel (hud_pos / hud_axis) is in the same space and the line starts at the origin.
#define FN_LAYOUT_POS 0x6DFBC0ull
#define HUD_CAM_GLOBAL 0x3ACD808ull
#define HUD_PROJ_DEFAULT 0x3ACD6E8ull
static const float* HudProjection(void) { // main+0x6dfbd8..0x6dfc98 / 0x6dfd54: the projection 0x6dfbc0 uses
    const uint64_t g = *(volatile uint64_t*)(g_main + HUD_CAM_GLOBAL);
    if (!g) return 0;
    const uint64_t m = *(volatile uint64_t*)(g + 0x28);
    if (!m) return 0;
    const uint64_t cam = *(volatile uint64_t*)m;
    if (!cam) return 0;
    const uint16_t h = *(volatile uint16_t*)(cam + 0x8a);
    const uint32_t alt = (h & 0x21) ? ((h >> 1) & 1u) : 0u;
    uint64_t proj = 0;
    if (alt) {
        const uint64_t o = *(volatile uint64_t*)(cam + 0x1f0);
        if (o) proj = *(volatile uint64_t*)(o + 0x160);
    }
    if (!proj) {
        proj = *(volatile uint64_t*)(cam + 0x80);
        if (!proj) proj = g_main + HUD_PROJ_DEFAULT;
    }
    return (const float*)(proj + 0xC); // sead::Projection matrix (4x4 rows), brought up to date by the call
}

__attribute__((visibility("hidden"))) uint32_t totkvr_hud_marker(float* out, const float* world, float* depth) {
    float own_depth = 0.0f;
    float* dp = depth ? depth : &own_depth;
    const uint32_t ok = ((uint32_t (*)(float*, const float*, float*))(g_main + FN_LAYOUT_POS))(out, world, dp) & 1u;
    if (!ok || !PortOn() || !out || !g_ctl.hud_valid) {
        return ok;
    }
    const float* mx = HudProjection();
    if (!mx || mx[12] != 0.0f || mx[13] != 0.0f || mx[14] != -1.0f || mx[15] != 0.0f) {
        return ok;
    }
    // camera-space point from the game's result: x_ndc * d = m00 x + m01 y - m02 d + m03 (w = -z = d)
    const float d = *dp, nx = out[0] / 960.0f, ny = out[1] / 540.0f;
    const float ax = nx * d + mx[2] * d - mx[3], ay = ny * d + mx[6] * d - mx[7];
    const float det = mx[0] * mx[5] - mx[1] * mx[4];
    if (!(d > 0.0f) || !(det != 0.0f)) {
        return ok;
    }
    const float p[3] = {(ax * mx[5] - mx[1] * ay) / det, (mx[0] * ay - mx[4] * ax) / det, -d};
    // BetterVR: the line from the eye (the middle pose, the origin here) to the point, crossed with the panel
    const float* c = (const float*)g_ctl.hud_pos;
    const float* n = (const float*)g_ctl.hud_axis[2];
    const float along = p[0] * n[0] + p[1] * n[1] + p[2] * n[2];
    if (along > -0.01f) {
        return ok;
    }
    const float s = (c[0] * n[0] + c[1] * n[1] + c[2] * n[2]) / along;
    const float r[3] = {p[0] * s - c[0], p[1] * s - c[1], p[2] * s - c[2]};
    const float* xa = (const float*)g_ctl.hud_axis[0];
    const float* ya = (const float*)g_ctl.hud_axis[1];
    const float sx = (r[0] * xa[0] + r[1] * xa[1] + r[2] * xa[2]) / (g_ctl.hud_size[0] * 0.5f);
    const float sy = (r[0] * ya[0] + r[1] * ya[1] + r[2] * ya[2]) / (g_ctl.hud_size[1] * 0.5f);
    if (!(sx == sx) || !(sy == sy) || AbsF(sx) > 1.0e6f || AbsF(sy) > 1.0e6f) {
        return ok;
    }
    out[0] = sx * 960.0f;
    out[1] = sy * 540.0f;
    return ok;
}

// --- mono sections: BetterVR patch_RND_StereoReplay.asm mono_drawDepthShadow (gpuWriteMonoSection, IT_HLE_VIEW_SCOPE
// MonoSectionBegin / MonoSectionEnd) ---
// BotW: "The shadow cascades are rendered from the mono record camera and both eyes sample the same ones, so their
// casters draw once in a mono section" (both drawOpa calls of drawDepthShadow are bracketed). TotK: the cascade pass
// binds its 800x800 depth-only target through main+0xf5db0 (clear and bind 0x518310; its SetRenderTargets returns to
// main+0xf6070, found 2026-11-21 by recording every depth bind with its size, runs mono1-mono7), then the casters
// draw into it until the command buffer's next render-target bind. The module puts MonoSectionBegin into that command
// buffer before the cascade bind and MonoSectionEnd before its next bind, as a "TVRM" payload {magic, 1 / 0} in the
// command stream (the emulator's counterpart of IT_HLE_VIEW_SCOPE; same dummy upload as the right words).
// BetterVR's third section (the HUD after the 3D capture) needs nothing: the emulator replays only the world part (tag 0 to 1).
#define PFN_SET_RENDER_TARGETS 0x3A26D10ull // nvnCommandBufferSetRenderTargets (loader main+0xbe4fd0, GOT 0x396e228)
#define MONO_MAGIC 0x4D525654u              // "TVRM"
#define SHADOW_BIND_RET 0xF6070ull          // the cascade pass's SetRenderTargets call returns here (0x518310 caller)
// BetterVR mono_cubeMapFace ("one cube face of the environment illuminant capture, drawn from the record camera once
// for both eyes"): TotK binds a cube face with its depth target through main+0x13d540 (its SetRenderTargets returns to
// 0x13d868; the capture task 0x762a34 binds face cube*6+face and draws the scene into it) and through 0x88b06c (returns
// to 0x88b8f4, 64x64 cube with depth). Found 2026-11-21 run cube1 (nvnTextureGetTarget 8 = cube, 6 layers). The cube's
// filter passes (cubemap_gaussian 0x74bf3c / 0x74c754) stay replayed, as in BetterVR.
#define CUBE_FACE_BIND_RET 0x13D868ull
#define CUBE_FACE_BIND2_RET 0x88B8F4ull
#define MONO_CMDS 16
static uint64_t g_setrt_orig;
static void* volatile g_mono_cmd[MONO_CMDS]; // command buffers with an open mono section (one per recording thread)
typedef void (*SetRtFn)(void*, int32_t, const void* const*, const void* const*, const void*, const void*);
static void MonoSignal(void* cmd, uint32_t begin) {
    const uint32_t payload[2] = {MONO_MAGIC, begin};
    ((void (*)(void*, uint64_t, uint64_t, int64_t, uint64_t, const void*))g_update_orig)(
        cmd, RIGHT_DUMMY_ADDR, RIGHT_DUMMY_SIZE, 0, sizeof(payload), payload);
}
__attribute__((visibility("hidden"))) void totkvr_set_render_targets(void* cmd, int32_t n, const void* const* colors,
                                                                     const void* const* color_views, const void* depth,
                                                                     const void* depth_view) {
    if (PortOn() && g_update_orig && cmd) {
        // the caller's caller (frame record of the game function that called SetRenderTargets)
        const uint64_t fp = (uint64_t)__builtin_frame_address(0);
        const uint64_t cfp = *(volatile uint64_t*)fp;
        uint64_t lr2 = 0;
        if (cfp > fp && cfp - fp < 0x100000ull && (cfp & 0xF) == 0) {
            lr2 = *(volatile uint64_t*)(cfp + 8);
        }
        const int shadow = lr2 == g_main + SHADOW_BIND_RET || lr2 == g_main + CUBE_FACE_BIND_RET ||
                           lr2 == g_main + CUBE_FACE_BIND2_RET;
        int open = -1;
        for (int i = 0; i < MONO_CMDS; i++) {
            if (g_mono_cmd[i] == cmd) {
                open = i;
                break;
            }
        }
        if (open >= 0 && !shadow) { // the casters are done: the command buffer binds its next target
            MonoSignal(cmd, 0);
            g_mono_cmd[open] = 0;
        } else if (open < 0 && shadow) {
            for (int i = 0; i < MONO_CMDS; i++) {
                void* expected = 0;
                if (__atomic_compare_exchange_n(&g_mono_cmd[i], &expected, cmd, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                    MonoSignal(cmd, 1);
                    break;
                }
            }
        }
    }
    ((SetRtFn)g_setrt_orig)(cmd, n, colors, color_views, depth, depth_view);
}

// --- a once-per-frame top-down map (192x192 R16, then 96x96): mono section, as BetterVR mono_drawDepthShadow ---
// Found 2026-11-24 (rain save by the wooden ramps; the right eye's wood and dirt flatter and darker than the left's:
// detail of the right eye 0.81 of the left's on parallax-matched patches, the game's own two eyes 0.99-1.00).
// - The game's own two views (module STEREO_PORT 0, frame dump lookaround/tworef1): the 192x192 R16_UNORM pass
//   (vs 2c56f7ab) and its 96x96 downsample (fa8999b5) are drawn for view 0 only, once per frame, and both views
//   sample that one result - BetterVR's case for a mono section (drawn once from the record camera, both eyes use it).
// - Port mode replayed them for the right eye; with EDEN_TOTKVR_STEREO_KEEP the right copies carry over between frames
//   (the map is redrawn about every 5th frame) and the right eye sampled its own drifting copy. Measured: re-seeding
//   the 256x256 / 192x192 / 128x128 right copies every frame -> 0.994-0.999 (6 of 6 pairs), without KEEP 0.995-0.999.
// - Drawn by main+0x76b0ac(obj, ctx) (its only caller: bl at main+0x760e64): the 192x192 target is bound with
//   main+0x36da0 (bind returns to main+0x76b350), the 96x96 pass by commands it writes straight into the command
//   buffer [ctx+0xb8] (not through nvnCommandBufferSetRenderTargets). So the whole call is bracketed, as BetterVR
//   brackets the drawDepthShadow call: mono begin in [ctx+0xb8], the call, mono end. hook-table +0xe8.
#define OCC_MAP_FN 0x76B0ACull
__attribute__((visibility("hidden"))) void totkvr_occ_map(void* obj, uint8_t* ctx) {
    void* const cmd = (PortOn() && g_update_orig && ctx) ? *(void* const volatile*)(ctx + 0xb8) : 0;
    if (cmd) {
        MonoSignal(cmd, 1);
    }
    ((void (*)(void*, uint8_t*))(g_main + OCC_MAP_FN))(obj, ctx);
    if (cmd) {
        MonoSignal(cmd, 0);
    }
}

// --- stamina wheel: BetterVR hook_FixStaminaGaugeScreenPosition / hook_FixExtraStaminaGaugeIconPositions
// (interface_hooks.cpp, patch_CTRL_FixScreenChecks.asm) ---
// BotW, first person only: the gauge's screen position becomes a fixed HUD spot "nested under hearts" (-482, 170 in
// BotW's layout, with playerPosToCameraPos 0) and the extra gauge icons stay in place instead of hanging onto the
// wheel. TotK: UIPlayerStatus3DScreen places the wheel with main+0x6dfbc0 at 0x6de94c (Link's position + a height;
// then scale = 8 / depth clamped to 0.75..1 and position - 72) and its extra icons at 0x6debf8 (position + 100). In
// first person both points are at the camera, so the wheel sat in the middle of the view (rig run stam1). Fixed spot
// (user's choice 2026-11-21): right of the ability icon under the hearts, wheel centre (-750, 388) in TotK's layout
// (1920x1080, centre origin, y up): the first call returns (-678, 388) and depth 8 (scale 1, as the game's own fixed
// mode at 0x6dee24 uses); measured in run stam2, x lands at the value - 72 and y at the value. The second returns
// (-778, 288) so the icons (+ 100 by the game) land on the wheel (hook-table +0xc8).
#define STAMINA_WHEEL_RET 0x6DE950ull
#define STAMINA_ICONS_RET 0x6DEBFCull
__attribute__((visibility("hidden"))) uint32_t totkvr_stamina_pos(float* out, const float* world, float* depth) {
    const uint32_t ok = ((uint32_t (*)(float*, const float*, float*))(g_main + FN_LAYOUT_POS))(out, world, depth) & 1u;
    const uint8_t* mb = (const uint8_t*)(g_main + MAILBOX_MAIN_OFFSET);
    const int first_person = *(volatile uint32_t*)(mb + MB_HEAD_ACTIVE) != 0 && *(volatile uint64_t*)(mb + MB_FP_POS) != 0;
    if (!first_person || !out || g_ctl.mono_view) {
        return ok;
    }
    const uint64_t at = (uint64_t)__builtin_return_address(0) - g_main;
    if (at == STAMINA_WHEEL_RET) {
        out[0] = -678.0f;
        out[1] = 388.0f; // run stam2: y lands as returned (x as returned - 72)
        if (depth) {
            *depth = 8.0f;
        }
    } else if (at == STAMINA_ICONS_RET) {
        out[0] = -778.0f;
        out[1] = 288.0f; // as the wheel: + 100 by the game (not seen yet in a run)
    } else {
        return ok;
    }
    return 1u;
}

// --- sky and clouds: BetterVR hook_getStereoProjection (updateUniforms.cpp, patch_RND_StereoReplay.asm skyProjForEye /
// cloudProjForEye) ---
// BotW: "the sky and clouds would use the combined frustum of both eyes (VFC[view]+0xC0), so they get the average
// instead": the sky and cloud uniform writers are handed 0.5 * (left projection + right projection), the same for both
// eyes. TotK: the vfx2 sky (shader 9b4f68c1, the half-resolution sky image 0x518b10000) builds its view rays from a
// per-view constant block (bound slot 15, 0x220-0x3e0 bytes) whose +0x220 = {aspect * tan(fovy/2), 1/aspect, .., ..}
// and +0x230 = {p2/p0, p6/p5, .., offset y} come from the game's (combined) projection (found 2026-11-21 in a traced
// frame: 2.0803 = 1.807 * 1.1512, 0.5534 = 1/1.807, -0.0406, -0.0176). main+0xf8740.. copies the view's constant blocks
// into the uniform ring with the memcpy at main+0xf88f8 (hook-table +0xcc); the copy of the sky block gets those fields
// from the average of the two eyes' projections (identical for both eyes, so written into memory, as BetterVR's).
#define SKY_COPY_RET 0xF88FCull
__attribute__((visibility("hidden"))) void* totkvr_sky_copy(void* dst, const void* src, uint64_t size) {
    void* r = ((void* (*)(void*, const void*, uint64_t))(g_main + FN_MEMCPY))(dst, src, size);
    if (!PortOn() || g_ctl.mono_view || !dst || size < 0x240 || size > 0x1000) {
        return r;
    }
    const float aspect = g_ctl.comb[4], tan_half = g_ctl.comb[3];
    if (!(aspect > 0.0f) || !(tan_half > 0.0f)) {
        return r;
    }
    volatile float* f = (volatile float*)dst;
    const float w = aspect * tan_half; // what the game put there from its own (combined) projection
    if (AbsF(f[0x88] - w) > w * 0.01f || AbsF(f[0x89] - 1.0f / aspect) > 0.01f / aspect) {
        return r;
    }
    // Each eye's own projection (2026-11-21: the average made the stars, which this sky pass draws, identical in both
    // eyes, so in the headset they sat at a finite distance; the stars get each eye's camera in BetterVR,
    // recalcStarCamera). Left into memory, right as right words with the frame's ring blocks (PortRingBlocks).
    float eye[2][8];
    for (int e = 0; e < 2; e++) {
        const float p0 = g_ctl.eye_proj[e][0], p2 = g_ctl.eye_proj[e][1], p5 = g_ctl.eye_proj[e][2], p6 = g_ctl.eye_proj[e][3];
        if (!(p0 > 0.0f) || !(p5 > 0.0f)) {
            return r;
        }
        for (int k = 0; k < 8; k++) {
            eye[e][k] = f[0x88 + k];
        }
        eye[e][0] = 1.0f / p0;   // +0x220: aspect * tan(fovy/2)
        eye[e][1] = p0 / p5;     // 1 / aspect
        eye[e][4] = p2 / p0;     // +0x230 (by symmetry with +0x234 = p6/p5, which matched the game exactly; the sky
                                 // does not read it, run skyeye1)
        eye[e][5] = p6 / p5;
        eye[e][7] = 0.5f * p6;   // CalculateFOVAndOffset offset y
        eye[e][6] = 0.5f * p2;   // CalculateFOVAndOffset offset x: the word the sky's rays read (run skyeye2: the sky
                                 // band 30-31 px apart between the eyes, 31.7 expected; with only +0x230 per eye: 0)
    }
    const uint32_t k = __atomic_fetch_add(&g_ring_right_n, 1, __ATOMIC_RELAXED);
    if (k >= MAX_RING_WORDS) {
        return r;
    }
    RingRight* e1 = &g_ring_right[k];
    e1->dst = (float*)(f + 0x88);
    e1->count = 8;
    CopyWords(e1->right, eye[1], 8);
    for (int w = 0; w < 8; w++) {
        f[0x88 + w] = eye[0][w];
    }
    return r;
}

#define MAIN_DATA_BEGIN 0x3569000ull // main's .data (xrefs.py segment layout)
#define MAIN_DATA_END 0x3ADF000ull   // end of .bss
static void SubmitHookInstall(void) {
    volatile uint64_t* rslot = (volatile uint64_t*)(g_main + PFN_SET_RENDER_TARGETS);
    const uint64_t rmine = (uint64_t)&totkvr_set_render_targets;
    if (*rslot && *rslot != rmine) {
        g_setrt_orig = *rslot;
        *rslot = rmine;
    }
    volatile uint64_t* slot = (volatile uint64_t*)(g_main + PFN_QUEUE_SUBMIT);
    const uint64_t mine = (uint64_t)&totkvr_submit;
    if (*slot && *slot != mine) {
        g_submit_orig = *slot;
        *slot = mine;
    }
    volatile uint64_t* uslot = (volatile uint64_t*)(g_main + PFN_UPDATE_UNIFORM);
    const uint64_t umine = (uint64_t)&totkvr_update_uniform;
    if (*uslot && *uslot != umine) {
        g_update_orig = *uslot;
        *uslot = umine;
    }
    // Other copies of the same NVN function pointer in main's data / bss (code that keeps its own procs table): the
    // quarter-resolution shadow pass's cascade upload (0x100 bytes at +0xa0 of its 0x200 block) reached the GPU without
    // passing the slot above (emulator devwatch 2026-11-22). Every copy is pointed at the same wrapper; scanned again every
    // 300 frames (a table filled later).
    static uint32_t scans;
    if (g_update_orig && (scans++ % 300) == 0) {
        volatile uint64_t* p = (volatile uint64_t*)(g_main + MAIN_DATA_BEGIN);
        volatile uint64_t* const end = (volatile uint64_t*)(g_main + MAIN_DATA_END);
        uint32_t replaced = 0;
        for (; p < end; p++) {
            if (*p == g_update_orig && p != uslot) {
                *p = umine;
                replaced++;
            }
        }
        (void)replaced;
    }
}

// World layer, first step: tag 0 (a new frame).
static void PortFrameStart(void* cmd) {
    SubmitHookInstall();
    g_port_frame += 1;
    PortMarker(cmd, 0);
}

// "UI 2D": tag 1 (the left eye is complete), then tag 2.
static void PortUiStart(void* cmd) {
    for (int i = 0; i < PORT_RECORDS; i++) {
        if (!g_left_block[i]) {
            continue;
        }
        int same = 1;
        for (int k = 0; k < 12; k++) {
            if (((volatile float*)g_left_block[i])[k] != g_left_written[i][k]) {
                same = 0;
            }
        }
        g_left_block[i] = 0;
    }
    PortMarker(cmd, 1);
    PortMarker(cmd, 2);
}
