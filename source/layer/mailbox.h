// TotK VR: finds the input mailbox in Lichii's guest memory and writes it.
#pragma once

#include <cstdint>
#include <memory>

namespace totkvr {

class GuestMemory;

struct MailboxInput {
    bool active = false;
    uint64_t buttons = 0;
    int32_t stick_l[2]{};
    int32_t stick_r[2]{};
};

struct MailboxHead {
    bool active = false;
    float fov_override = 0.0f;  // radians, 0 = game's own
    float inv[3][4]{};          // inverse head pose, row-major 3x4
    uint32_t pose_seq = 0;
    bool ui_split = false;      // ask the game for the 3D/UI marker clear
    uint64_t fp_pos = 0;        // first person: guest address of Link's position, 0 = third person
    float fp_back = 0.0f;       // eye = position - fp_back * forward (m)
    float fp_height = 0.0f;     // eye height above Link's position (m)
};

// Background search for the mailbox (written into TotK's code by the exefs patch). Finding it also
// means "TotK is running with the TotK VR patch". Thread-safe.
class GuestMailbox {
public:
    static std::unique_ptr<GuestMailbox> Create();
    virtual ~GuestMailbox() = default;
    // Writes the input if the mailbox is currently found; returns whether it was written.
    virtual bool Write(const MailboxInput& in) = 0;
    // Head pose for the game camera. Inactive = game camera untouched.
    virtual void WriteHead(const MailboxHead& head) = 0;
    // Guest memory access once the mailbox and Lichii's page table are found, else null.
    virtual std::shared_ptr<GuestMemory> Memory() = 0;
    // Guest address of the Player actor from the last search (0 = none found). The caller
    // validates it (IsPlayerActor) and calls RequestPlayerScan when it's gone.
    virtual uint64_t PlayerActor() = 0;
    virtual void RequestPlayerScan() = 0;
};

} // namespace totkvr
