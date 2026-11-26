# stereo6a.py: right-eye versions of the smaller per-eye blocks (scene block of the lighting / shadow passes,
# half-size cameras ...). Their addresses change every frame, so they are found by content:
#  - every frame the left part's draws are paired with the game's right-part draws (drawn or dropped) by a draw key,
#    which gives the game's own left->right block pairs;
#  - per family (stage, slot, bound size) these pairs teach which words differ between the eyes and how far apart
#    the two blocks lie;
#  - while the left part is drawn, a bound block of a known family is looked for in that distance window: the block
#    equal to it in every word outside the family's per-eye words. Its bytes become the right pass's block.
#  - the game's own pairs of each frame are first used to check the search made with what was known before
#    (counters in the log).
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def sub(path, old, new, count=1):
    t = io.open(path, encoding='utf-8', newline='').read()
    n = '\r\n' if '\r\n' in t else '\n'
    old = old.replace('\n', n); new = new.replace('\n', n)
    assert t.count(old) == count, (path, old[:60], t.count(old))
    io.open(path, 'w', encoding='utf-8', newline='').write(t.replace(old, new))

HEADER = r'''
// ---- The smaller per-eye blocks (STEREO_PORT_MAP section 11) ----
/// EDEN_TOTKVR_STEREO_NOMINOR=1: only the camera block gets a right-eye version (the state before this).
inline const bool no_minor = std::getenv("EDEN_TOTKVR_STEREO_NOMINOR") != nullptr;
struct DrawNote {
    unsigned long long key;
    unsigned first;
    unsigned count;
};
struct BindNote {
    unsigned family_low; ///< stage << 8 | slot
    unsigned size;
    unsigned long long addr;
};
inline std::vector<DrawNote> draw_notes[2]; ///< [0] left part, [1] right part of the frame being drawn
inline std::vector<BindNote> bind_notes[2];
struct Family {
    std::vector<unsigned char> per_eye; ///< per word: differs between the eyes in some pair seen
    long long delta_min = 0;
    long long delta_max = 0;
    long long delta_last = 0;
    unsigned pairs = 0;
    unsigned per_eye_words = 0;
    bool bad = false; ///< too many per-eye words or too wide a window: per-object data, not searched
};
inline std::unordered_map<unsigned long long, Family> families;
inline std::unordered_map<unsigned long long, unsigned long long> found_right; ///< this frame: left block -> right (0 none)
inline std::atomic<unsigned> minor_patched{0};
inline std::atomic<unsigned> minor_not_found{0};
inline std::atomic<unsigned> check_agree{0};
inline std::atomic<unsigned> check_disagree{0};
inline std::atomic<unsigned> check_none{0};
inline std::atomic<unsigned> paired_draws{0};
inline std::atomic<unsigned> unpaired_draws{0};
inline constexpr unsigned kMaxFamilySize = 0x1000;
inline constexpr long long kWindowSlack = 0x800;
inline constexpr long long kMaxWindow = 0x40000;
inline unsigned long long FamilyKey(unsigned stage, unsigned slot, unsigned size) {
    return (static_cast<unsigned long long>(stage) << 40) | (static_cast<unsigned long long>(slot) << 32) | size;
}
/// The right-eye block for a left block of a known family, by content. read(addr, dest, size) reads guest memory.
template <typename Read>
inline unsigned long long FindRight(Read&& read, unsigned stage, unsigned slot, unsigned size,
                                    unsigned long long addr, bool use_cache = true) {
    if (size < 16 || size > kMaxFamilySize) {
        return 0;
    }
    const auto fam_it = families.find(FamilyKey(stage, slot, size));
    if (fam_it == families.end() || fam_it->second.bad || fam_it->second.pairs < 2) {
        return 0;
    }
    if (use_cache) {
        if (const auto it = found_right.find(addr); it != found_right.end()) {
            return it->second;
        }
    }
    const Family& family = fam_it->second;
    const unsigned words = size / 4;
    static std::vector<unsigned> left;
    static std::vector<unsigned> window;
    left.resize(words);
    read(addr, left.data(), words * 4ULL);
    const long long first = family.delta_min - kWindowSlack;
    const long long last = family.delta_max + kWindowSlack;
    const size_t bytes = static_cast<size_t>(last - first) + words * 4ULL;
    window.resize(bytes / 4);
    read(static_cast<unsigned long long>(static_cast<long long>(addr) + first), window.data(), window.size() * 4ULL);
    unsigned long long best = 0;
    long long best_distance = 0;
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
        const long long distance = delta > family.delta_last ? delta - family.delta_last : family.delta_last - delta;
        if (best == 0 || distance < best_distance) {
            best = static_cast<unsigned long long>(static_cast<long long>(addr) + delta);
            best_distance = distance;
        }
    }
    if (use_cache) {
        found_right[addr] = best;
    }
    return best;
}
/// At marker 2: pairs the two parts' draws, checks the search against the game's own pairs, then learns from them.
template <typename Read>
inline void LearnFamilies(Read&& read) {
    const auto& ld = draw_notes[0];
    const auto& rd = draw_notes[1];
    static std::vector<unsigned> a;
    static std::vector<unsigned> b;
    static constexpr size_t kLook = 512;
    size_t i = 0;
    size_t j = 0;
    unsigned paired = 0;
    while (i < ld.size() && j < rd.size()) {
        if (ld[i].key != rd[j].key) {
            size_t skip_left = 0;
            size_t skip_right = 0;
            for (size_t n = 1; n <= kLook && i + n < ld.size(); ++n) {
                if (ld[i + n].key == rd[j].key) {
                    skip_left = n;
                    break;
                }
            }
            for (size_t n = 1; n <= kLook && j + n < rd.size(); ++n) {
                if (ld[i].key == rd[j + n].key) {
                    skip_right = n;
                    break;
                }
            }
            if (skip_left != 0 && (skip_right == 0 || skip_left <= skip_right)) {
                i += skip_left;
            } else if (skip_right != 0) {
                j += skip_right;
            } else {
                ++i;
                ++j;
                continue;
            }
        }
        ++paired;
        const DrawNote& l = ld[i++];
        const DrawNote& r = rd[j++];
        if (l.count != r.count) {
            continue;
        }
        for (unsigned n = 0; n < l.count; ++n) {
            const BindNote& lb = bind_notes[0][l.first + n];
            const BindNote& rb = bind_notes[1][r.first + n];
            if (lb.family_low != rb.family_low || lb.size != rb.size || lb.addr == rb.addr || lb.size < 16 ||
                lb.size > kMaxFamilySize || lb.addr == 0 || rb.addr == 0 || cam_pairs.contains(lb.addr)) {
                continue;
            }
            const unsigned words = lb.size / 4;
            a.resize(words);
            b.resize(words);
            read(lb.addr, a.data(), words * 4ULL);
            read(rb.addr, b.data(), words * 4ULL);
            unsigned different = 0;
            for (unsigned word = 0; word < words; ++word) {
                different += a[word] != b[word] ? 1U : 0U;
            }
            if (different == 0) {
                continue; // the same data at another address: nothing per-eye in it
            }
            const unsigned stage = lb.family_low >> 8;
            const unsigned slot = lb.family_low & 0xff;
            // Check first, with what was known before this frame.
            if (const unsigned long long guess = FindRight(read, stage, slot, lb.size, lb.addr, false); guess != 0) {
                bool agree = guess == rb.addr;
                if (!agree) {
                    static std::vector<unsigned> c;
                    c.resize(words);
                    read(guess, c.data(), words * 4ULL);
                    agree = c == b;
                }
                (agree ? check_agree : check_disagree).fetch_add(1, std::memory_order_relaxed);
            } else if (const auto it = families.find(FamilyKey(stage, slot, lb.size));
                       it != families.end() && !it->second.bad && it->second.pairs >= 2) {
                check_none.fetch_add(1, std::memory_order_relaxed);
            }
            Family& family = families[FamilyKey(stage, slot, lb.size)];
            const long long delta = static_cast<long long>(rb.addr) - static_cast<long long>(lb.addr);
            if (family.pairs == 0) {
                family.per_eye.assign(words, 0);
                family.delta_min = family.delta_max = delta;
            }
            if (family.bad) {
                continue;
            }
            if (different * 4 > words) {
                // More than a quarter of the words differ: per-object data (or a wrong pairing).
                if (++family.pairs > 8 && family.per_eye_words == 0) {
                    family.bad = true;
                }
                continue;
            }
            for (unsigned word = 0; word < words; ++word) {
                if (a[word] != b[word] && family.per_eye[word] == 0) {
                    family.per_eye[word] = 1;
                    ++family.per_eye_words;
                }
            }
            family.delta_min = (std::min)(family.delta_min, delta);
            family.delta_max = (std::max)(family.delta_max, delta);
            family.delta_last = delta;
            ++family.pairs;
            if (family.per_eye_words * 3 > words || family.delta_max - family.delta_min > kMaxWindow) {
                family.bad = true;
            }
        }
    }
    paired_draws.fetch_add(paired, std::memory_order_relaxed);
    unpaired_draws.fetch_add(static_cast<unsigned>(ld.size() + rd.size()) - 2 * paired, std::memory_order_relaxed);
}

} // namespace TotkvrStereo
'''
H = S + 'renderer_vulkan/totkvr_stereo.h'
t = io.open(H, encoding='utf-8', newline='').read()
n = '\r\n' if '\r\n' in t else '\n'
tail = '} // namespace TotkvrStereo'
assert t.count(tail) == 1
t = t.replace(tail, HEADER.strip('\n').replace('\n', n))
t = t.replace('#include <atomic>', '#include <algorithm>' + n + '#include <atomic>', 1)
io.open(H, 'w', encoding='utf-8', newline='').write(t)

