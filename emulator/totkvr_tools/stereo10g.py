# stereo10g.py: look-alike blocks are paired by their order (2026-11-20, sparkle "explosion" with the ability on).
# Captured (tools/rig/act_cave2.sh, right hand in view, Fuse on): the ore's sparkle sprites are drawn in the right eye
# as a fan of triangles across the screen, 134 of 300 frames. Particle emitters of one kind have blocks that are equal
# except in their per-eye (position) words; with the hand's swirl effect on screen several such blocks lie inside the
# search window and FindRight took the one "nearest to the last pair", i.e. a neighbouring emitter's.
# Now, when several candidates in one range pass the content test, the left block's look-alikes around it are counted
# too: the left block that is the n-th of its look-alikes gets the n-th candidate (both views write their blocks in
# the same order). If the two counts differ, or the left scan would reach into the candidates, that range gives no
# candidate (the draw keeps the left block).
import io
p = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/totkvr_stereo.h'
t = io.open(p, encoding='utf-8', newline='').read(); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
old = '''        for (long long delta = first; delta <= last; delta += 0x100) {
            if (delta == 0) {
                continue;
            }
            const unsigned* const candidate = window.data() + (delta - first) / 4;
            bool same = true;
            unsigned different = 0;
            for (unsigned word = 0; word < words; ++word) {
                if (candidate[word] != left[word]) {
                    if (family.per_eye[word] == 0) {
                        same = false;
                        break;
                    }
                    ++different;
                }
            }
            if (!same) {
                continue;
            }
            const long long distance =
                delta > family.delta_last ? delta - family.delta_last : family.delta_last - delta;
            if (best == 0 || different < best_different ||
                (different == best_different && distance < best_distance)) {
                best_different = different;
                best = static_cast<unsigned long long>(static_cast<long long>(addr) + delta);
                best_distance = distance;
            }
        }
    }
'''
new = '''        struct Match {
            long long delta;
            unsigned different;
        };
        static std::vector<Match> matches;
        matches.clear();
        for (long long delta = first; delta <= last; delta += 0x100) {
            if (delta == 0) {
                continue;
            }
            const unsigned* const candidate = window.data() + (delta - first) / 4;
            bool same = true;
            unsigned different = 0;
            for (unsigned word = 0; word < words; ++word) {
                if (candidate[word] != left[word]) {
                    if (family.per_eye[word] == 0) {
                        same = false;
                        break;
                    }
                    ++different;
                }
            }
            if (same) {
                matches.push_back(Match{delta, different});
            }
        }
        if (matches.empty()) {
            continue;
        }
        Match chosen = matches.front();
        if (matches.size() > 1) {
            // Several look-alikes: pair by order. Count the left block's own look-alikes around it.
            const long long span = matches.back().delta - matches.front().delta;
            const long long reach = span + 0x100;
            if (reach >= (first > 0 ? first : -last)) {
                continue; // the left scan would run into the candidates themselves
            }
            static std::vector<unsigned> around;
            around.resize(static_cast<size_t>(2 * reach) / 4 + words);
            read(static_cast<unsigned long long>(static_cast<long long>(addr) - reach), around.data(),
                 around.size() * 4ULL);
            unsigned below = 0;
            unsigned total = 1; // the left block itself
            for (long long off = -reach; off <= reach; off += 0x100) {
                if (off == 0) {
                    continue;
                }
                const unsigned* const other = around.data() + (off + reach) / 4;
                bool alike = true;
                for (unsigned word = 0; word < words; ++word) {
                    if (other[word] != left[word] && family.per_eye[word] == 0) {
                        alike = false;
                        break;
                    }
                }
                if (alike) {
                    ++total;
                    below += off < 0 ? 1U : 0U;
                }
            }
            if (total != matches.size()) {
                rank_refused.fetch_add(1, std::memory_order_relaxed);
                continue; // the two views' look-alikes do not line up: no candidate from this range
            }
            rank_used.fetch_add(1, std::memory_order_relaxed);
            chosen = matches[below];
        }
        const long long distance = chosen.delta > family.delta_last ? chosen.delta - family.delta_last
                                                                    : family.delta_last - chosen.delta;
        if (best == 0 || chosen.different < best_different ||
            (chosen.different == best_different && distance < best_distance)) {
            best_different = chosen.different;
            best = static_cast<unsigned long long>(static_cast<long long>(addr) + chosen.delta);
            best_distance = distance;
        }
    }
'''
assert t.count(old) == 1
t = t.replace(old, new)
old2 = 'inline std::atomic<unsigned> unknown_skips{0};\n'
assert t.count(old2) == 1
t = t.replace(old2, old2 + 'inline std::atomic<unsigned> rank_used{0};    ///< look-alike candidates paired by order\n'
                          'inline std::atomic<unsigned> rank_refused{0}; ///< ... refused: the counts of the two views differed\n')
io.open(p, 'w', encoding='utf-8', newline='').write(t.replace('\n', n))
v = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/vk_rasterizer.cpp'
t = io.open(v, encoding='utf-8', newline='').read(); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
old3 = ('                    fams += fmt::format(" shared {}/{} per-eye {} unknown-skipped {}", TotkvrStereo::shared_blocks.size(),\n'
        '                                        TotkvrStereo::shared_skips.exchange(0), TotkvrStereo::per_eye_blocks.size(),\n'
        '                                        TotkvrStereo::unknown_skips.exchange(0));\n')
assert t.count(old3) == 1
t = t.replace(old3, old3 + '                    fams += fmt::format(" by-order {} refused {}", TotkvrStereo::rank_used.exchange(0),\n'
                          '                                        TotkvrStereo::rank_refused.exchange(0));\n')
io.open(v, 'w', encoding='utf-8', newline='').write(t.replace('\n', n))
print('ok')
