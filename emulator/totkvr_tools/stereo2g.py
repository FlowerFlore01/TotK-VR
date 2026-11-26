import io
def load(p):
    s = io.open(p, encoding="utf-8", newline="").read(); return s, ("\r\n" if "\r\n" in s else "\n")
def save(p, s): io.open(p, "w", encoding="utf-8", newline="").write(s)
def swap(s, nl, old, new, count=1):
    a = old.replace("\n", nl); assert s.count(a) == count, (old[:70], s.count(a)); return s.replace(a, new.replace("\n", nl))
p = "src/video_core/renderer_vulkan/totkvr_stereo.h"
s, nl = load(p)
s = swap(s, nl, "/// Set on the Vulkan worker thread while it replays", """/// Set while the module's marker clear is recorded: it is the VR layer's signal on the game's own image
/// and must not be repeated into a right-eye image (measured: the layer then held every frame).
inline bool marker_clear = false;

/// Set on the Vulkan worker thread while it replays""")
save(p, s)
p = "src/video_core/renderer_vulkan/vk_scheduler.cpp"
s, nl = load(p)
s = swap(s, nl, """    if (TotkvrStereo::enabled && TotkvrStereo::segment == 1 && totkvr_right_provider &&
        !totkvr_in_provider) [[unlikely]] {""", """    if (TotkvrStereo::enabled && TotkvrStereo::segment == 1 && totkvr_right_provider &&
        !totkvr_in_provider && !TotkvrStereo::marker_clear) [[unlikely]] {""")
save(p, s)
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s, nl = load(p)
s = swap(s, nl, """    if (!can_defer_clear) {
        scheduler.RequestRenderpass(framebuffer);
        scheduler.TotkvrNoteClear(); // TotK VR stereo: a clear inside the pass counts as drawing
""", """    if (!can_defer_clear || TotkvrStereo::marker_clear) {
        scheduler.RequestRenderpass(framebuffer);
        scheduler.TotkvrNoteClear(); // TotK VR stereo: a clear inside the pass counts as drawing
""")
# a pass of its own for the marker clear
s = swap(s, nl, """    } else if (TotkvrTrace::active) {
        const auto& trace_regs = maxwell3d->regs;
        TotkvrTrace::text += fmt::format("CLEAR rt0""", """    }
    struct TotkvrMarkerScope {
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
    if (totkvr_marker_scope.on) {
        scheduler.RequestOutsideRenderPassOperationContext(); // nothing before it shares its pass
        TotkvrStereo::marker_clear = true;
    }
    if (TotkvrTrace::MarkerTag(maxwell3d->regs.clear_color) < 0 && TotkvrTrace::active) {
        const auto& trace_regs = maxwell3d->regs;
        TotkvrTrace::text += fmt::format("CLEAR rt0""")
save(p, s)
print("ok")
