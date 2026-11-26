# stereo10c.py: replaces stereo10b's camera-distance rule. Measured 2026-11-20 04:09 (cave run): one camera distance
# only, and each multi-range family's pairs split half and half between two ranges about -0x84000 and +0x84000 from
# the left block: the game's buffers swap from frame to frame, so the right copy alternates between two areas.
# FindRight's tie-break "nearest to the last pair" therefore prefers the wrong area after every swap.
# Now: each frame gets a phase from the game's own pairs (most far pairs at a positive distance = phase 0, negative
# = phase 1); each family counts in which range its pairs lay per phase; the next frame is expected to have the other
# phase, and when a family's counts for that phase put 98 % or more of at least 64 pairs in one range, only that
# range is searched. EDEN_TOTKVR_STEREO_NOCAMRANGE=1 turns the rule off. Log: <ph0:r0/r1/r2/r3 ph1:...>.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def patch(p, subs):
    t = io.open(p, encoding='utf-8', newline='').read(); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
    for old, new in subs:
        assert t.count(old) == 1, (p, old[:70], t.count(old))
        t = t.replace(old, new)
    io.open(p, 'w', encoding='utf-8', newline='').write(t.replace('\n', n))

patch(S + 'renderer_vulkan/totkvr_stereo.h', [
    ('/// The camera pair of the frame being drawn: right camera block - left camera block (0 = none yet).\n'
     'inline long long cur_cam_delta = 0;\n',
     '/// The camera pair of the frame being drawn: right camera block - left camera block (0 = none yet).\n'
     'inline long long cur_cam_delta = 0;\n'
     '/// The buffer phase expected for the frame being drawn (0 / 1, -1 = not known): the other one than the frame\n'
     '/// before had, which is read from the game\'s own pairs at its end (by_cam[phase][range] holds the counts).\n'
     'inline int next_phase = -1;\n'),
    ('    if (!no_cam_range && family.ranges.size() > 1 && cur_cam_delta != 0) {\n'
     '        for (unsigned ci = 0; ci < family.cam_n; ++ci) {\n'
     '            if (family.cam_keys[ci] != cur_cam_delta) {\n'
     '                continue;\n'
     '            }\n',
     '    if (!no_cam_range && family.ranges.size() > 1 && next_phase >= 0) {\n'
     '        for (unsigned ci = static_cast<unsigned>(next_phase); ci < 2; ++ci) {\n'),
    ('                if (cur_cam_delta != 0) { // in which range the pair lay, for this frame\'s camera distance\n'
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
     '                }\n',
     '                // in which range the pair lay: counted per phase once this frame\'s phase is known (below)\n'
     '                for (size_t q = 0; q < family.ranges.size() && q < 4; ++q) {\n'
     '                    if (delta >= family.ranges[q].min && delta <= family.ranges[q].max) {\n'
     '                        phase_notes.push_back(PhaseNote{&family, static_cast<unsigned>(q)});\n'
     '                        break;\n'
     '                    }\n'
     '                }\n'
     '                if (delta >= 0x40000) {\n'
     '                    ++far_positive;\n'
     '                } else if (delta <= -0x40000) {\n'
     '                    ++far_negative;\n'
     '                }\n'),
    ('    for (auto& [key, family] : families) {\n        family.usable = family.trial && family.agree >= 50 && family.disagree * 50ULL <= family.agree;\n    }\n',
     '    for (auto& [key, family] : families) {\n        family.usable = family.trial && family.agree >= 50 && family.disagree * 50ULL <= family.agree;\n    }\n'
     '    // This frame\'s phase from its far pairs; the next frame is expected to have the other one.\n'
     '    if (far_positive + far_negative >= 8 && far_positive != far_negative) {\n'
     '        const unsigned phase = far_positive > far_negative ? 0U : 1U;\n'
     '        for (const PhaseNote& note : phase_notes) {\n'
     '            if (++note.family->by_cam[phase][note.range] >= 40000) { // recent behaviour counts\n'
     '                for (auto& row : note.family->by_cam) {\n'
     '                    for (unsigned& cell : row) {\n'
     '                        cell /= 2;\n'
     '                    }\n'
     '                }\n'
     '            }\n'
     '        }\n'
     '        next_phase = phase == 0 ? 1 : 0;\n'
     '    } else if (next_phase >= 0) {\n'
     '        next_phase = next_phase == 0 ? 1 : 0;\n'
     '    }\n'
     '    phase_notes.clear();\n'),
    ('    unsigned paired = 0;\n    unsigned run = 0; ///< draws matched one after another\n',
     '    unsigned paired = 0;\n    unsigned run = 0; ///< draws matched one after another\n'
     '    struct PhaseNote {\n        Family* family;\n        unsigned range;\n    };\n'
     '    static std::vector<PhaseNote> phase_notes;\n'
     '    unsigned far_positive = 0;\n    unsigned far_negative = 0;\n'),
])
t = io.open(S + 'renderer_vulkan/totkvr_stereo.h', encoding='utf-8', newline='').read()
# the loop written by 10b iterated camera distances and ended with "break;" after the first match: with the phase as
# the index it must look at exactly one row.
assert t.count('            if (total >= 64 && best * 50ULL >= total * 49ULL) {') == 1
patch(S + 'renderer_vulkan/vk_rasterizer.cpp', [
    ('                            for (unsigned ci = 0; ci < family.cam_n; ++ci) {\n'
     '                                fams += fmt::format("<cam{:+#x}:{}/{}/{}/{}>", family.cam_keys[ci], family.by_cam[ci][0],\n'
     '                                                    family.by_cam[ci][1], family.by_cam[ci][2], family.by_cam[ci][3]);\n'
     '                            }\n',
     '                            fams += fmt::format("<ph0:{}/{}/{}/{}_ph1:{}/{}/{}/{}>", family.by_cam[0][0], family.by_cam[0][1],\n'
     '                                                family.by_cam[0][2], family.by_cam[0][3], family.by_cam[1][0],\n'
     '                                                family.by_cam[1][1], family.by_cam[1][2], family.by_cam[1][3]);\n'),
])
print('ok')
