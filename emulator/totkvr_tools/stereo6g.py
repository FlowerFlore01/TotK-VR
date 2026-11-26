# stereo6g.py: among the candidates that equal the left block outside the per-eye words, the one that differs from
# it in the fewest words is the right block (another pass's block differs in that pass's own words as well);
# the distance from the last pair only decides between equals.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/'
for p in (S + 'src/video_core/renderer_vulkan/totkvr_stereo.h', S + 'totkvr_tools/minor_block.inc'):
    t = io.open(p, encoding='utf-8', newline='').read(); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
    def sub(old, new):
        global t
        assert t.count(old) == 1, (p, old[:60], t.count(old))
        t = t.replace(old, new)
    sub('    unsigned long long best = 0;\n    long long best_distance = 0;\n    for (const Family::Range& range',
        '    unsigned long long best = 0;\n    long long best_distance = 0;\n    unsigned best_different = 0;\n    for (const Family::Range& range')
    sub('            bool same = true;\n            for (unsigned word = 0; word < words; ++word) {\n'
        '                if (candidate[word] != left[word] && family.per_eye[word] == 0) {\n'
        '                    same = false;\n                    break;\n                }\n            }\n',
        '            bool same = true;\n            unsigned different = 0;\n            for (unsigned word = 0; word < words; ++word) {\n'
        '                if (candidate[word] != left[word]) {\n'
        '                    if (family.per_eye[word] == 0) {\n'
        '                        same = false;\n                        break;\n                    }\n'
        '                    ++different;\n                }\n            }\n')
    sub('            if (best == 0 || distance < best_distance) {\n',
        '            if (best == 0 || different < best_different ||\n'
        '                (different == best_different && distance < best_distance)) {\n'
        '                best_different = different;\n')
    io.open(p, 'w', encoding='utf-8', newline='').write(t.replace('\n', n))
print('ok')
