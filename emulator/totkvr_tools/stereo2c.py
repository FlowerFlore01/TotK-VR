import io
p = "src/video_core/texture_cache/texture_cache_base.h"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = "        u64 left_handle = 0; ///< the left image the copy was made for (ids are reused)"
assert s.count(old) == 1
s = s.replace(old, old + nl + "        u64 shape = 0;       ///< format, size, levels, layers and samples it was made with")
old = "        u64 left_handle = 0;" + nl + "        Image* image = nullptr;"
assert s.count(old) == 1
s = s.replace(old, "        u64 left_handle = 0;" + nl + "        u64 shape = 0; ///< type, format and range it was made with" + nl + "        Image* image = nullptr;")
io.open(p, "w", encoding="utf-8", newline="").write(s)

p = "src/video_core/texture_cache/texture_cache.h"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = "    TotkvrSibling& sibling = totkvr_siblings[image_id.index];" + nl + "    if (!sibling.image || sibling.left_handle != left_image_handle) {"
assert s.count(old) == 1
s = s.replace(old, """    // Ids and host handles are both reused: the copy must also have the left image's shape.
    const auto mix = [](u64 hash, u64 value) { return (hash ^ value) * 0x100000001b3ULL; };
    u64 image_shape = 0xcbf29ce484222325ULL;
    for (const u64 value : {static_cast<u64>(left_image.info.format), static_cast<u64>(left_image.info.type),
                            u64{left_image.info.size.width}, u64{left_image.info.size.height},
                            u64{left_image.info.size.depth}, static_cast<u64>(left_image.info.resources.levels),
                            static_cast<u64>(left_image.info.resources.layers),
                            static_cast<u64>(left_image.info.num_samples)}) {
        image_shape = mix(image_shape, value);
    }
    TotkvrSibling& sibling = totkvr_siblings[image_id.index];
    if (!sibling.image || sibling.left_handle != left_image_handle || sibling.shape != image_shape) {""".replace("\n", nl))
old = "        sibling.left_handle = left_image_handle;" + nl + "        sibling.valid = false;"
assert s.count(old) == 1
s = s.replace(old, "        sibling.left_handle = left_image_handle;" + nl + "        sibling.shape = image_shape;" + nl + "        sibling.valid = false;")
old = "    TotkvrSiblingView& view = totkvr_sibling_views[id.index];" + nl + "    if (!view.view || view.left_handle != left_view_handle || view.image != sibling.image.get()) {"
assert s.count(old) == 1
s = s.replace(old, """    u64 view_shape = 0xcbf29ce484222325ULL;
    for (const u64 value : {static_cast<u64>(left_view.type), static_cast<u64>(left_view.format),
                            static_cast<u64>(left_view.range.base.level), static_cast<u64>(left_view.range.base.layer),
                            static_cast<u64>(left_view.range.extent.levels),
                            static_cast<u64>(left_view.range.extent.layers), image_shape}) {
        view_shape = mix(view_shape, value);
    }
    TotkvrSiblingView& view = totkvr_sibling_views[id.index];
    if (!view.view || view.left_handle != left_view_handle || view.image != sibling.image.get() ||
        view.shape != view_shape) {""".replace("\n", nl))
old = "        view.left_handle = left_view_handle;" + nl
assert s.count(old) == 1
s = s.replace(old, old + "        view.shape = view_shape;" + nl)
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
