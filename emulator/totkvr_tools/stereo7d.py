# stereo7d.py: per-eye values of blocks rewritten in place, second version, from the write trace
# (lookaround/wtrace1.txt): the light block 0x7b6a6c00 gets its words 144.. by constant-buffer data commands
# (Maxwell3D::ProcessCBMultiData; its fast path gives no write notice), one value for the left part and another
# 9 draws into the right part; later in each part a DMA copy overwrites them with a value that is the same in both.
#  - the data commands are noted per word and per part (how often, last value);
#  - a word written exactly once in each part with different plain float values is a per-eye word;
#  - in the next frame's left part a bound block gets a right version only for words that still hold the value
#    this frame's left command wrote (not after the DMA copy): the frame before's right value if the left value is
#    unchanged, else the left value plus the frame before's eye difference.
# Words written several times a part (per-draw data, e.g. vertex slot 6 size 0x60) are left alone.
# On by default again; EDEN_TOTKVR_STEREO_NOINPLACE=1 turns it off.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def rd(p): return io.open(p, encoding='utf-8', newline='').read()
def wr(p, t): io.open(p, 'w', encoding='utf-8', newline='').write(t)
H = S + 'renderer_vulkan/totkvr_stereo.h'
t = rd(H); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
def sub(old, new):
    global t
    assert t.count(old) == 1, old[:70]
    t = t.replace(old, new)
a = t.index('/// Opt-in (EDEN_TOTKVR_STEREO_INPLACE=1)')
b = t.index('struct StreamWord {')
t = t[:a] + 'inline const bool no_in_place = std::getenv("EDEN_TOTKVR_STEREO_NOINPLACE") != nullptr;\n' + t[b:]
sub('    bool has_left = false;\n    bool has_right = false;\n};\n',
    '    unsigned short left_writes = 0;\n    unsigned short right_writes = 0;\n};\n')
sub('        if (part == 0) {\n            entry.left = value;\n            entry.has_left = true;\n        } else {\n            entry.right = value;\n            entry.has_right = true;\n        }\n',
    '        if (part == 0) {\n            entry.left = value;\n            entry.left_writes += entry.left_writes < 1000 ? 1 : 0;\n        } else {\n'
    '            entry.right = value;\n            entry.right_writes += entry.right_writes < 1000 ? 1 : 0;\n        }\n')
sub('        if (word.has_left && word.has_right && word.left != word.right && PlainFloat(word.left) &&\n',
    '        if (word.left_writes == 1 && word.right_writes == 1 && word.left != word.right && PlainFloat(word.left) &&\n')
sub('        if (!have) {\n            read(addr, block.data(), words * 4ULL);\n            have = true;\n        }\n        const unsigned now = block[word];\n',
    '        // Only while the word still holds what this frame\'s left command wrote.\n'
    '        const auto current = stream_words.find(addr + word * 4ULL);\n'
    '        if (current == stream_words.end() || current->second.left_writes != 1) {\n            continue;\n        }\n'
    '        if (!read_done) {\n            read(addr, block.data(), words * 4ULL);\n            read_done = true;\n        }\n'
    '        const unsigned now = block[word];\n'
    '        if (now != current->second.left) {\n            continue;\n        }\n'
    '        have = true;\n')
sub('    block.resize(words);\n    bool have = false;\n', '    block.resize(words);\n    bool have = false;\n    bool read_done = false;\n')
wr(H, t.replace('\n', n))

M = S + 'engines/maxwell_3d.cpp'
t = rd(M); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
sub('        const GPUVAddr address{buffer_address + regs.const_buffer.offset};\n        if (!WriteBoundConstantBuffer(',
    '        const GPUVAddr address{buffer_address + regs.const_buffer.offset};\n'
    '        if (TotkvrStereo::enabled && !TotkvrStereo::no_in_place) [[unlikely]] {\n'
    '            // TotK VR stereo: constant-buffer data is how the game gives a block its values per view.\n'
    '            if (const auto totkvr_addr = memory_manager.GpuToCpuAddress(address); totkvr_addr) {\n'
    '                TotkvrStereo::NoteInline(*totkvr_addr, start_base, write_size);\n'
    '            }\n'
    '        }\n'
    '        if (!WriteBoundConstantBuffer(')
first_include = t.index('#include')
t = t[:first_include] + '#include "video_core/renderer_vulkan/totkvr_stereo.h"\n' + t[first_include:]
wr(M, t.replace('\n', n))
print('ok')