# buffer cache: note the bindings of a draw; find the right block of a minor family
B = S + 'buffer_cache/buffer_cache.h'
sub(B, 'template <class P>\nvoid BufferCache<P>::TotkvrTraceUniforms(std::string& out) {\n',
    'template <class P>\n'
    'void BufferCache<P>::TotkvrNoteDraw(unsigned long long key) {\n'
    '    const int part = TotkvrStereo::segment - 1;\n'
    '    if (part != 0 && part != 1) {\n'
    '        return;\n'
    '    }\n'
    '    auto& binds = TotkvrStereo::bind_notes[part];\n'
    '    const unsigned first = static_cast<unsigned>(binds.size());\n'
    '    for (const size_t stage : {size_t{0}, size_t{4}}) {\n'
    '        for (u32 index = 0; index < NUM_GRAPHICS_UNIFORM_BUFFERS; ++index) {\n'
    '            const Binding& binding = channel_state->uniform_buffers[stage][index];\n'
    '            binds.push_back(TotkvrStereo::BindNote{\n'
    '                .family_low = static_cast<unsigned>((stage << 8) | index),\n'
    '                .size = binding.size,\n'
    '                .addr = binding.device_addr,\n'
    '            });\n'
    '        }\n'
    '    }\n'
    '    TotkvrStereo::draw_notes[part].push_back(TotkvrStereo::DrawNote{\n'
    '        .key = key, .first = first, .count = static_cast<unsigned>(binds.size()) - first});\n'
    '}\n'
    '\n'
    'template <class P>\nvoid BufferCache<P>::TotkvrTraceUniforms(std::string& out) {\n')
