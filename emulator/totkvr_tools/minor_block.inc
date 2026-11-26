// ---- The smaller per-eye blocks (STEREO_PORT_MAP section 11) ----
/// EDEN_TOTKVR_STEREO_NOMINOR=1: only the camera block gets a right-eye version (the state before this).
inline const bool no_minor = std::getenv("EDEN_TOTKVR_STEREO_NOMINOR") != nullptr;
struct DrawNote {
    unsigned long long key;
    unsigned first;
    unsigned count;
};
struct BindNote {
    unsigned family_low; ///< stage << 8 | slot
    unsigned size;
    unsigned long long addr;
};
/// [0]: the left part's draws with the blocks their shaders use (size as the shader uses it);
/// [1]: the right part's draws (drawn or dropped) with every bound block, 18 slots for stage 0 then stage 4.
inline std::vector<DrawNote> draw_notes[2];
inline std::vector<BindNote> bind_notes[2];
struct Family {
    std::vector<unsigned char> per_eye; ///< per word: differs between the eyes in half of the pairs or more
    std::vector<unsigned> diff_count;   ///< per word: pairs in which it differed
    struct Range {
        long long min;
        long long max;
    };
    std::vector<Range> ranges; ///< where the right block lies, as distances from the left one
    long long delta_last = 0;
    unsigned pairs = 0;     ///< pairs seen whose data differed
    unsigned fitting = 0;   ///< ... that differed only in per-eye words
    unsigned per_eye_words = 0;
    bool touched = false;
    bool trial = false;     ///< passes the form test: its search is being compared with the game's pairs
    unsigned agree = 0;
    unsigned disagree = 0;
    bool usable = false;    ///< enough pairs, nearly all of them fitting: its right blocks are searched for
};
inline std::unordered_map<unsigned long long, Family> families;
inline std::unordered_map<unsigned long long, unsigned long long> found_right; ///< this frame: left block -> right (0 none)
inline std::atomic<unsigned> minor_patched{0};
inline std::atomic<unsigned> check_agree{0};
inline std::atomic<unsigned> check_disagree{0};
inline std::atomic<unsigned> check_none{0};
inline std::atomic<unsigned> paired_draws{0};
inline std::atomic<unsigned> unpaired_draws{0};
inline constexpr unsigned kMaxFamilySize = 0x1000;
inline constexpr long long kWindowSlack = 0x800;
inline constexpr long long kRangeJoin = 0x8000;
inline unsigned long long FamilyKey(unsigned stage, unsigned slot, unsigned size) {
    return (static_cast<unsigned long long>(stage) << 40) | (static_cast<unsigned long long>(slot) << 32) | size;
}
/// The right-eye block for a left block of a usable family, by content. read(addr, dest, size) reads guest memory.
template <typename Read>
inline unsigned long long FindRight(Read&& read, unsigned stage, unsigned slot, unsigned size,
                                    unsigned long long addr, bool use_cache = true) {
    if (size < 16 || size > kMaxFamilySize) {
        return 0;
    }
    const auto fam_it = families.find(FamilyKey(stage, slot, size));
    if (fam_it == families.end() || !(use_cache ? fam_it->second.usable : fam_it->second.trial)) {
        return 0;
    }
    if (use_cache) {
        if (const auto it = found_right.find(addr); it != found_right.end()) {
            return it->second;
        }
    }
    const Family& family = fam_it->second;
    const unsigned words = size / 4;
    static std::vector<unsigned> left;
    static std::vector<unsigned> window;
    left.resize(words);
    read(addr, left.data(), words * 4ULL);
    unsigned long long best = 0;
    long long best_distance = 0;
    unsigned best_different = 0;
    for (const Family::Range& range : family.ranges) {
        const long long first = range.min - kWindowSlack;
        const long long last = range.max + kWindowSlack;
        const size_t bytes = static_cast<size_t>(last - first) + words * 4ULL;
        window.resize(bytes / 4);
        read(static_cast<unsigned long long>(static_cast<long long>(addr) + first), window.data(),
             window.size() * 4ULL);
        for (long long delta = first; delta <= last; delta += 0x100) {
            if (delta == 0) {
                continue;
            }
            const unsigned* const candidate = window.data() + (delta - first) / 4;
            bool same = true;
            unsigned different = 0;
            for (unsigned word = 0; word < words; ++word) {
                if (candidate[word] != left[word]) {
                    if (family.per_eye[word] == 0) {
                        same = false;
                        break;
                    }
                    ++different;
                }
            }
            if (!same) {
                continue;
            }
            const long long distance =
                delta > family.delta_last ? delta - family.delta_last : family.delta_last - delta;
            if (best == 0 || different < best_different ||
                (different == best_different && distance < best_distance)) {
                best_different = different;
                best = static_cast<unsigned long long>(static_cast<long long>(addr) + delta);
                best_distance = distance;
            }
        }
    }
    if (use_cache) {
        found_right[addr] = best;
    }
    return best;
}
/// At marker 2: pairs the two parts' draws, checks the search against the game's own pairs, then learns from them.
template <typename Read>
inline void LearnFamilies(Read&& read) {
    const auto& ld = draw_notes[0];
    const auto& rd = draw_notes[1];
    static std::vector<unsigned> a;
    static std::vector<unsigned> b;
    static std::vector<unsigned> c;
    static constexpr size_t kLook = 512;
    size_t i = 0;
    size_t j = 0;
    unsigned paired = 0;
    unsigned run = 0; ///< draws matched one after another
    while (i < ld.size() && j < rd.size()) {
        if (ld[i].key != rd[j].key) {
            run = 0;
            size_t skip_l = 0;
            size_t skip_r = 0;
            for (size_t n = 1; n <= kLook && i + n < ld.size(); ++n) {
                if (ld[i + n].key == rd[j].key) {
                    skip_l = n;
                    break;
                }
            }
            for (size_t n = 1; n <= kLook && j + n < rd.size(); ++n) {
                if (ld[i].key == rd[j + n].key) {
                    skip_r = n;
                    break;
                }
            }
            if (skip_l != 0 && (skip_r == 0 || skip_l <= skip_r)) {
                i += skip_l;
            } else if (skip_r != 0) {
                j += skip_r;
            } else {
                ++i;
                ++j;
                continue;
            }
        }
        ++paired;
        const DrawNote& l = ld[i++];
        const DrawNote& r = rd[j++];
        if (++run < 6 || r.count != 36) {
            continue; // only inside a stretch of draws that match one after another
        }
        for (unsigned n = 0; n < l.count; ++n) {
            const BindNote& lb = bind_notes[0][l.first + n];
            const unsigned stage = lb.family_low >> 8;
            const unsigned slot = lb.family_low & 0xff;
            if (slot >= 18 || (stage != 0 && stage != 4)) {
                continue;
            }
            const BindNote& rb = bind_notes[1][r.first + (stage == 0 ? 0 : 18) + slot];
            if (lb.addr == rb.addr || lb.size < 16 || lb.size > kMaxFamilySize || lb.addr == 0 || rb.addr == 0 ||
                rb.size < lb.size || cam_pairs.contains(lb.addr)) {
                continue;
            }
            const unsigned words = lb.size / 4;
            a.resize(words);
            b.resize(words);
            read(lb.addr, a.data(), words * 4ULL);
            read(rb.addr, b.data(), words * 4ULL);
            unsigned different = 0;
            for (unsigned word = 0; word < words; ++word) {
                different += a[word] != b[word] ? 1U : 0U;
            }
            if (different == 0) {
                continue; // the same data at another address: nothing per-eye in it
            }
            const unsigned long long key = FamilyKey(stage, slot, lb.size);
            // Check first, with what was known before this frame.
            if (const auto it = families.find(key); it != families.end() && it->second.trial) {
                Family& tested = it->second;
                const unsigned long long guess = FindRight(read, stage, slot, lb.size, lb.addr, false);
                if (guess == 0) {
                    ++tested.disagree;
                    check_none.fetch_add(1, std::memory_order_relaxed);
                } else {
                    bool agree = guess == rb.addr;
                    if (!agree) {
                        c.resize(words);
                        read(guess, c.data(), words * 4ULL);
                        agree = c == b;
                    }
                    ++(agree ? tested.agree : tested.disagree);
                    if (tested.usable) {
                        (agree ? check_agree : check_disagree).fetch_add(1, std::memory_order_relaxed);
                    }
                    if (tested.agree + tested.disagree >= 4000) { // recent behaviour counts
                        tested.agree /= 2;
                        tested.disagree /= 2;
                    }
                }
            }
            Family& family = families[key];
            const long long delta = static_cast<long long>(rb.addr) - static_cast<long long>(lb.addr);
            if (family.pairs == 0) {
                family.per_eye.assign(words, 0);
                family.diff_count.assign(words, 0);
                family.delta_last = delta;
            }
            bool fits = true;
            for (unsigned word = 0; word < words; ++word) {
                if (a[word] != b[word]) {
                    ++family.diff_count[word];
                    fits &= family.per_eye[word] != 0;
                }
            }
            ++family.pairs;
            if (family.pairs <= 16 || fits) {
                ++family.fitting;
                bool placed = false;
                for (Family::Range& range : family.ranges) {
                    if (delta >= range.min - kRangeJoin && delta <= range.max + kRangeJoin) {
                        range.min = (std::min)(range.min, delta);
                        range.max = (std::max)(range.max, delta);
                        placed = true;
                        break;
                    }
                }
                if (!placed && family.ranges.size() < 4) {
                    family.ranges.push_back(Family::Range{delta, delta});
                }
                family.delta_last = delta;
            }
            family.touched = true;
        }
    }
    for (auto& [key, family] : families) {
        if (!family.touched) {
            continue;
        }
        family.touched = false;
        family.per_eye_words = 0;
        for (size_t word = 0; word < family.per_eye.size(); ++word) {
            family.per_eye[word] = family.diff_count[word] * 20ULL >= family.pairs ? 1 : 0; // in 5 % of the pairs or more
            family.per_eye_words += family.per_eye[word];
        }
        // Per-eye data differs in the same few words every time; per-object data and wrong pairings do not.
        family.trial = family.pairs >= 64 && family.fitting * 10ULL >= family.pairs * 9ULL &&
                       family.per_eye_words != 0 && family.per_eye_words * 3 <= family.per_eye.size();
    }
    for (auto& [key, family] : families) {
        family.usable = family.trial && family.agree >= 50 && family.disagree * 50ULL <= family.agree;
    }
    paired_draws.fetch_add(paired, std::memory_order_relaxed);
    unpaired_draws.fetch_add(static_cast<unsigned>(ld.size() + rd.size()) - 2 * paired, std::memory_order_relaxed);
}

} // namespace TotkvrStereo
