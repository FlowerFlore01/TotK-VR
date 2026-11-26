# stereo10e.py: no right-block search for a draw whose block the game itself shares between the eyes (2026-11-20).
# Bisect in the cave with the ability on (tools/rig/caverun.sh, EDEN_TOTKVR_STEREO_NOFAM): families 0.3+0x70 and
# 0.3+0x120 give the sheets / spikes across the right eye although their self-test shows 0 wrong picks. The self-test
# only sees blocks the game binds at DIFFERENT addresses in its two views. A draw the game issues with the SAME block
# in both views has no right copy; FindRight then takes whatever block lies at the family's usual distance and passes
# the content test (these blocks are equal between objects except in the per-eye words).
# Now LearnFamilies also notes, per (draw key, stage, slot, size), that the game bound one and the same block in both
# views; such a draw's block is not searched for (it is dropped from the set if the game later binds two blocks).
# Log: "shared K/S" at the end of the family line = keys known / searches left out in the window.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def patch(p, subs):
    t = io.open(p, encoding='utf-8', newline='').read(); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
    for old, new in subs:
        assert t.count(old) == 1, (p, old[:70], t.count(old))
        t = t.replace(old, new)
    io.open(p, 'w', encoding='utf-8', newline='').write(t.replace('\n', n))

patch(S + 'renderer_vulkan/totkvr_stereo.h', [
    ('inline unsigned long long FamilyKey(unsigned stage, unsigned slot, unsigned size) {\n'
     '    return (static_cast<unsigned long long>(stage) << 40) | (static_cast<unsigned long long>(slot) << 32) | size;\n'
     '}\n',
     'inline unsigned long long FamilyKey(unsigned stage, unsigned slot, unsigned size) {\n'
     '    return (static_cast<unsigned long long>(stage) << 40) | (static_cast<unsigned long long>(slot) << 32) | size;\n'
     '}\n'
     '/// (draw key, family) pairs for which the game bound one and the same block in both views: no right copy exists.\n'
     'inline std::unordered_set<unsigned long long> shared_blocks;\n'
     'inline std::atomic<unsigned> shared_skips{0};\n'
     'inline unsigned long long SharedKey(unsigned long long draw_key, unsigned long long family_key) {\n'
     '    return (draw_key * 0x9E3779B97F4A7C15ULL) ^ (family_key * 0xC2B2AE3D27D4EB4FULL);\n'
     '}\n'),
    ('            if (lb.addr == rb.addr || lb.size < 16 || lb.size > kMaxFamilySize || lb.addr == 0 || rb.addr == 0 ||\n',
     '            if (lb.addr == rb.addr && lb.addr != 0 && lb.size >= 16 && lb.size <= kMaxFamilySize) {\n'
     '                if (shared_blocks.size() >= 20000) {\n'
     '                    shared_blocks.clear();\n'
     '                }\n'
     '                shared_blocks.insert(SharedKey(l.key, FamilyKey(stage, slot, lb.size)));\n'
     '            }\n'
     '            if (lb.addr == rb.addr || lb.size < 16 || lb.size > kMaxFamilySize || lb.addr == 0 || rb.addr == 0 ||\n'),
    ('            const unsigned long long key = FamilyKey(stage, slot, lb.size);\n'
     '            // Check first, with what was known before this frame.\n',
     '            const unsigned long long key = FamilyKey(stage, slot, lb.size);\n'
     '            shared_blocks.erase(SharedKey(l.key, key)); // two different blocks: this draw\'s block is per-eye\n'
     '            // Check first, with what was known before this frame.\n'),
])
t = io.open(S + 'renderer_vulkan/totkvr_stereo.h', encoding='utf-8', newline='').read()
if '#include <unordered_set>' not in t:
    n = '\r\n' if '\r\n' in t else '\n'
    i = t.index('#include')
    t = t[:i] + '#include <unordered_set>' + n + t[i:]
    io.open(S + 'renderer_vulkan/totkvr_stereo.h', 'w', encoding='utf-8', newline='').write(t)
patch(S + 'buffer_cache/buffer_cache.h', [
    ('                if (totkvr_right == 0 && TotkvrStereo::segment == 1 && !TotkvrStereo::no_minor &&\n'
     '                    (stage == 0 || stage == 4) && totkvr_binding.device_addr != 0 &&\n'
     '                    !TotkvrStereo::families.empty()) {\n',
     '                bool totkvr_shared = false;\n'
     '                if (totkvr_right == 0 && TotkvrStereo::segment == 1 && !TotkvrStereo::no_minor &&\n'
     '                    (stage == 0 || stage == 4) && !TotkvrStereo::draw_notes[0].empty() &&\n'
     '                    !TotkvrStereo::shared_blocks.empty()) {\n'
     '                    // the game issues this draw with one block for both views: there is no right copy to find\n'
     '                    totkvr_shared = TotkvrStereo::shared_blocks.contains(TotkvrStereo::SharedKey(\n'
     '                        TotkvrStereo::draw_notes[0].back().key,\n'
     '                        TotkvrStereo::FamilyKey(static_cast<unsigned>(stage), index, totkvr_size)));\n'
     '                    if (totkvr_shared) {\n'
     '                        TotkvrStereo::shared_skips.fetch_add(1, std::memory_order_relaxed);\n'
     '                    }\n'
     '                }\n'
     '                if (!totkvr_shared && totkvr_right == 0 && TotkvrStereo::segment == 1 && !TotkvrStereo::no_minor &&\n'
     '                    (stage == 0 || stage == 4) && totkvr_binding.device_addr != 0 &&\n'
     '                    !TotkvrStereo::families.empty()) {\n'),
])
patch(S + 'renderer_vulkan/vk_rasterizer.cpp', [
    ('                    LOG_INFO(HW_GPU, "TotK VR stereo: smaller per-eye blocks: {} put into replayed draws; check against "\n',
     '                    fams += fmt::format(" shared {}/{}", TotkvrStereo::shared_blocks.size(),\n'
     '                                        TotkvrStereo::shared_skips.exchange(0));\n'
     '                    LOG_INFO(HW_GPU, "TotK VR stereo: smaller per-eye blocks: {} put into replayed draws; check against "\n'),
])
print('ok')
