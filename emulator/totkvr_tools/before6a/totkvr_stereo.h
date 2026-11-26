// TotK VR copy of Lichii: emulator-side stereo, after BetterVR's Cemu fork (LatteView / VulkanRendererView):
// the draws of the left eye's scene are recorded while they are issued and replayed into right-eye images
// ("siblings") when their render pass ends. Off unless EDEN_TOTKVR_STEREO=1.
// See C:\Users\Owner\Downloads\TotK-VR\STEREO_PORT_MAP_2026-11-19.md.
#pragma once

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <vector>

namespace TotkvrStereo {

/// Debug breadcrumbs, flushed at once (EDEN_TOTKVR_STEREO_CRUMBS=1): TotKVR_stereo_crumbs.txt in the
/// working directory, at most 4000 lines.
inline void Crumb(const char* text, unsigned long long a = 0, unsigned long long b = 0,
                  unsigned long long c = 0) {
    static const bool on = std::getenv("EDEN_TOTKVR_STEREO_CRUMBS") != nullptr;
    static std::FILE* file = nullptr;
    static unsigned lines = 0;
    if (!on || lines >= 400000) {
        return;
    }
    if (file == nullptr) {
        file = std::fopen("TotKVR_stereo_crumbs.txt", "w");
        if (file == nullptr) {
            return;
        }
    }
    ++lines;
    std::fprintf(file, "%s %llx %llx %llx\n", text, a, b, c);
    std::fflush(file);
}

inline const bool enabled = [] {
    const char* const value = std::getenv("EDEN_TOTKVR_STEREO");
    return value != nullptr && value[0] == '1';
}();

/// Where the game's frame is, set on the thread that records draws by the module's marker clears:
/// 0 outside the world scene, 1 in the left eye's part (tag 0 to tag 1), 2 in the right eye's part
/// (tag 1 to tag 2, the game's own second view while it still draws it).
inline int segment = 0;

/// Set while the module's marker clear is recorded: it is the VR layer's signal on the game's own image
/// and must not be repeated into a right-eye image (measured: the layer then held every frame).
inline bool marker_clear = false;

/// Set on the Vulkan worker thread while it replays a left pass's commands for the right eye.
inline thread_local bool right_eye = false;

/// Counters for the log (per reporting window).
inline std::atomic<unsigned> replayed_passes{0};
inline std::atomic<unsigned> replayed_commands{0};
inline std::atomic<unsigned> replayed_draws{0};
inline std::atomic<unsigned> skipped_passes{0};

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
inline std::atomic<unsigned> cam_pairs_refused{0}; ///< candidate pairs that were not one camera from two eyes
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
    if (left != 0 && right != 0 && left != right && !cam_pairs.contains(left) && !same_camera(left, right)) {
        cam_pairs_refused.fetch_add(1, std::memory_order_relaxed);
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
inline std::atomic<unsigned> patched_buffers{0};
inline std::atomic<unsigned> patched_images{0};
/// Why a camera block bound in the left part got no right-eye twin (debug counters).
inline std::atomic<unsigned> cam_seen{0};      ///< bindings of the left camera block in the left part
inline std::atomic<unsigned> cam_no_entry{0};  ///< ... that added no descriptor entry, or more than one
inline std::atomic<unsigned> cam_entry_delta{0}; ///< the last entry count difference seen

/// EDEN_TOTKVR_STEREO_SHOW=1: at the end of the left eye's part every right-eye image is copied over
/// its left image, so what is shown (and captured) as the left eye is the emulator-made right eye.
inline const bool show = [] {
    const char* const value = std::getenv("EDEN_TOTKVR_STEREO_SHOW");
    return value != nullptr && value[0] == '1';
}();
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
inline std::atomic<unsigned> learn_frames{0}; ///< frames drawn in full to learn a pair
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
inline std::atomic<unsigned> skipped_draws{0};
inline std::atomic<unsigned> skipped_clears{0};
/// EDEN_TOTKVR_STEREO_KEEP=1: right-eye images keep their contents from frame to frame (as BetterVR's
/// siblings do) and are seeded from the left image only when new. Without it every one is seeded again
/// in each frame.
inline const bool keep_siblings = std::getenv("EDEN_TOTKVR_STEREO_KEEP") != nullptr;
/// EDEN_TOTKVR_STEREO_SHOWALL=1: the hand-over copies every right-eye image over its left image (the
/// first version); without it only the image the marker is on, which is what the VR layer takes.
inline const bool show_all = std::getenv("EDEN_TOTKVR_STEREO_SHOWALL") != nullptr;
/// EDEN_TOTKVR_STEREO_NOPATCH=1: the right pass keeps the left eye's descriptors (stage 1 behaviour).
inline const bool no_patch = std::getenv("EDEN_TOTKVR_STEREO_NOPATCH") != nullptr;
/// Halves of it, for finding causes: EDEN_TOTKVR_STEREO_NOBUF=1 no right-eye data blocks,
/// EDEN_TOTKVR_STEREO_NOIMG=1 no right-eye sampled images.
/// EDEN_TOTKVR_STEREO_KEEPSTALE=1: the first version of KEEP, in which a right-eye copy stayed valid when
/// its left image was changed outside the replay (far objects then drew pale in the right eye).
inline const bool keep_stale = std::getenv("EDEN_TOTKVR_STEREO_KEEPSTALE") != nullptr;
inline std::atomic<unsigned> forgotten_siblings{0}; ///< right-eye copies dropped with their image slot
inline std::atomic<unsigned> seeded_siblings{0};    ///< right-eye copies filled from the left image
inline std::atomic<unsigned> seeded_pixels_k{0};    ///< ... thousands of pixels copied for that
inline std::atomic<unsigned> mirrored_copies{0};     ///< cache copies repeated between right-eye copies
/// EDEN_TOTKVR_STEREO_NOALIAS=1: such copies are not repeated (the destination's copy goes stale).
inline const bool no_alias = std::getenv("EDEN_TOTKVR_STEREO_NOALIAS") != nullptr;
inline std::atomic<unsigned> stale_siblings{0}; ///< right-eye copies made stale (per reporting window)
inline const bool no_buf = std::getenv("EDEN_TOTKVR_STEREO_NOBUF") != nullptr;
inline const bool no_img = std::getenv("EDEN_TOTKVR_STEREO_NOIMG") != nullptr;

} // namespace TotkvrStereo
