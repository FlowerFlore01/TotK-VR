# stereo7a.py: blocks the game rewrites in place between the eyes (same address, other values for view 1; measured
# in lookaround/strace/t1.txt: slot 13 words 144-162 in about 55 draws, slot 6 words 16-21 in 41, slot 3 words 4-6).
# Their values come in the command stream (inline writes). Each frame the words written with one value in the left
# part and another in the right part are kept; in the next frame's left part a bound block that holds such words gets
# a right version: the left block as it is now with, per kept word, the right value of the frame before (if the left
# value did not change) or the left value plus the frame before's eye difference (floats). Words that are not plain
# floats in both eyes (texture handles ...) are left alone. Off with EDEN_TOTKVR_STEREO_NOINPLACE=1.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def rd(p): return io.open(p, encoding='utf-8', newline='').read()
def wr(p, t): io.open(p, 'w', encoding='utf-8', newline='').write(t)

HEADER = '''// ---- Blocks rewritten in place between the eyes (STEREO_PORT_MAP section 12) ----
inline const bool no_in_place = std::getenv("EDEN_TOTKVR_STEREO_NOINPLACE") != nullptr;
struct StreamWord {
    unsigned left = 0;
    unsigned right = 0;
    bool has_left = false;
    bool has_right = false;
};
struct EyeWord {
    unsigned left;
    unsigned right;
};
inline std::unordered_map<unsigned long long, StreamWord> stream_words; ///< this frame's inline writes, per word
inline std::unordered_map<unsigned long long, EyeWord> eye_words;       ///< the frame before: words that differed
inline std::vector<unsigned long long> eye_bits = std::vector<unsigned long long>(1024); ///< which 256-byte rows hold any
inline unsigned stream_words_noted = 0;
inline std::atomic<unsigned> in_place_patched{0};
inline std::atomic<unsigned> in_place_words{0};
inline std::atomic<unsigned> in_place_noted{0};
inline std::atomic<unsigned> in_place_dropped{0};
inline constexpr unsigned kMaxStreamWords = 60000;
inline bool PlainFloat(unsigned bits) {
    const unsigned exponent = (bits >> 23) & 0xff;
    return exponent >= 107 && exponent <= 147; // magnitude 2^-20 .. 2^20
}
inline unsigned EyeRow(unsigned long long addr) {
    return static_cast<unsigned>(((addr >> 8) * 0x9E3779B97F4A7C15ULL) >> 48);
}
/// An inline write of the command stream, in either part of the frame.
inline void NoteInline(unsigned long long addr, const void* data, size_t size) {
    const int part = segment - 1;
    if ((part != 0 && part != 1) || (addr & 3) != 0 || size < 4 || size > 0x1000) {
        return;
    }
    const unsigned words = static_cast<unsigned>(size / 4);
    if (stream_words_noted + words > kMaxStreamWords) {
        in_place_dropped.fetch_add(words, std::memory_order_relaxed);
        return;
    }
    stream_words_noted += words;
    const unsigned char* const bytes = static_cast<const unsigned char*>(data);
    for (unsigned word = 0; word < words; ++word) {
        unsigned value;
        std::memcpy(&value, bytes + word * 4ULL, 4);
        StreamWord& entry = stream_words[addr + word * 4ULL];
        if (part == 0) {
            entry.left = value;
            entry.has_left = true;
        } else {
            entry.right = value;
            entry.has_right = true;
        }
    }
}
/// At marker 2: the words both parts wrote with different plain float values.
inline void LearnInPlace() {
    eye_words.clear();
    std::fill(eye_bits.begin(), eye_bits.end(), 0ULL);
    for (const auto& [addr, word] : stream_words) {
        if (word.has_left && word.has_right && word.left != word.right && PlainFloat(word.left) &&
            PlainFloat(word.right)) {
            eye_words[addr] = EyeWord{word.left, word.right};
            const unsigned row = EyeRow(addr);
            eye_bits[row >> 6] |= 1ULL << (row & 63);
        }
    }
    in_place_words.fetch_add(static_cast<unsigned>(eye_words.size()), std::memory_order_relaxed);
    in_place_noted.fetch_add(stream_words_noted, std::memory_order_relaxed);
}
inline void NewFrameInPlace() {
    stream_words.clear();
    stream_words_noted = 0;
}
/// The right version of a block bound in the left part, if it holds such words. read(addr, dest, size).
template <typename Read>
inline bool InPlaceRight(Read&& read, unsigned long long addr, unsigned size, std::vector<unsigned>& block) {
    if (eye_words.empty() || size < 4 || size > 0x1000 || (addr & 3) != 0) {
        return false;
    }
    bool any = false;
    for (unsigned long long row = addr >> 8; row <= (addr + size - 1) >> 8; ++row) {
        const unsigned bit = EyeRow(row << 8);
        if ((eye_bits[bit >> 6] >> (bit & 63)) & 1) {
            any = true;
            break;
        }
    }
    if (!any) {
        return false;
    }
    const unsigned words = size / 4;
    block.resize(words);
    bool have = false;
    for (unsigned word = 0; word < words; ++word) {
        const auto it = eye_words.find(addr + word * 4ULL);
        if (it == eye_words.end()) {
            continue;
        }
        if (!have) {
            read(addr, block.data(), words * 4ULL);
            have = true;
        }
        const unsigned now = block[word];
        if (now == it->second.left) {
            block[word] = it->second.right;
        } else if (PlainFloat(now)) {
            float now_value;
            float left_value;
            float right_value;
            std::memcpy(&now_value, &now, 4);
            std::memcpy(&left_value, &it->second.left, 4);
            std::memcpy(&right_value, &it->second.right, 4);
            const float result = now_value + (right_value - left_value);
            std::memcpy(&block[word], &result, 4);
        }
    }
    return have;
}

} // namespace TotkvrStereo
'''
H = S + 'renderer_vulkan/totkvr_stereo.h'
t = rd(H); n = '\r\n' if '\r\n' in t else '\n'
tail = '} // namespace TotkvrStereo'
assert t.count(tail) == 1
t = t.replace(tail, HEADER.rstrip('\n').replace('\n', n))
t = t.replace('#include <cstdlib>', '#include <cstdlib>' + n + '#include <cstring>', 1)
wr(H, t)

