# cmp_siblings.py: TEMPORARY verification tool (2026-11-20). Compares a left image with its right-eye copy, pixel for
# pixel, at the start of the draw after one that sampled it (both have then had the same commands: the earlier passes'
# replays are recorded, and ending the open pass records its replay). Meant for eye separation 0, where they must be
# equal. EDEN_TOTKVR_STEREO_CMPGPU=<hex addresses>: images to compare; comparing starts once 0x511770000 (the ability's
# effect texture) has been sampled, after EDEN_TOTKVR_STEREO_CMPSKIP further samplings; at most 120 compares.
# Log: "TotK VR cmp: image <id> <w>x<h> fmt <f> gpu <a>: <n> of <total> bytes differ, max <m>, first at x <x> y <y>".
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def patch(p, subs):
    t = io.open(p, encoding='utf-8', newline='').read(); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
    for a, b in subs:
        assert t.count(a) == 1, (p, a[:70], t.count(a))
        t = t.replace(a, b)
    io.open(p, 'w', encoding='utf-8', newline='').write(t.replace('\n', n))

patch(S + 'texture_cache/texture_cache_base.h', [
    ('    u64 TotkvrSiblingSampled(ImageViewId id, TextureType type);\n',
     '    u64 TotkvrSiblingSampled(ImageViewId id, TextureType type);\n'
     '    /// TEMPORARY (cmp_siblings.py): compares the noted images with their right-eye copies.\n'
     '    void TotkvrComparePending();\n'
     '    std::vector<ImageId> totkvr_cmp_pending;\n'),
])
patch(S + 'texture_cache/texture_cache.h', [
    # note the image when its right copy is used for sampling
    ('        TotkvrTraceGpu(slot_images[slot_image_views[id].image_id].gpu_addr, "sampled: right copy used; image", slot_image_views[id].image_id.index);\n',
     '        TotkvrTraceGpu(slot_images[slot_image_views[id].image_id].gpu_addr, "sampled: right copy used; image", slot_image_views[id].image_id.index);\n'
     '        {\n'
     '            static const std::string cmp_list = [] {\n'
     '                const char* const value = std::getenv("EDEN_TOTKVR_STEREO_CMPGPU");\n'
     '                return "," + std::string(value != nullptr ? value : "") + ",";\n'
     '            }();\n'
     '            static const u32 cmp_skip = [] {\n'
     '                const char* const value = std::getenv("EDEN_TOTKVR_STEREO_CMPSKIP");\n'
     '                return value != nullptr ? static_cast<u32>(std::strtoul(value, nullptr, 10)) : 20U;\n'
     '            }();\n'
     '            static bool armed = false;\n'
     '            static u32 seen_after = 0;\n'
     '            const u64 gpu = slot_images[slot_image_views[id].image_id].gpu_addr;\n'
     '            if (cmp_list.size() > 2) {\n'
     '                if (gpu == 0x511770000ULL) {\n'
     '                    armed = true;\n'
     '                }\n'
     '                if (armed && cmp_list.find(fmt::format(",{:x},", gpu)) != std::string::npos && ++seen_after > cmp_skip &&\n'
     '                    totkvr_cmp_pending.size() < 8) {\n'
     '                    totkvr_cmp_pending.push_back(slot_image_views[id].image_id);\n'
     '                }\n'
     '            }\n'
     '        }\n'),
    ('template <class P>\ntypename P::Image* TextureCache<P>::TotkvrValidSibling(ImageViewId id) {\n',
     '''template <class P>
void TextureCache<P>::TotkvrComparePending() {
    if (totkvr_cmp_pending.empty()) {
        return;
    }
    static u32 compares = 0;
    std::vector<ImageId> pending;
    pending.swap(totkvr_cmp_pending);
    for (const ImageId image_id : pending) {
        if (compares >= 120 || !image_id) {
            return;
        }
        const auto it = totkvr_siblings.find(image_id.index);
        Image& left = slot_images[image_id];
        if (it == totkvr_siblings.end() || !it->second.valid || !it->second.image ||
            it->second.left_handle != TotkvrHandle((left.Handle()))) {
            LOG_INFO(HW_GPU, "TotK VR cmp: image {} gpu {:#x}: right copy no longer valid at compare time", image_id.index,
                     left.gpu_addr);
            continue;
        }
        ++compares;
        const auto copies = FullDownloadCopies(left.info);
        auto map_left = runtime.DownloadStagingBuffer(left.unswizzled_size_bytes);
        auto map_right = runtime.DownloadStagingBuffer(left.unswizzled_size_bytes);
        left.DownloadMemory(map_left, copies);
        it->second.image->DownloadMemory(map_right, copies);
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
                if (first == bytes) {
                    first = i;
                }
                const u32 d = a[i] > b[i] ? a[i] - b[i] : b[i] - a[i];
                max_diff = (std::max)(max_diff, d);
            }
        }
        const u32 bpp = (std::max)(1U, VideoCore::Surface::BytesPerBlock(left.info.format));
        const u32 width = (std::max)(1U, left.info.size.width);
        const size_t pixel = first / bpp;
        LOG_INFO(HW_GPU, "TotK VR cmp {}: image {} {}x{} fmt {} gpu {:#x} (part {}): {} of {} bytes differ, max {}, first at x {} y {}",
                 compares, image_id.index, left.info.size.width, left.info.size.height, static_cast<u32>(left.info.format),
                 left.gpu_addr, TotkvrStereo::segment, differ, bytes, max_diff, first == bytes ? 0 : pixel % width,
                 first == bytes ? 0 : pixel / width);
    }
}

template <class P>
typename P::Image* TextureCache<P>::TotkvrValidSibling(ImageViewId id) {
'''),
])
patch(S + 'renderer_vulkan/vk_rasterizer.cpp', [
    ('        TotkvrNoteDraw(is_indexed ? 1U : 0U);\n',
     '        TotkvrNoteDraw(is_indexed ? 1U : 0U);\n'
     '    }\n'
     '    if (TotkvrStereo::enabled && TotkvrStereo::segment == 1) [[unlikely]] {\n'
     '        texture_cache.TotkvrComparePending(); // TEMPORARY (cmp_siblings.py)\n'),
])
print('ok')
