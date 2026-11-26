// TotK VR: read access to TotK's memory by guest virtual address.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

namespace totkvr {

// Guest virtual address -> host pointer, through Lichii's page table (src/common/page_table.h):
// a reserved array of 8-byte entries, one per 4 KiB guest page; bits 1-2 = page type
// (1 Memory, 3 RasterizerCachedMemory), bits 12-56 = (host - guest) >> 12, sign-extended.
// The table is found from the mailbox: the entry whose page maps to the mailbox's host page.
class GuestMemory {
public:
    // mailbox_host: host address of the mailbox (inside TotK main at kMailboxMainOffset).
    static std::unique_ptr<GuestMemory> Find(const uint8_t* mailbox_host);

    uint64_t MainBase() const { return main_base_; }
    // Host pointer for a guest address, or nullptr if unmapped. Valid until the game stops.
    uint8_t* Translate(uint64_t va) const;
    // Copies n bytes; false if any page is unmapped or unreadable.
    bool Read(uint64_t va, void* out, size_t n) const;
    // Writes n bytes (must not cross a page); false if unmapped or unwritable.
    bool Write(uint64_t va, const void* in, size_t n) const;
    // Calls fn(guest page va, host page) for every mapped guest page. fn returns false to stop.
    // Reading these is safe for memory use: Lichii's kernel clears every page when it maps it to
    // the game, so none is untouched; pages Lichii trimmed from the working set (TrimZeroPages,
    // host_memory.cpp, "trimming keeps the contents") come back with a soft fault. Host pages may
    // vanish at any time; read them with SEH (CopyPage below).
    template <class F>
    void ForEachMappedPage(F&& fn) const;
    // Copies one 4 KiB host page; false if it became unreadable.
    static bool CopyPage(void* dst, const uint8_t* host_page);

    template <class T>
    std::optional<T> Read(uint64_t va) const {
        T v{};
        if (!Read(va, &v, sizeof(T))) {
            return std::nullopt;
        }
        return v;
    }

private:
    // Host pages for the mapped entries of one committed 4 KiB page of the table.
    size_t MappedPagesInTablePage(size_t first_entry, uint64_t* va_out, uint8_t** host_out) const;

    const uint64_t* table_ = nullptr;
    size_t entries_ = 0;
    uint64_t main_base_ = 0;
};

// Validates a candidate Player actor (see kPlayerNameStrings).
bool IsPlayerActor(const GuestMemory& mem, uint64_t actor);

template <class F>
void GuestMemory::ForEachMappedPage(F&& fn) const {
    constexpr size_t kPerTablePage = 0x1000 / 8;
    uint64_t vas[kPerTablePage];
    uint8_t* hosts[kPerTablePage];
    for (size_t first = 0; first < entries_; first += kPerTablePage) {
        const size_t n = MappedPagesInTablePage(first, vas, hosts);
        for (size_t i = 0; i < n; ++i) {
            if (!fn(vas[i], hosts[i])) {
                return;
            }
        }
    }
}

} // namespace totkvr
