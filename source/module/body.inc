// Link's body and arms in first person: port of BetterVR src/game/botw/player/skeleton.cpp
// (hook_ModifyBoneMatrix) and link_skeleton.h/.cpp (BoneHierarchy, SolveTwoBoneIK, RestPose, HandCorrection).
// MIT licence, Copyright (c) 2021 Crementif; see reference/BotW-BetterVR/LICENSE.
//
// BetterVR changes Link's LOCAL bone matrices while the pose is copied; TotK hands us final WORLD matrices
// (actor model update hook, main+0x2471b0), so the same locals are applied on top of them:
//   newWorld[i] = newWorld[parent] * L[i],  L[i] = BetterVR's local for the bones it writes,
//                                           else the animated local inverse(oldWorld[parent]) * oldWorld[i].
// Included by main.c (needs g_main, g_ctl, IsGuestPointer, SinCosDeg, NormDeg, g_base_yaw, MAILBOX offsets).

typedef struct { float m[16]; } M4; // column-major, like the game's bone matrices and glm
typedef struct { float x, y, z; } V3;
typedef struct { float x, y, z, w; } Q4;

static float Sqrtf(float x) { float r; __asm__("fsqrt %s0, %s1" : "=w"(r) : "w"(x)); return r; } // no libm in the module
static float Absf(float x) { return x < 0 ? -x : x; }
static float Atanf01(float a) { // 0..1
    const float s = a * a;
    return a * (0.9998660f + s * (-0.3302995f + s * (0.1801410f + s * (-0.0851330f + s * 0.0208351f))));
}
static float Atan2f(float y, float x) {
    const float ay = Absf(y), ax = Absf(x);
    if (ax + ay == 0.0f) return 0.0f;
    float r = ay < ax ? Atanf01(ay / ax) : 1.5707963f - Atanf01(ax / ay);
    if (x < 0) r = 3.1415927f - r;
    return y < 0 ? -r : r;
}
static float Acosf(float c) {
    if (c > 1.0f) c = 1.0f;
    if (c < -1.0f) c = -1.0f;
    return Atan2f(Sqrtf(1.0f - c * c), c);
}
static void SinCosRad(float r, float* s, float* c) { SinCosDeg(r * 57.29577951f, s, c); }