B = S + 'buffer_cache/buffer_cache.h'
t = rd(B); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
old = '                        .offset = stream.offset,\n                        .size = totkvr_size,\n                    });\n                }\n'
assert t.count(old) == 1
t = t.replace(old, old +
    '                if (totkvr_right == 0 && TotkvrStereo::segment == 1 && !TotkvrStereo::no_patch &&\n'
    '                    !TotkvrStereo::no_buf && !TotkvrStereo::no_in_place && (stage == 0 || stage == 4) &&\n'
    '                    !TotkvrStereo::eye_words.empty() &&\n'
    '                    runtime.TotkvrDescriptorCount() == totkvr_before + 1) {\n'
    '                    // A block the game rewrites in place for its second view: the left block with the\n'
    '                    // frame before\'s eye difference in the words that had one.\n'
    '                    static std::vector<unsigned> totkvr_block;\n'
    '                    if (TotkvrStereo::InPlaceRight(\n'
    '                            [this](unsigned long long addr, void* dest, size_t size) {\n'
    '                                device_memory.ReadBlockUnsafe(addr, dest, size);\n'
    '                            },\n'
    '                            totkvr_binding.device_addr, totkvr_size & ~3U, totkvr_block)) {\n'
    '                        const auto stream = runtime.TotkvrStreamUniform(totkvr_size);\n'
    '                        device_memory.ReadBlockUnsafe(totkvr_binding.device_addr, stream.mapped_span.data(),\n'
    '                                                      totkvr_size);\n'
    '                        std::memcpy(stream.mapped_span.data(), totkvr_block.data(), totkvr_block.size() * 4);\n'
    '                        TotkvrStereo::buffer_patches.push_back(TotkvrStereo::BufferPatch{\n'
    '                            .entry = static_cast<unsigned>(totkvr_before),\n'
    '                            .buffer = static_cast<unsigned long long>(\n'
    '                                reinterpret_cast<uintptr_t>(stream.buffer)),\n'
    '                            .offset = stream.offset,\n'
    '                            .size = totkvr_size,\n'
    '                        });\n'
    '                        TotkvrStereo::in_place_patched.fetch_add(1, std::memory_order_relaxed);\n'
    '                    }\n'
    '                }\n')
wr(B, t.replace('\n', n))

V = S + 'renderer_vulkan/vk_rasterizer.cpp'
t = rd(V); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
def sub(old, new):
    global t
    assert t.count(old) == 1, old[:70]
    t = t.replace(old, new)
sub('    auto cpu_addr = gpu_memory->GpuToCpuAddress(address);\n    if (gpu_memory->UsesNativeTiling()) {\n        u32 first_word{};\n',
    '    auto cpu_addr = gpu_memory->GpuToCpuAddress(address);\n'
    '    if (TotkvrStereo::enabled && TotkvrStereo::segment != 0 && !TotkvrStereo::no_in_place && cpu_addr &&\n'
    '        memory.size() >= copy_size) [[unlikely]] {\n'
    '        TotkvrStereo::NoteInline(*cpu_addr, memory.data(), copy_size);\n'
    '    }\n'
    '    if (gpu_memory->UsesNativeTiling()) {\n        u32 first_word{};\n')
sub('            if (totkvr_tag == 2 && before == 2 && !TotkvrStereo::no_minor) {\n',
    '            if (totkvr_tag == 2 && before == 2 && !TotkvrStereo::no_in_place) {\n'
    '                TotkvrStereo::LearnInPlace();\n'
    '            }\n'
    '            if (totkvr_tag == 0) {\n'
    '                TotkvrStereo::NewFrameInPlace();\n'
    '            }\n'
    '            if (totkvr_tag == 2 && before == 2 && !TotkvrStereo::no_minor) {\n')
sub('                {\n                    std::string fams;\n',
    '                LOG_INFO(HW_GPU, "TotK VR stereo: blocks rewritten in place: {} inline words noted ({} over the limit), {} "\n'
    '                                 "per-eye words kept, {} blocks given a right version",\n'
    '                         TotkvrStereo::in_place_noted.exchange(0), TotkvrStereo::in_place_dropped.exchange(0),\n'
    '                         TotkvrStereo::in_place_words.exchange(0), TotkvrStereo::in_place_patched.exchange(0));\n'
    '                {\n                    std::string fams;\n')
wr(V, t.replace('\n', n))
print('ok')
