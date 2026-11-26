import io
p = "src/video_core/renderer_vulkan/vk_scheduler.h"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = """                if (TotkvrReplayable(location.file_name())) {
                    totkvr_list.emplace_back(c);
                }
""".replace("\n", nl)
assert s.count(old) == 1
s = s.replace(old, """                if (TotkvrReplayable(location.file_name())) {
                    totkvr_list.emplace_back(c);
                    totkvr_lines.push_back(static_cast<u32>(location.line()) |
                                           (std::string_view{location.file_name()}.ends_with("vk_rasterizer.cpp") ? 0U
                                            : std::string_view{location.file_name()}.ends_with("vk_graphics_pipeline.cpp") ? 1U << 28
                                            : std::string_view{location.file_name()}.ends_with("vk_buffer_cache.cpp") ? 2U << 28
                                            : 3U << 28));
                }
""".replace("\n", nl))
old = """            if constexpr (std::is_copy_constructible_v<std::decay_t<T>>) {
                totkvr_prelude.emplace_back(c);
            }
""".replace("\n", nl)
assert s.count(old) == 1
s = s.replace(old, """            if constexpr (std::is_copy_constructible_v<std::decay_t<T>>) {
                totkvr_prelude.emplace_back(c);
                totkvr_prelude_lines.push_back(static_cast<u32>(location.line()) | 2U << 28);
            }
""".replace("\n", nl))
old = """    void TotkvrDrawBegin() {
        totkvr_prelude.clear();
""".replace("\n", nl)
assert s.count(old) == 1
s = s.replace(old, old + "        totkvr_prelude_lines.clear();" + nl)
old = "    bool totkvr_capture = false;" + nl
assert s.count(old) == 1
s = s.replace(old, old + "    std::vector<u32> totkvr_lines;          ///< where each kept command was recorded (file << 28 | line)" + nl +
              "    std::vector<u32> totkvr_prelude_lines;" + nl)
io.open(p, "w", encoding="utf-8", newline="").write(s)

p = "src/video_core/renderer_vulkan/vk_scheduler.cpp"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = """        totkvr_list = std::move(totkvr_prelude);
        totkvr_prelude.clear();
""".replace("\n", nl)
assert s.count(old) == 1
s = s.replace(old, old + """        totkvr_lines = std::move(totkvr_prelude_lines);
        totkvr_prelude_lines.clear();
""".replace("\n", nl))
old = """    if (mode == 1) {
        totkvr_list.clear();
        return;
    }
""".replace("\n", nl)
assert s.count(old) == 1
s = s.replace(old, """    {
        static u32 logged = 0;
        if (logged < 6) {
            ++logged;
            std::string text;
            for (size_t i = 0; i < totkvr_lines.size() && i < 60; ++i) {
                static constexpr const char* files[] = {"rast", "pipe", "bufc", "other"};
                text += fmt::format(" {}:{}", files[totkvr_lines[i] >> 28], totkvr_lines[i] & 0x0fffffff);
            }
            LOG_INFO(HW_GPU, "TotK VR stereo: replay list of {} commands, {} draws:{}", totkvr_list.size(),
                     totkvr_draws, text);
        }
    }
""".replace("\n", nl) + old)
old = """        totkvr_list.clear();
        return;
    }
""".replace("\n", nl)
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