static V3 V(float x, float y, float z) { V3 v = {x, y, z}; return v; }
static V3 Vadd(V3 a, V3 b) { return V(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 Vsub(V3 a, V3 b) { return V(a.x - b.x, a.y - b.y, a.z - b.z); }
static V3 Vmul(V3 a, float s) { return V(a.x * s, a.y * s, a.z * s); }
static float Vdot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 Vcross(V3 a, V3 b) { return V(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static float Vlen(V3 a) { return Sqrtf(Vdot(a, a)); }
static V3 Vnorm(V3 a) { const float l = Vlen(a); return l > 1e-12f ? Vmul(a, 1.0f / l) : a; }

static M4 Mident(void) { M4 r = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}; return r; }
static M4 Mmul(const M4* a, const M4* b) {
    M4 r;
    for (int c = 0; c < 4; c++)
        for (int k = 0; k < 4; k++)
            r.m[c * 4 + k] = a->m[k] * b->m[c * 4] + a->m[4 + k] * b->m[c * 4 + 1] + a->m[8 + k] * b->m[c * 4 + 2] + a->m[12 + k] * b->m[c * 4 + 3];
    return r;
}
static M4 Mtrans(V3 t) { M4 r = Mident(); r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z; return r; }
static V3 Mpos(const M4* a) { return V(a->m[12], a->m[13], a->m[14]); }
static V3 Mpoint(const M4* a, V3 p) {
    return V(a->m[0] * p.x + a->m[4] * p.y + a->m[8] * p.z + a->m[12], a->m[1] * p.x + a->m[5] * p.y + a->m[9] * p.z + a->m[13],
             a->m[2] * p.x + a->m[6] * p.y + a->m[10] * p.z + a->m[14]);
}
static M4 Minv(const M4* a) { // affine inverse (last row 0 0 0 1)
    const float* m = a->m;
    const float c00 = m[5] * m[10] - m[9] * m[6], c01 = m[9] * m[2] - m[1] * m[10], c02 = m[1] * m[6] - m[5] * m[2];
    float det = m[0] * c00 + m[4] * c01 + m[8] * c02;
    M4 r = Mident();
    if (Absf(det) < 1e-20f) return r;
    const float id = 1.0f / det;
    r.m[0] = c00 * id; r.m[1] = c01 * id; r.m[2] = c02 * id;
    r.m[4] = (m[8] * m[6] - m[4] * m[10]) * id; r.m[5] = (m[0] * m[10] - m[8] * m[2]) * id; r.m[6] = (m[4] * m[2] - m[0] * m[6]) * id;
    r.m[8] = (m[4] * m[9] - m[8] * m[5]) * id; r.m[9] = (m[8] * m[1] - m[0] * m[9]) * id; r.m[10] = (m[0] * m[5] - m[4] * m[1]) * id;
    r.m[12] = -(r.m[0] * m[12] + r.m[4] * m[13] + r.m[8] * m[14]);
    r.m[13] = -(r.m[1] * m[12] + r.m[5] * m[13] + r.m[9] * m[14]);
    r.m[14] = -(r.m[2] * m[12] + r.m[6] * m[13] + r.m[10] * m[14]);
    return r;
}
static Q4 Qmul(Q4 a, Q4 b) {
    Q4 r = {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    return r;
}
static Q4 Qaxis(float deg, float x, float y, float z) {
    float s, c;
    SinCosDeg(deg * 0.5f, &s, &c);
    Q4 r = {x * s, y * s, z * s, c};
    return r;
}
static V3 Qrot(Q4 q, V3 v) {
    const V3 u = V(q.x, q.y, q.z);
    const V3 t = Vmul(Vcross(u, v), 2.0f);
    return Vadd(Vadd(v, Vmul(t, q.w)), Vcross(u, t));
}
static M4 Mquat(Q4 q) {
    M4 r = Mident();
    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z, xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z, wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    r.m[0] = 1 - 2 * (yy + zz); r.m[1] = 2 * (xy + wz); r.m[2] = 2 * (xz - wy);
    r.m[4] = 2 * (xy - wz); r.m[5] = 1 - 2 * (xx + zz); r.m[6] = 2 * (yz + wx);
    r.m[8] = 2 * (xz + wy); r.m[9] = 2 * (yz - wx); r.m[10] = 1 - 2 * (xx + yy);
    return r;
}
static Q4 Qmat(const M4* a) { // glm::quat_cast of the rotation part (orthonormalised columns)
    V3 c0 = Vnorm(V(a->m[0], a->m[1], a->m[2])), c1 = Vnorm(V(a->m[4], a->m[5], a->m[6])), c2 = Vnorm(V(a->m[8], a->m[9], a->m[10]));
    const float m00 = c0.x, m01 = c0.y, m02 = c0.z, m10 = c1.x, m11 = c1.y, m12 = c1.z, m20 = c2.x, m21 = c2.y, m22 = c2.z;
    const float tr = m00 + m11 + m22;
    Q4 q;
    if (tr > 0) { const float s = Sqrtf(tr + 1.0f) * 2; q.w = 0.25f * s; q.x = (m12 - m21) / s; q.y = (m20 - m02) / s; q.z = (m01 - m10) / s; }
    else if (m00 > m11 && m00 > m22) { const float s = Sqrtf(1.0f + m00 - m11 - m22) * 2; q.w = (m12 - m21) / s; q.x = 0.25f * s; q.y = (m10 + m01) / s; q.z = (m20 + m02) / s; }
    else if (m11 > m22) { const float s = Sqrtf(1.0f + m11 - m00 - m22) * 2; q.w = (m20 - m02) / s; q.x = (m10 + m01) / s; q.y = 0.25f * s; q.z = (m21 + m12) / s; }
    else { const float s = Sqrtf(1.0f + m22 - m00 - m11) * 2; q.w = (m01 - m10) / s; q.x = (m20 + m02) / s; q.y = (m21 + m12) / s; q.z = 0.25f * s; }
    return q;
}
static Q4 QtwistY(Q4 q) { // RenderUtils::swingTwistY(q).second: the rotation about Y
    Q4 t = {0, q.y, 0, q.w};
    const float l = Sqrtf(t.y * t.y + t.w * t.w);
    if (l < 1e-6f) { t.y = 0; t.w = 1; } else { t.y /= l; t.w /= l; }
    return t;
}
static M4 Meuler(float a, float b, float c) { // glm::eulerAngleZYX(a, b, c) = Rz(a) * Ry(b) * Rx(c)
    float sa, ca, sb, cb, sc, cc;
    SinCosRad(a, &sa, &ca); SinCosRad(b, &sb, &cb); SinCosRad(c, &sc, &cc);
    M4 rz = Mident(), ry = Mident(), rx = Mident();
    rz.m[0] = ca; rz.m[1] = sa; rz.m[4] = -sa; rz.m[5] = ca;
    ry.m[0] = cb; ry.m[2] = -sb; ry.m[8] = sb; ry.m[10] = cb;
    rx.m[5] = cc; rx.m[6] = sc; rx.m[9] = -sc; rx.m[10] = cc;
    M4 t = Mmul(&rz, &ry);
    return Mmul(&t, &rx);
}

// ---- BetterVR's rest skeleton (LinkSkeleton::RestPose) with TotK's bone indices (Link's model, 127 bones:
// layer log tools/rig/patch_skeldump.py; the game's resource holds the same numbers) ----
enum { R_Root, R_SklRoot, R_Spine1, R_Spine2, R_ClavL, R_Arm1L, R_Arm1AL, R_Arm2L, R_ElbowL, R_WristAL, R_WristL, R_WeaponL, R_ClavAL,
       R_ClavR, R_Arm1R, R_Arm1AR, R_Arm2R, R_ElbowR, R_WristAR, R_WristR, R_WeaponR, R_ClavAR, R_Neck, R_Head, R_Face, R_Chin, R_EyeL, R_EyeR, R_COUNT };
typedef struct { short game, parent; float px, py, pz, ex, ey, ez; unsigned char face, left; } RestBone;
static const RestBone kRest[R_COUNT] = {
    {0, -1, 0, 0, 0, 0, 0, 0, 0, 0},
    {1, R_Root, 0, 0.99426f, 0, 0, 0, 0, 0, 0},
    {2, R_SklRoot, 0, 0, 0, 1.5708f, 0, 1.5708f, 0, 0},
    {3, R_Spine1, 0.136f, 0, 0, 0, 0, 0, 0, 0},
    {4, R_Spine2, 0.23961f, -0.00002f, 0.03291f, 0, -1.5708f, 0, 0, 1},
    {5, R_ClavL, 0.15f, 0, 0.01074f, 0, 0, 0, 0, 1},
    {6, R_Arm1L, 0.06f, 0.00002f, 0, 0, 0, 0, 0, 1},
    {7, R_Arm1L, 0.24f, 0, 0, 0, 0, 0, 0, 1},
    {8, R_Arm2L, 0.04151f, -0.02934f, 0.00021f, 0, 0, 0, 0, 1},
    {9, R_Arm2L, 0.25809f, 0.00002f, -0.00012f, 0, 0, 0, 0, 1},
    {10, R_Arm2L, 0.27718f, 0, 0, 0, 0, 0, 0, 1},
    {29, R_WristL, 0.1069f, 0.00002f, 0.02769f, 1.5708f, 0, 3.14159f, 0, 1},
    {30, R_ClavL, 0.116f, 0, 0.0107f, 0, 0, 0, 0, 1},
    {31, R_Spine2, 0.2396f, -0.00002f, -0.03291f, 3.14159f, -1.5708f, 0, 0, 0},
    {32, R_ClavR, -0.15f, 0, -0.01074f, 0, 0, 0, 0, 0},
    {33, R_Arm1R, -0.06f, -0.00002f, 0, 0, 0, 0, 0, 0},
    {34, R_Arm1R, -0.24f, 0, 0, 0, 0, 0, 0, 0},
    {35, R_Arm2R, -0.04151f, 0.02934f, -0.0002f, 0, 0, 0, 0, 0},
    {36, R_Arm2R, -0.25809f, -0.00002f, 0.00012f, 0, 0, 0, 0, 0},
    {37, R_Arm2R, -0.27718f, 0, 0, 0, 0, 0, 0, 0},
    {56, R_WristR, -0.1069f, -0.00002f, -0.02769f, 1.5708f, 0, 0, 0, 0},
    {57, R_ClavR, -0.116f, 0, -0.0107f, 0, 0, 0, 0, 0},
    {58, R_Spine2, 0.26326f, 0, 0, 0, 0, 0, 1, 0},
    {59, R_Neck, 0.12447f, 0, 0, 0, 0, 0, 1, 0},
    {62, R_Head, 0, 0, 0, 0, 0, 0, 1, 0},
    {67, R_Face, 0.04787f, 0.05757f, 0, 0, 0, 2.53073f, 1, 0},
    {77, R_Face, 0.07017f, 0.12036f, 0.04815f, 0, 0, 0, 1, 0},
    {78, R_Face, 0.07017f, 0.12036f, -0.04815f, 0, 0, 0, 1, 0},
};
#define LINK_BONES 127
static M4 g_rl[R_COUNT], g_rw[R_COUNT]; // BetterVR's s_skeleton: local and world (model space) matrices
static V3 g_rest_eye;                   // s_restEyeOffset
static int g_rest_ready;
static void RestWorld(void) {
    for (int i = 0; i < R_COUNT; i++) {
        if (kRest[i].parent < 0) g_rw[i] = g_rl[i];
        else g_rw[i] = Mmul(&g_rw[kRest[i].parent], &g_rl[i]);
    }
}
static M4 RestLocal(int i) {
    M4 t = Mtrans(V(kRest[i].px, kRest[i].py, kRest[i].pz)), e = Meuler(kRest[i].ex, kRest[i].ey, kRest[i].ez);
    return Mmul(&t, &e);
}
static void RestReset(void) { // BoneHierarchy::Parse
    for (int i = 0; i < R_COUNT; i++) g_rl[i] = RestLocal(i);
    RestWorld();
    if (!g_rest_ready) { // EnsureSkeletonInitialized
        const V3 eye = Vmul(Vadd(Mpos(&g_rw[R_EyeL]), Mpos(&g_rw[R_EyeR])), 0.5f);
        g_rest_eye = Vsub(eye, Mpos(&g_rw[R_SklRoot]));
        g_rest_ready = 1;
    }
}
// BoneHierarchy::SolveTwoBoneIK(root, mid, end, target, pole, sign, 0.75)
static void RestTwoBoneIK(int root, int mid, int end, V3 target, V3 pole, float sign) {
    const float bias = 0.75f;
    const M4 parent = g_rw[kRest[root].parent];
    const V3 root_local = V(kRest[root].px, kRest[root].py, kRest[root].pz), mid_local = V(kRest[mid].px, kRest[mid].py, kRest[mid].pz),
             end_local = V(kRest[end].px, kRest[end].py, kRest[end].pz);
    const V3 root_pos = Mpoint(&parent, root_local);
    const float l1o = Vlen(mid_local), l2o = Vlen(end_local);
    float l1 = l1o, l2 = l2o;
    const float total = l1 + l2;
    const V3 dir = Vsub(target, root_pos);
    float dist = Vlen(dir);
    if (!(dist > 0.000001f) || !(l1 > 0.000001f) || !(l2 > 0.000001f)) return;
    const float eps = 0.001f;
    if (dist > total - eps) { const float extra = dist - total + eps; l1 += extra * bias; l2 += extra * (1.0f - bias); }
    if (dist < eps) dist = eps;
    if (dist > l1 + l2 - eps) dist = l1 + l2 - eps;
    float cos_alpha = (l1 * l1 + dist * dist - l2 * l2) / (2 * l1 * dist);
    const float alpha = Acosf(cos_alpha);
    const V3 dn = Vnorm(dir);
    V3 normal = Vcross(dn, pole);
    if (Vdot(normal, normal) < 0.000001f) normal = Vcross(dn, Absf(dn.y) < 0.9f ? V(0, 1, 0) : V(1, 0, 0));
    normal = Vnorm(normal);
    const V3 ortho = Vnorm(Vcross(normal, dn));
    float sa, ca;
    SinCosRad(alpha, &sa, &ca);
    const V3 arm1 = Vnorm(Vadd(Vmul(dn, ca), Vmul(ortho, sa)));
    const V3 elbow = Vadd(root_pos, Vmul(arm1, l1));
    const V3 arm2 = Vnorm(Vsub(target, elbow));
    const V3 x1 = Vmul(arm1, sign), y1 = Vcross(normal, x1), x2 = Vmul(arm2, sign), y2 = Vcross(normal, x2);
    M4 r1 = Mident(), r2 = Mident(); // glm::mat3(x, -y, -z) as columns
    r1.m[0] = x1.x; r1.m[1] = x1.y; r1.m[2] = x1.z; r1.m[4] = -y1.x; r1.m[5] = -y1.y; r1.m[6] = -y1.z; r1.m[8] = -normal.x; r1.m[9] = -normal.y; r1.m[10] = -normal.z;
    r2.m[0] = x2.x; r2.m[1] = x2.y; r2.m[2] = x2.z; r2.m[4] = -y2.x; r2.m[5] = -y2.y; r2.m[6] = -y2.z; r2.m[8] = -normal.x; r2.m[9] = -normal.y; r2.m[10] = -normal.z;
    const M4 pinv = Minv(&parent);
    M4 a1 = Mmul(&pinv, &r1);
    a1.m[12] = root_local.x; a1.m[13] = root_local.y; a1.m[14] = root_local.z; a1.m[15] = 1.0f;
    const M4 a1w = Mmul(&parent, &a1);
    const M4 a1wi = Minv(&a1w);
    M4 a2 = Mmul(&a1wi, &r2);
    const float st = l1 / l1o;
    a2.m[12] = mid_local.x * st; a2.m[13] = mid_local.y * st; a2.m[14] = mid_local.z * st; a2.m[15] = 1.0f;
    g_rl[root] = a1;
    g_rl[mid] = a2;
    RestWorld();
}

// ---- inputs ----
static Q4 HandCorrection(int right) { // LinkSkeleton::HandCorrection
    if (!right) return Qmul(Qmul(Qaxis(90.0f, 0, 1, 0), Qaxis(-90.0f, 0, 0, 1)), Qaxis(30.0f, 0, 0, 1));
    return Qmul(Qmul(Qmul(Qaxis(-90.0f, 0, 0, 1), Qaxis(-180.0f, 0, 1, 0)), Qaxis(270.0f, 1, 0, 0)), Qaxis(30.0f, 0, 0, 1));
}
// Posed world matrices of Link's skeleton this frame (relative to his unit origin) for the armour copy.
static float g_link_world[LINK_BONES][16];
static float g_link_origin[3];
static volatile uint32_t g_link_posed; // frame counter of the last pose
static uint8_t* volatile g_link_skel;
// The skinning hook (armor.inc) runs on other threads than the actor update that poses Link: both sides take
// this lock around the shared pose data and the armour scratch arrays.
static volatile char g_pose_lock;
static void PoseLock(void) { while (__atomic_test_and_set(&g_pose_lock, __ATOMIC_ACQUIRE)) { __asm__ volatile("yield"); } }
static void PoseUnlock(void) { __atomic_clear(&g_pose_lock, __ATOMIC_RELEASE); }
static volatile uint32_t g_link_unposed; // 1 = the game's own pose was kept (no controller tracked)

#define BODY_POSE 1
#define BODY_ZERO_XZ 0 // 1 once roomscale (BetterVR roomscale.cpp) moves the actor with the head
// stage -> world: Camera::GetFreshReferenceMtx() = T(anchor) * R(base yaw); anchor = Link's position.
// Stage axes: -z forward. Base yaw b (degrees, forward = (sin b, 0, cos b)).
static M4 CameraReference(V3 anchor_rel) {
    float yaw = g_base_yaw;
    if (!g_has_base_yaw) { // not owned (cutscene, start): the game camera's own yaw, as BetterVR adopts it
        const uint8_t* cam = (const uint8_t*)g_ctl.main_cam;
        if (IsGuestPointer((uint64_t)cam)) {
            const volatile float* pa = (const volatile float*)(cam + 0x38);
            yaw = Atan2f(pa[3] - pa[0], pa[5] - pa[2]) * 57.29577951f;
        }
    }
    float s, c;
    SinCosDeg(yaw, &s, &c);
    M4 r = Mident();
    r.m[0] = -c; r.m[1] = 0; r.m[2] = s;   // stage +x = right
    r.m[8] = -s; r.m[9] = 0; r.m[10] = -c; // stage +z = backward
    r.m[12] = anchor_rel.x; r.m[13] = anchor_rel.y; r.m[14] = anchor_rel.z;
    return r;
}
static void PoseLinkSkeleton(uint8_t* unit) {
    uint8_t* skel = *(uint8_t**)(unit + 0x110);
    if (!IsGuestPointer((uint64_t)skel)) return;
    volatile float* world = *(volatile float**)(skel + 0x20);
    const uint32_t count = *(volatile uint16_t*)(skel + 0x48);
    uint8_t* res = *(uint8_t**)skel;
    uint8_t* bones = IsGuestPointer((uint64_t)res) ? *(uint8_t**)(res + 0x10) : 0;
    if (!IsGuestPointer((uint64_t)world) || !IsGuestPointer((uint64_t)bones) || count != LINK_BONES) return;
    const uint8_t* mb = (const uint8_t*)(g_main + MAILBOX_MAIN_OFFSET);
    const volatile float* P = *(const volatile float**)(mb + MB_FP_POS);
    const volatile float* origin = (const volatile float*)(unit + 0x2E0);
    const int right_active = g_ctl.hand_valid[1] != 0, left_active = g_ctl.hand_valid[0] != 0;
    // BetterVR changes nothing for a side whose controller is not tracked; with neither, the pose stays the
    // game's. The bone positions are still kept (held-item detection reads the hand bones).
    if (!right_active && !left_active) {
        PoseLock();
        for (uint32_t i = 0; i < count; i++) for (int k = 0; k < 16; k++) g_link_world[i][k] = world[i * 16 + k];
        g_link_origin[0] = origin[0]; g_link_origin[1] = origin[1]; g_link_origin[2] = origin[2];
        g_link_skel = skel;
        g_link_unposed = 1;
        PoseUnlock();
        return;
    }
    g_link_unposed = 0;
    static M4 oldw[LINK_BONES], neww[LINK_BONES];
    for (uint32_t i = 0; i < count; i++)
        for (int k = 0; k < 16; k++) oldw[i].m[k] = world[i * 16 + k];
    for (uint32_t i = 0; i < count; i++) { oldw[i].m[3] = 0; oldw[i].m[7] = 0; oldw[i].m[11] = 0; oldw[i].m[15] = 1; }
    const M4 player = oldw[0]; // the actor's matrix (BetterVR playerMtx4), relative to the unit origin
    const M4 player_inv = Minv(&player);
    const M4 camera = CameraReference(V(P[0] - origin[0], P[1] - origin[1], P[2] - origin[2]));
    // headset pose in stage space = inverse of the mailbox head matrix (the one the view was built with)
    M4 hinv = Mident();
    {
        const volatile float* h = (const volatile float*)(mb + 0x38); // 3x4 rows
        for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) hinv.m[c * 4 + r] = h[r * 4 + c];
    }
    const M4 headset = Minv(&hinv);

    RestReset();
    // --- Skl_Root (skeleton.cpp, boneName == "Skl_Root") ---
    M4 t0 = Mmul(&player_inv, &camera);
    M4 headset_model = Mmul(&t0, &headset);
    // BetterVR zeroes the model-space x/z here (headsetModel[3].x = z = 0): its roomscale code has already moved
    // Link's actor under the head and removed that part from the camera and hands. Roomscale is not ported, so
    // the head's horizontal offset stays in: the body is put under the head, the actor stays where it is.
    if (BODY_ZERO_XZ) { headset_model.m[12] = 0.0f; headset_model.m[14] = 0.0f; }
    const Q4 head_rot = Qmat(&headset_model);
    Q4 yaw = QtwistY(head_rot);                    // ExtractPlayerBodyYaw: the yaw part ...
    yaw = Qmul(yaw, Qaxis(180.0f, 0, 1, 0));       // ... turned 180 degrees ("fix body inversion")
    const V3 manual_body = V(0.0f, 0.0f, -0.075f); // s_manualBodyOffset
    const V3 neck_to_eye = V(0.0f, 0.10f, -0.09f); // NeckToEyeOffset
    V3 target = Vadd(Vsub(Mpos(&headset_model), Qrot(yaw, g_rest_eye)), Qrot(yaw, manual_body));
    V3 shift = Vsub(Qrot(head_rot, neck_to_eye), Qrot(QtwistY(head_rot), neck_to_eye));
    shift.y = 0.0f;
    target = Vsub(target, shift);
    if (right_active) {
        M4 tr = Mtrans(target), rq = Mquat(yaw);
        g_rl[R_SklRoot] = Mmul(&tr, &rq);
        RestWorld();
    }
    // --- arms: controller targets in model space (CalcControllerTargetModel) ---
    M4 hand_target[2];
    for (int side = 0; side < 2; side++) {
        const volatile float* hp = g_ctl.hand[side];
        const Q4 q = {hp[3], hp[4], hp[5], hp[6]};
        M4 tr = Mtrans(V(hp[0], hp[1], hp[2])), rq = Mquat(q), hc = Mquat(HandCorrection(side));
        M4 cm = Mmul(&tr, &rq);
        cm = Mmul(&cm, &hc);
        M4 tw = Mmul(&camera, &cm);
        const int weapon = side ? R_WeaponR : R_WeaponL;
        M4 back = Mtrans(V(-kRest[weapon].px, -kRest[weapon].py, -kRest[weapon].pz));
        tw = Mmul(&tw, &back);
        hand_target[side] = Mmul(&player_inv, &tw);
    }
    for (int side = 0; side < 2; side++) {
        if (!(side ? right_active : left_active)) continue;
        const int arm1 = side ? R_Arm1R : R_Arm1L, arm2 = side ? R_Arm2R : R_Arm2L, wrist = side ? R_WristR : R_WristL, wa = side ? R_WristAR : R_WristAL;
        V3 pole = side ? V(-1.0f, -1.0f, -0.5f) : V(1.0f, -1.0f, -0.5f);
        pole = Qrot(Qmat(&g_rl[R_SklRoot]), pole);
        RestTwoBoneIK(arm1, arm2, wrist, Mpos(&hand_target[side]), pole, side ? -1.0f : 1.0f);
        // Wrist and Wrist_Assist: CalculateLocalMatrixFromWorld(bone, target)
        const M4 pinv = Minv(&g_rw[kRest[wrist].parent]);
        g_rl[wrist] = Mmul(&pinv, &hand_target[side]);
        g_rl[wa] = g_rl[wrist];
        RestWorld();
    }
    // --- apply on top of the game's pose ---
    static signed char rest_of[LINK_BONES];
    static int rest_map_ready;
    if (!rest_map_ready) {
        for (int i = 0; i < LINK_BONES; i++) rest_of[i] = -1;
        for (int i = 0; i < R_COUNT; i++) rest_of[kRest[i].game] = (signed char)i;
        rest_map_ready = 1;
    }
    neww[0] = oldw[0];
    for (uint32_t i = 1; i < count; i++) {
        uint32_t parent = *(volatile uint16_t*)(bones + (uint64_t)i * 0x58 + 0x22);
        if (parent >= i) parent = 0;
        const int r = rest_of[i];
        M4 local;
        // Weapon_L / Weapon_R keep the game's own local matrix. Measured 2026-11-18: the game's is Rx(90) (plus
        // its grip animation when something is held); the table's "1.5708 0 0" through eulerAngleZYX is Rz(90),
        // which laid the sword sideways (blade = bone +Z). With the game's local the blade is forward and 30
        // degrees up from the grip pose. The table entry is still used for the wrist-to-weapon offset.
        const int written = r >= 0 && r != R_WeaponL && r != R_WeaponR && !kRest[r].face && (kRest[r].left ? left_active : right_active);
        if (written) local = g_rl[r];
        else { const M4 pi = Minv(&oldw[parent]); local = Mmul(&pi, &oldw[i]); }
        neww[i] = Mmul(&neww[parent], &local);
    }
    PoseLock();
    for (uint32_t i = 0; i < count; i++)
        for (int k = 0; k < 16; k++) { if ((k & 3) != 3) world[i * 16 + k] = neww[i].m[k]; g_link_world[i][k] = neww[i].m[k]; } // the game's own w components stay
    g_link_origin[0] = origin[0]; g_link_origin[1] = origin[1]; g_link_origin[2] = origin[2];
    g_link_skel = skel;
    g_link_posed += 1;
    PoseUnlock();
}
