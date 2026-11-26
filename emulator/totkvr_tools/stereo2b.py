import io
p = "src/video_core/texture_cache/texture_cache_base.h"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = "    std::unordered_map<u64, TotkvrRightFramebuffer> totkvr_right_framebuffers; ///< by left handle"
assert s.count(old) == 1
s = s.replace(old, "    ::Common::unordered_map<RenderTargets, TotkvrRightFramebuffer> totkvr_right_framebuffers; ///< by the left one's key")
io.open(p, "w", encoding="utf-8", newline="").write(s)

p = "src/video_core/texture_cache/texture_cache.h"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
a = s.index("    const u64 handle = TotkvrHandle((left->Handle()));")
b = s.index("    const RenderTargets targets = *key;", a)
new = """    // The left framebuffer's key, from the cache's own table. (Host handles are reused when a
    // framebuffer is destroyed, so they cannot name it: an earlier version matched by handle and
    // paired passes with right framebuffers of another size.)
    const RenderTargets* key = nullptr;
    if (const auto current = framebuffers.find(render_targets);
        current != framebuffers.end() && slot_framebuffers[current->second].Handle() == left->Handle()) {
        key = &current->first;
    } else {
        for (const auto& [candidate, id] : framebuffers) {
            if (slot_framebuffers[id].Handle() == left->Handle()) {
                key = &candidate;
                break;
            }
        }
    }
    if (key == nullptr) {
        return nullptr; // not one of the cache's (a helper's own framebuffer)
    }
    auto it = totkvr_right_framebuffers.find(*key);
""".replace("\n", nl)
s = s[:a] + new + s[b:]
old = "        TotkvrRightFramebuffer& right = totkvr_right_framebuffers[handle];"
assert s.count(old) == 1
s = s.replace(old, "        TotkvrRightFramebuffer& right = totkvr_right_framebuffers[targets];")
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
