// TotK VR copy of Lichii: emulator-side stereo, after BetterVR's Cemu fork (LatteView / VulkanRendererView):
// the draws of the left eye's scene are recorded while they are issued and replayed into right-eye images
// ("siblings") when their render pass ends. Off unless EDEN_TOTKVR_STEREO=1.
// See C:\Users\Owner\Downloads\TotK-VR\STEREO_PORT_MAP_2026-11-19.md.
#pragma once

#include <cmath>
#include <unordered_set>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace TotkvrStereo {

inline const bool enabled = [] {
    const char* const value = std::getenv("EDEN_TOTKVR_STEREO");
    return value != nullptr && value[0] == '1';
}();

/// BetterVR game-side stereo (EDEN_TOTKVR_STEREO_PORT=1; module/stereo_port.inc): the game draws one picture (the
/// left eye) and the module sends the right eye's uniform words in the command stream, between marker tags 5 and 6,
/// as constant-buffer uploads {magic "TVRW", address low, address high, count, words}. They are kept here and never
/// written to memory; a uniform block bound in the left part that holds any of them gets a right version for the
/// replay = the block's memory with those words over it (Cemu fork LatteView.cpp LatteView_itViewMemWrite /
/// LatteView_GetRightUniformBlock). No camera pairs are learned and no blocks are searched for.
inline const bool port = [] {
    const char* const value = std::getenv("EDEN_TOTKVR_STEREO_PORT");
    return value != nullptr && value[0] == '1';
}();
inline bool right_section = false; ///< between marker tags 5 and 6 (no longer sent by the module)
inline constexpr unsigned long long kRightDummyAddress = 0x10000; ///< the module's upload address for right words
inline unsigned right_frame = 0xFFFFFFFFu; ///< the module's frame id of the words kept
inline bool begin_open = false;
struct RightRun {
    unsigned long long addr = 0;
    unsigned count = 0;
    bool gpu = false; ///< "TVRG": addr is a GPU address (an upload in the game's own command buffer), else guest VA
    bool subst = false; ///< "TVRS": 48 words {game's matrix, left, right} (no address)
    std::vector<unsigned> words;
};
inline std::vector<RightRun> right_runs; ///< this frame's right words (cleared at tag 0, as Cemu at each scope)
inline std::vector<std::pair<unsigned long long, unsigned long long>> right_ranges; ///< [begin, end) of the runs
inline bool run_open = false;
/// BetterVR recalcShadowUniforms for slot-17 matrices that reach a block only as constant-buffer data (the module never
/// sees that upload): the module's "TVRS" table, 48 words per captured cascade {the game's matrix, left, right}. An
/// upload holding an exact copy gets the left values in memory and the right values as right words after it.
inline std::vector<unsigned> subst_table;
/// BetterVR mono sections (IT_HLE_VIEW_SCOPE MonoSectionBegin / MonoSectionEnd): the module's "TVRM" payload {magic,
/// 1 = begin / 0 = end} in the game's command buffer around draws that are for both eyes as they are (shadow casters).
/// Passes that begin inside one get no right-eye twin.
inline bool mono_open = false;
inline bool mono_section = false;
inline bool run_done = false; ///< a run is complete and still holds its guest address
/// Index over right_ranges and right_runs for the lookups below: the same entries sorted by their first address, with
/// the longest entry's length, so a lookup reads only the entries that can reach the asked range. Rebuilt on the next
/// lookup after anything changed either vector (right_index_dirty is set at every place that does).
struct RightSpan {
    unsigned long long begin;
    unsigned long long end;
    unsigned index; ///< position in right_ranges / right_runs
};
inline std::vector<RightSpan> right_range_index;
inline std::vector<RightSpan> right_run_index; ///< complete runs with words only
inline unsigned long long right_range_max = 0;
inline unsigned long long right_run_max = 0;
inline bool right_index_dirty = true;
inline void RightIndexBuild() {
    const auto by_begin = [](const RightSpan& a, const RightSpan& b) { return a.begin < b.begin; };
    right_range_index.clear();
    right_range_max = 0;
    for (unsigned i = 0; i < right_ranges.size(); ++i) {
        const auto& range = right_ranges[i];
        right_range_index.push_back(RightSpan{range.first, range.second, i});
        if (range.second > range.first) {
            right_range_max = (std::max)(right_range_max, range.second - range.first);
        }
    }
    std::sort(right_range_index.begin(), right_range_index.end(), by_begin);
    right_run_index.clear();
    right_run_max = 0;
    for (unsigned i = 0; i < right_runs.size(); ++i) {
        const RightRun& run = right_runs[i];
        if (run.words.size() != run.count || run.count == 0) {
            continue; // an unfinished run gives no words
        }
        const unsigned long long length = run.count * 4ULL;
        right_run_index.push_back(RightSpan{run.addr, run.addr + length, i});
        right_run_max = (std::max)(right_run_max, length);
    }
    std::sort(right_run_index.begin(), right_run_index.end(), by_begin);
    right_index_dirty = false;
}
/// The entries of `index` that may reach [begin, end): those whose first address is in (begin - longest, end).
template <typename Visit>
inline void RightVisit(const std::vector<RightSpan>& index, unsigned long long longest, unsigned long long begin,
                       unsigned long long end, Visit&& visit) {
    const unsigned long long low = begin > longest ? begin - longest : 0;
    auto it = std::lower_bound(index.begin(), index.end(), low,
                               [](const RightSpan& span, unsigned long long value) { return span.begin < value; });
    for (; it != index.end() && it->begin < end; ++it) {
        if (!visit(*it)) {
            return;
        }
    }
}
/// Whether any range of right_ranges overlaps [begin, end) (the test: first < end && second > begin).
inline bool RightAnyRange(unsigned long long begin, unsigned long long end) {
    if (right_index_dirty) {
        RightIndexBuild();
    }
    bool any = false;
    RightVisit(right_range_index, right_range_max, begin, end, [&](const RightSpan& span) {
        any = span.begin < end && span.end > begin;
        return !any;
    });
    return any;
}
inline void RightNewFrame() {
    right_index_dirty = true;
    right_runs.clear();
    subst_table.clear();
    right_ranges.clear();
    run_open = false;
    run_done = false;
    right_section = false;
}
/// One constant-buffer upload word at word index `index` of the payload.
inline void RightWord(unsigned index, unsigned value) {
    right_index_dirty = true; // every path below may change right_runs
    if (index == 0 && value == 0x4D525654u) { // "TVRM": mono section, word 1 = 1 begin / 0 end
        mono_open = true;
        begin_open = false;
        run_open = false;
        return;
    }
    if (index == 1 && mono_open) {
        mono_open = false;
        mono_section = value != 0;
        return;
    }
    if (index == 0) {
        mono_open = false;
    }
    if (index == 0 && value == 0x42525654u) { // "TVRB": a frame's words begin, word 1 = the module's frame id
        begin_open = true;
        run_open = false;
        return;
    }
    if (index == 1 && begin_open) {
        begin_open = false;
        if (value != right_frame) { // a new frame: the words of the last one go (Cemu: a new scope)
            right_frame = value;
            right_runs.clear();
            right_ranges.clear();
            subst_table.clear();
        }
        return;
    }
    if (index == 0) {
        begin_open = false;
        // "TVRW": guest address; "TVRG": GPU address, sent by the module right after one of the game's own uniform
        // uploads (BetterVR hook_setUniformNVNFull: the eye's values follow the upload in the display list)
        run_open = value == 0x57525654u || value == 0x47525654u || value == 0x53525654u;
        if (!run_open) {
            return;
        }
        right_runs.emplace_back();
        right_runs.back().gpu = value == 0x47525654u;
        right_runs.back().subst = value == 0x53525654u;
        return;
    }
    if (!run_open || right_runs.empty()) {
        return;
    }
    RightRun& run = right_runs.back();
    if (index == 1) {
        run.addr = value;
    } else if (index == 2) {
        run.addr |= static_cast<unsigned long long>(value) << 32;
    } else if (index == 3) {
        run.count = value;
        if (value == 0 || value > 1024) {
            run_open = false;
            right_runs.pop_back();
        }
    } else if (run.words.size() < run.count) {
        run.words.push_back(value);
        if (run.words.size() == run.count) {
            run_open = false;
            run_done = true;
        }
    }
}
/// The module sends guest (process) addresses; uniform blocks are bound by device address. The finished run is
/// split at 4 KiB pages and each piece stored at every device address its page has (translate(va, emit)).
template <typename Translate>
inline void TranslateLastRun(Translate&& translate) {
    run_done = false;
    right_index_dirty = true;
    if (right_runs.empty()) {
        return;
    }
    RightRun run = std::move(right_runs.back());
    right_runs.pop_back();
    if (run.subst) {
        if (run.count == 48 && run.words.size() == 48 && subst_table.size() < 48 * 32) {
            subst_table.insert(subst_table.end(), run.words.begin(), run.words.end());
        }
        return;
    }
    unsigned i = 0;
    while (i < run.count) {
        const unsigned long long va = run.addr + i * 4ULL;
        const unsigned in_page = static_cast<unsigned>((0x1000ULL - (va & 0xFFFULL)) / 4);
        const unsigned n = (std::min)(in_page, run.count - i);
        bool mapped = false;
        translate(va, run.gpu, [&](unsigned long long device_addr) {
            mapped = true;
            RightRun part;
            part.addr = device_addr;
            part.count = n;
            part.words.assign(run.words.begin() + i, run.words.begin() + i + n);
            right_ranges.emplace_back(device_addr, device_addr + n * 4ULL);
            right_runs.push_back(std::move(part));
        });
        i += n;
    }
}
/// The game wrote [begin, end) with its own constant-buffer upload: right words there are no longer the block's (with
/// registers, as in BetterVR, a later upload replaces both eyes' values; the module sends new ones after it if needed).
inline void RightErase(unsigned long long begin, unsigned long long end) {
    if (run_open) {
        return;
    }
    if (!RightAnyRange(begin, end)) {
        return;
    }
    right_index_dirty = true;
    std::vector<RightRun> runs;
    std::vector<std::pair<unsigned long long, unsigned long long>> ranges;
    runs.reserve(right_runs.size());
    ranges.reserve(right_ranges.size());
    for (RightRun& run : right_runs) {
        const unsigned long long run_end = run.addr + run.count * 4ULL;
        if (run.addr >= end || run_end <= begin) {
            ranges.emplace_back(run.addr, run_end);
            runs.push_back(std::move(run));
            continue;
        }
        // keep the words before and after the written range
        if (run.addr < begin) {
            RightRun head;
            head.addr = run.addr;
            head.count = static_cast<unsigned>((begin - run.addr) / 4);
            head.words.assign(run.words.begin(), run.words.begin() + head.count);
            ranges.emplace_back(head.addr, head.addr + head.count * 4ULL);
            runs.push_back(std::move(head));
        }
        if (run_end > end) {
            RightRun tail;
            const unsigned skip = static_cast<unsigned>((end - run.addr) / 4);
            tail.addr = run.addr + skip * 4ULL;
            tail.count = run.count - skip;
            tail.words.assign(run.words.begin() + skip, run.words.end());
            ranges.emplace_back(tail.addr, tail.addr + tail.count * 4ULL);
            runs.push_back(std::move(tail));
        }
    }
    right_runs = std::move(runs);
    right_ranges = std::move(ranges);
}
/// The right version of the block [addr, addr + size), if any right word falls in it.
template <typename Read>
inline bool RightBlock(Read&& read, unsigned long long addr, unsigned size, std::vector<unsigned>& block) {
    if (right_ranges.empty() || addr == 0 || size < 4) {
        return false;
    }
    const unsigned long long end = addr + size;
    if (!RightAnyRange(addr, end)) {
        return false;
    }
    block.resize(size / 4);
    read(addr, block.data(), block.size() * 4);
    // The runs with a word in the block, in the order they were received (a later run's word replaces an earlier one's).
    static std::vector<unsigned> order;
    order.clear();
    const unsigned long long block_end = addr + block.size() * 4ULL;
    RightVisit(right_run_index, right_run_max, addr, block_end, [&](const RightSpan& span) {
        if (span.end > addr) {
            order.push_back(span.index);
        }
        return true;
    });
    std::sort(order.begin(), order.end());
    for (const unsigned index : order) {
        const RightRun& run = right_runs[index];
        for (unsigned i = 0; i < run.count; ++i) {
            const unsigned long long word = run.addr + i * 4ULL;
            if (word >= addr && word + 4 <= block_end) {
                block[(word - addr) / 4] = run.words[i];
            }
        }
    }
    return true;
}

