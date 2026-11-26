# stereo6f.py: a family's right blocks can lie in more than one distance range (measured: the scene blocks sit about
# 0x80000-0x88000 above the left one in some frames and as far below it in others): up to 4 ranges per family.
# The log also lists families that fail the form test.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def rd(p): return io.open(p, encoding='utf-8', newline='').read()
def wr(p, t): io.open(p, 'w', encoding='utf-8', newline='').write(t)
for name in ('renderer_vulkan/totkvr_stereo.h', '../../totkvr_tools/minor_block.inc'):
    p = S + name
    t = rd(p); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
    def sub(old, new, cnt=1):
        global t
        assert t.count(old) == cnt, (name, old[:60], t.count(old))
        t = t.replace(old, new)
    sub('    long long delta_min = 0;\n    long long delta_max = 0;\n    long long delta_last = 0;\n',
        '    struct Range {\n        long long min;\n        long long max;\n    };\n'
        '    std::vector<Range> ranges; ///< where the right block lies, as distances from the left one\n'
        '    long long delta_last = 0;\n')
    a = t.index('    const long long first = family.delta_min - kWindowSlack;')
    b = t.index('    if (use_cache) {\n        found_right[addr] = best;')
    t = t[:a] + '''    unsigned long long best = 0;
    long long best_distance = 0;
    for (const Family::Range& range : family.ranges) {
        const long long first = range.min - kWindowSlack;
        const long long last = range.max + kWindowSlack;
        const size_t bytes = static_cast<size_t>(last - first) + words * 4ULL;
        window.resize(bytes / 4);
        read(static_cast<unsigned long long>(static_cast<long long>(addr) + first), window.data(),
             window.size() * 4ULL);
        for (long long delta = first; delta <= last; delta += 0x100) {
            if (delta == 0) {
                continue;
            }
            const unsigned* const candidate = window.data() + (delta - first) / 4;
            bool same = true;
            for (unsigned word = 0; word < words; ++word) {
                if (candidate[word] != left[word] && family.per_eye[word] == 0) {
                    same = false;
                    break;
                }
            }
            if (!same) {
                continue;
            }
            const long long distance =
                delta > family.delta_last ? delta - family.delta_last : family.delta_last - delta;
            if (best == 0 || distance < best_distance) {
                best = static_cast<unsigned long long>(static_cast<long long>(addr) + delta);
                best_distance = distance;
            }
        }
    }
''' + t[b:]
    sub('                family.delta_min = family.delta_max = family.delta_last = delta;\n', '                family.delta_last = delta;\n')
    sub('                if (delta - family.delta_min <= kMaxWindow && family.delta_max - delta <= kMaxWindow) {\n'
        '                    family.delta_min = (std::min)(family.delta_min, delta);\n'
        '                    family.delta_max = (std::max)(family.delta_max, delta);\n'
        '                }\n',
        '                bool placed = false;\n'
        '                for (Family::Range& range : family.ranges) {\n'
        '                    if (delta >= range.min - kRangeJoin && delta <= range.max + kRangeJoin) {\n'
        '                        range.min = (std::min)(range.min, delta);\n'
        '                        range.max = (std::max)(range.max, delta);\n'
        '                        placed = true;\n'
        '                        break;\n'
        '                    }\n'
        '                }\n'
        '                if (!placed && family.ranges.size() < 4) {\n'
        '                    family.ranges.push_back(Family::Range{delta, delta});\n'
        '                }\n')
    sub('inline constexpr long long kMaxWindow = 0x40000;\n', 'inline constexpr long long kRangeJoin = 0x8000;\n')
    wr(p, t.replace('\n', n))
V = S + 'renderer_vulkan/vk_rasterizer.cpp'
t = rd(V); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
old = '                        if (!family.trial) {\n                            continue;\n                        }\n'
assert t.count(old) == 1
t = t.replace(old, '                        if (!family.trial) {\n'
    '                            if (family.pairs >= 64) {\n'
    '                                fams += fmt::format(" ?{}.{}+{:#x}:pairs{}/fit{}/{}w", key >> 40, (key >> 32) & 0xff,\n'
    '                                                    key & 0xffffffffULL, family.pairs, family.fitting,\n'
    '                                                    family.per_eye_words);\n'
    '                            }\n'
    '                            continue;\n                        }\n'
    '                        std::string where;\n'
    '                        for (const auto& range : family.ranges) {\n'
    '                            where += fmt::format("[{:#x}..{:#x}]", range.min, range.max);\n'
    '                        }\n')
old = ('                        fams += fmt::format(" {}{}.{}+{:#x}:{}w[{:#x}..{:#x}]{}/{}", family.usable ? "" : "!", key >> 40,\n'
       '                                            (key >> 32) & 0xff, key & 0xffffffffULL, family.per_eye_words,\n'
       '                                            family.delta_min, family.delta_max, family.agree, family.disagree);\n')
assert t.count(old) == 1
t = t.replace(old, '                        fams += fmt::format(" {}{}.{}+{:#x}:{}w{}{}/{}", family.usable ? "" : "!", key >> 40,\n'
       '                                            (key >> 32) & 0xff, key & 0xffffffffULL, family.per_eye_words, where,\n'
       '                                            family.agree, family.disagree);\n')
wr(V, t.replace('\n', n))
print('ok')
