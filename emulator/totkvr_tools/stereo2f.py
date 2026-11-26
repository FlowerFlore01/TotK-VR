import io
def load(p):
    s = io.open(p, encoding="utf-8", newline="").read(); return s, ("\r\n" if "\r\n" in s else "\n")
def save(p, s): io.open(p, "w", encoding="utf-8", newline="").write(s)
def swap(s, nl, old, new, count=1):
    a = old.replace("\n", nl); assert s.count(a) == count, (old[:70], s.count(a)); return s.replace(a, new.replace("\n", nl))
p = "src/video_core/renderer_vulkan/totkvr_stereo.h"
s, nl = load(p)
s = swap(s, nl, """    if (left != 0 && right != 0 && left != right) {
        left_cam = left;
        right_cam = right;
    }
}
""", """    if (left != 0 && right != 0 && left != right) {
        left_cam = left;
        right_cam = right;
        // The block's address differs from frame to frame (measured: the left one of the frame before
        // was bound 0 times), so every pair seen is kept and a binding is looked up among them.
        if (!cam_pairs.contains(left)) {
            if (cam_pairs.size() >= 64) {
                cam_pairs.clear();
            }
            ++cam_pairs_learned;
        }
        cam_pairs[left] = right;
    }
}
/// The right eye's block for a left camera block seen in an earlier frame, or 0.
inline unsigned long long RightCameraOf(unsigned long long left) {
    const auto it = cam_pairs.find(left);
    return it != cam_pairs.end() ? it->second : 0ULL;
}
""")
s = swap(s, nl, "inline std::unordered_map<unsigned long long, unsigned> cam_count_right;\n", """inline std::unordered_map<unsigned long long, unsigned> cam_count_right;
inline std::unordered_map<unsigned long long, unsigned long long> cam_pairs; ///< left block -> right block
inline unsigned cam_pairs_learned = 0;
""")
save(p, s)
p = "src/video_core/buffer_cache/buffer_cache.h"
s, nl = load(p)
s = swap(s, nl, """                if (TotkvrStereo::segment == 1 && totkvr_binding.device_addr == TotkvrStereo::left_cam &&
                    TotkvrStereo::left_cam != 0) {
""", """                const unsigned long long totkvr_right =
                    TotkvrStereo::segment == 1 ? TotkvrStereo::RightCameraOf(totkvr_binding.device_addr) : 0ULL;
                if (totkvr_right != 0) {
""")
s = swap(s, nl, """                if (TotkvrStereo::segment == 1 && !TotkvrStereo::no_patch && TotkvrStereo::right_cam != 0 &&
                    totkvr_binding.device_addr == TotkvrStereo::left_cam && totkvr_size != 0 &&
                    runtime.TotkvrDescriptorCount() == totkvr_before + 1) {
""", """                if (totkvr_right != 0 && !TotkvrStereo::no_patch && totkvr_size != 0 &&
                    runtime.TotkvrDescriptorCount() == totkvr_before + 1) {
""")
s = swap(s, nl, "                    device_memory.ReadBlockUnsafe(TotkvrStereo::right_cam, stream.mapped_span.data(),", "                    device_memory.ReadBlockUnsafe(totkvr_right, stream.mapped_span.data(),")
save(p, s)
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s, nl = load(p)
s = swap(s, nl, """                LOG_INFO(HW_GPU, "TotK VR stereo: left camera block bound {} times in the left part, {} of them "
                                 "without exactly one new descriptor entry (last difference {})",
                         TotkvrStereo::cam_seen.exchange(0), TotkvrStereo::cam_no_entry.exchange(0),
                         TotkvrStereo::cam_entry_delta.load());
""", """                {
                    std::string pairs;
                    for (const auto& [left_block, right_block] : TotkvrStereo::cam_pairs) {
                        pairs += fmt::format(" {:#x}->{:+#x}", left_block,
                                             static_cast<s64>(right_block) - static_cast<s64>(left_block));
                    }
                    LOG_INFO(HW_GPU, "TotK VR stereo: a known left camera block bound {} times in the left part, {} "
                                     "of them without exactly one new descriptor entry (last difference {}); {} "
                                     "pairs learned, kept:{}",
                             TotkvrStereo::cam_seen.exchange(0), TotkvrStereo::cam_no_entry.exchange(0),
                             TotkvrStereo::cam_entry_delta.load(), TotkvrStereo::cam_pairs_learned, pairs);
                }
""")
save(p, s)
print("ok")
