import io
def load(p):
    s = io.open(p, encoding="utf-8", newline="").read(); return s, ("\r\n" if "\r\n" in s else "\n")
def save(p, s): io.open(p, "w", encoding="utf-8", newline="").write(s)
def swap(s, nl, old, new, count=1):
    a = old.replace("\n", nl); assert s.count(a) == count, (old[:70], s.count(a)); return s.replace(a, new.replace("\n", nl))
p = "src/video_core/texture_cache/texture_cache.h"
s, nl = load(p)
s = swap(s, nl, """    const RenderTargets* key = nullptr;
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
""", """    const RenderTargets* key = nullptr;
    TotkvrStereo::Crumb(" fb lookup", framebuffers.size(), slot_framebuffers.size());
    if (const auto current = framebuffers.find(render_targets);
        current != framebuffers.end() && slot_framebuffers.contains(current->second) &&
        slot_framebuffers[current->second].Handle() == left->Handle()) {
        key = &current->first;
    } else {
        TotkvrStereo::Crumb(" fb scan");
        for (const auto& [candidate, id] : framebuffers) {
            if (slot_framebuffers.contains(id) && slot_framebuffers[id].Handle() == left->Handle()) {
                key = &candidate;
                break;
            }
        }
    }
""")
save(p, s)
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s, nl = load(p)
s = swap(s, nl, "                    return texture_cache.TotkvrRightFramebufferFor(left);", """                    // Reached from wherever a pass begins, not only from draws: the cache's lock is
                    // taken here (it is recursive; a draw already holds it).
                    std::scoped_lock lock{texture_cache.mutex};
                    return texture_cache.TotkvrRightFramebufferFor(left);""")
save(p, s)
print("ok")
