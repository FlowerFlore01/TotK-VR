# stereo8b.py: a 2D blit the game issues in the left eye's part is repeated between the right-eye copies when its
# source has a valid one (BetterVR: LatteView_OnTextureCopy). Without this the destination had no right-eye
# contents and the right pass sampled the left eye's picture from it (a scene copy sampled by a translucent
# surface shows the other eye's scene). EDEN_TOTKVR_STEREO_NOBLIT=1 turns it off. Counters in the log.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def rd(p): return io.open(p, encoding='utf-8', newline='').read()
def wr(p, t): io.open(p, 'w', encoding='utf-8', newline='').write(t)
P = S + 'texture_cache/texture_cache.h'
t = rd(P); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
old = ('        runtime.BlitImage(dst_framebuffer, dst_view, src_view, dst_region, src_region, copy.filter,\n'
       '                          copy.operation);\n    }\n    return true;\n}\n')
assert t.count(old) == 1
new = ('        runtime.BlitImage(dst_framebuffer, dst_view, src_view, dst_region, src_region, copy.filter,\n'
       '                          copy.operation);\n'
       '        if (TotkvrStereo::enabled && TotkvrStereo::segment == 1) [[unlikely]] {\n'
       '            TotkvrStereo::blits_left_part.fetch_add(1, std::memory_order_relaxed);\n'
       '            if constexpr (TotkvrHasRenderTarget<ImageView>) {\n'
       '                if (TotkvrValidSibling(src_view_id) != nullptr) {\n'
       '                    TotkvrStereo::blits_with_right_source.fetch_add(1, std::memory_order_relaxed);\n'
       '                    static u32 logged = 0;\n'
       '                    if (logged < 24) {\n'
       '                        ++logged;\n'
       '                        LOG_INFO(HW_GPU, "TotK VR stereo: blit in the left part from a right-eye-valid image: {:#x} "\n'
       '                                         "{}x{} -> {:#x} {}x{}",\n'
       '                                 src_image.gpu_addr, src_image.info.size.width, src_image.info.size.height,\n'
       '                                 dst_image.gpu_addr, dst_image.info.size.width, dst_image.info.size.height);\n'
       '                    }\n'
       '                    if (!TotkvrStereo::no_blit) {\n'
       '                        // The destination\'s right-eye copy: made or filled from the left destination\n'
       '                        // (which holds the left blit), then the same blit from the source\'s copy.\n'
       '                        ImageView* const right_src = TotkvrSiblingViewFor(src_view_id, false);\n'
       '                        ImageView* const right_dst = TotkvrSiblingViewFor(dst_view_id, true);\n'
       '                        Framebuffer* const right_fb =\n'
       '                            right_src != nullptr && right_dst != nullptr\n'
       '                                ? TotkvrRightFramebufferFor(&slot_framebuffers[dst_framebuffer_id])\n'
       '                                : nullptr;\n'
       '                        if (right_fb != nullptr) {\n'
       '                            runtime.BlitImage(right_fb, *right_dst, *right_src, dst_region, src_region,\n'
       '                                              copy.filter, copy.operation);\n'
       '                            TotkvrStereo::blits_repeated.fetch_add(1, std::memory_order_relaxed);\n'
       '                        }\n'
       '                    }\n'
       '                }\n'
       '            }\n'
       '        }\n'
       '    }\n    return true;\n}\n')
wr(P, t.replace(old, new).replace('\n', n))
H = S + 'renderer_vulkan/totkvr_stereo.h'
t = rd(H); n = '\r\n' if '\r\n' in t else '\n'
a = 'inline std::atomic<unsigned> stale_siblings{0};'
assert t.count(a) == 1
wr(H, t.replace(a, 'inline const bool no_blit = std::getenv("EDEN_TOTKVR_STEREO_NOBLIT") != nullptr;' + n +
   'inline std::atomic<unsigned> blits_left_part{0};         ///< 2D blits issued in the left part' + n +
   'inline std::atomic<unsigned> blits_with_right_source{0}; ///< ... whose source has a valid right-eye copy' + n +
   'inline std::atomic<unsigned> blits_repeated{0};          ///< ... repeated between the right-eye copies' + n + a))
V = S + 'renderer_vulkan/vk_rasterizer.cpp'
t = rd(V); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
old = '                {\n                    std::string fams;\n'
assert t.count(old) == 1
t = t.replace(old, '                LOG_INFO(HW_GPU, "TotK VR stereo: 2D blits in the left part: {}, {} from an image with right-eye contents, {} "\n'
    '                                 "repeated for the right eye",\n'
    '                         TotkvrStereo::blits_left_part.exchange(0), TotkvrStereo::blits_with_right_source.exchange(0),\n'
    '                         TotkvrStereo::blits_repeated.exchange(0));\n' + old)
wr(V, t.replace('\n', n))
print('ok')
