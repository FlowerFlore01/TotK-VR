// TotK VR: guest mailbox search.
//
// Lichii backs guest RAM with one pagefile section mapped PAGE_READWRITE (MEM_MAPPED), and maps the
// same pages again in its fastmem arena (src/common/host_memory.cpp: CreateFileMapping2 +
// MapViewOfFile3). The exefs patch puts a 16-byte magic at page offset 0xF80 of TotK's code. We look
// for it only in readable MEM_MAPPED pages that are already resident (QueryWorkingSetEx "Valid"):
// reading an untouched page of the section would make Windows commit a fresh zero page, so the scan
// never touches pages the emulator hasn't touched. Every access goes through SEH because Lichii can
// unmap views at any time (game stop).
#include "mailbox.h"

#include <windows.h>
#include <psapi.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#include "guest_memory.h"
#include "log.h"
#include "mailbox_layout.h"

namespace totkvr {

namespace {

constexpr std::string_view kTag = "Input";
constexpr size_t kPage = 0x1000;

bool IsReadable(DWORD protect) {
    if (protect & (PAGE_GUARD | PAGE_NOACCESS)) {
        return false;
    }
    return (protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                       PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

bool IsWritable(DWORD protect) {
    return (protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) != 0;
}

// SEH helpers: no C++ objects with destructors in these functions.
bool ProbeMagic(const uint8_t* p) {
    __try {
        return std::memcmp(p, kMailboxMagic, sizeof(kMailboxMagic)) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool WriteGuarded(InputMailbox* mb, const MailboxInput* in, uint32_t seq) {
    __try {
        if (std::memcmp(mb->magic, kMailboxMagic, sizeof(kMailboxMagic)) != 0) {
            return false;
        }
        mb->buttons = in->active ? in->buttons : 0;
        mb->stick_l[0] = in->active ? in->stick_l[0] : 0;
        mb->stick_l[1] = in->active ? in->stick_l[1] : 0;
        mb->stick_r[0] = in->active ? in->stick_r[0] : 0;
        mb->stick_r[1] = in->active ? in->stick_r[1] : 0;
        mb->sequence = seq;
        // Publish "active" last so the hook never ORs a half-written state from a stale frame.
        MemoryBarrier();
        mb->active = in->active ? 1u : 0u;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool WriteHeadGuarded(InputMailbox* mb, const MailboxHead* h) {
    __try {
        if (std::memcmp(mb->magic, kMailboxMagic, sizeof(kMailboxMagic)) != 0) {
            return false;
        }
        if (!h->active) {
            mb->head_active = 0; // first, so the hooks stop using the rest
            mb->ui_split = 0;
            mb->fp_pos = 0;
            MemoryBarrier();
            mb->fov_override = 0.0f;
            return true;
        }
        std::memcpy(mb->head_inv, h->inv, sizeof(mb->head_inv));
        mb->fov_override = h->fov_override;
        mb->pose_seq = h->pose_seq;
        mb->ui_split = h->ui_split ? 1u : 0u;
        mb->fp_back = h->fp_back;
        mb->fp_height = h->fp_height;
        MemoryBarrier();
        mb->fp_pos = h->fp_pos;
        MemoryBarrier();
        mb->head_active = 1;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

class GuestMailboxImpl final : public GuestMailbox {
public:
    GuestMailboxImpl() {
        thread_ = std::thread([this] { SearchLoop(); });
    }

    ~GuestMailboxImpl() override {
        stop_ = true;
        if (thread_.joinable()) {
            thread_.join();
        }
        // Leave the game's input untouched once the layer goes away.
        std::scoped_lock lock{mutex_};
        const MailboxInput off{};
        const MailboxHead head_off{};
        for (InputMailbox* mb : found_) {
            WriteGuarded(mb, &off, ++sequence_);
            WriteHeadGuarded(mb, &head_off);
        }
    }

    void WriteHead(const MailboxHead& head) override {
        std::scoped_lock lock{mutex_};
        for (InputMailbox* mb : found_) {
            WriteHeadGuarded(mb, &head);
        }
    }

    bool Write(const MailboxInput& in) override {
        std::scoped_lock lock{mutex_};
        bool any = false;
        for (size_t i = 0; i < found_.size();) {
            if (WriteGuarded(found_[i], &in, ++sequence_)) {
                any = true;
                ++i;
            } else {
                found_.erase(found_.begin() + static_cast<ptrdiff_t>(i)); // unmapped or reused
            }
        }
        if (!any && had_mailbox_) {
            had_mailbox_ = false;
            memory_.reset();
        }
        return any;
    }

    std::shared_ptr<GuestMemory> Memory() override {
        std::scoped_lock lock{mutex_};
        return memory_;
    }

    uint64_t PlayerActor() override {
        return player_actor_.load();
    }

    void RequestPlayerScan() override {
        player_scan_requested_ = true;
    }


private:
    // Finds the Player actor: an 8-aligned qword equal to one of the "Player" string addresses,
    // at actor+0x218, that passes IsPlayerActor. All mapped guest pages (see ForEachMappedPage).
    void ScanForPlayer(const GuestMemory& mem) {
        const uint64_t needle0 = mem.MainBase() + kPlayerNameStrings[0];
        const uint64_t needle1 = mem.MainBase() + kPlayerNameStrings[1];
        std::vector<uint64_t> found;
        alignas(8) uint8_t buf[0x1000];
        mem.ForEachMappedPage([&](uint64_t va, const uint8_t* host) {
            if (stop_) {
                return false;
            }
            if (!GuestMemory::CopyPage(buf, host)) {
                return true;
            }
            const auto* q = reinterpret_cast<const uint64_t*>(buf);
            for (size_t i = 0; i < 0x1000 / 8; ++i) {
                if (q[i] == needle0 || q[i] == needle1) {
                    const uint64_t actor = va + i * 8 - kActorNamePtr;
                    if (IsPlayerActor(mem, actor)) {
                        found.push_back(actor);
                    }
                }
            }
            return found.size() < 16;
        });
        player_actor_ = found.empty() ? 0 : found.front();
    }

private:
    void SearchLoop() {
        bool noted_readonly = false;
        while (!stop_) {
            bool need_memory = false;
            const uint8_t* mailbox_host = nullptr;
            {
                std::scoped_lock lock{mutex_};
                need_memory = !found_.empty() && !memory_ && !memory_failed_;
                if (need_memory) {
                    mailbox_host = reinterpret_cast<const uint8_t*>(found_.front());
                }
            }
            if (need_memory) {
                std::shared_ptr<GuestMemory> mem = GuestMemory::Find(mailbox_host);
                std::scoped_lock lock{mutex_};
                memory_ = mem;
                memory_failed_ = !mem;
                player_actor_ = 0;
            }
            if (player_scan_requested_) {
                std::shared_ptr<GuestMemory> mem = Memory();
                if (mem) {
                    player_scan_requested_ = false;
                    ScanForPlayer(*mem);
                }
            }
            bool need = false;
            {
                std::scoped_lock lock{mutex_};
                need = found_.empty();
            }
            if (need) {
                size_t readonly_hits = 0;
                std::vector<InputMailbox*> hits = Scan(readonly_hits);
                if (!hits.empty()) {
                    std::scoped_lock lock{mutex_};
                    found_ = std::move(hits);
                    had_mailbox_ = true;
                    memory_failed_ = false;
                } else if (readonly_hits && !noted_readonly) {
                    log::Warn(kTag, "Mailbox seen only in read-only views ({}); waiting for the "
                                    "writable backing page to become resident",
                              readonly_hits);
                    noted_readonly = true;
                }
            }
            for (int i = 0; i < 20 && !stop_ && !player_scan_requested_; ++i) {
                Sleep(100); // rescan every 2 s while not found
            }
        }
    }

    std::vector<InputMailbox*> Scan(size_t& readonly_hits) {
        std::vector<InputMailbox*> hits;
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        auto* addr = static_cast<uint8_t*>(si.lpMinimumApplicationAddress);
        auto* const end = static_cast<uint8_t*>(si.lpMaximumApplicationAddress);
        std::vector<PSAPI_WORKING_SET_EX_INFORMATION> ws;
        const HANDLE self = GetCurrentProcess();
        MEMORY_BASIC_INFORMATION mbi{};
        while (addr < end && !stop_ && VirtualQuery(addr, &mbi, sizeof(mbi)) == sizeof(mbi)) {
            auto* const base = static_cast<uint8_t*>(mbi.BaseAddress);
            auto* const next = base + mbi.RegionSize;
            if (mbi.State == MEM_COMMIT && mbi.Type == MEM_MAPPED && IsReadable(mbi.Protect)) {
                const bool writable = IsWritable(mbi.Protect);
                constexpr size_t kBatch = 8192;
                for (uint8_t* p = base; p < next && !stop_; p += kBatch * kPage) {
                    const size_t n = std::min<size_t>(kBatch, static_cast<size_t>(next - p) / kPage);
                    ws.resize(n);
                    for (size_t i = 0; i < n; ++i) {
                        ws[i] = {};
                        ws[i].VirtualAddress = p + i * kPage;
                    }
                    if (!QueryWorkingSetEx(self, ws.data(),
                                           static_cast<DWORD>(n * sizeof(ws[0])))) {
                        continue;
                    }
                    for (size_t i = 0; i < n; ++i) {
                        if (!ws[i].VirtualAttributes.Valid) {
                            continue; // not resident: don't fault it in
                        }
                        uint8_t* const page = p + i * kPage;
                        if (!ProbeMagic(page + kMailboxPageOffset)) {
                            continue;
                        }
                        if (writable) {
                            hits.push_back(reinterpret_cast<InputMailbox*>(page + kMailboxPageOffset));
                        } else {
                            ++readonly_hits;
                        }
                    }
                }
            }
            addr = next;
        }
        return hits;
    }

    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    std::vector<InputMailbox*> found_;
    bool had_mailbox_ = false;
    uint32_t sequence_ = 0;
    std::shared_ptr<GuestMemory> memory_;
    bool memory_failed_ = false;
    std::atomic<uint64_t> player_actor_{0};
    std::atomic<bool> player_scan_requested_{false};
};

} // namespace

std::unique_ptr<GuestMailbox> GuestMailbox::Create() {
    return std::make_unique<GuestMailboxImpl>();
}

} // namespace totkvr
