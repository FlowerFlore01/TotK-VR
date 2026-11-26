# cmp_step4.py: TEMPORARY verification tool (2026-11-20). For the draw whose shader offsets are EDEN_TOTKVR_STEREO_CMPVS /
# _CMPFS (first 8 after the ability texture appears): every uniform block it binds (stage 0 / 4), whether the replay gets a
# right block (camera pair / searched / shared / none), and the words that differ between left and right block; the
# textures it samples are logged by cmp_siblings2's "draw samples" lines. Needs totkvr_stereo.h log_draw (added separately).
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def patch(p, subs):
    t = io.open(p, encoding='utf-8', newline='').read(); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
    for a, b in subs:
        assert t.count(a) == 1, (p, a[:60], t.count(a))
        t = t.replace(a, b)
    io.open(p, 'w', encoding='utf-8', newline='').write(t.replace('\n', n))
patch(S + 'buffer_cache/buffer_cache.h', [
 ('                if (totkvr_right != 0 && !TotkvrStereo::no_patch && !TotkvrStereo::no_buf && totkvr_size != 0 &&\n',
  '''                if (TotkvrStereo::log_draw && TotkvrStereo::segment == 1 && (stage == 0 || stage == 4)) [[unlikely]] {
                    // TEMPORARY (cmp step 4): every block the watched draw binds, and what the replay gets for it.
                    unsigned totkvr_diff = 0;
                    std::string totkvr_words;
                    if (totkvr_right != 0 && totkvr_size != 0 && totkvr_size <= 0x1000) {
                        static std::vector<u32> la, ra;
                        la.resize(totkvr_size / 4);
                        ra.resize(totkvr_size / 4);
                        device_memory.ReadBlockUnsafe(totkvr_binding.device_addr, la.data(), la.size() * 4);
                        device_memory.ReadBlockUnsafe(totkvr_right, ra.data(), ra.size() * 4);
                        for (size_t w = 0; w < la.size(); ++w) {
                            if (la[w] != ra[w]) {
                                ++totkvr_diff;
                                if (totkvr_words.size() < 400) {
                                    float lf, rf;
                                    std::memcpy(&lf, &la[w], 4);
                                    std::memcpy(&rf, &ra[w], 4);
                                    totkvr_words += fmt::format(" w{}:{}/{}", w, lf, rf);
                                }
                            }
                        }
                    }
                    LOG_INFO(HW_GPU, "TotK VR cmp4 block: stage {} slot {} size {:#x} left {:#x} right {:#x} ({}) differing words {}{}",
                             stage, index, totkvr_size, totkvr_binding.device_addr, totkvr_right,
                             totkvr_right == 0 ? (totkvr_shared ? "shared: left kept" : "none: left kept")
                                               : (totkvr_camera ? "camera pair" : "searched"),
                             totkvr_diff, totkvr_words);
                }
                if (totkvr_right != 0 && !TotkvrStereo::no_patch && !TotkvrStereo::no_buf && totkvr_size != 0 &&
'''),
])
patch(S + 'renderer_vulkan/vk_rasterizer.cpp', [
 ('            static u32 draws_since = 0;\n            ++draws_since;\n',
  '''            static u32 draws_since = 0;
            ++draws_since;
            {   // TEMPORARY (cmp step 4): EDEN_TOTKVR_STEREO_CMPVS / _CMPFS = shader offsets of the draw to log (first 8)
                static const u64 want_vs = [] { const char* v = std::getenv("EDEN_TOTKVR_STEREO_CMPVS"); return v ? std::strtoull(v, nullptr, 16) : 0ULL; }();
                static const u64 want_fs = [] { const char* v = std::getenv("EDEN_TOTKVR_STEREO_CMPFS"); return v ? std::strtoull(v, nullptr, 16) : 0ULL; }();
                static u32 logged_draws = 0;
                const bool hit = want_vs != 0 && logged_draws < 8 && watched >= 1 && r.pipelines[1].offset == want_vs &&
                                 r.pipelines[5].offset == want_fs;
                if (hit) {
                    ++logged_draws;
                    const auto& ds = maxwell3d->draw_manager.draw_state;
                    LOG_INFO(HW_GPU, "TotK VR cmp4: draw vs {:#x} fs {:#x} count {} rt0 {:#x} (log {})", want_vs, want_fs,
                             is_indexed ? ds.index_buffer.count : ds.vertex_buffer.count,
                             r.rt[r.rt_control.Map(0)].Address(), logged_draws);
                }
                TotkvrStereo::log_draw = hit;
                if (hit) {
                    texture_cache.totkvr_cmp_draw = true;
                }
            }
'''),
])
print('ok')
