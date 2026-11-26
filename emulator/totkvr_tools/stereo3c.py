import io
def load(p):
    s = io.open(p, encoding="utf-8", newline="").read(); return s, ("\r\n" if "\r\n" in s else "\n")
def save(p, s): io.open(p, "w", encoding="utf-8", newline="").write(s)
def swap(s, nl, old, new, count=1):
    a = old.replace("\n", nl); assert s.count(a) == count, (old[:70], s.count(a)); return s.replace(a, new.replace("\n", nl))
p = "src/video_core/renderer_vulkan/totkvr_stereo.h"
s, nl = load(p)
s = swap(s, nl, "namespace TotkvrStereo {\n", """namespace TotkvrStereo {

/// Debug breadcrumbs, flushed at once (EDEN_TOTKVR_STEREO_CRUMBS=1): TotKVR_stereo_crumbs.txt in the
/// working directory, at most 4000 lines.
inline void Crumb(const char* text, unsigned long long a = 0, unsigned long long b = 0,
                  unsigned long long c = 0) {
    static const bool on = std::getenv("EDEN_TOTKVR_STEREO_CRUMBS") != nullptr;
    static std::FILE* file = nullptr;
    static unsigned lines = 0;
    if (!on || lines >= 4000) {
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
""")
s = swap(s, nl, "#include <cstdlib>\n", "#include <cstdio>\n#include <cstdlib>\n")
save(p, s)
p = "src/video_core/texture_cache/texture_cache.h"
s, nl = load(p)
s = swap(s, nl, """            runtime.CopyImage(left_image, *sibling.image, copies);
        }
    }
}
""", """            TotkvrStereo::Crumb("show copy", index, (u64{info.size.width} << 32) | info.size.height,
                                (static_cast<u64>(info.resources.levels) << 32) | static_cast<u64>(info.resources.layers));
            runtime.CopyImage(left_image, *sibling.image, copies);
            TotkvrStereo::Crumb("show copied", index);
        }
        TotkvrStereo::Crumb("show done");
    }
}
""")
s = swap(s, nl, """void TextureCache<P>::TotkvrShowSiblings() {
    if constexpr (TotkvrHasRenderTarget<ImageView>) {
""", """void TextureCache<P>::TotkvrShowSiblings() {
    if constexpr (TotkvrHasRenderTarget<ImageView>) {
        TotkvrStereo::Crumb("show begin", totkvr_siblings.size());
""")
save(p, s)
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s, nl = load(p)
s = swap(s, nl, """                if (show_after) {
""", """                TotkvrStereo::Crumb("marker scope end", show_after ? 1 : 0, static_cast<unsigned>(TotkvrStereo::segment));
                if (show_after) {
""")
s = swap(s, nl, """    if (totkvr_marker_scope.on) {
        scheduler.RequestOutsideRenderPassOperationContext(); // nothing before it shares its pass
""", """    if (totkvr_marker_scope.on) {
        TotkvrStereo::Crumb("marker", static_cast<unsigned>(totkvr_marker_tag));
        scheduler.RequestOutsideRenderPassOperationContext(); // nothing before it shares its pass
""")
save(p, s)
print("ok")
