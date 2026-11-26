# stereo10d.py: replaces stereo10c's "other phase than the frame before" rule (measured 2026-11-20 04:13: the
# self-test disagreed about 40 % of the time, the phases do not alternate frame by frame).
# The range the right copy lies in is now learned per family from the LEFT block's address (64 KiB buckets): the
# game's buffers are reused, so a left block in a given buffer has its right copy in a fixed other one. When a bucket
# has at least 8 pairs and 98 % or more of them in one range, only that range is searched for a left block in that
# bucket; otherwise the search is as before. EDEN_TOTKVR_STEREO_NOCAMRANGE=1 turns the rule off.
# Log per family: <addr D/T> = buckets that are decided / buckets seen.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def patch(p, subs):
    t = io.open(p, encoding='utf-8', newline='').read(); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
    for old, new in subs:
        assert t.count(old) == 1, (p, old[:70], t.count(old))
        t = t.replace(old, new)
    io.open(p, 'w', encoding='utf-8', newline='').write(t.replace('\n', n))

h = S + 'renderer_vulkan/totkvr_stereo.h'
t = io.open(h, encoding='utf-8', newline='').read(); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
# FindRight: the phase lookup -> the address bucket lookup
a = t.index("    // The range that goes with this frame's camera pairing, if the game's pairs say so clearly.\n")
b = t.index('    int range_index = -1;\n', a)
t = t[:a] + ('''    // The range the right copy lies in for a left block at this address, if the game's pairs say so clearly.
    int only_range = -1;
    if (!no_cam_range && family.ranges.size() > 1) {
        if (const auto bucket = family.by_addr.find(addr >> 16); bucket != family.by_addr.end()) {
            unsigned total = 0;
            unsigned best = 0;
            int best_index = -1;
            for (unsigned ri = 0; ri < 4; ++ri) {
                total += bucket->second[ri];
                if (bucket->second[ri] > best) {
                    best = bucket->second[ri];
                    best_index = static_cast<int>(ri);
                }
            }
            if (total >= 8 && best * 50ULL >= total * 49ULL) {
                only_range = best_index;
            }
        }
    }
''') + t[b:]
def sub(old, new):
    global t
    assert t.count(old) == 1, (old[:70], t.count(old))
    t = t.replace(old, new)
sub('    unsigned by_cam[4][4]{};   ///< [camera distance][range]: the game\'s own pairs counted\n',
    '    unsigned by_cam[4][4]{};   ///< (unused since stereo10d)\n'
    '    std::unordered_map<unsigned long long, std::array<unsigned, 4>> by_addr; ///< left address >> 16 -> pairs per range\n')
sub('                        phase_notes.push_back(PhaseNote{&family, static_cast<unsigned>(q)});\n',
    '                        std::array<unsigned, 4>& cells = family.by_addr[lb.addr >> 16];\n'
    '                        if (++cells[q] >= 4000) { // recent behaviour counts\n'
    '                            for (unsigned& cell : cells) {\n'
    '                                cell /= 2;\n'
    '                            }\n'
    '                        }\n')
# the phase bookkeeping is no longer used: remove it
a = t.index("    // This frame's phase from its far pairs; the next frame is expected to have the other one.\n")
b = t.index('    phase_notes.clear();\n', a) + len('    phase_notes.clear();\n')
t = t[:a] + t[b:]
sub('    struct PhaseNote {\n        Family* family;\n        unsigned range;\n    };\n    static std::vector<PhaseNote> phase_notes;\n    unsigned far_positive = 0;\n    unsigned far_negative = 0;\n', '')
sub('                if (delta >= 0x40000) {\n                    ++far_positive;\n                } else if (delta <= -0x40000) {\n                    ++far_negative;\n                }\n', '')
if '#include <array>' not in t:
    i = t.index('#include')
    t = t[:i] + '#include <array>\n' + t[i:]
io.open(h, 'w', encoding='utf-8', newline='').write(t.replace('\n', n))
patch(S + 'renderer_vulkan/vk_rasterizer.cpp', [
    ('                            fams += fmt::format("<ph0:{}/{}/{}/{}_ph1:{}/{}/{}/{}>", family.by_cam[0][0], family.by_cam[0][1],\n'
     '                                                family.by_cam[0][2], family.by_cam[0][3], family.by_cam[1][0],\n'
     '                                                family.by_cam[1][1], family.by_cam[1][2], family.by_cam[1][3]);\n',
     '                            unsigned decided = 0;\n'
     '                            for (const auto& [bucket, cells] : family.by_addr) {\n'
     '                                const unsigned total = cells[0] + cells[1] + cells[2] + cells[3];\n'
     '                                const unsigned best = (std::max)((std::max)(cells[0], cells[1]), (std::max)(cells[2], cells[3]));\n'
     '                                decided += total >= 8 && best * 50ULL >= total * 49ULL ? 1U : 0U;\n'
     '                            }\n'
     '                            fams += fmt::format("<addr{}/{}>", decided, family.by_addr.size());\n'),
])
print('ok')
