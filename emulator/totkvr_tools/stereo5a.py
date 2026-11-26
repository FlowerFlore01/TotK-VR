# stereo5a.py: a right-eye copy stops being valid when its left image is changed by anything the replay does not
# repeat (upload from guest memory, copy, blit, storage write, a pass outside the left eye's part).
import io
R = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/texture_cache/'

def sub(path, old, new, count=1):
    text = io.open(path, encoding='utf-8', newline='').read()
    nl = '\r\n' if '\r\n' in text else '\n'
    old = old.replace('\n', nl); new = new.replace('\n', nl)
    assert text.count(old) == count, (path, old[:60], text.count(old))
    io.open(path, 'w', encoding='utf-8', newline='').write(text.replace(old, new))

sub(R + 'texture_cache_base.h',
    '    void TotkvrShowSiblings(ImageViewId only = ImageViewId{});\n',
    '    void TotkvrShowSiblings(ImageViewId only = ImageViewId{});\n'
    '    /// TotK VR stereo: the left image was changed by something the replay does not repeat for the\n'
    '    /// right eye: its right-eye copy is stale from here on (it is seeded again at its next pass).\n'
    '    void TotkvrLeftChanged(ImageId image_id, const char* how);\n')

sub(R + 'texture_cache.h',
    'template <class P>\ntypename P::Image* TextureCache<P>::TotkvrValidSibling(ImageViewId id) {\n',
    'template <class P>\n'
    'void TextureCache<P>::TotkvrLeftChanged(ImageId image_id, const char* how) {\n'
    '    if (!TotkvrStereo::enabled || TotkvrStereo::keep_stale || totkvr_siblings.empty()) {\n'
    '        return;\n'
    '    }\n'
    '    const auto it = totkvr_siblings.find(image_id.index);\n'
    '    if (it == totkvr_siblings.end() || !it->second.valid) {\n'
    '        return;\n'
    '    }\n'
    '    it->second.valid = false;\n'
    '    TotkvrStereo::stale_siblings.fetch_add(1, std::memory_order_relaxed);\n'
    '    static std::unordered_map<std::string, u32> seen;\n'
    '    const Image& image = slot_images[image_id];\n'
    '    const std::string key = fmt::format("{} {}x{}x{} levels {} layers {} format {} by {} in part {}",\n'
    '                                        image_id.index, image.info.size.width, image.info.size.height,\n'
    '                                        image.info.size.depth, image.info.resources.levels,\n'
    '                                        image.info.resources.layers, static_cast<u32>(image.info.format),\n'
    '                                        how, TotkvrStereo::segment);\n'
    '    u32& count = seen[key];\n'
    '    ++count;\n'
    '    if ((count == 1 && seen.size() <= 200) || count == 600) {\n'
    '        LOG_INFO(HW_GPU, "TotK VR stereo: right-eye copy made stale ({} times): image {} gpu {:#x}", count, key,\n'
    '                 image.gpu_addr);\n'
    '    }\n'
    '}\n'
    '\n'
    'template <class P>\ntypename P::Image* TextureCache<P>::TotkvrValidSibling(ImageViewId id) {\n')

# guest upload
sub(R + 'texture_cache.h',
    '    image.flags &= ~ImageFlagBits::CpuModified;\n    image.load_tick = modification_tick;\n    image.storage_written_levels = 0;\n\n    // Images uploaded by layer',
    '    image.flags &= ~ImageFlagBits::CpuModified;\n    image.load_tick = modification_tick;\n    image.storage_written_levels = 0;\n'
    '    TotkvrLeftChanged(image_id, "upload");\n\n    // Images uploaded by layer')

# GPU-side modification through PrepareImage
sub(R + 'texture_cache.h',
    '        MarkModification(image);\n        if (drawing_render_targets && image.first_written_frame == 0) {\n',
    '        MarkModification(image);\n'
    '        // TotK VR stereo: a pass of the left eye\'s part is repeated for the right eye; the module\'s\n'
    '        // marker clears are a signal on the left image only. Anything else leaves the copy stale.\n'
    '        if (TotkvrStereo::enabled && !TotkvrStereo::marker_clear) [[unlikely]] {\n'
    '            const bool pass = drawing_render_targets || clearing_render_targets;\n'
    '            if (!(pass && TotkvrStereo::segment == 1)) {\n'
    '                TotkvrLeftChanged(image_id, pass ? "pass" : "copy");\n'
    '            }\n'
    '        }\n'
    '        if (drawing_render_targets && image.first_written_frame == 0) {\n')

# storage writes and direct marks
sub(R + 'texture_cache.h',
    'void TextureCache<P>::MarkModification(ImageId id) noexcept {\n    MarkModification(slot_images[id]);\n',
    'void TextureCache<P>::MarkModification(ImageId id) noexcept {\n    MarkModification(slot_images[id]);\n'
    '    TotkvrLeftChanged(id, "mark");\n')
sub(R + 'texture_cache.h',
    '    const u32 levels_before = image.storage_written_levels;\n    MarkModification(image);\n    NoteStorageWrite(image, levels_before, view.range);\n',
    '    const u32 levels_before = image.storage_written_levels;\n    MarkModification(image);\n'
    '    TotkvrLeftChanged(view.image_id, "storage");\n    NoteStorageWrite(image, levels_before, view.range);\n')

H = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/totkvr_stereo.h'
sub(H, 'inline const bool no_buf =',
    '/// EDEN_TOTKVR_STEREO_KEEPSTALE=1: the first version of KEEP, in which a right-eye copy stayed valid when\n'
    '/// its left image was changed outside the replay (far objects then drew pale in the right eye).\n'
    'inline const bool keep_stale = std::getenv("EDEN_TOTKVR_STEREO_KEEPSTALE") != nullptr;\n'
    'inline std::atomic<unsigned> stale_siblings{0}; ///< right-eye copies made stale (per reporting window)\n'
    'inline const bool no_buf =')
print('ok')
