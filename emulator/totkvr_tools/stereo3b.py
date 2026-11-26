import io
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
skip = """    if (TotkvrStereo::enabled && TotkvrStereo::skip_right && TotkvrStereo::segment == 2) [[unlikely]] {
        TotkvrStereo::skipped_draws.fetch_add(1, std::memory_order_relaxed);
        return; // the game's own right eye is not drawn (totkvr_stereo.h)
    }
""".replace("\n", nl)
assert s.count(skip) == 1
s = s.replace(skip, "")
for head in ("void RasterizerVulkan::Draw(bool is_indexed, u32 instance_count) {" + nl,
             "void RasterizerVulkan::DrawIndirect() {" + nl,
             "void RasterizerVulkan::DrawTexture() {" + nl):
    assert s.count(head) == 1, head
    s = s.replace(head, head + skip)
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
