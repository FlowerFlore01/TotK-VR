// What Link holds in each hand (BetterVR player/weapon.cpp hook_ChangeWeaponMtx: held actor, WeaponType and
// name per hand -> EquipType). BetterVR observes the game's attach-to-bone call for Weapon_L / Weapon_R.
// Here the same fact is read from the result: the actor whose position is at Link's Weapon_L / Weapon_R bone.
// Actor names in TotK: Weapon_Sword_* (one-handed), Weapon_Lsword_* (two-handed), Weapon_Spear_*,
// Weapon_Bow_*, Weapon_Shield_*; arrows contain "Arrow". Included by main.c after body.inc / armor.inc.
// EquipType values as BetterVR's enum order used by its controls: 0 None, 1 Melee, 2 Shield, 3 Bow, 4 Arrow,
// 5 SheikahSlate (TotK: Purah Pad), 6 MagnetGlove, 7 ThrowableObject.
enum { EQ_NONE, EQ_MELEE, EQ_SHIELD, EQ_BOW, EQ_ARROW, EQ_SLATE, EQ_GLOVE, EQ_THROWABLE };
// WeaponType detail kept beside it: 1 small sword, 2 large sword, 3 spear, 4 bow, 5 shield, 0 other.
static int NameHas(const volatile char* n, const char* part) {
    for (int i = 0; i < 48 && n[i]; i++) {
        int k = 0;
        while (part[k] && n[i + k] == part[k]) k++;
        if (!part[k]) return 1;
    }
    return 0;
}
static uint32_t ClassifyHeld(const volatile char* n, int left) {
    if (NameHas(n, "Weapon_Sword")) return EQ_MELEE | 1 << 8;
    if (NameHas(n, "Weapon_Lsword")) return EQ_MELEE | 2 << 8;
    if (NameHas(n, "Weapon_Spear")) return EQ_MELEE | 3 << 8;
    if (NameHas(n, "Weapon_Bow")) return EQ_BOW | 4 << 8;
    if (NameHas(n, "Weapon_Shield")) return EQ_SHIELD | 5 << 8;
    if (!left && NameHas(n, "Arrow")) return EQ_ARROW;
    return EQ_NONE | 0xFF << 8; // something else is held (occupied)
}
static volatile uint32_t g_held[2];      // equip | weapon type << 8 | occupied << 16, per hand (0 left, 1 right)
static uint8_t* volatile g_held_actor[2];
#define HELD_EVERY 2
static void HeldUpdate(uint8_t* link) {
    static uint32_t wait;
    if (wait) { wait--; return; }
    wait = HELD_EVERY - 1;
    if (!g_link_skel) { g_held[0] = g_held[1] = 0; g_held_actor[0] = g_held_actor[1] = 0; return; }
    uint8_t* own = *(uint8_t**)(link + ACTOR_SLOT);
    if (!IsGuestPointer((uint64_t)own) || *(uint8_t**)(own + SLOT_ACTOR) != link) return;
    MemoryInfo mi;
    if (QueryMemory(&mi, (uint64_t)own) != 0) return;
    const uint64_t lo = mi.addr, hi = mi.addr + mi.size;
    // hand bone positions in world space (posed matrices are relative to the unit origin)
    float hand[2][3];
    for (int s = 0; s < 2; s++) {
        const int bone = s ? 56 : 29; // Weapon_R, Weapon_L
        for (int k = 0; k < 3; k++) hand[s][k] = g_link_world[bone][12 + k] + g_link_origin[k];
    }
    // how far each hand bone moved since the last check
    static float prev_hand[2][3];
    float keep[2];
    for (int s = 0; s < 2; s++) {
        const float dx = hand[s][0] - prev_hand[s][0], dy = hand[s][1] - prev_hand[s][1], dz = hand[s][2] - prev_hand[s][2];
        float moved = __builtin_sqrtf(dx * dx + dy * dy + dz * dz);
        if (!(moved < 1.0f)) moved = 1.0f; // also covers a first call / a jump
        keep[s] = 0.1f + 1.5f * moved;
        for (int k = 0; k < 3; k++) prev_hand[s][k] = hand[s][k];
    }
    uint32_t found[2] = {0, 0};
    uint8_t* actor_of[2] = {0, 0};
    float best[2] = {0.01f, 0.01f}; // within 10 cm of the hand bone (measured: held 0.00-0.07 m)
    for (int64_t i = -4096; i < 8192; i++) {
        uint8_t* slot = own + i * SLOT_STRIDE;
        if ((uint64_t)slot < lo || (uint64_t)slot + SLOT_STRIDE > hi || *(volatile uint64_t*)slot != 0x101) continue;
        uint8_t* actor = *(uint8_t**)(slot + SLOT_ACTOR);
        if (!IsGuestPointer((uint64_t)actor) || actor == link || *(uint8_t**)(actor + ACTOR_SLOT) != slot) continue;
        const volatile float* ap = (const volatile float*)(actor + ACTOR_POS);
        for (int s = 0; s < 2; s++) {
            const float dx = ap[0] - hand[s][0], dy = ap[1] - hand[s][1], dz = ap[2] - hand[s][2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (!(d2 < best[s])) continue;
            const volatile char* name = *(const volatile char**)(actor + ACTOR_NAME);
            if (!IsGuestPointer((uint64_t)name) || NameHas(name, "Armor_") || NameHas(name, "Accessory_") || NameHas(name, "Weapon_Sheath") ||
                NameHas(name, "Weapon_Quiver") || NameHas(name, "Camera") || NameHas(name, "PlayerRaulHand")) continue;
            best[s] = d2;
            found[s] = ClassifyHeld(name, s == 0) | 1u << 16;
            actor_of[s] = actor;
        }
    }
    // BetterVR keeps a hand's observation for HeldWeaponStaleFrames = 6 game frames after the last bind it
    // saw (weapon.cpp). Same here: a hand keeps its item until it has been missed for 6 frames (measured:
    // a held actor is 0.00-0.07 m from the bone, a sheathed one 0.5 m or more; a sample mid-swing can miss).
    // A weapon already in a hand trails the hand bone by up to a frame of hand motion: it stays held while it is
    // still a live actor within that distance.
    for (int s = 0; s < 2; s++) {
        uint8_t* actor = g_held_actor[s];
        if (found[s] || !g_held[s] || !IsGuestPointer((uint64_t)actor)) continue;
        uint8_t* slot = *(uint8_t**)(actor + ACTOR_SLOT);
        if ((uint64_t)slot < lo || (uint64_t)slot + SLOT_STRIDE > hi || *(volatile uint64_t*)slot != 0x101 ||
            *(uint8_t**)(slot + SLOT_ACTOR) != actor) continue;
        const volatile float* ap = (const volatile float*)(actor + ACTOR_POS);
        const float dx = ap[0] - hand[s][0], dy = ap[1] - hand[s][1], dz = ap[2] - hand[s][2];
        if (!(dx * dx + dy * dy + dz * dz < keep[s] * keep[s])) continue;
        found[s] = g_held[s];
        actor_of[s] = actor;
    }
    static uint32_t missed[2];
    for (int s = 0; s < 2; s++) {
        if (found[s]) { missed[s] = 0; continue; }
        missed[s] += HELD_EVERY;
        if (g_held[s] && missed[s] < 6) { found[s] = g_held[s]; actor_of[s] = g_held_actor[s]; }
    }
    for (int s = 0; s < 2; s++) { g_held[s] = found[s]; g_held_actor[s] = actor_of[s]; }
    g_ctl.held[0] = found[0];
    g_ctl.held[1] = found[1];
    g_ctl.held_seq += 1;
}

// Real swing hits (BetterVR weapon.cpp hook_EnableWeaponAttackSensor: while the motion analyser reports an attack the
// weapon's attack sensor is set up as active, otherwise deactivated).
// TotK (traced 2026-11-20, STEREO_PORT_MAP / CONTROLS_PORT notes): the weapon's update main+0x5e93c8 starts and
// holds an attack while bit 0 is set in the flag word (+0xf0) of the player's weapon-slot record
// ([[player+0x228]+0x230] + 0x570 + slot*0x100). The only code that sets that bit is main+0x1b73ac0
// (x0 = that component, x1 = 0x30-byte request, w2 = slot); main+0x1b73b94 (component, slot) clears it and restores the
// record's defaults. Measured in a Y swing of a one-handed sword (slot 0): request = {1, 0, {1, 2}, {1, 0}, 1.0, 1.0,
// 0x16, 0}, held for about 12 frames. The same request is issued here for as long as the hand swing lasts.
#define SWING_HITS 1
typedef struct {
    uint64_t flags;   // +0x00 -> record +0x28
    uint16_t a;       // +0x08 -> record +0x30
    uint16_t pad0;
    uint32_t b[2];    // +0x0c -> record +0x34
    uint32_t c[2];    // +0x14 -> record +0x3c
    uint32_t pad1;
    uint32_t f[2];    // +0x20 -> record +0x48 (floats)
    uint32_t d;       // +0x28 -> record +0x50
    uint16_t e;       // +0x2c -> record +0x54
    uint16_t pad2;
} AttackRequest;
_Static_assert(sizeof(AttackRequest) == 0x30, "request size");
static void SwingUpdate(uint8_t* link) {
    static uint32_t last_seq, same, on;
    static uint8_t* on_comp;
    const uint32_t seq = g_ctl.swing_seq, s = g_ctl.swing[1];
    if (seq == last_seq) { if (same < 1000) same++; } else { same = 0; last_seq = seq; }
    uint8_t* c1 = *(uint8_t**)(link + 0x228);
    uint8_t* comp = IsGuestPointer((uint64_t)c1) ? *(uint8_t**)(c1 + 0x230) : 0;
    if (!IsGuestPointer((uint64_t)comp)) { on = 0; return; }
    // The game's own request (a button attack: the flag is set and it is not ours): kept per weapon type.
    static uint32_t req_of[4][12];
    static uint8_t req_have[4];
    const uint32_t wt = (g_held[1] >> 8) & 0xFF;
    volatile uint32_t* rec = (volatile uint32_t*)(comp + 0x570);
    if (!on && (rec[0xF0 / 4] & 1) && (g_held[1] & 0xFF) == EQ_MELEE && wt >= 1 && wt <= 3) {
        int changed = !req_have[wt];
        for (int k = 0; k < 12; k++) {
            const uint32_t v = rec[0x28 / 4 + k];
            if (k == 7) continue; // +0x44: written by the request function itself, not part of the request
            if (req_of[wt][k] != v) { req_of[wt][k] = v; changed = 1; }
        }
        req_have[wt] = 1;
        if (changed) {
            for (int k = 0; k < 12; k++) g_ctl.game_req[k] = req_of[wt][k];
            g_ctl.game_req_type = wt;
            g_ctl.game_req_seq += 1;
        }
    }
    // the layer's signal must be fresh (it writes every headset frame) and the right hand must hold a melee weapon
    const int want = SWING_HITS && (s & 1) && same < 30 && (g_held[1] & 0xFF) == EQ_MELEE;
    if (want) {
        AttackRequest r = {1, 0, 0, {1, 2}, {1, 0}, 0, {0x3F800000u, 0x3F800000u}, 0x16, 0, 0};
        if (wt >= 1 && wt <= 3 && req_have[wt]) { // this weapon type's own request, as the game issued it
            const uint32_t* q = req_of[wt];
            r.flags = q[0] | (uint64_t)q[1] << 32; // record +0x28
            r.a = (uint16_t)q[2];                  // +0x30
            r.b[0] = q[3]; r.b[1] = q[4];          // +0x34
            r.c[0] = q[5]; r.c[1] = q[6];          // +0x3c
            r.f[0] = q[8]; r.f[1] = q[9];          // +0x48
            r.d = q[10];                           // +0x50
            r.e = (uint16_t)q[11];                 // +0x54
        }
        ((void (*)(uint8_t*, AttackRequest*, uint32_t))(g_main + 0x1B73AC0ull))(comp, &r, 0);
        on = 1;
        on_comp = comp;
    } else if (on) {
        if (on_comp == comp) ((void (*)(uint8_t*, uint32_t))(g_main + 0x1B73B94ull))(comp, 0);
        on = 0;
    }
}
