import io
def load(p):
    s = io.open(p, encoding="utf-8", newline="").read(); return s, ("\r\n" if "\r\n" in s else "\n")
def save(p, s): io.open(p, "w", encoding="utf-8", newline="").write(s)
def put(s, nl, anchor, text, after=True, count=1):
    a = anchor.replace("\n", nl); assert s.count(a) == count, (anchor[:70], s.count(a))
    t = text.replace("\n", nl); return s.replace(a, a + t if after else t + a)
p = "src/video_core/texture_cache/texture_cache.h"
s, nl = load(p)
s = put(s, nl, "    Image& left_image = slot_images[image_id];\n    const u64 left_image_handle = TotkvrHandle((left_image.Handle()));\n",
        "    TotkvrStereo::Crumb(\" sib enter\", id.index, image_id.index, left_image_handle);\n")
s = put(s, nl, "        sibling.image = std::make_unique<Image>(runtime, left_image.info, left_image.gpu_addr,\n                                                left_image.cpu_addr);\n",
        "        TotkvrStereo::Crumb(\" sib made\", image_id.index);\n")
s = put(s, nl, "        runtime.TransitionImageLayout(*sibling.image);\n", "        TotkvrStereo::Crumb(\" sib transitioned\");\n")
s = put(s, nl, "        runtime.CopyImage(*sibling.image, left_image, copies);\n        sibling.valid = true;\n", "        TotkvrStereo::Crumb(\" sib seeded\", copies.size());\n")
s = put(s, nl, "        view.view = std::make_unique<ImageView>(runtime, view_info, image_id, *sibling.image);\n", "        TotkvrStereo::Crumb(\" sib view made\");\n")
s = put(s, nl, "        const auto found = std::ranges::find(left_image.image_view_ids, id);\n",
        "        TotkvrStereo::Crumb(\" sib view lookup\", left_image.image_view_ids.size(), left_image.image_view_infos.size());\n", after=False)
s = put(s, nl, "        TotkvrRightFramebuffer& right = totkvr_right_framebuffers[targets];\n", "        TotkvrStereo::Crumb(\" fb making\");\n", after=False)
s = put(s, nl, "    auto it = totkvr_right_framebuffers.find(*key);\n", "    TotkvrStereo::Crumb(\" fb key found\");\n", after=False)
save(p, s)
print("ok")
