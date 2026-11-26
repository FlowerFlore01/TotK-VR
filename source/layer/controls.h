// TotK VR: OpenXR controller input, ported from BetterVR (see controls.cpp for scope and license).
#pragma once

#include <openxr/openxr.h>

#include <cstdint>

#include "mailbox.h"

namespace totkvr {

class XrControls {
public:
    // Instance level: action sets, actions and suggested bindings. Call right after xrCreateInstance.
    bool Create(XrInstance instance);
    // Per session, before the first xrSyncActions.
    bool Attach(XrSession session);
    // The instance was destroyed (action handles die with it).
    void Reset();
    // Syncs actions and computes this frame's pad state. game_frame = Lichii's present count (one
    // per game frame), used to keep one-shot presses visible for a whole game frame.
    // in_game: BetterVR's !IsShowingMenu() (gameplay_fps set) vs menu (menu set).
    MailboxInput Update(XrSession session, bool focused, uint64_t game_frame, bool in_game);
    // Controller grip poses in `base` at `time` (left, right); false where the pose is not active or not located.
    // velocity / velocity_valid (optional): linear velocity of each grip in `base`.
    void LocateHands(XrSession session, XrSpace base, XrTime time, XrPosef out[2], bool valid[2],
                     XrVector3f* velocity = nullptr, bool* velocity_valid = nullptr,
                     XrVector3f* angular = nullptr, bool* angular_valid = nullptr);
    // Head and hands in one space, for the body-slot gestures (BetterVR ProcessHandGesture). Used by the next Update.
    void SetTracking(const XrPosef& head, const XrPosef hands[2], const bool valid[2], const XrVector3f velocity[2],
                     const bool velocity_valid[2]);
    // What Link holds per hand, from the module (held.inc): equip type | weapon type << 8 | occupied << 16.
    void SetHeld(uint32_t left, uint32_t right);
    // A quick menu is being held open by a grip: the right stick picks in it (no first-person turning then).
    bool QuickMenuHeld() const {
        return dpad_menu_requested_ || ability_hold_ || dpad_latch_ != 0 || r_held_;
    }

private:
    struct ButtonState {
        enum class Event { None, Pressed, ShortPress, LongPress };
        Event lastEvent = Event::None;
        bool wasDownLastFrame = false;
        bool longFired = false;
        bool longFired_stillPressed = false;
        bool longFired_actedUpon = false;
        int64_t pressStartTime = 0;
        bool down = false;
        bool longHeld = false;
        bool cancelled = false; // BetterVR Cancel(): no more events from this press
        void resetFrameFlags() { lastEvent = Event::None; }
        bool IsDown() const { return down && !cancelled; }
        bool IsLongHeld() const { return longHeld && !cancelled; }
        void Cancel() { cancelled = true; lastEvent = Event::None; }
    };
    static void CheckButtonState(bool buttonPressed, ButtonState& buttonState);
    bool Bool(XrSession session, XrAction action) const;
    float Float(XrSession session, XrAction action) const;
    XrVector2f Vec2(XrSession session, XrAction action) const;
    void AddPulse(uint64_t bits, uint64_t game_frame);
    float FloatOf(XrSession session, XrAction action, int hand) const;

    // BetterVR EquipType (module held.inc uses the same numbers).
    enum class Equip : uint32_t { None, Melee, Shield, Bow, Arrow, Slate, Glove, Throwable };
    enum class Slot { None, LeftShoulder, RightShoulder };
    struct Gesture {
        bool valid = false;
        bool behindHead = false, closeToHead = false, closeToMouth = false, nearChestHeight = false, onLeftSide = false;
    };
    Gesture GestureOf(int hand) const;
    static bool OverLeftShoulder(const Gesture& g) { return g.valid && g.behindHead && g.closeToHead && g.onLeftSide; }
    static bool OverRightShoulder(const Gesture& g) { return g.valid && g.behindHead && g.closeToHead && !g.onLeftSide; }
    static bool OverMouth(const Gesture& g) { return g.valid && g.closeToMouth && !g.behindHead; }
    static bool NotOverAnySlot(const Gesture& g) { return !g.valid || (!g.behindHead && !g.closeToMouth); }
    static Slot SlotUnder(const Gesture& g) {
        return OverLeftShoulder(g) ? Slot::LeftShoulder : OverRightShoulder(g) ? Slot::RightShoulder : Slot::None;
    }
    bool SlotItemInHand(Slot slot) const;
    bool EquipFromBodySlot(Slot slot, uint64_t game_frame);
    void ToggleBodySlotEquip(Slot slot, uint64_t game_frame);
    bool OpenQuickMenuFromSlot(ButtonState::Event event, const Gesture& g, uint64_t& hold, uint64_t game_frame);
    void ProcessHand(int hand, const Gesture& g, bool trigger, uint64_t& hold, uint64_t game_frame, int64_t now, float dt);