/// Where the game's frame is, set on the thread that records draws by the module's marker clears:
/// 0 outside the world scene, 1 in the left eye's part (tag 0 to tag 1), 2 in the right eye's part
/// (tag 1 to tag 2, the game's own second view while it still draws it).
inline int segment = 0;

/// Set while the module's marker clear is recorded: it is the VR layer's signal on the game's own image
/// and must not be repeated into a right-eye image (measured: the layer then held every frame).
inline bool marker_clear = false;

/// Set on the Vulkan worker thread while it replays a left pass's commands for the right eye.
inline thread_local bool right_eye = false;

/// Images drawn in a mono section (shadow casters, cube faces; texture_cache.h TotkvrRightFramebufferFor) since an eye
/// pass last drew into them: right-eye draws read them, not a right copy.
inline std::unordered_set<unsigned> mono_images;

/// The camera block: the uniform block the scene's draws bind most in vertex slot 4, per eye, learned
/// from the frame before while the game still draws both views (device addresses; 0 = not known).
inline unsigned long long left_cam = 0;
inline unsigned long long right_cam = 0;
inline std::unordered_map<unsigned long long, unsigned> cam_count_left;
inline std::unordered_map<unsigned long long, unsigned> cam_count_right;
inline std::unordered_map<unsigned long long, unsigned long long> cam_pairs; ///< left block -> right block
inline unsigned cam_pairs_learned = 0;
inline void NoteCamera(unsigned long long device_addr) {
    if (segment == 1) {
        ++cam_count_left[device_addr];
    } else if (segment == 2) {
        ++cam_count_right[device_addr];
    }
}
/// At the start of a frame: the blocks counted in the frame before become the pair.
/// same_camera(left, right): whether the two blocks hold the same camera for two eyes.
template <typename SameCamera>
inline void LearnCamera(SameCamera&& same_camera) {
    const auto most = [](std::unordered_map<unsigned long long, unsigned>& counts) {
        unsigned long long best = 0;
        unsigned best_count = 0;
        for (const auto& [addr, count] : counts) {
            if (count > best_count) {
                best = addr;
                best_count = count;
            }
        }
        counts.clear();
        return best_count >= 16 ? best : 0ULL;
    };
    const unsigned long long left = most(cam_count_left);
    const unsigned long long right = most(cam_count_right);
    if (left != 0 && right != 0 && left != right && !same_camera(left, right)) {
        return;
    }
    if (left != 0 && right != 0 && left != right) {
        left_cam = left;
        right_cam = right;
        // The block's address differs from frame to frame (measured: the left one of the frame before
        // was bound 0 times), so every pair seen is kept and a binding is looked up among them.
        if (!cam_pairs.contains(left)) {
            if (cam_pairs.size() >= 64) {
                cam_pairs.clear();
            }
            ++cam_pairs_learned;
        }
        cam_pairs[left] = right;
    }
}
/// The right eye's block for a left camera block seen in an earlier frame, or 0.
inline unsigned long long RightCameraOf(unsigned long long left) {
    const auto it = cam_pairs.find(left);
    return it != cam_pairs.end() ? it->second : 0ULL;
}

