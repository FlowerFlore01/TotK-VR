# stereo6e.py: per-family self-test. A family that passes the form test is "on trial": its search is compared with
# the game's own pairs; it is used for the right eye only while at least 50 comparisons agree and at most 2 % disagree.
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
    sub('    bool usable = false;    ///<', '    bool trial = false;     ///< passes the form test: its search is being compared with the game\'s pairs\n'
        '    unsigned agree = 0;\n    unsigned disagree = 0;\n    bool usable = false;    ///<')
    sub('    if (fam_it == families.end() || !fam_it->second.usable) {\n        return 0;\n    }\n',
        '    if (fam_it == families.end() || !(use_cache ? fam_it->second.usable : fam_it->second.trial)) {\n        return 0;\n    }\n')
    sub('            if (const auto it = families.find(key); it != families.end() && it->second.usable) {\n',
        '            if (const auto it = families.find(key); it != families.end() && it->second.trial) {\n'
        '                Family& tested = it->second;\n')
    sub('                if (guess == 0) {\n                    check_none.fetch_add(1, std::memory_order_relaxed);\n',
        '                if (guess == 0) {\n                    ++tested.disagree;\n                    check_none.fetch_add(1, std::memory_order_relaxed);\n')
    sub('                    (agree ? check_agree : check_disagree).fetch_add(1, std::memory_order_relaxed);\n',
        '                    ++(agree ? tested.agree : tested.disagree);\n'
        '                    if (tested.usable) {\n'
        '                        (agree ? check_agree : check_disagree).fetch_add(1, std::memory_order_relaxed);\n'
        '                    }\n'
        '                    if (tested.agree + tested.disagree >= 4000) { // recent behaviour counts\n'
        '                        tested.agree /= 2;\n                        tested.disagree /= 2;\n                    }\n')
    sub('        family.usable = family.pairs >= 64 &&', '        family.trial = family.pairs >= 64 &&')
    sub('                        family.per_eye_words != 0 && family.per_eye_words * 3 <= family.per_eye.size();\n',
        '                       family.per_eye_words != 0 && family.per_eye_words * 3 <= family.per_eye.size();\n'
        '    }\n'
        '    for (auto& [key, family] : families) {\n'
        '        family.usable = family.trial && family.agree >= 50 && family.disagree * 50ULL <= family.agree;\n')
    wr(p, t.replace('\n', n))
V = S + 'renderer_vulkan/vk_rasterizer.cpp'
t = rd(V); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
old = '                        if (!family.usable) {\n                            continue;\n                        }\n'
assert t.count(old) == 1
t = t.replace(old, '                        if (!family.trial) {\n                            continue;\n                        }\n')
old = ('                        fams += fmt::format(" {}.{}+{:#x}:{}w[{:#x}..{:#x}]", key >> 40, (key >> 32) & 0xff,\n'
       '                                            key & 0xffffffffULL, family.per_eye_words, family.delta_min,\n'
       '                                            family.delta_max);\n')
assert t.count(old) == 1
t = t.replace(old, '                        fams += fmt::format(" {}{}.{}+{:#x}:{}w[{:#x}..{:#x}]{}/{}", family.usable ? "" : "!", key >> 40,\n'
       '                                            (key >> 32) & 0xff, key & 0xffffffffULL, family.per_eye_words,\n'
       '                                            family.delta_min, family.delta_max, family.agree, family.disagree);\n')
wr(V, t.replace('\n', n))
print('ok')
