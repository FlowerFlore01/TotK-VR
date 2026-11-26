import io
def load(p):
    s = io.open(p, encoding="utf-8", newline="").read(); return s, ("\r\n" if "\r\n" in s else "\n")
def save(p, s): io.open(p, "w", encoding="utf-8", newline="").write(s)
def swap(s, nl, old, new, count=1):
    a = old.replace("\n", nl); assert s.count(a) == count, (old[:70], s.count(a)); return s.replace(a, new.replace("\n", nl))
p = "src/video_core/renderer_vulkan/totkvr_stereo.h"
s, nl = load(p)
s = swap(s, nl, "    if (!on || lines >= 4000) {", "    if (!on || lines >= 400000) {")
save(p, s)
p = "src/video_core/renderer_vulkan/vk_scheduler.cpp"
s, nl = load(p)
s = swap(s, nl, """        totkvr_in_provider = true;
        totkvr_right = totkvr_right_provider(framebuffer);
        totkvr_in_provider = false;
""", """        TotkvrStereo::Crumb("provider", framebuffer->RenderArea().width, framebuffer->RenderArea().height);
        totkvr_in_provider = true;
        totkvr_right = totkvr_right_provider(framebuffer);
        totkvr_in_provider = false;
        TotkvrStereo::Crumb("provider done", totkvr_right != nullptr ? 1 : 0);
""")
s = swap(s, nl, """        cmdbuf.BeginRenderPass(renderpass_bi, VK_SUBPASS_CONTENTS_INLINE);
        TotkvrStereo::right_eye = true;
        for (const auto& command : list) {
            command(cmdbuf);
        }
        TotkvrStereo::right_eye = false;
        cmdbuf.EndRenderPass();
""", """        TotkvrStereo::Crumb("  replay", list.size(), render_area.width, render_area.height);
        cmdbuf.BeginRenderPass(renderpass_bi, VK_SUBPASS_CONTENTS_INLINE);
        TotkvrStereo::right_eye = true;
        for (const auto& command : list) {
            command(cmdbuf);
        }
        TotkvrStereo::right_eye = false;
        cmdbuf.EndRenderPass();
        TotkvrStereo::Crumb("  replay done");
""")
save(p, s)
print("ok")