/// What the right eye's descriptors replace in the draw being prepared (entry = index in the draw's
/// descriptor payload). Filled by the buffer cache and the image descriptor loop, used and cleared by
/// GraphicsPipeline::ConfigureDraw. Handles are stored as numbers (this header has no Vulkan types).
struct BufferPatch {
    unsigned entry;
    unsigned long long buffer;
    unsigned long long offset;
    unsigned long long size;
};
struct ImagePatch {
    unsigned entry;
    unsigned long long view;
};
inline std::vector<BufferPatch> buffer_patches;
inline std::vector<ImagePatch> image_patches;

/// EDEN_TOTKVR_STEREO_SKIP2=1: the game's own right eye is not drawn. Between marker 1 and marker 2 the
/// rasterizer drops the game's draws and clears; right after marker 1 (where the VR layer takes the left
/// eye) every right-eye image is copied over its left image, so at marker 2 the layer takes the
/// emulator-made right eye.
inline const bool skip_right = [] {
    const char* const value = std::getenv("EDEN_TOTKVR_STEREO_SKIP2");
    return value != nullptr && value[0] == '1';
}();
/// Whether the frame being drawn skips the game's own right eye: decided at marker 1, when the left
/// part is over. A frame whose left camera block has no known right partner is drawn by the game in
/// full, which is how the pair gets learned (the right block is only seen in the game's own draws).
inline bool skip_now = false;
/// The block the left part of the current frame bound most in vertex slot 4 (0 if none yet).
inline unsigned long long CurrentLeftCamera() {
    unsigned long long best = 0;
    unsigned best_count = 0;
    for (const auto& [addr, count] : cam_count_left) {
        if (count > best_count) {
            best = addr;
            best_count = count;
        }
    }
    return best_count >= 16 ? best : 0ULL;
}
/// EDEN_TOTKVR_STEREO_KEEP=1: right-eye images keep their contents from frame to frame (as BetterVR's
/// siblings do) and are seeded from the left image only when new. Without it every one is seeded again
/// in each frame.
inline const bool keep_siblings = std::getenv("EDEN_TOTKVR_STEREO_KEEP") != nullptr;
// ---- The smaller per-eye blocks (STEREO_PORT_MAP section 11) ----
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
inline std::atomic<unsigned> check_agree{0};
inline std::atomic<unsigned> check_disagree{0};
inline constexpr unsigned kMaxFamilySize = 0x1000;
inline constexpr long long kWindowSlack = 0x800;
inline constexpr long long kRangeJoin = 0x8000;
inline unsigned long long FamilyKey(unsigned stage, unsigned slot, unsigned size) {
    return (static_cast<unsigned long long>(stage) << 40) | (static_cast<unsigned long long>(slot) << 32) | size;
}
/// (draw key, family) pairs for which the game bound one and the same block in both views: no right copy exists.
inline std::unordered_set<unsigned long long> shared_blocks;
/// (draw key, family) pairs for which the game bound two different blocks in its two views: a right copy exists.
/// Only these are searched for (stereo10f): a draw not seen before would otherwise be searched in its first frame,
/// before the game's own second view has shown whether its block is shared (measured: 2 full-screen frames in 150).
inline std::unordered_set<unsigned long long> per_eye_blocks;
inline unsigned long long SharedKey(unsigned long long draw_key, unsigned long long family_key) {
    return (draw_key * 0x9E3779B97F4A7C15ULL) ^ (family_key * 0xC2B2AE3D27D4EB4FULL);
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
        // A family whose right copy was always seen at one exact distance is looked for there only. Measured
        // 2026-11-20 (cave, ability on): family 0.3+0x40 (1 per-eye word, always at +0x200) took a neighbouring
        // object's block from the slack around it when the block at +0x200 did not match (51 wrong picks in 3,000):
        // one part of an object drawn with another part's matrix, a spike or sheet across the right eye.
        const long long slack = range.max == range.min ? 0 : kWindowSlack;
        const long long first = range.min - slack;
        const long long last = range.max + slack;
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
            if (lb.addr == rb.addr && lb.addr != 0 && lb.size >= 16 && lb.size <= kMaxFamilySize) {
                if (shared_blocks.size() >= 20000) {
                    shared_blocks.clear();
                }
                shared_blocks.insert(SharedKey(l.key, FamilyKey(stage, slot, lb.size)));
                per_eye_blocks.erase(SharedKey(l.key, FamilyKey(stage, slot, lb.size)));
            }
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
            shared_blocks.erase(SharedKey(l.key, key)); // two different blocks: this draw's block is per-eye
            if (per_eye_blocks.size() >= 40000) {
                per_eye_blocks.clear();
            }
            per_eye_blocks.insert(SharedKey(l.key, key));
            // Check first, with what was known before this frame.
            if (const auto it = families.find(key); it != families.end() && it->second.trial) {
                Family& tested = it->second;
                const unsigned long long guess = FindRight(read, stage, slot, lb.size, lb.addr, false);
                if (guess == 0) {
                    ++tested.disagree;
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
        // Trusted only while the search almost never differs from the game's own pairs: 1 in 400 at most (was 1 in 50).
        // Measured 2026-11-20 (cave, ability on): families with 1-2 % wrong picks (0.12+0xc0, 0.8+0x1f0, 4.8+0x1e0,
        // 4.8+0x1f0, 0.8+0x200: right copy in one of several buffer areas) drew parts of objects with another
        // block's matrices, sheets and spikes across the right eye in up to 1 frame in 10; runs in which they happened
        // to be distrusted were clean. A distrusted family's draws use the left eye's block.
        family.usable = family.trial && family.agree >= 50 && family.disagree * 400ULL <= family.agree;
    }
}

// ---- Which of the game's right-part work is a duplicate of the left part ----
inline std::vector<unsigned long long> left_targets; ///< targets the left part drew or cleared this frame
inline unsigned long long left_target_last = 0;
inline unsigned long long TargetKey(unsigned long long color, unsigned long long depth) {
    return color != 0 ? color : depth | (1ULL << 63);
}
inline void NoteLeftTarget(unsigned long long key) {
    if (key == left_target_last) {
        return;
    }
    left_target_last = key;
    for (const unsigned long long seen : left_targets) {
        if (seen == key) {
            return;
        }
    }
    left_targets.push_back(key);
}
inline bool LeftDrewInto(unsigned long long key) {
    for (const unsigned long long seen : left_targets) {
        if (seen == key) {
            return true;
        }
    }
    return false;
}

} // namespace TotkvrStereo
