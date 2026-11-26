# stereo5e.py: a camera pair is only kept if the two blocks are the same camera seen from two eyes.
# Measured (STEREO_PORT_MAP section 6): between the eyes only words 3 and 15 of the block's first 0x70 bytes
# differ. Measured 2026-11-19 in a headset session: a light-probe capture's top-down camera (bound 132 times in
# the left part only) was once paired with the right eye's main camera and then replaced by it in every frame.
import io
H = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/totkvr_stereo.h'
V = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/vk_rasterizer.cpp'
def sub(path, old, new):
    t = io.open(path, encoding='utf-8', newline='').read()
    n = '\r\n' if '\r\n' in t else '\n'
    old = old.replace('\n', n); new = new.replace('\n', n)
    assert t.count(old) == 1, (path, old[:50], t.count(old))
    io.open(path, 'w', encoding='utf-8', newline='').write(t.replace(old, new))
sub(H, 'inline void LearnCamera() {\n', 'inline std::atomic<unsigned> cam_pairs_refused{0}; ///< candidate pairs that were not one camera from two eyes\n'
       '/// same_camera(left, right): whether the two blocks hold the same camera for two eyes.\n'
       'template <typename SameCamera>\ninline void LearnCamera(SameCamera&& same_camera) {\n')
sub(H, '    if (left != 0 && right != 0 && left != right) {\n        left_cam = left;\n',
       '    if (left != 0 && right != 0 && left != right && !cam_pairs.contains(left) && !same_camera(left, right)) {\n'
       '        cam_pairs_refused.fetch_add(1, std::memory_order_relaxed);\n'
       '        return;\n'
       '    }\n'
       '    if (left != 0 && right != 0 && left != right) {\n        left_cam = left;\n')
sub(V, '                TotkvrStereo::LearnCamera();\n',
       '                TotkvrStereo::LearnCamera([this](unsigned long long left, unsigned long long right) {\n'
       '                    // The same camera from two eyes: of the 28 words of the smallest size the block is\n'
       '                    // bound with, only the x translations differ (words 3 and 15, measured). A few more\n'
       '                    // are allowed for; another camera differs in nearly all of them.\n'
       '                    std::array<u32, 28> a{};\n'
       '                    std::array<u32, 28> b{};\n'
       '                    device_memory.ReadBlockUnsafe(left, a.data(), sizeof(a));\n'
       '                    device_memory.ReadBlockUnsafe(right, b.data(), sizeof(b));\n'
       '                    u32 different = 0;\n'
       '                    for (size_t word = 0; word < a.size(); ++word) {\n'
       '                        different += a[word] != b[word] ? 1U : 0U;\n'
       '                    }\n'
       '                    static u32 logged = 0;\n'
       '                    if (logged < 12) {\n'
       '                        ++logged;\n'
       '                        LOG_INFO(HW_GPU, "TotK VR stereo: camera pair candidate {:#x} -> {:#x}: {} of 28 words differ", left,\n'
       '                                 right, different);\n'
       '                    }\n'
       '                    return different <= 6;\n'
       '                });\n')
sub(V, '"frames drawn in full to learn a camera pair",', '"frames drawn in full to learn a camera pair, {} candidate pairs refused",')
sub(V, '                         TotkvrStereo::learn_frames.exchange(0));', '                         TotkvrStereo::learn_frames.exchange(0), TotkvrStereo::cam_pairs_refused.exchange(0));')
print('ok')