sub(B, '                const unsigned long long totkvr_right =\n'
       '                    TotkvrStereo::segment == 1 ? TotkvrStereo::RightCameraOf(totkvr_binding.device_addr) : 0ULL;\n',
       '                unsigned long long totkvr_right =\n'
       '                    TotkvrStereo::segment == 1 ? TotkvrStereo::RightCameraOf(totkvr_binding.device_addr) : 0ULL;\n'
       '                const bool totkvr_camera = totkvr_right != 0;\n'
       '                if (totkvr_right == 0 && TotkvrStereo::segment == 1 && !TotkvrStereo::no_minor &&\n'
       '                    (stage == 0 || stage == 4) && totkvr_binding.device_addr != 0 &&\n'
       '                    !TotkvrStereo::families.empty()) {\n'
       '                    // One of the smaller per-eye blocks: its right version, found by content.\n'
       '                    totkvr_right = TotkvrStereo::FindRight(\n'
       '                        [this](unsigned long long addr, void* dest, size_t size) {\n'
       '                            device_memory.ReadBlockUnsafe(addr, dest, size);\n'
       '                        },\n'
       '                        static_cast<unsigned>(stage), index, totkvr_binding.size, totkvr_binding.device_addr);\n'
       '                    if (totkvr_right != 0) {\n'
       '                        TotkvrStereo::minor_patched.fetch_add(1, std::memory_order_relaxed);\n'
       '                    }\n'
       '                }\n')
sub(B, '                if (totkvr_right != 0) {\n                    TotkvrStereo::cam_seen.fetch_add(1, std::memory_order_relaxed);\n',
       '                if (totkvr_camera) {\n                    TotkvrStereo::cam_seen.fetch_add(1, std::memory_order_relaxed);\n')
BB = S + 'buffer_cache/buffer_cache_base.h'
t = io.open(BB, encoding='utf-8', newline='').read()
assert t.count('void TotkvrTraceUniforms(std::string& out);') == 1
t = t.replace('void TotkvrTraceUniforms(std::string& out);',
              'void TotkvrTraceUniforms(std::string& out);\n    /// TotK VR stereo: notes the uniform blocks bound for the draw about to be issued (or dropped).\n    void TotkvrNoteDraw(unsigned long long key);')
io.open(BB, 'w', encoding='utf-8', newline='').write(t)

