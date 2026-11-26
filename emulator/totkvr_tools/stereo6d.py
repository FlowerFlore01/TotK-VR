# stereo6d.py: second version of the smaller per-eye block search (minor_block.inc replaces the header's section):
# the left part's notes hold only the blocks each draw's shader uses, a family is usable only if nearly all of its
# pairs differ in the same words.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
T = 'C:/Users/Owner/Downloads/lichii-src-split/totkvr_tools/'
def rd(p): return io.open(p, encoding='utf-8', newline='').read()
def wr(p, t): io.open(p, 'w', encoding='utf-8', newline='').write(t)
H = S + 'renderer_vulkan/totkvr_stereo.h'
t = rd(H); n = '\r\n' if '\r\n' in t else '\n'
a = t.index('// ---- The smaller per-eye blocks')
t = t[:a] + rd(T + 'minor_block.inc').replace('\r\n', '\n').replace('\n', n)
wr(H, t)

B = S + 'buffer_cache/buffer_cache.h'
t = rd(B); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
def sub(old, new):
    global t
    assert t.count(old) == 1, old[:70]
    t = t.replace(old, new)
# left part: the draw note only, its blocks are added where they are bound
sub('    auto& binds = TotkvrStereo::bind_notes[part];\n    const unsigned first = static_cast<unsigned>(binds.size());\n',
    '    auto& binds = TotkvrStereo::bind_notes[part];\n    const unsigned first = static_cast<unsigned>(binds.size());\n'
    '    if (part == 0) {\n'
    '        TotkvrStereo::draw_notes[0].push_back(TotkvrStereo::DrawNote{.key = key, .first = first, .count = 0});\n'
    '        return;\n'
    '    }\n')
sub('                if (stage == 0 && index == 4) {\n                    TotkvrStereo::NoteCamera(totkvr_binding.device_addr);\n                }\n',
    '                if (stage == 0 && index == 4) {\n                    TotkvrStereo::NoteCamera(totkvr_binding.device_addr);\n                }\n'
    '                if (TotkvrStereo::segment == 1 && !TotkvrStereo::no_minor && (stage == 0 || stage == 4) &&\n'
    '                    !TotkvrStereo::draw_notes[0].empty()) {\n'
    '                    // (the draw being prepared was noted at the top of Draw)\n'
    '                    TotkvrStereo::bind_notes[0].push_back(TotkvrStereo::BindNote{\n'
    '                        .family_low = static_cast<unsigned>((stage << 8) | index),\n'
    '                        .size = totkvr_size,\n'
    '                        .addr = totkvr_binding.device_addr,\n'
    '                    });\n'
    '                    ++TotkvrStereo::draw_notes[0].back().count;\n'
    '                }\n')
sub('                        static_cast<unsigned>(stage), index, totkvr_binding.size, totkvr_binding.device_addr);\n',
    '                        static_cast<unsigned>(stage), index, totkvr_size, totkvr_binding.device_addr);\n')
wr(B, t.replace('\n', n))

V = S + 'renderer_vulkan/vk_rasterizer.cpp'
t = rd(V); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
sub('                        if (family.bad || family.pairs < 16) {\n', '                        if (!family.usable) {\n')
wr(V, t.replace('\n', n))
print('ok')
