# stereo6c.py: the family learning made robust against wrongly paired draws (measured: in skip mode the right part
# arrives as about 4,600 draw calls against 3,400 on the left, the simple pairing drifts, and single wrong pairs
# added per-eye words to a family until the search matched other blocks).
#  - a pair teaches only inside a run of at least 6 consecutively matching draws;
#  - a word is per-eye only if it differed in at least one eighth of the family's pairs;
#  - the distance window only grows from pairs that fit the family's per-eye words (after 16 pairs).
import io
H = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/totkvr_stereo.h'
t = io.open(H, encoding='utf-8', newline='').read()
n = '\r\n' if '\r\n' in t else '\n'
t = t.replace('\r\n', '\n')
def sub(old, new):
    global t
    assert t.count(old) == 1, old[:60]
    t = t.replace(old, new)
sub('    std::vector<unsigned char> per_eye; ///< per word: differs between the eyes in some pair seen\n',
    '    std::vector<unsigned char> per_eye; ///< per word: differs between the eyes in an eighth of the pairs or more\n'
    '    std::vector<unsigned> diff_count;   ///< per word: pairs in which it differed\n')
sub('    unsigned paired = 0;\n', '    unsigned paired = 0;\n    unsigned run = 0; ///< draws matched one after another\n')
sub('        if (ld[i].key != rd[j].key) {\n            size_t skip_l = 0;\n',
    '        if (ld[i].key != rd[j].key) {\n            run = 0;\n            size_t skip_l = 0;\n')
sub('        if (l.count != r.count) {\n            continue;\n        }\n',
    '        if (l.count != r.count || ++run < 6) {\n            continue;\n        }\n')
a = t.index('            if (family.pairs == 0) {\n                family.per_eye.assign(words, 0);')
b = t.index('    paired_draws.fetch_add(paired, std::memory_order_relaxed);')
new = '''            if (family.pairs == 0) {
                family.per_eye.assign(words, 0);
                family.diff_count.assign(words, 0);
                family.delta_min = family.delta_max = family.delta_last = delta;
            }
            if (family.bad) {
                continue;
            }
            if (different * 4 > words) {
                // More than a quarter of the words differ: per-object data (or a wrong pairing).
                if (++family.rejected > 64 && family.rejected > family.pairs) {
                    family.bad = true;
                }
                continue;
            }
            bool fits = true;
            for (unsigned word = 0; word < words; ++word) {
                if (a[word] != b[word]) {
                    ++family.diff_count[word];
                    fits &= family.per_eye[word] != 0;
                }
            }
            ++family.pairs;
            if (family.pairs <= 16 || fits) {
                if (delta - family.delta_min <= kMaxWindow && family.delta_max - delta <= kMaxWindow) {
                    family.delta_min = (std::min)(family.delta_min, delta);
                    family.delta_max = (std::max)(family.delta_max, delta);
                }
                family.delta_last = delta;
            }
            family.touched = true;
        }
    }
    for (auto& [key, family] : families) {
        if (!family.touched) {
            continue;
        }
        family.touched = false;
        family.per_eye_words = 0;
        for (size_t word = 0; word < family.per_eye.size(); ++word) {
            family.per_eye[word] = family.diff_count[word] * 8 >= family.pairs ? 1 : 0;
            family.per_eye_words += family.per_eye[word];
        }
        if (family.per_eye_words * 3 > family.per_eye.size()) {
            family.bad = true;
        }
    }
'''
t = t[:a] + new + t[b:]
sub('    bool bad = false; ///<', '    unsigned rejected = 0;\n    bool touched = false;\n    bool bad = false; ///<')
sub('fam_it->second.bad || fam_it->second.pairs < 2) {', 'fam_it->second.bad || fam_it->second.pairs < 16) {')
sub('!it->second.bad && it->second.pairs >= 2) {', '!it->second.bad && it->second.pairs >= 16) {')
io.open(H, 'w', encoding='utf-8', newline='').write(t.replace('\n', n))
V = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/vk_rasterizer.cpp'
v = io.open(V, encoding='utf-8', newline='').read()
assert v.count('if (family.bad || family.pairs < 2) {') == 1
io.open(V, 'w', encoding='utf-8', newline='').write(v.replace('if (family.bad || family.pairs < 2) {', 'if (family.bad || family.pairs < 16) {'))
print('ok')