    XrInstance instance_ = XR_NULL_HANDLE;
    XrActionSet gameplay_ = XR_NULL_HANDLE;
    XrActionSet menu_ = XR_NULL_HANDLE;
    bool attached_ = false;
    bool sync_error_logged_ = false;

    // gameplay_fps
    XrAction grip_pose_ = XR_NULL_HANDLE, aim_pose_ = XR_NULL_HANDLE;
    XrSpace grip_space_[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    XrPath hand_path_[2] = {XR_NULL_PATH, XR_NULL_PATH};
    XrAction move_ = XR_NULL_HANDLE, camera_ = XR_NULL_HANDLE;
    XrAction ingame_modmenu_ = XR_NULL_HANDLE, grab_interact_ = XR_NULL_HANDLE;
    XrAction jump_ = XR_NULL_HANDLE, run_interact_ = XR_NULL_HANDLE;
    XrAction userune_dpadmenu_ = XR_NULL_HANDLE, use_right_ = XR_NULL_HANDLE;
    XrAction use_left_ = XR_NULL_HANDLE, crouch_scope_ = XR_NULL_HANDLE;
    XrAction ingame_inventory_map_ = XR_NULL_HANDLE, rumble_ = XR_NULL_HANDLE;
    XrAction dpad_modifier_ = XR_NULL_HANDLE; // right thumb rest touched: the left stick is the d-pad
    XrAction menu_dpad_modifier_ = XR_NULL_HANDLE; // the same in the menu set
    // menu
    XrAction menu_grip_pose_ = XR_NULL_HANDLE, menu_aim_pose_ = XR_NULL_HANDLE;
    XrAction scroll_ = XR_NULL_HANDLE, navigate_ = XR_NULL_HANDLE, select_ = XR_NULL_HANDLE;
    XrAction cancel_ = XR_NULL_HANDLE, sort_ = XR_NULL_HANDLE, hold_ = XR_NULL_HANDLE;
    XrAction left_grip_ = XR_NULL_HANDLE, right_grip_ = XR_NULL_HANDLE;
    XrAction left_trigger_ = XR_NULL_HANDLE, right_trigger_ = XR_NULL_HANDLE;
    XrAction inmenu_inventory_map_ = XR_NULL_HANDLE, inmenu_modmenu_ = XR_NULL_HANDLE;

    ButtonState crouch_scopeState_, runState_, useRune_runeMenuState_, inventory_mapState_, holdState_;
    ButtonState grabState_[2];
    Equip equip_[2] = {Equip::None, Equip::None};
    bool occupied_[2] = {false, false};
    Equip last_equip_held_ = Equip::None;
    bool have_tracking_ = false;
    XrPosef head_{}, hand_[2]{};
    bool hand_valid_[2] = {false, false};
    XrVector3f hand_vel_[2]{};
    bool hand_vel_valid_[2] = {false, false};
    Slot pull_slot_[2] = {Slot::None, Slot::None};
    bool prevent_grab_ = false;
    int64_t prevent_grab_time_ = 0;
    bool dpad_menu_requested_ = false, was_dpad_menu_open_ = false, dpad_selection_equipped_ = false;
    Equip last_dpad_menu_ = Equip::None;
    bool locking_on_ = false, shield_guarding_ = false, trigger_over_slot_ = false;
    float prev_left_speed_ = 0.0f;
    int64_t prev_update_ns_ = 0;
    uint64_t prev_hold_ = 0;
    bool map_open_ = false;
    bool was_in_game_ = true;
    bool prevent_inputs_ = false;
    int64_t prevent_inputs_time_ = 0;
    uint64_t old_stick_hold_ = 0;
    uint64_t dpad_latch_ = 0;  // d-pad direction held by the left stick (after the thumb rest armed it)
    bool dpad_armed_ = false;  // thumb rest touched with the left stick centred
    bool r_held_ = false;      // left X held in the game (= R): the right stick is the d-pad
    bool ability_hold_ = false; // left Y held long: L held (the ability wheel), in the game and in the menu set
    uint64_t pulse_bits_ = 0;
    uint64_t pulse_until_frame_ = 0;
};

} // namespace totkvr
