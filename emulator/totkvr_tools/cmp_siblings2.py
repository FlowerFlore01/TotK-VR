# cmp_siblings2.py: TEMPORARY verification tool, second step (2026-11-20). For the draw that writes the image at
# EDEN_TOTKVR_STEREO_CMPTRIG (hex address, colour target 0 and width 1600): at the start of that draw ("pre") and at
# the start of the next draw ("post"), every right-eye copy whose left image's address is in EDEN_TOTKVR_STEREO_CMPGPU
# is compared with its left image; between them, every texture the draw samples is logged with whether its right copy
# was used. First 6 such draws after the ability texture first appears; at most 200 compares.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def patch(p, subs):
    t = io.open(p, encoding='utf-8', newline='').read(); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
    for a, b in subs:
        assert t.count(a) == 1, (p, a[:70], t.count(a))
        t = t.replace(a, b)
    io.open(p, 'w', encoding='utf-8', newline='').write(t.replace('\n', n))

patch(S + 'texture_cache/texture_cache_base.h', [
    ('    void TotkvrComparePending();\n',
     '    void TotkvrComparePending();\n'
     '    /// TEMPORARY (cmp_siblings2.py): compares every listed right-eye copy with its left image now.\n'
     '    void TotkvrCompareListed(const char* label);\n'
     '    bool totkvr_cmp_draw = false; ///< the draw being set up is the watched one: log its sampled textures\n'),
])
patch(S + 'texture_cache/texture_cache.h', [
    ('template <class P>\nvoid TextureCache<P>::TotkvrComparePending() {\n',
     '''template <class P>
void TextureCache<P>::TotkvrCompareListed(const char* label) {
    static const std::string cmp_list = [] {
        const char* const value = std::getenv("EDEN_TOTKVR_STEREO_CMPGPU");
        return "," + std::string(value != nullptr ? value : "") + ",";
    }();
    static u32 compares = 0;
    for (auto& [index, sibling] : totkvr_siblings) {
        if (compares >= 200) {
            return;
        }
        const ImageId image_id{index};
        if (!slot_images.contains(image_id)) {
            continue;
        }
        Image& left = slot_images[image_id];
        if (cmp_list.find(fmt::format(",{:x},", left.gpu_addr)) == std::string::npos) {
            continue;
        }
        if (!sibling.valid || !sibling.image || sibling.left_handle != TotkvrHandle((left.Handle()))) {
            LOG_INFO(HW_GPU, "TotK VR cmp2 {}: image {} {}x{} fmt {} gpu {:#x}: right copy not valid", label, index,
                     left.info.size.width, left.info.size.height, static_cast<u32>(left.info.format), left.gpu_addr);
            continue;
        }
        ++compares;
        const auto copies = FullDownloadCopies(left.info);
        auto map_left = runtime.DownloadStagingBuffer(left.unswizzled_size_bytes);
        auto map_right = runtime.DownloadStagingBuffer(left.unswizzled_size_bytes);
        left.DownloadMemory(map_left, copies);
        sibling.image->DownloadMemory(map_right, copies);
        runtime.Finish();
        const std::span<const u8> a = map_left.mapped_span;
        const std::span<const u8> b = map_right.mapped_span;
        const size_t bytes = (std::min)({a.size(), b.size(), static_cast<size_t>(left.unswizzled_size_bytes)});
        size_t differ = 0;
        size_t first = bytes;
        u32 max_diff = 0;
        for (size_t i = 0; i < bytes; ++i) {
            if (a[i] != b[i]) {
                ++differ;
                first = first == bytes ? i : first;
                max_diff = (std::max)(max_diff, static_cast<u32>(a[i] > b[i] ? a[i] - b[i] : b[i] - a[i]));
            }
        }
        const u32 bpp = (std::max)(1U, VideoCore::Surface::BytesPerBlock(left.info.format));
        const size_t pixel = first == bytes ? 0 : first / bpp;
        const u32 width = (std::max)(1U, left.info.size.width);
        LOG_INFO(HW_GPU, "TotK VR cmp2 {}: image {} {}x{} fmt {} gpu {:#x}: {} of {} bytes differ, max {}, first at x {} y {}",
                 label, index, left.info.size.width, left.info.size.height, static_cast<u32>(left.info.format),
                 left.gpu_addr, differ, bytes, max_diff, pixel % width, pixel / width);
    }
}

template <class P>
void TextureCache<P>::TotkvrComparePending() {
'''),
    # log the watched draw's sampled textures
    ('        if (TotkvrValidSibling(id) == nullptr) {\n            if (id && slot_image_views[id].image_id) {\n',
     '        if (totkvr_cmp_draw && id && slot_image_views[id].image_id) {\n'
     '            const Image& s = slot_images[slot_image_views[id].image_id];\n'
     '            LOG_INFO(HW_GPU, "TotK VR cmp2 draw samples: image {} {}x{} fmt {} gpu {:#x} view {}x{} right copy {}",\n'
     '                     slot_image_views[id].image_id.index, s.info.size.width, s.info.size.height,\n'
     '                     static_cast<u32>(s.info.format), s.gpu_addr, slot_image_views[id].size.width,\n'
     '                     slot_image_views[id].size.height, TotkvrValidSibling(id) != nullptr ? "used" : "NOT valid: left image used");\n'
     '        }\n'
     '        if (TotkvrValidSibling(id) == nullptr) {\n            if (id && slot_image_views[id].image_id) {\n'),
])
patch(S + 'renderer_vulkan/vk_rasterizer.cpp', [
    ('        texture_cache.TotkvrComparePending(); // TEMPORARY (cmp_siblings.py)\n',
     '        texture_cache.TotkvrComparePending(); // TEMPORARY (cmp_siblings.py)\n'
     '        { // TEMPORARY (cmp_siblings2.py)\n'
     '            static const u64 trig = [] {\n'
     '                const char* const value = std::getenv("EDEN_TOTKVR_STEREO_CMPTRIG");\n'
     '                return value != nullptr ? std::strtoull(value, nullptr, 16) : 0ULL;\n'
     '            }();\n'
     '            static u32 watched = 0;\n'
     '            static bool post_due = false;\n'
     '            if (post_due) {\n'
     '                post_due = false;\n'
     '                texture_cache.totkvr_cmp_draw = false;\n'
     '                texture_cache.TotkvrCompareListed("post");\n'
     '            }\n'
     '            const auto& r = maxwell3d->regs;\n'
     '            if (trig != 0 && watched < 6 && r.rt_control.count != 0 &&\n'
     '                r.rt[r.rt_control.Map(0)].Address() == trig && r.rt[r.rt_control.Map(0)].width == 1600) {\n'
     '                ++watched;\n'
     '                LOG_INFO(HW_GPU, "TotK VR cmp2: watched draw {}: rt count {} depth {:#x} zeta_enable {} depth_write {} "\n'
     '                                 "blend0 {} vs {:#x} fs {:#x}",\n'
     '                         watched, static_cast<u32>(r.rt_control.count), r.zeta.Address(), static_cast<u32>(r.zeta_enable),\n'
     '                         static_cast<u32>(r.depth_write_enabled), static_cast<u32>(r.blend.enable[0]),\n'
     '                         r.pipelines[1].offset, r.pipelines[5].offset);\n'
     '                texture_cache.TotkvrCompareListed("pre");\n'
     '                texture_cache.totkvr_cmp_draw = true;\n'
     '                post_due = true;\n'
     '            }\n'
     '        }\n'),
])
print('ok')
