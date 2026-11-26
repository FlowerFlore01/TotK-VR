import io
def load(p):
    s = io.open(p, encoding="utf-8", newline="").read(); return s, ("\r\n" if "\r\n" in s else "\n")
def save(p, s): io.open(p, "w", encoding="utf-8", newline="").write(s)
def swap(s, nl, old, new, count=1):
    a = old.replace("\n", nl); assert s.count(a) == count, (old[:70], s.count(a)); return s.replace(a, new.replace("\n", nl))
p = "src/video_core/renderer_vulkan/totkvr_stereo.h"
s, nl = load(p)
s = swap(s, nl, "/// EDEN_TOTKVR_STEREO_NOPATCH=1:", """/// EDEN_TOTKVR_STEREO_KEEP=1: right-eye images keep their contents from frame to frame (as BetterVR's
/// siblings do) and are seeded from the left image only when new. Without it every one is seeded again
/// in each frame.
inline const bool keep_siblings = std::getenv("EDEN_TOTKVR_STEREO_KEEP") != nullptr;
/// EDEN_TOTKVR_STEREO_SHOWALL=1: the hand-over copies every right-eye image over its left image (the
/// first version); without it only the image the marker is on, which is what the VR layer takes.
inline const bool show_all = std::getenv("EDEN_TOTKVR_STEREO_SHOWALL") != nullptr;
/// EDEN_TOTKVR_STEREO_NOPATCH=1:""")
save(p, s)
p = "src/video_core/texture_cache/texture_cache_base.h"
s, nl = load(p)
s = swap(s, nl, "    void TotkvrShowSiblings();", "    void TotkvrShowSiblings(ImageViewId only = ImageViewId{});")
save(p, s)
p = "src/video_core/texture_cache/texture_cache.h"
s, nl = load(p)
s = swap(s, nl, """void TextureCache<P>::TotkvrNewFrame() {
    for (auto& [id, sibling] : totkvr_siblings) {
        sibling.valid = false;
    }
}
""", """void TextureCache<P>::TotkvrNewFrame() {
    if (TotkvrStereo::keep_siblings) {
        return;
    }
    for (auto& [id, sibling] : totkvr_siblings) {
        sibling.valid = false;
    }
}
""")
s = swap(s, nl, """void TextureCache<P>::TotkvrShowSiblings() {
    if constexpr (TotkvrHasRenderTarget<ImageView>) {
        TotkvrStereo::Crumb("show begin", totkvr_siblings.size());
        for (auto& [index, sibling] : totkvr_siblings) {
            ImageId image_id;
            image_id.index = index;
""", """void TextureCache<P>::TotkvrShowSiblings(ImageViewId only) {
    if constexpr (TotkvrHasRenderTarget<ImageView>) {
        TotkvrStereo::Crumb("show begin", totkvr_siblings.size());
        u32 only_image = ~0U;
        if (only && slot_image_views.contains(only) && slot_image_views[only].image_id) {
            only_image = slot_image_views[only].image_id.index;
        }
        for (auto& [index, sibling] : totkvr_siblings) {
            if (only_image != ~0U && index != only_image) {
                continue;
            }
            ImageId image_id;
            image_id.index = index;
""")
save(p, s)
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s, nl = load(p)
s = swap(s, nl, """                    std::scoped_lock lock{rasterizer.texture_cache.mutex};
                    rasterizer.texture_cache.TotkvrShowSiblings();
""", """                    std::scoped_lock lock{rasterizer.texture_cache.mutex};
                    // The marker's own target is the game's picture: only that one is handed over.
                    const auto marker_target = rasterizer.texture_cache.GetRenderTargets().color_buffer_ids[0];
                    if (TotkvrStereo::show_all || !marker_target) {
                        rasterizer.texture_cache.TotkvrShowSiblings();
                    } else {
                        rasterizer.texture_cache.TotkvrShowSiblings(marker_target);
                    }
""")
save(p, s)
print("ok")
