import io
p = "src/video_core/texture_cache/texture_cache.h"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = "    if (seed && !sibling.valid) {" + nl
assert s.count(old) == 1
s = s.replace(old, "    static const bool totkvr_no_seed = std::getenv(\"EDEN_TOTKVR_STEREO_NOSEED\") != nullptr;" + nl +
              "    if (seed && !sibling.valid && totkvr_no_seed) {" + nl + "        sibling.valid = true;" + nl + "    }" + nl + old)
io.open(p, "w", encoding="utf-8", newline="").write(s)
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = "                scheduler.TotkvrSetRightProvider([this](const Framebuffer* left) -> const Framebuffer* {" + nl + "                    return texture_cache.TotkvrRightFramebufferFor(left);"
assert s.count(old) == 1
s = s.replace(old, "                scheduler.TotkvrSetRightProvider([this](const Framebuffer* left) -> const Framebuffer* {" + nl +
              "                    static const bool none = std::getenv(\"EDEN_TOTKVR_STEREO_NOPROVIDER\") != nullptr;" + nl +
              "                    if (none) {" + nl + "                        return nullptr;" + nl + "                    }" + nl +
              "                    return texture_cache.TotkvrRightFramebufferFor(left);")
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
