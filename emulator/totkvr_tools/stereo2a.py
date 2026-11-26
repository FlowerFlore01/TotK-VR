import io
p = "src/video_core/texture_cache/texture_cache.h"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = "        if (logged < 48) {"
assert s.count(old) == 1
s = s.replace(old, "        if (logged < 600 && !before_logged.contains(left_image_handle)) {" + nl + "            before_logged.insert(left_image_handle);")
old = "        static u32 logged = 0;" + nl + "        if (logged < 600"
assert s.count(old) == 1
s = s.replace(old, "        static u32 logged = 0;" + nl + "        static std::unordered_set<u64> before_logged;" + nl + "        if (logged < 600")
old = """        right.framebuffer = std::make_unique<Framebuffer>(
            runtime, std::span<ImageView*, NUM_RT>{colors}, depth, targets);
""".replace("\n", nl)
assert s.count(old) == 1
s = s.replace(old, old + """        {
            static u32 fb_logged = 0;
            if (fb_logged < 600) {
                ++fb_logged;
                std::string text;
                for (size_t index = 0; index < NUM_RT; ++index) {
                    if (colors[index] != nullptr) {
                        const ImageView& v = slot_image_views[targets.color_buffer_ids[index]];
                        text += fmt::format(" c{}: image {} type {} level {} layer {} levels {} layers {} size {}x{}",
                                            index, v.image_id.index, static_cast<u32>(v.type), v.range.base.level,
                                            v.range.base.layer, v.range.extent.levels, v.range.extent.layers,
                                            v.size.width, v.size.height);
                    }
                }
                if (depth != nullptr) {
                    const ImageView& v = slot_image_views[targets.depth_buffer_id];
                    text += fmt::format(" depth: image {} type {} level {} layer {} levels {} layers {} size {}x{}",
                                        v.image_id.index, static_cast<u32>(v.type), v.range.base.level,
                                        v.range.base.layer, v.range.extent.levels, v.range.extent.layers,
                                        v.size.width, v.size.height);
                }
                LOG_INFO(HW_GPU, "TotK VR stereo: right framebuffer {} area {}x{} (left {}x{}) layers {} (left {}) key size {}x{} rescaled {}:{}",
                         fb_logged, right.framebuffer->RenderArea().width, right.framebuffer->RenderArea().height,
                         left->RenderArea().width, left->RenderArea().height, right.framebuffer->Layers(),
                         left->Layers(), targets.size.width, targets.size.height, targets.is_rescaled, text);
            }
        }
""".replace("\n", nl))
if "#include <unordered_set>" not in s:
    s = s.replace("#pragma once", "#pragma once" + nl + nl + "#include <unordered_set>", 1)
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
