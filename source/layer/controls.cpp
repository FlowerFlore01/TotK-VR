// TotK VR: OpenXR controller input.
//
// Ported from BetterVR (https://github.com/Crementif/BotW-BetterVR), src/rendering/openxr.cpp,
// src/utils/controller_bindings.h and src/hooking/controls.cpp:
//   Copyright (c) 2021 Crementif. MIT License: Permission is hereby granted, free of charge, to any
//   person obtaining a copy of this software and associated documentation files (the "Software"), to
//   deal in the Software without restriction, including without limitation the rights to use, copy,
//   modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
//   persons to whom the Software is furnished to do so, subject to the following conditions: The above
//   copyright notice and this permission notice shall be included in all copies or substantial
//   portions of the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
//
// Same action sets, action names and Oculus Touch bindings as BetterVR. Wii U VPAD buttons map 1:1 to
// the Switch buttons of the same name. Ported so far (milestone 3, no game state yet): BetterVR's
// in-game branch for the "normal" case (not climbing/paragliding/riding, no input prevention):
// jump, run/interact, crouch/scope, inventory/map, rune/D-pad menu, left trigger (lock-on), and both
// sticks with deadzone and direction bits. Not yet: menu context (needs in-game/menu detection),
// swings, bow aiming, mod menu, haptics, walking direction. Grips, body slots, quick menus, the shield
// gesture, parry, the context right trigger and the whistle were ported 2026-11-19 (CONTROLS_PORT_2026-11-19.md).
#include "controls.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "log.h"
#include "mailbox_layout.h"

