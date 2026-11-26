// TotK VR: guest memory access through Lichii's page table. See guest_memory.h.
#include "guest_memory.h"

#include <windows.h>
#include <psapi.h>

#include <cmath>
#include <cstring>
#include <vector>

#include "log.h"
#include "mailbox_layout.h"

namespace totkvr {

namespace {

constexpr std::string_view kTag = "Memory";
constexpr uint64_t kPage = 0x1000;

uint64_t EntryDelta(uint64_t e) {
    // Data{ marked:1, type:2, block:9, page:45, block2:7 }; page = (ptr >> 12), sign bit at bit 44.
    uint64_t page = (e >> 12) & ((1ull << 45) - 1);
    if (page & (1ull << 44)) {
        page |= ~((1ull << 45) - 1);
    }
    return page << 12;
}

bool EntryMapsMemory(uint64_t e) {
    const uint64_t type = (e >> 1) & 3;
    return type == 1 || type == 3;
}

bool ReadQwordGuarded(const uint64_t* p, uint64_t* out) {
    __try {
        *out = *p;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool CopyGuarded(void* dst, const void* src, size_t n) {
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Searches one committed page of a candidate table for the entry mapping `target_page`.
// Returns the guest page address, or 0.
uint64_t SearchTablePage(const uint64_t* table, const uint64_t* page, uint64_t target_page) {
    __try {
        const size_t first = static_cast<size_t>(page - table);
        for (size_t i = 0; i < kPage / 8; ++i) {
            const uint64_t e = page[i];
            if (!EntryMapsMemory(e)) {
                continue;
            }
            const uint64_t va = (static_cast<uint64_t>(first + i)) << 12;
            if (va + EntryDelta(e) == target_page) {
                return va;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return 0;
}

} // namespace

std::unique_ptr<GuestMemory> GuestMemory::Find(const uint8_t* mailbox_host) {
    const uint64_t target_page = reinterpret_cast<uint64_t>(mailbox_host) & ~(kPage - 1);

    // Candidate tables: private reservations whose total size is a power of two of at least
    // 64 MiB (2^(address bits - 12) entries * 8 bytes; 1 GiB for a 39-bit address space).
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    auto* addr = static_cast<uint8_t*>(si.lpMinimumApplicationAddress);
    auto* const end = static_cast<uint8_t*>(si.lpMaximumApplicationAddress);
    MEMORY_BASIC_INFORMATION mbi{};
    while (addr < end && VirtualQuery(addr, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        auto* const alloc_base = static_cast<uint8_t*>(mbi.AllocationBase);
        if (mbi.Type != MEM_PRIVATE || alloc_base == nullptr || alloc_base != mbi.BaseAddress) {
            addr = static_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
            continue;
        }
        // Walk the whole allocation: total size and its committed read-write regions.
        size_t total = 0;
        std::vector<std::pair<uint8_t*, size_t>> committed;
        uint8_t* p = alloc_base;
        MEMORY_BASIC_INFORMATION r{};
        while (p < end && VirtualQuery(p, &r, sizeof(r)) == sizeof(r) && r.AllocationBase == alloc_base) {
            total += r.RegionSize;
            if (r.State == MEM_COMMIT && (r.Protect & PAGE_READWRITE) && !(r.Protect & PAGE_GUARD)) {
                committed.emplace_back(static_cast<uint8_t*>(r.BaseAddress), r.RegionSize);
            }
            p = static_cast<uint8_t*>(r.BaseAddress) + r.RegionSize;
        }
        addr = p;
        const bool pow2 = total && (total & (total - 1)) == 0;
        if (!pow2 || total < (64ull << 20) || committed.empty()) {
            continue;
        }
        const auto* table = reinterpret_cast<const uint64_t*>(alloc_base);
        for (const auto& [base, size] : committed) {
            for (uint8_t* pg = base; pg < base + size; pg += kPage) {
                const uint64_t va = SearchTablePage(table, reinterpret_cast<const uint64_t*>(pg), target_page);
                if (!va) {
                    continue;
                }
                auto gm = std::unique_ptr<GuestMemory>(new GuestMemory());
                gm->table_ = table;
                gm->entries_ = total / 8;
                const uint64_t mailbox_va = va | (reinterpret_cast<uint64_t>(mailbox_host) & (kPage - 1));
                gm->main_base_ = mailbox_va - kMailboxMainOffset;
                // Verify: the mailbox reads back through the table, and main starts with a MOD0 header.
                char magic[16]{};
                uint32_t mod0_off = 0;
                char mod0[4]{};
                if (gm->Read(mailbox_va, magic, sizeof(magic)) &&
                    std::memcmp(magic, kMailboxMagic, sizeof(magic)) == 0 &&
                    gm->Read(gm->main_base_ + 4, &mod0_off, 4) &&
                    gm->Read(gm->main_base_ + mod0_off, mod0, 4) && std::memcmp(mod0, "MOD0", 4) == 0) {
                    return gm;
                }
                log::Warn(kTag, "Page table candidate at {} failed verification", static_cast<const void*>(table));
                break; // wrong table; try the next allocation
            }
        }
    }
    log::Warn(kTag, "Lichii's page table was not found; game-state features are unavailable");
    return nullptr;
}

bool IsPlayerActor(const GuestMemory& mem, uint64_t actor) {
    const uint64_t base = mem.MainBase();
    const auto name = mem.Read<uint64_t>(actor + kActorNamePtr);
    if (!name || (*name != base + kPlayerNameStrings[0] && *name != base + kPlayerNameStrings[1])) {
        return false;
    }
    const auto vtable = mem.Read<uint64_t>(actor);
    if (!vtable || *vtable < base + kMainRodataStart || *vtable >= base + kMainDataEnd) {
        return false;
    }
    float pos[3]{};
    if (!mem.Read(actor + kActorPosition, pos, sizeof(pos))) {
        return false;
    }
    for (float v : pos) {
        if (!std::isfinite(v) || std::fabs(v) > 100000.0f) {
            return false;
        }
    }
    return true;
}

bool GuestMemory::CopyPage(void* dst, const uint8_t* host_page) {
    return CopyGuarded(dst, host_page, kPage);
}

size_t GuestMemory::MappedPagesInTablePage(size_t first_entry, uint64_t* va_out, uint8_t** host_out) const {
    // Skip table pages that aren't committed (most of the 1 GiB reservation).
    MEMORY_BASIC_INFORMATION mbi{};
    const uint64_t* tp = table_ + first_entry;
    if (VirtualQuery(tp, &mbi, sizeof(mbi)) != sizeof(mbi) || mbi.State != MEM_COMMIT) {
        return 0;
    }
    constexpr size_t kPerTablePage = kPage / 8;
    size_t n = 0;
    for (size_t i = 0; i < kPerTablePage && first_entry + i < entries_; ++i) {
        uint64_t e = 0;
        if (!ReadQwordGuarded(tp + i, &e) || !EntryMapsMemory(e)) {
            continue;
        }
        const uint64_t va = static_cast<uint64_t>(first_entry + i) << 12;
        const uint64_t host = va + EntryDelta(e);
        if (!host) {
            continue;
        }
        va_out[n] = va;
        host_out[n] = reinterpret_cast<uint8_t*>(host);
        ++n;
    }
    return n;
}

uint8_t* GuestMemory::Translate(uint64_t va) const {
    const uint64_t index = va >> 12;
    if (index >= entries_) {
        return nullptr;
    }
    uint64_t e = 0;
    if (!ReadQwordGuarded(table_ + index, &e) || !EntryMapsMemory(e)) {
        return nullptr;
    }
    const uint64_t page_host = (va & ~(kPage - 1)) + EntryDelta(e);
    if (!page_host) {
        return nullptr;
    }
    return reinterpret_cast<uint8_t*>(page_host + (va & (kPage - 1)));
}

bool GuestMemory::Write(uint64_t va, const void* in, size_t n) const {
    if ((va & (kPage - 1)) + n > kPage) {
        return false;
    }
    uint8_t* dst = Translate(va);
    return dst && CopyGuarded(dst, in, n);
}

bool GuestMemory::Read(uint64_t va, void* out, size_t n) const {
    auto* dst = static_cast<uint8_t*>(out);
    while (n) {
        const size_t chunk = static_cast<size_t>(std::min<uint64_t>(n, kPage - (va & (kPage - 1))));
        const uint8_t* src = Translate(va);
        if (!src || !CopyGuarded(dst, src, chunk)) {
            return false;
        }
        va += chunk;
        dst += chunk;
        n -= chunk;
    }
    return true;
}

} // namespace totkvr
