import io
def load(p):
    s = io.open(p, encoding="utf-8", newline="").read(); return s, ("\r\n" if "\r\n" in s else "\n")
def save(p, s): io.open(p, "w", encoding="utf-8", newline="").write(s)
def swap(s, nl, old, new, count=1):
    a = old.replace("\n", nl); assert s.count(a) == count, (old[:70], s.count(a)); return s.replace(a, new.replace("\n", nl))
p = "src/video_core/renderer_vulkan/totkvr_stereo.h"
s, nl = load(p)
s = swap(s, nl, """inline std::atomic<unsigned> skipped_draws{0};
""", """/// Whether the frame being drawn skips the game's own right eye: decided at marker 1, when the left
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
""")
save(p, s)
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s, nl = load(p)
# the decision, at marker 1 (before the segment changes)
s = swap(s, nl, """            if (totkvr_tag == 0) {
                TotkvrStereo::LearnCamera();
            }
""", """            if (totkvr_tag == 0) {
                TotkvrStereo::LearnCamera();
                TotkvrStereo::skip_now = false;
            }
            if (totkvr_tag == 1 && before == 1 && TotkvrStereo::skip_right) {
                const unsigned long long current = TotkvrStereo::CurrentLeftCamera();
                TotkvrStereo::skip_now = current != 0 && TotkvrStereo::RightCameraOf(current) != 0;
                if (!TotkvrStereo::skip_now) {
                    TotkvrStereo::learn_frames.fetch_add(1, std::memory_order_relaxed);
                }
            }
""")
s = swap(s, nl, """    if (TotkvrStereo::enabled && TotkvrStereo::skip_right && TotkvrStereo::segment == 2 &&
        totkvr_marker_tag < 0) {""", """    if (TotkvrStereo::enabled && TotkvrStereo::skip_now && TotkvrStereo::segment == 2 &&
        totkvr_marker_tag < 0) {""")
s = swap(s, nl, """                          TotkvrStereo::skip_right && totkvr_marker_tag == 1};""", """                          TotkvrStereo::skip_now && totkvr_marker_tag == 1};""")
s = swap(s, nl, """    if (TotkvrStereo::enabled && TotkvrStereo::skip_right && TotkvrStereo::segment == 2) [[unlikely]] {""",
         """    if (TotkvrStereo::enabled && TotkvrStereo::skip_now && TotkvrStereo::segment == 2) [[unlikely]] {""", count=3)
s = swap(s, nl, """                LOG_INFO(HW_GPU, "TotK VR stereo: {} draws and {} clears of the game's own right eye dropped",
                         TotkvrStereo::skipped_draws.exchange(0), TotkvrStereo::skipped_clears.exchange(0));
""", """                LOG_INFO(HW_GPU, "TotK VR stereo: {} draws and {} clears of the game's own right eye dropped; {} "
                                 "frames drawn in full to learn a camera pair",
                         TotkvrStereo::skipped_draws.exchange(0), TotkvrStereo::skipped_clears.exchange(0),
                         TotkvrStereo::learn_frames.exchange(0));
""")
save(p, s)
print("ok")
