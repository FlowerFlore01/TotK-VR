import io
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
def put(anchor, text, after=True):
    global s
    a = anchor.replace("\n", nl)
    assert s.count(a) == 1, (anchor[:60], s.count(a))
    t = text.replace("\n", nl)
    s = s.replace(a, a + t if after else t + a)
put("""        TotkvrTrace::OnMarker(totkvr_tag);
""", """        if (TotkvrStereo::enabled) {
            // TotK VR stereo (totkvr_stereo.h): tag 0 opens the left eye's part, tag 1 the game's own
            // right eye, tag 2 ends the scene.
            static bool set_up = false;
            if (!set_up) {
                set_up = true;
                VideoCommon::Nx2FastDraw::SetEnabled(false);
                scheduler.TotkvrSetRightProvider([this](const Framebuffer* left) -> const Framebuffer* {
                    return texture_cache.TotkvrRightFramebufferFor(left);
                });
                LOG_INFO(HW_GPU, "TotK VR stereo: on (left passes are replayed into right-eye images)");
            }
            const int before = TotkvrStereo::segment;
            if (totkvr_tag == 0 && before != 1) {
                std::scoped_lock lock{texture_cache.mutex};
                texture_cache.TotkvrNewFrame();
            }
            if (totkvr_tag != 0 && before == 1) {
                scheduler.RequestOutsideRenderPassOperationContext(); // the left part's last pass ends here
            }
            TotkvrStereo::segment = totkvr_tag == 0 ? 1 : totkvr_tag == 1 ? 2 : 0;
            static u32 frames = 0;
            if (totkvr_tag == 0 && (++frames % 600) == 0) {
                LOG_INFO(HW_GPU, "TotK VR stereo: {} right passes replayed ({} commands, {} draws), {} "
                                 "passes without a right framebuffer, in 600 frames",
                         TotkvrStereo::replayed_passes.exchange(0), TotkvrStereo::replayed_commands.exchange(0),
                         TotkvrStereo::replayed_draws.exchange(0), TotkvrStereo::skipped_passes.exchange(0));
            }
        }
""")
put("""    if (TotkvrTrace::active) [[unlikely]] {
        const auto& trace_regs = maxwell3d->regs;
        const auto& trace_draw""", """    scheduler.TotkvrNoteDraw();
""", after=False)
put("""void RasterizerVulkan::PrepareDraw(bool is_indexed, Func&& draw_func, bool is_indirect) {
""", """    scheduler.TotkvrDrawBegin();
""")
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
