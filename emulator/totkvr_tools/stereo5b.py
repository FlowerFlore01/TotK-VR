# stereo5b.py: a right-eye copy belongs to one image slot's lifetime. When the slot (or a view slot) is freed or
# filled again, its copy is forgotten, so a new image that gets the same slot number and the same host handle
# cannot inherit it (measured: far objects' newly loaded textures were replaced by an old render target's copy).
import io
P = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/texture_cache/'

def sub(path, old, new, count=1):
    text = io.open(path, encoding='utf-8', newline='').read()
    nl = '\r\n' if '\r\n' in text else '\n'
    old = old.replace('\n', nl); new = new.replace('\n', nl)
    assert text.count(old) == count, (path, old[:60], text.count(old))
    io.open(path, 'w', encoding='utf-8', newline='').write(text.replace(old, new))

sub(P + 'texture_cache_base.h',
    '    void TotkvrLeftChanged(ImageId image_id, const char* how);\n',
    '    void TotkvrLeftChanged(ImageId image_id, const char* how);\n'
    '    /// TotK VR stereo: an image slot / view slot is freed or filled again: its right-eye copy goes.\n'
    '    void TotkvrForgetImage(ImageId image_id);\n'
    '    void TotkvrForgetView(ImageViewId view_id);\n')

sub(P + 'texture_cache.h',
    'template <class P>\nvoid TextureCache<P>::TotkvrLeftChanged(ImageId image_id, const char* how) {\n',
    'template <class P>\n'
    'void TextureCache<P>::TotkvrForgetImage(ImageId image_id) {\n'
    '    if (totkvr_siblings.empty()) {\n'
    '        return;\n'
    '    }\n'
    '    const auto it = totkvr_siblings.find(image_id.index);\n'
    '    if (it == totkvr_siblings.end()) {\n'
    '        return;\n'
    '    }\n'
    '    if (it->second.image) {\n'
    '        totkvr_old_images.push_back(std::move(it->second.image)); // the GPU may still use it\n'
    '    }\n'
    '    totkvr_siblings.erase(it);\n'
    '    TotkvrStereo::forgotten_siblings.fetch_add(1, std::memory_order_relaxed);\n'
    '}\n'
    '\n'
    'template <class P>\n'
    'void TextureCache<P>::TotkvrForgetView(ImageViewId view_id) {\n'
    '    if (totkvr_sibling_views.empty()) {\n'
    '        return;\n'
    '    }\n'
    '    const auto it = totkvr_sibling_views.find(view_id.index);\n'
    '    if (it == totkvr_sibling_views.end()) {\n'
    '        return;\n'
    '    }\n'
    '    if (it->second.view) {\n'
    '        totkvr_old_views.push_back(std::move(it->second.view));\n'
    '    }\n'
    '    totkvr_sibling_views.erase(it);\n'
    '}\n'
    '\n'
    'template <class P>\nvoid TextureCache<P>::TotkvrLeftChanged(ImageId image_id, const char* how) {\n')

# view slots
sub(P + 'texture_cache.h',
    '        return slot_image_views.insert(runtime, info, view_info, config.Address());\n',
    '        const ImageViewId totkvr_new_view = slot_image_views.insert(runtime, info, view_info, config.Address());\n'
    '        TotkvrForgetView(totkvr_new_view);\n'
    '        return totkvr_new_view;\n')
sub(P + 'texture_cache.h',
    '        sentenced_image_view.Push(std::move(slot_image_views[image_view_id]));\n        slot_image_views.erase(image_view_id);\n    }\n    image.image_view_ids.clear();\n',
    '        sentenced_image_view.Push(std::move(slot_image_views[image_view_id]));\n        TotkvrForgetView(image_view_id);\n        slot_image_views.erase(image_view_id);\n    }\n    image.image_view_ids.clear();\n')
sub(P + 'texture_cache.h',
    '    const ImageViewId image_view_id = slot_image_views.insert(runtime, info, image_id, image, slot_images);\n',
    '    const ImageViewId image_view_id = slot_image_views.insert(runtime, info, image_id, image, slot_images);\n'
    '    TotkvrForgetView(image_view_id);\n')
sub(P + 'texture_cache.h',
    '            sentenced_image_view.Push(std::move(slot_image_views[image_view_id]));\n        }\n        slot_image_views.erase(image_view_id);\n',
    '            sentenced_image_view.Push(std::move(slot_image_views[image_view_id]));\n        }\n        TotkvrForgetView(image_view_id);\n        slot_image_views.erase(image_view_id);\n')
# image slots
sub(P + 'texture_cache.h',
    '    const ImageId new_image_id = slot_images.insert(runtime, new_info, gpu_addr, cpu_addr);\n',
    '    const ImageId new_image_id = slot_images.insert(runtime, new_info, gpu_addr, cpu_addr);\n'
    '    TotkvrForgetImage(new_image_id);\n')
sub(P + 'texture_cache.h',
    '    slot_images.erase(image_id);\n\n    alloc_images.erase(alloc_image_it);\n',
    '    TotkvrForgetImage(image_id);\n    slot_images.erase(image_id);\n\n    alloc_images.erase(alloc_image_it);\n')

H = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/totkvr_stereo.h'
sub(H, 'inline std::atomic<unsigned> stale_siblings{0};',
    'inline std::atomic<unsigned> forgotten_siblings{0}; ///< right-eye copies dropped with their image slot\n'
    'inline std::atomic<unsigned> seeded_siblings{0};    ///< right-eye copies filled from the left image\n'
    'inline std::atomic<unsigned> seeded_pixels_k{0};    ///< ... thousands of pixels copied for that\n'
    'inline std::atomic<unsigned> stale_siblings{0};')

# count seeds
sub(P + 'texture_cache.h',
    '        runtime.CopyImage(*sibling.image, left_image, copies);\n        sibling.valid = true;\n',
    '        runtime.CopyImage(*sibling.image, left_image, copies);\n        sibling.valid = true;\n'
    '        TotkvrStereo::seeded_siblings.fetch_add(1, std::memory_order_relaxed);\n'
    '        TotkvrStereo::seeded_pixels_k.fetch_add(info.size.width * info.size.height * info.resources.layers / 1000,\n'
    '                                                std::memory_order_relaxed);\n')

# report
V = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/vk_rasterizer.cpp'
text = io.open(V, encoding='utf-8', newline='').read()
anchor = 'TotkvrStereo::learn_frames.exchange(0));'
assert text.count(anchor) == 1
nl = '\r\n' if '\r\n' in text else '\n'
add = (anchor + nl +
       '                LOG_INFO(HW_GPU, "TotK VR stereo: right-eye copies: {} made stale, {} dropped with their slot, {} "' + nl +
       '                                 "filled from the left image ({} thousand pixels)",' + nl +
       '                         TotkvrStereo::stale_siblings.exchange(0), TotkvrStereo::forgotten_siblings.exchange(0),' + nl +
       '                         TotkvrStereo::seeded_siblings.exchange(0), TotkvrStereo::seeded_pixels_k.exchange(0));')
io.open(V, 'w', encoding='utf-8', newline='').write(text.replace(anchor, add))
print('ok')
