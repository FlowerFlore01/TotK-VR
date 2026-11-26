import io
def load(p):
    s = io.open(p, encoding="utf-8", newline="").read(); return s, ("\r\n" if "\r\n" in s else "\n")
def save(p, s): io.open(p, "w", encoding="utf-8", newline="").write(s)
def swap(s, nl, old, new, count=1):
    a = old.replace("\n", nl); assert s.count(a) == count, (old[:70], s.count(a)); return s.replace(a, new.replace("\n", nl))

p = "src/video_core/renderer_vulkan/totkvr_stereo.h"
s, nl = load(p)
s = swap(s, nl, "inline std::atomic<unsigned> patched_images{0};\n", """inline std::atomic<unsigned> patched_images{0};
/// Why a camera block bound in the left part got no right-eye twin (debug counters).
inline std::atomic<unsigned> cam_seen{0};      ///< bindings of the left camera block in the left part
inline std::atomic<unsigned> cam_no_entry{0};  ///< ... that added no descriptor entry, or more than one
inline std::atomic<unsigned> cam_entry_delta{0}; ///< the last entry count difference seen
""")
save(p, s)

p = "src/video_core/buffer_cache/buffer_cache.h"
s, nl = load(p)
s = swap(s, nl, """                if (TotkvrStereo::segment == 1 && !TotkvrStereo::no_patch && TotkvrStereo::right_cam != 0 &&
                    totkvr_binding.device_addr == TotkvrStereo::left_cam && totkvr_size != 0 &&
                    runtime.TotkvrDescriptorCount() == totkvr_before + 1) {
""", """                if (TotkvrStereo::segment == 1 && totkvr_binding.device_addr == TotkvrStereo::left_cam &&
                    TotkvrStereo::left_cam != 0) {
                    TotkvrStereo::cam_seen.fetch_add(1, std::memory_order_relaxed);
                    if (runtime.TotkvrDescriptorCount() != totkvr_before + 1) {
                        TotkvrStereo::cam_no_entry.fetch_add(1, std::memory_order_relaxed);
                        TotkvrStereo::cam_entry_delta.store(
                            static_cast<unsigned>(runtime.TotkvrDescriptorCount() - totkvr_before),
                            std::memory_order_relaxed);
                    }
                }
                if (TotkvrStereo::segment == 1 && !TotkvrStereo::no_patch && TotkvrStereo::right_cam != 0 &&
                    totkvr_binding.device_addr == TotkvrStereo::left_cam && totkvr_size != 0 &&
                    runtime.TotkvrDescriptorCount() == totkvr_before + 1) {
""")
save(p, s)

p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s, nl = load(p)
s = swap(s, nl, """                         TotkvrStereo::patched_buffers.exchange(0), TotkvrStereo::patched_images.exchange(0));
""", """                         TotkvrStereo::patched_buffers.exchange(0), TotkvrStereo::patched_images.exchange(0));
                LOG_INFO(HW_GPU, "TotK VR stereo: left camera block bound {} times in the left part, {} of them "
                                 "without exactly one new descriptor entry (last difference {})",
                         TotkvrStereo::cam_seen.exchange(0), TotkvrStereo::cam_no_entry.exchange(0),
                         TotkvrStereo::cam_entry_delta.load());
""")
save(p, s)

# a pass that only clears is replayed too
p = "src/video_core/renderer_vulkan/vk_scheduler.cpp"
s, nl = load(p)
s = swap(s, nl, """        totkvr_has_draw = false;
        totkvr_draws = 0;
        InvalidateState();
        totkvr_capture = true;
""", """        // A pass that begins by clearing changes its targets even without a draw.
        totkvr_has_draw = clear_value_count != 0;
        totkvr_draws = 0;
        InvalidateState();
        totkvr_capture = true;
""")
save(p, s)
p = "src/video_core/renderer_vulkan/vk_scheduler.h"
s, nl = load(p)
s = swap(s, nl, """    void TotkvrNoteDraw() {
        if (totkvr_capture) {
            totkvr_has_draw = true;
            ++totkvr_draws;
        }
    }
""", """    void TotkvrNoteDraw() {
        if (totkvr_capture) {
            totkvr_has_draw = true;
            ++totkvr_draws;
        }
    }
    /// TotK VR stereo: the pass being recorded clears something (it is replayed even without a draw).
    void TotkvrNoteClear() {
        if (totkvr_capture) {
            totkvr_has_draw = true;
        }
    }
""")
save(p, s)
print("ok")
