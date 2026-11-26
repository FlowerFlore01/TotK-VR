# stereo5d.py: copies the cache makes between images (aliases: a mip level or cube face kept as its own image) are
# repeated for the right eye when the source has a valid right-eye copy; otherwise the destination's copy is stale.
import io
P = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/texture_cache/'
path = P + 'texture_cache.h'
text = io.open(path, encoding='utf-8', newline='').read()
nl = '\r\n' if '\r\n' in text else '\n'
text = text.replace('\r\n', '\n')

# 1. split TotkvrSiblingViewFor: the image part becomes TotkvrSiblingImageFor
head = ('template <class P>\ntypename P::ImageView* TextureCache<P>::TotkvrSiblingViewFor(ImageViewId id, bool seed) {\n'
        '    if constexpr (!TotkvrHasRenderTarget<ImageView>) {\n        return nullptr;\n    } else {\n'
        '    ImageView& left_view = slot_image_views[id];\n    const ImageId image_id = left_view.image_id;\n'
        '    if (!image_id) {\n        return nullptr;\n    }\n')
assert text.count(head) == 1
a = text.index(head) + len(head)
end_anchor = '        TotkvrStereo::Crumb(" sib seeded", copies.size());\n    }\n'
b = text.index(end_anchor, a) + len(end_anchor)
body = text[a:b]
assert body.startswith('    Image& left_image = slot_images[image_id];\n'), body[:80]
assert 'return nullptr; // no memory behind one of them' in body
new_fn = ('template <class P>\ntypename P::Image* TextureCache<P>::TotkvrSiblingImageFor(ImageId image_id, bool seed) {\n'
          '    if constexpr (!TotkvrHasRenderTarget<ImageView>) {\n        return nullptr;\n    } else {\n'
          + body.replace('TotkvrStereo::Crumb(" sib enter", id.index, image_id.index, left_image_handle);',
                         'TotkvrStereo::Crumb(" sib enter", image_id.index, left_image_handle);') +
          '    return sibling.image.get();\n    }\n}\n\n')
view_part = ('    if (TotkvrSiblingImageFor(image_id, seed) == nullptr) {\n        return nullptr;\n    }\n'
             '    Image& left_image = slot_images[image_id];\n'
             '    TotkvrSibling& sibling = totkvr_siblings[image_id.index];\n'
             '    const u64 image_shape = sibling.shape;\n'
             '    const auto mix = [](u64 hash, u64 value) { return (hash ^ value) * 0x100000001b3ULL; };\n')
start_fn = text.index(head)
text = text[:start_fn] + new_fn + head + view_part + text[b:]

# 2. the cache's own image-to-image copy
old = ('    // As in BlitImage: land a parked deferred clear before the copy overwrites the image.\n'
       '    runtime.FlushDeferredClear();\n    const bool is_rescaled = True(src.flags & ImageFlagBits::Rescaled);\n')
assert text.count(old) == 1
text = text.replace(old, old +
    '    // TotK VR stereo: the right eye\'s copy of the destination follows the source\'s right-eye copy, or\n'
    '    // goes stale if the source has none (it is then the same picture for both eyes).\n'
    '    Image* totkvr_src = nullptr;\n'
    '    if (TotkvrStereo::enabled && !TotkvrStereo::keep_stale && !totkvr_siblings.empty()) [[unlikely]] {\n'
    '        if (const auto it = totkvr_siblings.find(src_id.index);\n'
    '            it != totkvr_siblings.end() && it->second.valid && it->second.image &&\n'
    '            it->second.left_handle == TotkvrHandle((src.Handle())) && !TotkvrStereo::no_alias) {\n'
    '            totkvr_src = it->second.image.get();\n'
    '        } else {\n'
    '            TotkvrLeftChanged(dst_id, "alias");\n'
    '        }\n'
    '    }\n')
old = ('            if (!runtime.CanImageBeCopied(dst, src)) {\n                return runtime.EmulateCopyImage(dst, src, copies);\n            }\n        }\n'
       '        return runtime.CopyImage(dst, src, copies);\n    }\n')
assert text.count(old) == 1
text = text.replace(old,
    '            if (!runtime.CanImageBeCopied(dst, src)) {\n'
    '                if (totkvr_src != nullptr) {\n                    TotkvrLeftChanged(dst_id, "alias emulated");\n                }\n'
    '                return runtime.EmulateCopyImage(dst, src, copies);\n            }\n        }\n'
    '        runtime.CopyImage(dst, src, copies);\n'
    '        if (totkvr_src != nullptr) {\n'
    '            if constexpr (TotkvrHasRenderTarget<ImageView>) {\n'
    '                // (made or seeded from the left destination, which already holds the copy just made)\n'
    '                if (Image* const totkvr_dst = TotkvrSiblingImageFor(dst_id, true); totkvr_dst != nullptr) {\n'
    '                    runtime.CopyImage(*totkvr_dst, *totkvr_src, copies);\n'
    '                    TotkvrStereo::mirrored_copies.fetch_add(1, std::memory_order_relaxed);\n'
    '                } else {\n'
    '                    TotkvrLeftChanged(dst_id, "alias no copy");\n'
    '                }\n'
    '            }\n'
    '        }\n'
    '        return;\n    }\n'
    '    if (totkvr_src != nullptr) {\n        TotkvrLeftChanged(dst_id, "alias converted");\n    }\n')
io.open(path, 'w', encoding='utf-8', newline='').write(text.replace('\n', nl))

def sub(path, old, new):
    t = io.open(path, encoding='utf-8', newline='').read()
    n = '\r\n' if '\r\n' in t else '\n'
    old = old.replace('\n', n); new = new.replace('\n', n)
    assert t.count(old) == 1, (path, old[:50])
    io.open(path, 'w', encoding='utf-8', newline='').write(t.replace(old, new))
sub(P + 'texture_cache_base.h', '    ImageView* TotkvrSiblingViewFor(ImageViewId id, bool seed);\n',
    '    ImageView* TotkvrSiblingViewFor(ImageViewId id, bool seed);\n    Image* TotkvrSiblingImageFor(ImageId image_id, bool seed);\n')
H = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/totkvr_stereo.h'
sub(H, 'inline std::atomic<unsigned> stale_siblings{0};',
    'inline std::atomic<unsigned> mirrored_copies{0};     ///< cache copies repeated between right-eye copies\n'
    '/// EDEN_TOTKVR_STEREO_NOALIAS=1: such copies are not repeated (the destination\'s copy goes stale).\n'
    'inline const bool no_alias = std::getenv("EDEN_TOTKVR_STEREO_NOALIAS") != nullptr;\n'
    'inline std::atomic<unsigned> stale_siblings{0};')
V = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/vk_rasterizer.cpp'
sub(V, '"filled from the left image ({} thousand pixels)",', '"filled from the left image ({} thousand pixels), {} cache copies repeated",')
sub(V, 'TotkvrStereo::seeded_siblings.exchange(0), TotkvrStereo::seeded_pixels_k.exchange(0));',
    'TotkvrStereo::seeded_siblings.exchange(0), TotkvrStereo::seeded_pixels_k.exchange(0),\n'
    '                         TotkvrStereo::mirrored_copies.exchange(0));')
print('ok')