namespace totkvr {

namespace {

constexpr std::string_view kTag = "Input";
// BetterVR defaults (mod_settings.h): kDefaultStickDeadzone, kDefaultAxisThreshold.
constexpr float kStickDeadzone = 0.15f;
constexpr float kAxisThreshold = 0.5f;
// One-shot presses stay down until this many more game frames have been presented, so the game's
// once-per-frame pad read sees them (BetterVR computes them inside the game's VPADRead instead).
constexpr uint64_t kPulseFrames = 2;

int64_t NowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

XrPath Path(XrInstance instance, const char* s) {
    XrPath p = XR_NULL_PATH;
    xrStringToPath(instance, s, &p);
    return p;
}

int32_t ToStick(float v) {
    const float scaled = std::round(v * static_cast<float>(npad::kStickMax));
    return static_cast<int32_t>(std::clamp(scaled, -static_cast<float>(npad::kStickMax),
                                           static_cast<float>(npad::kStickMax)));
}

} // namespace

void XrControls::CheckButtonState(bool buttonPressed, ButtonState& buttonState) {
    // BetterVR openxr.cpp CheckButtonState, unchanged apart from the clock type.
    buttonState.resetFrameFlags();

    constexpr int64_t longPressThreshold = 250'000'000; // 250 ms
    const bool down = buttonPressed;
    const int64_t now = NowNs();
    buttonState.down = down;
    buttonState.longHeld = false;
    if (buttonState.cancelled) { // BetterVR Cancel(): this press gives no more events
        if (!down) {
            buttonState.cancelled = false;
            buttonState.longFired = false;
            buttonState.longFired_stillPressed = false;
            buttonState.longFired_actedUpon = false;
        }
        buttonState.wasDownLastFrame = down;
        return;
    }

    if (down && !buttonState.wasDownLastFrame) {
        buttonState.pressStartTime = now;
        buttonState.lastEvent = ButtonState::Event::Pressed;
    }
    if (down) {
        const int64_t pressDuration = now - buttonState.pressStartTime;
        if (pressDuration >= longPressThreshold) {
            buttonState.longHeld = true;
            buttonState.lastEvent = ButtonState::Event::LongPress;
            buttonState.longFired = true;
            if (!buttonState.longFired_stillPressed) {
                buttonState.longFired_stillPressed = true;
                buttonState.longFired_actedUpon = true;
            }
        }
    } else {
        buttonState.longFired_stillPressed = false;
        buttonState.longFired_actedUpon = false;
    }
    if (!down && buttonState.wasDownLastFrame) {
        if (!buttonState.longFired) {
            buttonState.lastEvent = ButtonState::Event::ShortPress;
        } else {
            buttonState.longFired = false;
        }
    }
    buttonState.wasDownLastFrame = down;
}

bool XrControls::Create(XrInstance instance) {
    instance_ = instance;
    auto make_set = [&](const char* name, const char* localized, XrActionSet& out) {
        XrActionSetCreateInfo ci{XR_TYPE_ACTION_SET_CREATE_INFO};
        std::snprintf(ci.actionSetName, sizeof(ci.actionSetName), "%s", name);
        std::snprintf(ci.localizedActionSetName, sizeof(ci.localizedActionSetName), "%s", localized);
        ci.priority = 0;
        return XR_SUCCEEDED(xrCreateActionSet(instance, &ci, &out));
    };
    if (!make_set("gameplay_fps", "Gameplay", gameplay_) || !make_set("menu", "Menu Navigation", menu_)) {
        log::Error(kTag, "xrCreateActionSet failed; VR controllers disabled");
        Reset();
        return false;
    }
    const XrPath hands[2] = {Path(instance, "/user/hand/left"), Path(instance, "/user/hand/right")};
    bool ok = true;
    auto act = [&](XrActionSet set, const char* name, const char* localized, XrActionType type,
                   XrAction& out) {
        XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
        std::snprintf(ci.actionName, sizeof(ci.actionName), "%s", name);
        std::snprintf(ci.localizedActionName, sizeof(ci.localizedActionName), "%s", localized);
        ci.actionType = type;
        ci.countSubactionPaths = 2;
        ci.subactionPaths = hands;
        if (XR_FAILED(xrCreateAction(set, &ci, &out))) {
            log::Error(kTag, "xrCreateAction {} failed", name);
            ok = false;
        }
    };
    // Action set "gameplay_fps" (BetterVR openxr.cpp CreateActions).
    act(gameplay_, "pose", "Grip Pose", XR_ACTION_TYPE_POSE_INPUT, grip_pose_);
    act(gameplay_, "aim_pose", "Aim Pose", XR_ACTION_TYPE_POSE_INPUT, aim_pose_);
    act(gameplay_, "move", "Move", XR_ACTION_TYPE_VECTOR2F_INPUT, move_);
    act(gameplay_, "camera", "Camera Rotation", XR_ACTION_TYPE_VECTOR2F_INPUT, camera_);
    act(gameplay_, "ingame_modmenu", "Mod Menu", XR_ACTION_TYPE_BOOLEAN_INPUT, ingame_modmenu_);
    act(gameplay_, "grab_interact", "Interact / Pick up objects from floor or weapon from body slots",
        XR_ACTION_TYPE_FLOAT_INPUT, grab_interact_);
    act(gameplay_, "jump", "Jump", XR_ACTION_TYPE_BOOLEAN_INPUT, jump_);
    act(gameplay_, "run_interact_cancel",
        "Interact (Quick press) - Run/Cancel Interaction (Long press)", XR_ACTION_TYPE_BOOLEAN_INPUT,
        run_interact_);
    act(gameplay_, "userune_dpadmenu", "Use Rune (Quick press) - Dpad menu (Long press)",
        XR_ACTION_TYPE_BOOLEAN_INPUT, userune_dpadmenu_);
    act(gameplay_, "userighthanditem",
        "Use/Attack/Throw item held in right hand (Melee attacks/Draw bow/Throw object)",
        XR_ACTION_TYPE_BOOLEAN_INPUT, use_right_);
    act(gameplay_, "uselefthanditem", "Use item held in left hand (Rune/Shield Parry)",
        XR_ACTION_TYPE_BOOLEAN_INPUT, use_left_);
    act(gameplay_, "crouch_scope", "Crouch (Quick press) - Open Scope (Long press)",
        XR_ACTION_TYPE_BOOLEAN_INPUT, crouch_scope_);
    act(gameplay_, "ingame_inventory_map", "Open Inventory (Quick press) - Open Map (Long press)",
        XR_ACTION_TYPE_BOOLEAN_INPUT, ingame_inventory_map_);
    act(gameplay_, "rumble", "Rumble", XR_ACTION_TYPE_VIBRATION_OUTPUT, rumble_);
    // Not in BetterVR (its Oculus Touch profile has no d-pad at all, only its Steam Frame profile binds one): the
    // user's layout, 2026-11-19: thumb on the right controller's rest pad turns the left stick into the d-pad.
    act(gameplay_, "dpad_modifier", "D-pad on the left stick (hold)", XR_ACTION_TYPE_BOOLEAN_INPUT, dpad_modifier_);
    // Action set "menu".
    act(menu_, "pose", "Grip Pose", XR_ACTION_TYPE_POSE_INPUT, menu_grip_pose_);
    act(menu_, "aim_pose", "Aim Pose", XR_ACTION_TYPE_POSE_INPUT, menu_aim_pose_);
    act(menu_, "scroll", "Scroll (Right Thumbstick)", XR_ACTION_TYPE_VECTOR2F_INPUT, scroll_);
    act(menu_, "navigate", "Navigate (Left Thumbstick)", XR_ACTION_TYPE_VECTOR2F_INPUT, navigate_);
    act(menu_, "select", "Select (A Button)", XR_ACTION_TYPE_BOOLEAN_INPUT, select_);
    act(menu_, "cancel", "Back/Cancel (B Button)", XR_ACTION_TYPE_BOOLEAN_INPUT, cancel_);
    act(menu_, "sort", "Sort (Y Button)", XR_ACTION_TYPE_BOOLEAN_INPUT, sort_);
    act(menu_, "hold", "Hold (X Button)", XR_ACTION_TYPE_BOOLEAN_INPUT, hold_);
    act(menu_, "left_grip", "Switch To Left Tab (L Button)", XR_ACTION_TYPE_BOOLEAN_INPUT, left_grip_);
    act(menu_, "right_grip", "Switch To Right Tab (R Button)", XR_ACTION_TYPE_BOOLEAN_INPUT, right_grip_);
    act(menu_, "lefttrigger", "Left Trigger", XR_ACTION_TYPE_BOOLEAN_INPUT, left_trigger_);
    act(menu_, "righttrigger", "Right Trigger", XR_ACTION_TYPE_BOOLEAN_INPUT, right_trigger_);
    act(menu_, "inmenu_inventory_map",
        "Close Inventory (Wii U - Start Button) - Close Map (Wii U - Select Button)",
        XR_ACTION_TYPE_BOOLEAN_INPUT, inmenu_inventory_map_);
    act(menu_, "inmenu_modmenu", "Mod Menu", XR_ACTION_TYPE_BOOLEAN_INPUT, inmenu_modmenu_);
    act(menu_, "menu_dpad_modifier", "D-pad on the left stick (hold)", XR_ACTION_TYPE_BOOLEAN_INPUT, menu_dpad_modifier_);
    if (!ok) {
        Reset();
        return false;
    }

    // Oculus Touch bindings (BetterVR controller_bindings.h), verbatim paths.
    struct B {
        XrAction action;
        const char* path;
    };
    const B touch[] = {
        // === gameplay suggestions ===
        {grip_pose_, "/user/hand/left/input/grip/pose"},
        {grip_pose_, "/user/hand/right/input/grip/pose"},
        {aim_pose_, "/user/hand/left/input/aim/pose"},
        {aim_pose_, "/user/hand/right/input/aim/pose"},
        {move_, "/user/hand/left/input/thumbstick"},
        {camera_, "/user/hand/right/input/thumbstick"},
        {grab_interact_, "/user/hand/left/input/squeeze/value"},
        {grab_interact_, "/user/hand/right/input/squeeze/value"},
        {jump_, "/user/hand/right/input/b/click"},
        {run_interact_, "/user/hand/right/input/a/click"},
        {userune_dpadmenu_, "/user/hand/left/input/y/click"},
        {ingame_modmenu_, "/user/hand/left/input/x/click"},
        {use_left_, "/user/hand/left/input/trigger/value"},
        {use_right_, "/user/hand/right/input/trigger/value"},
        {crouch_scope_, "/user/hand/left/input/thumbstick/click"},
        {ingame_inventory_map_, "/user/hand/right/input/thumbstick/click"},
        {rumble_, "/user/hand/left/output/haptic"},
        {rumble_, "/user/hand/right/output/haptic"},
        {dpad_modifier_, "/user/hand/right/input/thumbrest/touch"},
        // === menu suggestions ===
        {menu_grip_pose_, "/user/hand/left/input/grip/pose"},
        {menu_grip_pose_, "/user/hand/right/input/grip/pose"},
        {menu_aim_pose_, "/user/hand/left/input/aim/pose"},
        {menu_aim_pose_, "/user/hand/right/input/aim/pose"},
        {scroll_, "/user/hand/right/input/thumbstick"},
        {navigate_, "/user/hand/left/input/thumbstick"},
        {select_, "/user/hand/right/input/a/click"},
        {cancel_, "/user/hand/right/input/b/click"},
        {sort_, "/user/hand/left/input/y/click"},
        {hold_, "/user/hand/left/input/x/click"},
        {left_grip_, "/user/hand/left/input/squeeze/value"},
        {right_grip_, "/user/hand/right/input/squeeze/value"},
        {left_trigger_, "/user/hand/left/input/trigger/value"},
        {right_trigger_, "/user/hand/right/input/trigger/value"},
        {inmenu_inventory_map_, "/user/hand/right/input/thumbstick/click"},
        {inmenu_modmenu_, "/user/hand/left/input/x/click"},
        {menu_dpad_modifier_, "/user/hand/right/input/thumbrest/touch"},
    };
    std::vector<XrActionSuggestedBinding> bindings;
    for (const B& b : touch) {
        bindings.push_back({b.action, Path(instance, b.path)});
    }
    XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    sb.interactionProfile = Path(instance, "/interaction_profiles/oculus/touch_controller");
    sb.countSuggestedBindings = static_cast<uint32_t>(bindings.size());
    sb.suggestedBindings = bindings.data();
    const XrResult r = xrSuggestInteractionProfileBindings(instance, &sb);
    if (XR_FAILED(r)) {
        log::Error(kTag, "Oculus Touch bindings rejected ({}); VR controllers disabled", static_cast<int>(r));
        Reset();
        return false;
    }
    return true;
}

bool XrControls::Attach(XrSession session) {
    attached_ = false;
    if (!gameplay_) {
        return false;
    }
    XrActionSet sets[2] = {gameplay_, menu_};
    XrSessionActionSetsAttachInfo ai{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    ai.countActionSets = 2;
    ai.actionSets = sets;
    const XrResult r = xrAttachSessionActionSets(session, &ai);
    if (XR_FAILED(r)) {
        log::Error(kTag, "xrAttachSessionActionSets failed ({})", static_cast<int>(r));
        return false;
    }
    // Grip pose spaces per hand (BetterVR openxr.cpp: xrCreateActionSpace for the pose action of each hand).
    hand_path_[0] = Path(instance_, "/user/hand/left");
    hand_path_[1] = Path(instance_, "/user/hand/right");
    for (int i = 0; i < 2; ++i) {
        XrActionSpaceCreateInfo sci{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        sci.action = grip_pose_;
        sci.subactionPath = hand_path_[i];
        sci.poseInActionSpace.orientation.w = 1.0f;
        if (XR_FAILED(xrCreateActionSpace(session, &sci, &grip_space_[i]))) {
            grip_space_[i] = XR_NULL_HANDLE;
            log::Error(kTag, "xrCreateActionSpace (grip {}) failed", i);
        }
    }
    attached_ = true;
    sync_error_logged_ = false;
    return true;
}

void XrControls::LocateHands(XrSession session, XrSpace base, XrTime time, XrPosef out[2], bool valid[2],
                             XrVector3f* velocity, bool* velocity_valid, XrVector3f* angular, bool* angular_valid) {
    for (int i = 0; i < 2; ++i) {
        valid[i] = false;
        if (velocity_valid) velocity_valid[i] = false;
        if (angular_valid) angular_valid[i] = false;
        if (!attached_ || !grip_space_[i] || !base) continue;
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = grip_pose_;
        gi.subactionPath = hand_path_[i];
        XrActionStatePose ps{XR_TYPE_ACTION_STATE_POSE};
        if (XR_FAILED(xrGetActionStatePose(session, &gi, &ps)) || !ps.isActive) continue;
        XrSpaceVelocity vel{XR_TYPE_SPACE_VELOCITY};
        XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
        loc.next = &vel;
        if (XR_FAILED(xrLocateSpace(grip_space_[i], base, time, &loc))) continue;
        if (velocity && velocity_valid && (vel.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT)) {
            velocity[i] = vel.linearVelocity;
            velocity_valid[i] = true;
        }
        if (angular && angular_valid && (vel.velocityFlags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT)) {
            angular[i] = vel.angularVelocity;
            angular_valid[i] = true;
        }
        const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        if ((loc.locationFlags & need) != need) continue;
        out[i] = loc.pose;
        valid[i] = true;
    }
}

void XrControls::Reset() {
    // Handles are destroyed together with the instance.
    *this = XrControls{};
}

bool XrControls::Bool(XrSession session, XrAction action) const {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = action;
    XrActionStateBoolean s{XR_TYPE_ACTION_STATE_BOOLEAN};
    return XR_SUCCEEDED(xrGetActionStateBoolean(session, &gi, &s)) && s.isActive && s.currentState;
}

float XrControls::Float(XrSession session, XrAction action) const {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = action;
    XrActionStateFloat s{XR_TYPE_ACTION_STATE_FLOAT};
    return XR_SUCCEEDED(xrGetActionStateFloat(session, &gi, &s)) && s.isActive ? s.currentState : 0.0f;
}

XrVector2f XrControls::Vec2(XrSession session, XrAction action) const {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = action;
    XrActionStateVector2f s{XR_TYPE_ACTION_STATE_VECTOR2F};
    if (XR_SUCCEEDED(xrGetActionStateVector2f(session, &gi, &s)) && s.isActive) {
        return s.currentState;
    }
    return {0.0f, 0.0f};
}

float XrControls::FloatOf(XrSession session, XrAction action, int hand) const {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = action;
    gi.subactionPath = hand_path_[hand];
    XrActionStateFloat s{XR_TYPE_ACTION_STATE_FLOAT};
    return XR_SUCCEEDED(xrGetActionStateFloat(session, &gi, &s)) && s.isActive ? s.currentState : 0.0f;
}

void XrControls::SetTracking(const XrPosef& head, const XrPosef hands[2], const bool valid[2],
                             const XrVector3f velocity[2], const bool velocity_valid[2]) {
    head_ = head;
    for (int i = 0; i < 2; ++i) {
        hand_[i] = hands[i];
        hand_valid_[i] = valid[i];
        hand_vel_[i] = velocity[i];
        hand_vel_valid_[i] = velocity_valid[i];
    }
    have_tracking_ = true;
}

void XrControls::SetHeld(uint32_t left, uint32_t right) {
    const uint32_t held[2] = {left, right};
    for (int i = 0; i < 2; ++i) {
        const uint32_t type = held[i] & 0xff;
        occupied_[i] = ((held[i] >> 16) & 0xff) != 0;
        equip_[i] = type <= static_cast<uint32_t>(Equip::Throwable) ? static_cast<Equip>(type) : Equip::None;
        // BetterVR isThrowableObjectHeld comes from the held actor's flags; here: something that is not a weapon,
        // bow, shield or arrow is carried in the hand.
        if (equip_[i] == Equip::None && occupied_[i]) equip_[i] = Equip::Throwable;
    }
}

// BetterVR ProcessHandGesture (controls.cpp 196-249): the hand relative to the headset.
XrControls::Gesture XrControls::GestureOf(int hand) const {
    Gesture g;
    if (!have_tracking_ || !hand_valid_[hand]) {
        return g;
    }
    constexpr float kShoulderRadius = 0.35f, kMouthRadius = 0.2f;
    constexpr float kMinGuardOffsetY = 0.40f, kMaxGuardOffsetY = 0.60f, kGuardHeightMin = 1.60f, kGuardHeightMax = 2.00f;
    const XrQuaternionf& q = head_.orientation;
    auto rotate = [&](float x, float y, float z, float out[3]) { // q * v * q^-1
        const float tx = 2.0f * (q.y * z - q.z * y), ty = 2.0f * (q.z * x - q.x * z), tz = 2.0f * (q.x * y - q.y * x);
        out[0] = x + q.w * tx + (q.y * tz - q.z * ty);
        out[1] = y + q.w * ty + (q.z * tx - q.x * tz);
        out[2] = z + q.w * tz + (q.x * ty - q.y * tx);
    };
    float fwd[3], right[3];
    rotate(0.0f, 0.0f, -1.0f, fwd);
    rotate(1.0f, 0.0f, 0.0f, right);
    fwd[1] = 0.0f;
    const float flen = std::sqrt(fwd[0] * fwd[0] + fwd[2] * fwd[2]);
    if (flen < 0.01f) { fwd[0] = 0.0f; fwd[2] = -1.0f; } else { fwd[0] /= flen; fwd[2] /= flen; }
    const float hx = hand_[hand].position.x - head_.position.x, hy = hand_[hand].position.y - head_.position.y,
                hz = hand_[hand].position.z - head_.position.z;
    g.valid = true;
    g.behindHead = fwd[0] * hx + fwd[2] * hz < 0.0f;
    g.onLeftSide = right[0] * hx + right[1] * hy + right[2] * hz < 0.0f;
    g.closeToHead = hx * hx + hy * hy + hz * hz < kShoulderRadius * kShoulderRadius;
    // the mouth: 8 cm ahead of and 10 cm below the eyes
    const float mx = hx - fwd[0] * 0.08f, my = hy + 0.10f, mz = hz - fwd[2] * 0.08f;
    g.closeToMouth = mx * mx + my * my + mz * mz < kMouthRadius * kMouthRadius;
    const float t = std::clamp((head_.position.y - kGuardHeightMin) / (kGuardHeightMax - kGuardHeightMin), 0.0f, 1.0f);
    const float guard_offset = kMinGuardOffsetY + (kMaxGuardOffsetY - kMinGuardOffsetY) * t;
    g.nearChestHeight = hand_[hand].position.y > head_.position.y - guard_offset;
    return g;
}

// the left shoulder holds the bow, the right shoulder the melee weapon (BetterVR IsBodySlotItemInHand)
bool XrControls::SlotItemInHand(Slot slot) const {
    switch (slot) {
    case Slot::LeftShoulder: return equip_[0] == Equip::Bow;
    case Slot::RightShoulder: return equip_[1] == Equip::Melee;
    default: return false;
    }
}

// BetterVR EquipFromBodySlot: false when the slot's item is already in hand.
bool XrControls::EquipFromBodySlot(Slot slot, uint64_t game_frame) {
    if (slot == Slot::None || SlotItemInHand(slot)) {
        return false;
    }
    if (slot == Slot::LeftShoulder) {
        AddPulse(npad::ZR, game_frame);
        last_equip_held_ = Equip::Bow;
    } else {
        AddPulse(npad::Y, game_frame);
        last_equip_held_ = Equip::Melee;
    }
    return true;
}

void XrControls::ToggleBodySlotEquip(Slot slot, uint64_t game_frame) {
    if (!EquipFromBodySlot(slot, game_frame)) {
        AddPulse(npad::B, game_frame); // already in hand: put it away
    }
}

// BetterVR OpenDpadMenuBodySlots: a long grip over a shoulder opens that slot's quick menu. (Its third case, the
// rune menu from the waist, and the arrow menu are BotW-only and not ported.)
bool XrControls::OpenQuickMenuFromSlot(ButtonState::Event event, const Gesture& g, uint64_t& hold, uint64_t game_frame) {
    if (event != ButtonState::Event::LongPress || dpad_menu_requested_) {
        return false;
    }
    if (OverRightShoulder(g)) {
        if (equip_[0] == Equip::Bow) {
            return false; // BotW: arrow menu. TotK has no arrow types (see CONTROLS_PORT).
        }
        if (equip_[1] == Equip::Melee) dpad_selection_equipped_ = true;
        hold |= npad::Right;
        last_dpad_menu_ = Equip::Melee;
    } else if (OverLeftShoulder(g)) {
        if (equip_[1] == Equip::Melee) {
            hold |= npad::Left;
            last_dpad_menu_ = Equip::Shield;
        } else {
            if (equip_[0] != Equip::Bow) {
                AddPulse(npad::ZR, game_frame); // force a bow equip so the bow menu opens
            } else {
                dpad_selection_equipped_ = true;
            }
            hold |= npad::Right;
            last_dpad_menu_ = Equip::Bow;
        }
    } else {
        return false;
    }
    dpad_menu_requested_ = true;
    return true;
}

// BetterVR ProcessLeftHandInGameInput / ProcessRightHandInGameInput (controls.cpp 541-760), the parts that do not
// need BotW-only state.
void XrControls::ProcessHand(int hand, const Gesture& g, bool trigger, uint64_t& hold, uint64_t game_frame, int64_t now,
                             float dt) {
    using Ev = ButtonState::Event;
    ButtonState& grab = grabState_[hand];
    const Ev grab_event = grab.lastEvent;
    const bool grab_short = grab_event == Ev::ShortPress;
    const bool current_grab = grab.IsDown() || (grab_short && pull_slot_[hand] != Slot::None);

    if (hand == 0) {
        // Shield guard gesture: only with a shield in the left and a melee weapon in the right hand, so two-handed
        // weapons and a quick shield draw do not trigger it.
        if (!trigger && equip_[0] == Equip::Shield && equip_[1] == Equip::Melee && g.valid && g.nearChestHeight) {
            hold |= npad::ZL;
            shield_guarding_ = true;
        } else if (!trigger) {
            shield_guarding_ = false;
        }
        // Parry: a sharp push of the shield hand while guarding.
        constexpr float kParryAcceleration = 35.0f;
        const float speed = hand_vel_valid_[0]
                                ? std::sqrt(hand_vel_[0].x * hand_vel_[0].x + hand_vel_[0].y * hand_vel_[0].y +
                                            hand_vel_[0].z * hand_vel_[0].z)
                                : 0.0f;
        const float acceleration = dt > 0.0f ? (speed - prev_left_speed_) / dt : 0.0f;
        prev_left_speed_ = speed;
        if (acceleration > kParryAcceleration && equip_[0] == Equip::Shield && shield_guarding_) {
            AddPulse(npad::A, game_frame);
        }
    }

    if (OverLeftShoulder(g) || OverRightShoulder(g)) {
        if (OpenQuickMenuFromSlot(grab_event, g, hold, game_frame)) {
            pull_slot_[hand] = Slot::None;
            grab.Cancel();
            return;
        }
        if (!prevent_grab_ && grab_short) {
            ToggleBodySlotEquip(SlotUnder(g), game_frame);
            prevent_grab_ = true;
            prevent_grab_time_ = now;
        }
        if (hand == 1) {
            if (trigger) {
                // keep shooting, or throw the melee weapon, with the hand at the shoulder
                if (equip_[0] == Equip::Bow) {
                    hold |= npad::ZR;
                    trigger_over_slot_ = true;
                } else if (equip_[1] == Equip::Melee) {
                    hold |= npad::R;
                    trigger_over_slot_ = true;
                }
            } else {
                trigger_over_slot_ = false;
            }
        }
        return; // no normal input while over a slot
    }
    if (current_grab) { // pressed over a slot, then pulled away: equip
        EquipFromBodySlot(pull_slot_[hand], game_frame);
        if (pull_slot_[hand] != Slot::None) {
            pull_slot_[hand] = Slot::None;
            grab.Cancel();
            return;
        }
    }
    if (grab_short && !prevent_grab_) {
        AddPulse(npad::A, game_frame); // interact / pick up
    }
    if (NotOverAnySlot(g) && grab.IsLongHeld() && !prevent_grab_) {
        hold |= npad::A; // held grip = held A (pulling the Master Sword)
    }
}

void XrControls::AddPulse(uint64_t bits, uint64_t game_frame) {
    pulse_bits_ |= bits;
    pulse_until_frame_ = game_frame + kPulseFrames;
}

MailboxInput XrControls::Update(XrSession session, bool focused, uint64_t game_frame, bool in_game) {
    MailboxInput out{};
    if (!attached_ || !focused) {
        pulse_bits_ = 0;
        old_stick_hold_ = 0;
        return out;
    }
    // Only one set is synced at a time, like BetterVR (UpdateActions picks it from inMenu).
    XrActiveActionSet active{in_game ? gameplay_ : menu_, XR_NULL_PATH};
    XrActionsSyncInfo si{XR_TYPE_ACTIONS_SYNC_INFO};
    si.countActiveActionSets = 1;
    si.activeActionSets = &active;
    const XrResult r = xrSyncActions(session, &si);
    if (r != XR_SUCCESS) {
        if (XR_FAILED(r) && !sync_error_logged_) {
            log::Error(kTag, "xrSyncActions failed ({})", static_cast<int>(r));
            sync_error_logged_ = true;
        }
        return out;
    }
    if (game_frame >= pulse_until_frame_) {
        pulse_bits_ = 0;
    }
    // Left X is BetterVR's mod-menu button (long press) and, in menus, "hold" (X).
    using Ev = ButtonState::Event;

    // processInputPrevention: 400 ms of no "gated" inputs after switching between game and menu.
    const int64_t now = NowNs();
    constexpr int64_t kPreventDelay = 400'000'000;
    if (in_game != was_in_game_) {
        prevent_inputs_ = true;
        prevent_inputs_time_ = now;
    }
    if (prevent_inputs_ && now >= prevent_inputs_time_ + kPreventDelay) {
        prevent_inputs_ = false;
    }
    was_in_game_ = in_game;

    uint64_t hold = 0;
    XrVector2f ls{}, rs{};
    constexpr int64_t kPreventGrabDelay = 400'000'000;
    if (prevent_grab_ && now >= prevent_grab_time_ + kPreventGrabDelay) {
        prevent_grab_ = false;
    }
    const float dt = prev_update_ns_ ? static_cast<float>(now - prev_update_ns_) * 1e-9f : 0.0f;
    prev_update_ns_ = now;
    // Grips: analog over 0.51 in the game (BetterVR grab threshold), the menu set's grip buttons in menus.
    const bool grip_down[2] = {in_game ? FloatOf(session, grab_interact_, 0) > 0.51f : Bool(session, left_grip_),
                               in_game ? FloatOf(session, grab_interact_, 1) > 0.51f : Bool(session, right_grip_)};
    CheckButtonState(grip_down[0], grabState_[0]);
    CheckButtonState(grip_down[1], grabState_[1]);
    const Gesture gesture[2] = {GestureOf(0), GestureOf(1)};
    // BetterVR UpdatePullSlots: the slot a grip was pressed over.
    for (int side = 0; side < 2; ++side) {
        if (!grabState_[side].IsDown() && grabState_[side].lastEvent != Ev::ShortPress) {
            pull_slot_[side] = Slot::None;
        } else if (grabState_[side].lastEvent == Ev::Pressed) {
            pull_slot_[side] = SlotUnder(gesture[side]);
        }
    }
    // BetterVR KeepDpadMenuOpen / CloseDpadMenu: the quick menu stays open while a grip is held.
    if (dpad_menu_requested_) {
        if (!grip_down[0] && !grip_down[1]) {
            dpad_menu_requested_ = false;
            was_dpad_menu_open_ = true;
        } else if (last_dpad_menu_ == Equip::Shield) {
            hold |= npad::Left;
        } else if (last_dpad_menu_ == Equip::Melee || last_dpad_menu_ == Equip::Bow) {
            hold |= npad::Right;
        }
    }
    const bool holding_quick_menu = dpad_menu_requested_ || dpad_latch_ != 0;
    if (in_game) {
        // BetterVR EquipWeaponOnDpadMenuExit: draw what was picked, unless it was in hand already.
        if (was_dpad_menu_open_) {
            if (!dpad_selection_equipped_) {
                if (last_dpad_menu_ == Equip::Melee) {
                    AddPulse(npad::Y, game_frame);
                    last_equip_held_ = Equip::Melee;
                } else if (last_dpad_menu_ == Equip::Bow) {
                    AddPulse(npad::ZR, game_frame);
                    last_equip_held_ = Equip::Bow;
                }
            }
            dpad_selection_equipped_ = false;
            was_dpad_menu_open_ = false;
            last_dpad_menu_ = Equip::None;
        }
        CheckButtonState(Bool(session, crouch_scope_), crouch_scopeState_);
        CheckButtonState(Bool(session, run_interact_), runState_);
        CheckButtonState(Bool(session, userune_dpadmenu_), useRune_runeMenuState_);
        CheckButtonState(Bool(session, ingame_inventory_map_), inventory_mapState_);

        // BetterVR hook_InjectXRInput, in-game branch (normal case).
        if (!prevent_inputs_) {
            if (Bool(session, jump_)) {
                hold |= npad::X; // jump_cancel -> VPAD_BUTTON_X
            }
            if (crouch_scopeState_.lastEvent == Ev::LongPress) {
                hold |= npad::StickR; // scope
            }
            if (inventory_mapState_.lastEvent == Ev::ShortPress) {
                AddPulse(npad::Plus, game_frame); // inventory
                map_open_ = false;
            }
            if (inventory_mapState_.lastEvent == Ev::LongPress) {
                hold |= npad::Minus; // map
                map_open_ = true;
            }
        }
        if (crouch_scopeState_.lastEvent == Ev::ShortPress) {
            AddPulse(npad::StickL, game_frame); // crouch
        }
        // openDpadMenuRuneButton: D-pad up opens the rune/ability menu. (BetterVR's keep-open and
        // re-equip state machine needs equip state from the game; not ported yet.)
        // TotK (user layout 2026-11-19): the ability button. Short = L (use the ability), held = L held (the
        // ability wheel, picked with the right stick while held).
        ability_hold_ = useRune_runeMenuState_.IsLongHeld();
        if (ability_hold_) {
            hold |= npad::L;
        }
        // Left X held = R (the game's R: rotate in Ultrahand, throw what is carried, ...).
        r_held_ = Bool(session, ingame_modmenu_);
        if (r_held_) {
            hold |= npad::R;
        }
        if (useRune_runeMenuState_.lastEvent == Ev::ShortPress) {
            AddPulse(npad::L, game_frame); // equip rune / ability
        }
        if (runState_.lastEvent == Ev::LongPress) {
            hold |= npad::B; // run
        } else if (Bool(session, run_interact_)) {
            hold |= npad::A; // interact
        }
        const bool left_trigger = Bool(session, use_left_);
        const bool right_trigger = Bool(session, use_right_);
        // Whistle: both hands at the mouth with both grips held (BetterVR ProcessGameplayInput).
        if (OverMouth(gesture[0]) && OverMouth(gesture[1]) && grabState_[0].IsDown() && grabState_[1].IsDown()) {
            hold |= npad::Down;
        }
        ProcessHand(0, gesture[0], left_trigger, hold, game_frame, now, dt);
        ProcessHand(1, gesture[1], right_trigger, hold, game_frame, now, dt);
        // BetterVR ProcessLeftTriggerBindings: ZL (lock on / guard); if ZL was already held by the guard
        // gesture it is let go for one frame so the lock-on camera triggers again.
        if (!left_trigger) {
            locking_on_ = false;
        } else if (!locking_on_ && (prev_hold_ & npad::ZL)) {
            hold &= ~static_cast<uint64_t>(npad::ZL);
        } else {
            hold |= npad::ZL;
            locking_on_ = true;
            shield_guarding_ = true;
        }
        // BetterVR ProcessRightTriggerBindings: by what is in the hands.
        if (!OverRightShoulder(gesture[1])) {
            if (!right_trigger) {
                trigger_over_slot_ = false;
            } else if (occupied_[0] || occupied_[1] || equip_[0] != Equip::None || equip_[1] != Equip::None) {
                if (equip_[0] == Equip::Throwable || equip_[1] == Equip::Throwable) {
                    hold |= npad::R; // throw the carried object
                } else if (equip_[0] == Equip::Bow || last_equip_held_ == Equip::Bow) {
                    hold |= npad::ZR; // shoot
                } else if (!trigger_over_slot_) {
                    hold |= npad::Y; // melee attack
                }
            } else if (last_equip_held_ == Equip::Bow) {
                hold |= npad::ZR; // nothing in hand: draw what was held last
            } else {
                hold |= npad::Y;
            }
        }
        if (equip_[0] == Equip::Bow) last_equip_held_ = Equip::Bow;
        else if (equip_[1] == Equip::Melee) last_equip_held_ = Equip::Melee;
        ls = Vec2(session, move_);
        rs = Vec2(session, camera_);
        // While left X (R) is held the right stick is the d-pad (Ultrahand: R + d-pad rotates) and does not turn.
        if (r_held_) {
            constexpr float kDpad = 0.5f;
            if (std::abs(rs.y) >= std::abs(rs.x)) {
                if (rs.y >= kDpad) hold |= npad::Up;
                else if (rs.y <= -kDpad) hold |= npad::Down;
            } else {
                if (rs.x >= kDpad) hold |= npad::Right;
                else if (rs.x <= -kDpad) hold |= npad::Left;
            }
            rs = {0.0f, 0.0f};
        }
    } else {
        // BetterVR processMenuInput. (closeDpadMenu is always false until the D-pad menu state
        // machine is ported, so sort always maps to Y.)
        CheckButtonState(Bool(session, hold_), holdState_);
        const bool inventory_map = Bool(session, inmenu_inventory_map_);
        CheckButtonState(inventory_map, inventory_mapState_);
        // The ability wheel (left Y held = L held) stays open while the game counts as a menu: left Y is "sort" in
        // this set; it keeps L held until it is released and does not sort meanwhile.
        if (ability_hold_) {
            if (Bool(session, sort_)) hold |= npad::L;
            else ability_hold_ = false;
        } else if (!holding_quick_menu && Bool(session, sort_)) {
            hold |= npad::Y;
        }
        if (!prevent_inputs_) {
            if (Bool(session, cancel_)) {
                hold |= npad::B;
            }
            if (inventory_map) {
                hold |= map_open_ ? npad::Minus : npad::Plus;
            }
        }
        if (Bool(session, select_)) {
            hold |= npad::A;
        }
        if (!holding_quick_menu && Bool(session, left_trigger_)) {
            hold |= npad::L;
        }
        if (!holding_quick_menu && Bool(session, right_trigger_)) {
            hold |= npad::R;
        }
        if (holdState_.lastEvent == Ev::ShortPress) {
            AddPulse(npad::X, game_frame);
        }
        ls = Vec2(session, navigate_);
        rs = Vec2(session, scroll_);
        r_held_ = false;
    }
    // D-pad on the left stick. Armed by touching the right thumb rest while the left stick is centred; the first
    // direction pushed past half is then HELD for as long as the stick stays pushed, thumb rest or not (the right
    // thumb is needed on the right stick to pick in a quick menu). Same in the game and in menus.
    {
        constexpr float kPress = 0.5f, kKeep = 0.3f;
        const float ax = std::abs(ls.x), ay = std::abs(ls.y);
        if (dpad_latch_) {
            const float along = dpad_latch_ == npad::Up ? ls.y : dpad_latch_ == npad::Down ? -ls.y :
                                dpad_latch_ == npad::Right ? ls.x : -ls.x;
            if (along >= kKeep) {
                hold |= dpad_latch_;
                ls = {0.0f, 0.0f};
            } else {
                dpad_latch_ = 0;
                dpad_armed_ = false;
            }
        } else {
            if (!Bool(session, in_game ? dpad_modifier_ : menu_dpad_modifier_)) dpad_armed_ = false;
            else if (ax < kKeep && ay < kKeep) dpad_armed_ = true;
            if (dpad_armed_) {
                if (ax >= kPress || ay >= kPress) {
                    dpad_latch_ = ay >= ax ? (ls.y > 0 ? npad::Up : npad::Down) : (ls.x > 0 ? npad::Right : npad::Left);
                    hold |= dpad_latch_;
                    dpad_armed_ = false;
                }
                ls = {0.0f, 0.0f};
            }
        }
    }

    // Sticks: per-axis deadzone, then processJoystickInput's direction bits with hysteresis.
    for (XrVector2f* v : {&ls, &rs}) {
        if (std::abs(v->x) < kStickDeadzone) v->x = 0.0f;
        if (std::abs(v->y) < kStickDeadzone) v->y = 0.0f;
    }
    const float thr = kAxisThreshold;
    const float hthr = kAxisThreshold * 0.5f;
    const uint64_t old = old_stick_hold_;
    uint64_t stick_hold = 0;
    auto dir = [&](float x, float y, uint64_t left, uint64_t right, uint64_t down, uint64_t up) {
        if (x <= -thr || ((old & left) && x <= -hthr)) stick_hold |= left;
        else if (x >= thr || ((old & right) && x >= hthr)) stick_hold |= right;
        if (y <= -thr || ((old & down) && y <= -hthr)) stick_hold |= down;
        else if (y >= thr || ((old & up) && y >= hthr)) stick_hold |= up;
    };
    dir(ls.x, ls.y, npad::StickLLeft, npad::StickLRight, npad::StickLDown, npad::StickLUp);
    dir(rs.x, rs.y, npad::StickRLeft, npad::StickRRight, npad::StickRDown, npad::StickRUp);
    old_stick_hold_ = stick_hold;

    prev_hold_ = hold;
    out.active = true;
    out.buttons = hold | pulse_bits_ | stick_hold;
    out.stick_l[0] = ToStick(ls.x);
    out.stick_l[1] = ToStick(ls.y);
    out.stick_r[0] = ToStick(rs.x);
    out.stick_r[1] = ToStick(rs.y);
    return out;
}

} // namespace totkvr
