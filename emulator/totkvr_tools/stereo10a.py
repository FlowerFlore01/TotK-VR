# stereo10a.py: measure whether the right-eye camera block is read too early (2026-11-20, right-eye flicker).
# The replay reads the right camera block (cam_pairs[left]) from guest memory while the LEFT part is drawn. The game
# binds the same block itself later in the frame, in its right part. If the two reads of the first 28 words differ,
# the right eye was drawn with a camera from another moment. Counters only; nothing is changed in what is drawn.
# Log line: "TotK VR stereo: right camera block read for the replay: N frames compared with the game's own use, M
# differed (K words in the last one)".
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def rd(p): return io.open(p, encoding='utf-8', newline='').read()
def wr(p, t): io.open(p, 'w', encoding='utf-8', newline='').write(t)
def patch(p, subs):
    t = rd(p); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
    for old, new in subs:
        assert t.count(old) == 1, (p, old[:70], t.count(old))
        t = t.replace(old, new)
    wr(p, t.replace('\n', n))

patch(S + 'renderer_vulkan/totkvr_stereo.h', [
    ('/// The right eye\'s block for a left camera block seen in an earlier frame, or 0.\n',
     '/// Check of the moment the right camera block is read (stereo10a): its first 28 words as the replay read them,\n'
     '/// against the same block when the game binds it in its own right part of the same frame.\n'
     'inline unsigned long long cam_used_addr = 0;\n'
     'inline unsigned cam_used_words[28]{};\n'
     'inline bool cam_used_have = false;\n'
     'inline std::atomic<unsigned> cam_use_checked{0};\n'
     'inline std::atomic<unsigned> cam_use_differed{0};\n'
     'inline std::atomic<unsigned> cam_use_last_words{0};\n'
     '/// The right eye\'s block for a left camera block seen in an earlier frame, or 0.\n'),
])
patch(S + 'buffer_cache/buffer_cache.h', [
    ('                if (stage == 0 && index == 4) {\n                    TotkvrStereo::NoteCamera(totkvr_binding.device_addr);\n                }\n',
     '                if (stage == 0 && index == 4) {\n                    TotkvrStereo::NoteCamera(totkvr_binding.device_addr);\n'
     '                    if (TotkvrStereo::segment == 2 && TotkvrStereo::cam_used_have &&\n'
     '                        totkvr_binding.device_addr == TotkvrStereo::cam_used_addr) {\n'
     '                        // the game\'s own use of the block the replay read earlier in this frame\n'
     '                        unsigned totkvr_now[28]{};\n'
     '                        device_memory.ReadBlockUnsafe(totkvr_binding.device_addr, totkvr_now, sizeof(totkvr_now));\n'
     '                        unsigned totkvr_changed = 0;\n'
     '                        for (int w = 0; w < 28; ++w) {\n'
     '                            totkvr_changed += totkvr_now[w] != TotkvrStereo::cam_used_words[w] ? 1U : 0U;\n'
     '                        }\n'
     '                        TotkvrStereo::cam_use_checked.fetch_add(1, std::memory_order_relaxed);\n'
     '                        if (totkvr_changed != 0) {\n'
     '                            TotkvrStereo::cam_use_differed.fetch_add(1, std::memory_order_relaxed);\n'
     '                            TotkvrStereo::cam_use_last_words.store(totkvr_changed, std::memory_order_relaxed);\n'
     '                        }\n'
     '                        TotkvrStereo::cam_used_have = false;\n'
     '                    }\n'
     '                }\n'),
    ('                if (totkvr_camera) {\n                    TotkvrStereo::cam_seen.fetch_add(1, std::memory_order_relaxed);\n',
     '                if (totkvr_camera) {\n                    TotkvrStereo::cam_seen.fetch_add(1, std::memory_order_relaxed);\n'
     '                    if (!TotkvrStereo::cam_used_have) { // the first replay read of this frame\n'
     '                        device_memory.ReadBlockUnsafe(totkvr_right, TotkvrStereo::cam_used_words,\n'
     '                                                      sizeof(TotkvrStereo::cam_used_words));\n'
     '                        TotkvrStereo::cam_used_addr = totkvr_right;\n'
     '                        TotkvrStereo::cam_used_have = true;\n'
     '                    }\n'),
])
t = rd(S + 'renderer_vulkan/vk_rasterizer.cpp'); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
old = '                LOG_INFO(HW_GPU, "TotK VR stereo: right-part work kept because the left part did not draw into its target: {} "\n'
assert t.count(old) == 1
t = t.replace(old,
    '                LOG_INFO(HW_GPU, "TotK VR stereo: right camera block read for the replay: {} frames compared with the game\'s own "\n'
    '                                 "use, {} differed ({} words in the last one)",\n'
    '                         TotkvrStereo::cam_use_checked.exchange(0), TotkvrStereo::cam_use_differed.exchange(0),\n'
    '                         TotkvrStereo::cam_use_last_words.load());\n' + old)
wr(S + 'renderer_vulkan/vk_rasterizer.cpp', t.replace('\n', n))
print('ok')