# rasterizer: note every draw of both parts; learn at marker 2; reset at marker 0; report
V = S + 'renderer_vulkan/vk_rasterizer.cpp'
note = ('    if (TotkvrStereo::enabled && TotkvrStereo::segment != 0 && !TotkvrStereo::no_minor) [[unlikely]] {\n'
        '        TotkvrNoteDraw(%s);\n'
        '    }\n')
sub(V, 'void RasterizerVulkan::Draw(bool is_indexed, u32 instance_count) {\n',
       'void RasterizerVulkan::TotkvrNoteDraw(u32 kind) {\n'
       '    // What names a draw in both eyes: its shader programs, its size and its first target.\n'
       '    const auto& regs = maxwell3d->regs;\n'
       '    const auto& draw = maxwell3d->draw_manager.draw_state;\n'
       '    u64 key = 0xcbf29ce484222325ULL;\n'
       '    for (const u64 value : {u64{kind}, u64{regs.pipelines[1].offset}, u64{regs.pipelines[5].offset},\n'
       '                            u64{kind == 1 ? draw.index_buffer.count : draw.vertex_buffer.count},\n'
       '                            u64{regs.rt[0].Address()}, u64{regs.zeta.Address()}}) {\n'
       '        key = (key ^ value) * 0x100000001b3ULL;\n'
       '    }\n'
       '    buffer_cache.TotkvrNoteDraw(key);\n'
       '}\n\n'
       'void RasterizerVulkan::Draw(bool is_indexed, u32 instance_count) {\n' + note % 'is_indexed ? 1U : 0U')
sub(V, 'void RasterizerVulkan::DrawIndirect() {\n', 'void RasterizerVulkan::DrawIndirect() {\n' + note % '2U')
sub(V, '            if (totkvr_tag == 0) {\n                TotkvrStereo::LearnCamera(',
       '            if (totkvr_tag == 2 && before == 2 && !TotkvrStereo::no_minor) {\n'
       '                TotkvrStereo::LearnFamilies([this](unsigned long long addr, void* dest, size_t size) {\n'
       '                    device_memory.ReadBlockUnsafe(addr, dest, size);\n'
       '                });\n'
       '            }\n'
       '            if (totkvr_tag == 0) {\n'
       '                for (int part = 0; part < 2; ++part) {\n'
       '                    TotkvrStereo::draw_notes[part].clear();\n'
       '                    TotkvrStereo::bind_notes[part].clear();\n'
       '                }\n'
       '                TotkvrStereo::found_right.clear();\n'
       '            }\n'
       '            if (totkvr_tag == 0) {\n                TotkvrStereo::LearnCamera(')
sub(V, '                {\n                    std::string pairs;\n',
       '                {\n'
       '                    std::string fams;\n'
       '                    for (const auto& [key, family] : TotkvrStereo::families) {\n'
       '                        if (family.bad || family.pairs < 2) {\n'
       '                            continue;\n'
       '                        }\n'
       '                        fams += fmt::format(" {}.{}+{:#x}:{}w[{:#x}..{:#x}]", key >> 40, (key >> 32) & 0xff,\n'
       '                                            key & 0xffffffffULL, family.per_eye_words, family.delta_min,\n'
       '                                            family.delta_max);\n'
       '                    }\n'
       '                    LOG_INFO(HW_GPU, "TotK VR stereo: smaller per-eye blocks: {} put into replayed draws; check against "\n'
       '                                     "the game\'s own pairs: {} agree, {} disagree, {} not found; draws paired {} "\n'
       '                                     "unpaired {}; families:{}",\n'
       '                             TotkvrStereo::minor_patched.exchange(0), TotkvrStereo::check_agree.exchange(0),\n'
       '                             TotkvrStereo::check_disagree.exchange(0), TotkvrStereo::check_none.exchange(0),\n'
       '                             TotkvrStereo::paired_draws.exchange(0), TotkvrStereo::unpaired_draws.exchange(0), fams);\n'
       '                }\n'
       '                {\n                    std::string pairs;\n')
VH = S + 'renderer_vulkan/vk_rasterizer.h'
t = io.open(VH, encoding='utf-8', newline='').read()
anchor = '    Tegra::MaxwellDeviceMemoryManager& device_memory;'
assert t.count(anchor) == 1
t = t.replace(anchor, '    void TotkvrNoteDraw(u32 kind); ///< TotK VR stereo: notes a draw of either eye\'s part' + ('\r\n' if '\r\n' in t else '\n') + anchor)
io.open(VH, 'w', encoding='utf-8', newline='').write(t)
print('ok')
