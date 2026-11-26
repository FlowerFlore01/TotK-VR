// Armour pieces follow the posed body. Included by main.c after body.inc.
// Link's clothes are separate actors ("Armor_<n>_Upper/Lower/Head"; measured: moving Link's bones at the
// actor hook moves his body, shield and bow but not his legs and skirt). Their skeletons use Link's bone
// names, so at their skinning step each bone takes Link's posed matrix of the same name; bones Link does not
// have keep their place relative to their parent.
#define ARMOR_MAX 12
typedef struct { uint8_t* skel; uint8_t* unit; uint8_t* actor; uint16_t count; signed char map[128]; } ArmorSkel;
static uint8_t* g_armor_adding; // actor whose units ArmorAdd is given
static ArmorSkel g_armor[ARMOR_MAX];
static volatile uint32_t g_armor_count;
static const volatile char* BoneName(uint8_t* res, uint32_t i, uint32_t* len) {
    uint8_t* dict = *(uint8_t**)(res + 0x08);
    if (!IsGuestPointer((uint64_t)dict)) return 0;
    const volatile uint8_t* name = *(const volatile uint8_t**)(dict + 8 + 16ull * (i + 1) + 8);
    if (!IsGuestPointer((uint64_t)name)) return 0;
    *len = *(const volatile uint16_t*)name;
    return (const volatile char*)(name + 2);
}
static ArmorSkel g_armor_new[ARMOR_MAX];
static uint32_t g_armor_new_count;
static void ArmorAdd(uint8_t* unit, uint8_t* link_res) {
    if (g_armor_new_count >= ARMOR_MAX || !IsGuestPointer((uint64_t)unit) || *(volatile uint64_t*)unit != g_main + 0x390A0F8ull) return;
    uint8_t* skel = *(uint8_t**)(unit + 0x110);
    uint8_t* res = IsGuestPointer((uint64_t)skel) ? *(uint8_t**)skel : 0;
    if (!IsGuestPointer((uint64_t)res)) return;
    const uint32_t count = *(volatile uint16_t*)(skel + 0x48);
    if (!count || count > 128) return;
    ArmorSkel* a = &g_armor_new[g_armor_new_count];
    a->skel = skel; a->unit = unit; a->actor = g_armor_adding; a->count = (uint16_t)count;
    for (uint32_t j = 0; j < count; j++) {
        a->map[j] = -1;
        uint32_t ln = 0;
        const volatile char* n = BoneName(res, j, &ln);
        if (!n || !ln || ln > 40) continue;
        for (uint32_t i = 0; i < LINK_BONES; i++) {
            uint32_t ll = 0;
            const volatile char* l = BoneName(link_res, i, &ll);
            if (!l || ll != ln) continue;
            uint32_t k = 0;
            while (k < ln && n[k] == l[k]) k++;
            if (k == ln) { a->map[j] = (signed char)i; break; }
        }
    }
    g_armor_new_count++;
}
static void ArmorRefresh(uint8_t* link, uint8_t* link_unit) {
    static uint32_t wait;
    if (g_link_unposed) { g_armor_count = 0; wait = 0; return; }
    if (wait) { wait--; return; }
    wait = 30;
    uint8_t* link_skel = *(uint8_t**)(link_unit + 0x110);
    uint8_t* link_res = IsGuestPointer((uint64_t)link_skel) ? *(uint8_t**)link_skel : 0;
    uint8_t* own = *(uint8_t**)(link + ACTOR_SLOT);
    if (!IsGuestPointer((uint64_t)link_res) || !IsGuestPointer((uint64_t)own) || *(uint8_t**)(own + SLOT_ACTOR) != link) return;
    MemoryInfo mi;
    if (QueryMemory(&mi, (uint64_t)own) != 0) return;
    const uint64_t lo = mi.addr, hi = mi.addr + mi.size;
    g_armor_new_count = 0;
    const volatile float* lp = (const volatile float*)(link + ACTOR_POS);
    for (int64_t i = -4096; i < 8192 && g_armor_new_count < ARMOR_MAX; i++) {
        uint8_t* slot = own + i * SLOT_STRIDE;
        if ((uint64_t)slot < lo || (uint64_t)slot + SLOT_STRIDE > hi || *(volatile uint64_t*)slot != 0x101) continue;
        uint8_t* actor = *(uint8_t**)(slot + SLOT_ACTOR);
        if (!IsGuestPointer((uint64_t)actor) || actor == link || *(uint8_t**)(actor + ACTOR_SLOT) != slot) continue;
        const volatile char* name = *(const volatile char**)(actor + ACTOR_NAME);
        // Armor_* = clothes; PlayerRaulHand = Link's right arm, a separate actor with its own skeleton
        // (measured 2026-11-18: listed at Link's position; without it the right arm's skin stays in the game's pose).
        if (!IsGuestPointer((uint64_t)name)) continue;
        const int armor = name[0] == 'A' && name[1] == 'r' && name[2] == 'm' && name[3] == 'o' && name[4] == 'r' && name[5] == '_';
        const int raul = name[0] == 'P' && name[1] == 'l' && name[2] == 'a' && name[3] == 'y' && name[4] == 'e' && name[5] == 'r' && name[6] == 'R' && name[7] == 'a' && name[8] == 'u' && name[9] == 'l';
        if (!armor && !raul) continue;
        const volatile float* ap = (const volatile float*)(actor + ACTOR_POS);
        const float dx = ap[0] - lp[0], dy = ap[1] - lp[1], dz = ap[2] - lp[2];
        if (dx * dx + dy * dy + dz * dz > 9.0f) continue;
        uint8_t* comp = *(uint8_t**)(actor + 0x228);
        uint8_t* wrap = IsGuestPointer((uint64_t)comp) ? *(uint8_t**)(comp + 8) : 0;
        if (!IsGuestPointer((uint64_t)wrap) || *(volatile uint64_t*)wrap != g_main + 0x394BAD0ull) continue;
        uint8_t* model = *(uint8_t**)(wrap + 0x28);
        if (!IsGuestPointer((uint64_t)model)) continue;
        const int32_t units = *(volatile int32_t*)(model + 0x20);
        uint8_t** holders = *(uint8_t***)(model + 0x28);
        if (units <= 0 || units > 8 || !IsGuestPointer((uint64_t)holders)) continue;
        for (int32_t u = 0; u < units; u++) {
            uint8_t** holder = (uint8_t**)holders[u];
            g_armor_adding = actor;
            if (IsGuestPointer((uint64_t)holder)) ArmorAdd(*holder, link_res);
        }
    }
    int same = g_armor_new_count == g_armor_count;
    for (uint32_t n = 0; same && n < g_armor_new_count; n++)
        if (g_armor[n].skel != g_armor_new[n].skel || g_armor[n].count != g_armor_new[n].count) same = 0;
    if (!same) {
        PoseLock();
        g_armor_count = 0; // the skinning hook skips while the table is replaced
        for (uint32_t n = 0; n < g_armor_new_count; n++) g_armor[n] = g_armor_new[n];
        g_armor_count = g_armor_new_count;
        PoseUnlock();
    }
}
// Skinning hook: `skel` is about to be turned into GPU skinning data.
static void ArmorPose(uint8_t* skel) {
    static uint32_t seen_pose;
    static uint32_t stale;
    if (!g_armor_count || !g_link_skel || g_link_unposed) return;
    if (g_link_posed == seen_pose) { if (++stale > 200) return; } else { seen_pose = g_link_posed; stale = 0; } // Link no longer posed
    int mine = 0; // cheap test before taking the lock
    for (uint32_t n = 0; n < g_armor_count; n++) if (g_armor[n].skel == skel) mine = 1;
    if (!mine) return;
    PoseLock();
    for (uint32_t n = 0; n < g_armor_count; n++) {
        ArmorSkel* a = &g_armor[n];
        if (a->skel != skel) continue;
        volatile float* world = *(volatile float**)(skel + 0x20);
        uint8_t* res = *(uint8_t**)skel;
        uint8_t* bones = IsGuestPointer((uint64_t)res) ? *(uint8_t**)(res + 0x10) : 0;
        if (!IsGuestPointer((uint64_t)world) || !IsGuestPointer((uint64_t)bones) || *(volatile uint16_t*)(skel + 0x48) != a->count) { PoseUnlock(); return; }
        const volatile float* origin = (const volatile float*)(a->unit + 0x2E0);
        const float ox = g_link_origin[0] - origin[0], oy = g_link_origin[1] - origin[1], oz = g_link_origin[2] - origin[2];
        static M4 oldw[128], neww[128];
        for (uint32_t j = 0; j < a->count; j++) {
            for (int k = 0; k < 16; k++) oldw[j].m[k] = world[j * 16 + k];
            oldw[j].m[3] = 0; oldw[j].m[7] = 0; oldw[j].m[11] = 0; oldw[j].m[15] = 1;
        }
        for (uint32_t j = 0; j < a->count; j++) {
            const int li = a->map[j];
            if (li >= 0) {
                for (int k = 0; k < 16; k++) neww[j].m[k] = g_link_world[li][k];
                neww[j].m[12] += ox; neww[j].m[13] += oy; neww[j].m[14] += oz;
                continue;
            }
            uint32_t parent = *(volatile uint16_t*)(bones + (uint64_t)j * 0x58 + 0x22);
            if (j == 0 || parent >= j) { neww[j] = oldw[j]; continue; }
            const M4 pi = Minv(&oldw[parent]);
            const M4 local = Mmul(&pi, &oldw[j]);
            neww[j] = Mmul(&neww[parent], &local);
        }
        for (uint32_t j = 0; j < a->count; j++)
            for (int k = 0; k < 16; k++) if ((k & 3) != 3) world[j * 16 + k] = neww[j].m[k];
        PoseUnlock();
        return;
    }
    PoseUnlock();
}
// Actor update hook, for an armour / right-arm actor: its skeleton takes Link's pose inside its own update, so
// what the game derives afterwards (the unit's bounding sphere at unit+0x60, radius +0x6c, used for culling)
// follows too. Measured 2026-11-18: posed only at the skinning hook, PlayerRaulHand's sphere stayed at the game's
// pose while Link's own followed his, and the arm vanished whenever that old place left the view.
static void ArmorActorPose(uint8_t* actor) {
    if (!g_armor_count || g_link_unposed) return;
    for (uint32_t n = 0; n < g_armor_count; n++) {
        if (g_armor[n].actor != actor) continue;
        uint8_t* skel = g_armor[n].skel;
        if (IsGuestPointer((uint64_t)skel)) { ArmorPose(skel);  }
    }
}
