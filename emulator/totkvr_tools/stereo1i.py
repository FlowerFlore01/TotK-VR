import io
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = "                    return texture_cache.TotkvrRightFramebufferFor(left);"
assert s.count(old) == 1
s = s.replace(old, """                    // Test switch: only framebuffers this wide get a right-eye twin.
                    static const u32 only_width = [] {
                        const char* const value = std::getenv("EDEN_TOTKVR_STEREO_ONLYW");
                        return value != nullptr ? static_cast<u32>(std::atoi(value)) : 0U;
                    }();
                    if (only_width != 0 && left->RenderArea().width != only_width) {
                        return nullptr;
                    }
                    return texture_cache.TotkvrRightFramebufferFor(left);""".replace("\n", nl))
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
