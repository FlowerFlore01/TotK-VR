import io
p = "src/video_core/renderer_vulkan/vk_scheduler.h"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = """        if (TotkvrStereo::enabled && TotkvrStereo::segment == 1 && !totkvr_capture) [[unlikely]] {
            if constexpr (std::is_copy_constructible_v<std::decay_t<T>>) {
                totkvr_prelude.emplace_back(c);
            }
        }
""".replace("\n", nl)
assert s.count(old) == 1
s = s.replace(old, """        // Kept whether or not a pass is being recorded: the draw being prepared may begin a new pass,
        // whose list then starts with these (TotkvrDrawBegin drops them at the next draw).
        if (TotkvrStereo::enabled && TotkvrStereo::segment == 1) [[unlikely]] {
            if constexpr (std::is_copy_constructible_v<std::decay_t<T>>) {
                totkvr_prelude.emplace_back(c);
            }
        }
""".replace("\n", nl))
old = """    void TotkvrDrawBegin() {
        if (!totkvr_capture) {
            totkvr_prelude.clear();
        }
    }
""".replace("\n", nl)
assert s.count(old) == 1
s = s.replace(old, """    void TotkvrDrawBegin() {
        totkvr_prelude.clear();
    }
""".replace("\n", nl))
io.open(p, "w", encoding="utf-8", newline="").write(s)

p = "src/video_core/texture_cache/texture_cache.h"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = """        sibling.left_handle = left_image_handle;
        sibling.valid = false;
    }
""".replace("\n", nl)
assert s.count(old) == 1
s = s.replace(old, old + """    {
        static u32 logged = 0;
        if (logged < 48) {
            ++logged;
            LOG_INFO(HW_GPU, "TotK VR stereo: sibling for image {} {}x{}x{} levels {} layers {} samples {} format {} "
                             "left flags {:#x} sibling flags {:#x}",
                     image_id.index, left_image.info.size.width, left_image.info.size.height,
                     left_image.info.size.depth, left_image.info.resources.levels,
                     left_image.info.resources.layers, left_image.info.num_samples,
                     static_cast<u32>(left_image.info.format), static_cast<u32>(left_image.flags),
                     static_cast<u32>(sibling.image->flags));
        }
    }
    if (True(sibling.image->flags & ImageFlagBits::Unbacked) || True(left_image.flags & ImageFlagBits::Unbacked)) {
        return nullptr; // no memory behind one of them
    }
""".replace("\n", nl))
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
