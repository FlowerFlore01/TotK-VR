import io
p = "src/video_core/renderer_vulkan/vk_scheduler.h"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = """        if (totkvr_capture) [[unlikely]] {
            // TotK VR stereo: the left pass's commands are kept for the right pass (EndRenderPass).
            if constexpr (std::is_copy_constructible_v<std::decay_t<T>>) {
                totkvr_list.emplace_back(c);
            }
        }
""".replace("\n", nl)
assert s.count(old) == 1
new = """        if (totkvr_capture) [[unlikely]] {
            // TotK VR stereo: the left pass's commands are kept for the right pass (EndRenderPass).
            // Only what draws: binds, dynamic state, descriptors, draws and clears, by the file that
            // records them. Queries, transform feedback and the caches' own work run once.
            if constexpr (std::is_copy_constructible_v<std::decay_t<T>>) {
                if (TotkvrReplayable(location.file_name())) {
                    totkvr_list.emplace_back(c);
                }
            }
        }
""".replace("\n", nl)
s = s.replace(old, new)
old = "    [[nodiscard]] bool TotkvrCapturing() const noexcept {".replace("\n", nl)
assert s.count(old) == 1
s = s.replace(old, """    /// TotK VR stereo: whether commands recorded in `file` are replayed for the right eye.
    [[nodiscard]] static bool TotkvrReplayable(const char* file) noexcept {
        static const char* last_file = nullptr;
        static bool last_result = false;
        if (file == last_file) {
            return last_result;
        }
        const std::string_view name{file};
        last_file = file;
        last_result = name.ends_with("vk_rasterizer.cpp") || name.ends_with("vk_graphics_pipeline.cpp") ||
                      name.ends_with("vk_buffer_cache.cpp") || name.ends_with("vk_buffer_cache.h") ||
                      name.ends_with("vk_state_tracker.cpp") || name.ends_with("vk_state_tracker.h");
        return last_result;
    }
""".replace("\n", nl) + old)
if "#include <string_view>" not in s:
    s = s.replace("#include <type_traits>", "#include <string_view>" + nl + "#include <type_traits>", 1)
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
