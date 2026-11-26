# stereo10b.py: the right copy of a smaller per-eye block is looked for only in the memory area that goes with this
# frame's camera pairing (2026-11-20, right-eye flicker / ability glitch).
# Measured: families with several distance ranges (three areas about 0x84000 apart = the game's rotating buffers)
# logged 1-2 % wrong picks: FindRight broke ties between look-alike candidates by "nearest to the last pair", which
# takes an older frame's copy when the buffers rotate. Now each family counts, from the game's own pairs, in which
# range the right block lay for each camera-pair distance seen (left camera block -> right camera block of the same
# frame). When one range holds 98 % or more of at least 64 pairs for the current camera distance, only that range is
# searched. EDEN_TOTKVR_STEREO_NOCAMRANGE=1 turns this off. The family log shows the counts.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def patch(p, subs):
    t = io.open(p, encoding='utf-8', newline='').read(); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
    for old, new in subs:
        assert t.count(old) == 1, (p, old[:70], t.count(old))
        t = t.replace(old, new)
    io.open(p, 'w', encoding='utf-8', newline='').write(t.replace('\n', n))

patch(S + 'renderer_vulkan/totkvr_stereo.h', [
    ('    bool usable = false;    ///< enough pairs, nearly all of them fitting: its right blocks are searched for\n};\n',
     '    bool usable = false;    ///< enough pairs, nearly all of them fitting: its right blocks are searched for\n'
     '    long long cam_keys[4]{};   ///< camera-pair distances seen (right camera block - left camera block)\n'
     '    unsigned cam_n = 0;\n'
     '    unsigned by_cam[4][4]{};   ///< [camera distance][range]: the game\'s own pairs counted\n'
     '};\n'
     '/// The camera pair of the frame being drawn: right camera block - left camera block (0 = none yet).\n'
     'inline long long cur_cam_delta = 0;\n'
     'inline const bool no_cam_range = std::getenv("EDEN_TOTKVR_STEREO_NOCAMRANGE") != nullptr;\n'),
    ('    const Family& family = fam_it->second;\n    const unsigned words = size / 4;\n',
     '    const Family& family = fam_it->second;\n    const unsigned words = size / 4;\n'
     '    // The range that goes with this frame\'s camera pairing, if the game\'s pairs say so clearly.\n'
     '    int only_range = -1;\n'
     '    if (!no_cam_range && family.ranges.size() > 1 && cur_cam_delta != 0) {\n'
     '        for (unsigned ci = 0; ci < family.cam_n; ++ci) {\n'
     '            if (family.cam_keys[ci] != cur_cam_delta) {\n'
     '                continue;\n'
     '            }\n'
     '            unsigned total = 0;\n'
     '            unsigned best = 0;\n'
     '            int best_index = -1;\n'
     '            for (unsigned ri = 0; ri < 4; ++ri) {\n'
     '                total += family.by_cam[ci][ri];\n'
     '                if (family.by_cam[ci][ri] > best) {\n'
     '                    best = family.by_cam[ci][ri];\n'
     '                    best_index = static_cast<int>(ri);\n'
     '                }\n'
     '            }\n'
     '            if (total >= 64 && best * 50ULL >= total * 49ULL) {\n'
     '                only_range = best_index;\n'
     '            }\n'
     '            break;\n'
     '        }\n'
     '    }\n'
     '    int range_index = -1;\n'),
    ('    for (const Family::Range& range : family.ranges) {\n        // A family whose right copy was always seen at one exact distance',
     '    for (const Family::Range& range : family.ranges) {\n'
     '        ++range_index;\n'
     '        if (only_range >= 0 && range_index != only_range) {\n'
     '            continue;\n'
     '        }\n'
     '        // A family whose right copy was always seen at one exact distance'),
    ('                family.delta_last = delta;\n            }\n            family.touched = true;\n',
     '                family.delta_last = delta;\n'
     '                if (cur_cam_delta != 0) { // in which range the pair lay, for this frame\'s camera distance\n'
     '                    int ci = -1;\n'
     '                    for (unsigned q = 0; q < family.cam_n; ++q) {\n'
     '                        if (family.cam_keys[q] == cur_cam_delta) {\n'
     '                            ci = static_cast<int>(q);\n'
     '                        }\n'
     '                    }\n'
     '                    if (ci < 0 && family.cam_n < 4) {\n'
     '                        ci = static_cast<int>(family.cam_n);\n'
     '                        family.cam_keys[family.cam_n++] = cur_cam_delta;\n'
     '                    }\n'
     '                    for (size_t q = 0; ci >= 0 && q < family.ranges.size() && q < 4; ++q) {\n'
     '                        if (delta >= family.ranges[q].min && delta <= family.ranges[q].max) {\n'
     '                            if (++family.by_cam[ci][q] >= 40000) { // recent behaviour counts\n'
     '                                for (auto& row : family.by_cam) {\n'
     '                                    for (unsigned& cell : row) {\n'
     '                                        cell /= 2;\n'
     '                                    }\n'
     '                                }\n'
     '                            }\n'
     '                            break;\n'
     '                        }\n'
     '                    }\n'
     '                }\n'
     '            }\n            family.touched = true;\n'),
])
patch(S + 'buffer_cache/buffer_cache.h', [
    ('                if (totkvr_camera) {\n                    TotkvrStereo::cam_seen.fetch_add(1, std::memory_order_relaxed);\n',
     '                if (totkvr_camera) {\n                    TotkvrStereo::cam_seen.fetch_add(1, std::memory_order_relaxed);\n'
     '                    TotkvrStereo::cur_cam_delta = static_cast<long long>(totkvr_right) -\n'
     '                                                  static_cast<long long>(totkvr_binding.device_addr);\n'),
])
patch(S + 'renderer_vulkan/vk_rasterizer.cpp', [
    ('                        fams += fmt::format(" {}{}.{}+{:#x}:{}w{}{}/{}", family.usable ? "" : "!", key >> 40,\n'
     '                                            (key >> 32) & 0xff, key & 0xffffffffULL, family.per_eye_words, where,\n'
     '                                            family.agree, family.disagree);\n',
     '                        fams += fmt::format(" {}{}.{}+{:#x}:{}w{}{}/{}", family.usable ? "" : "!", key >> 40,\n'
     '                                            (key >> 32) & 0xff, key & 0xffffffffULL, family.per_eye_words, where,\n'
     '                                            family.agree, family.disagree);\n'
     '                        if (family.ranges.size() > 1) { // per camera distance: pairs counted in each range\n'
     '                            for (unsigned ci = 0; ci < family.cam_n; ++ci) {\n'
     '                                fams += fmt::format("<cam{:+#x}:{}/{}/{}/{}>", family.cam_keys[ci], family.by_cam[ci][0],\n'
     '                                                    family.by_cam[ci][1], family.by_cam[ci][2], family.by_cam[ci][3]);\n'
     '                            }\n'
     '                        }\n'),
])
print('ok')
