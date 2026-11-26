import io
def load(p):
    s = io.open(p, encoding="utf-8", newline="").read(); return s, ("\r\n" if "\r\n" in s else "\n")
def save(p, s): io.open(p, "w", encoding="utf-8", newline="").write(s)
def swap(s, nl, old, new, count=1):
    a = old.replace("\n", nl); assert s.count(a) == count, (old[:70], s.count(a)); return s.replace(a, new.replace("\n", nl))
p = "src/video_core/renderer_vulkan/totkvr_stereo.h"
s, nl = load(p)
s = swap(s, nl, "/// EDEN_TOTKVR_STEREO_NOPATCH=1:", """/// EDEN_TOTKVR_STEREO_SKIP2=1: the game's own right eye is not drawn. Between marker 1 and marker 2 the
/// rasterizer drops the game's draws and clears; right after marker 1 (where the VR layer takes the left
/// eye) every right-eye image is copied over its left image, so at marker 2 the layer takes the
/// emulator-made right eye.
inline const bool skip_right = [] {
    const char* const value = std::getenv("EDEN_TOTKVR_STEREO_SKIP2");
    return value != nullptr && value[0] == '1';
}();
inline std::atomic<unsigned> skipped_draws{0};
inline std::atomic<unsigned> skipped_clears{0};
/// EDEN_TOTKVR_STEREO_NOPATCH=1:""")
save(p, s)
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s, nl = load(p)
s = swap(s, nl, """    struct TotkvrMarkerScope {
        Scheduler& scheduler;
        bool on;
        ~TotkvrMarkerScope() {
            if (on) {
                scheduler.RequestOutsideRenderPassOperationContext(); // the marker's pass ends with it
                TotkvrStereo::marker_clear = false;
            }
        }
    } totkvr_marker_scope{scheduler, TotkvrStereo::enabled &&
                                         TotkvrTrace::MarkerTag(maxwell3d->regs.clear_color) >= 0};
""", """    const int totkvr_marker_tag = TotkvrTrace::MarkerTag(maxwell3d->regs.clear_color);
    if (TotkvrStereo::enabled && TotkvrStereo::skip_right && TotkvrStereo::segment == 2 &&
        totkvr_marker_tag < 0) {
        TotkvrStereo::skipped_clears.fetch_add(1, std::memory_order_relaxed);
        return; // the game's own right eye is not drawn
    }
    struct TotkvrMarkerScope {
        RasterizerVulkan& rasterizer;
        bool on;
        bool show_after;
        ~TotkvrMarkerScope() {
            if (on) {
                rasterizer.scheduler.RequestOutsideRenderPassOperationContext(); // the marker's pass ends with it
                TotkvrStereo::marker_clear = false;
                if (show_after) {
                    // Marker 1 is recorded (the layer takes the left eye there): from here the game's
                    // images hold the right eye.
                    std::scoped_lock lock{rasterizer.texture_cache.mutex};
                    rasterizer.texture_cache.TotkvrShowSiblings();
                }
            }
        }
    } totkvr_marker_scope{*this, TotkvrStereo::enabled && totkvr_marker_tag >= 0,
                          TotkvrStereo::skip_right && totkvr_marker_tag == 1};
""")
s = swap(s, nl, """void RasterizerVulkan::PrepareDraw(bool is_indexed, Func&& draw_func, bool is_indirect) {
    scheduler.TotkvrDrawBegin();
""", """void RasterizerVulkan::PrepareDraw(bool is_indexed, Func&& draw_func, bool is_indirect) {
    if (TotkvrStereo::enabled && TotkvrStereo::skip_right && TotkvrStereo::segment == 2) [[unlikely]] {
        TotkvrStereo::skipped_draws.fetch_add(1, std::memory_order_relaxed);
        return; // the game's own right eye is not drawn (totkvr_stereo.h)
    }
    scheduler.TotkvrDrawBegin();
""")
s = swap(s, nl, """                         TotkvrStereo::left_cam, TotkvrStereo::right_cam,
                         TotkvrStereo::patched_buffers.exchange(0), TotkvrStereo::patched_images.exchange(0));
""", """                         TotkvrStereo::left_cam, TotkvrStereo::right_cam,
                         TotkvrStereo::patched_buffers.exchange(0), TotkvrStereo::patched_images.exchange(0));
                LOG_INFO(HW_GPU, "TotK VR stereo: {} draws and {} clears of the game's own right eye dropped",
                         TotkvrStereo::skipped_draws.exchange(0), TotkvrStereo::skipped_clears.exchange(0));
""")
save(p, s)
print("ok")
