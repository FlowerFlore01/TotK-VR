# stereo9a.py: in skip mode only the right-eye DUPLICATES are dropped. A draw or clear of the game's right part is a
# duplicate only if the left part drew into the same target this frame (both eyes use the same guest targets).
# Work the game happens to record in its second view once per frame (measured in FOG_FIX: the ground-fog simulation
# runs in whichever eye is recorded first, the right one in about 10 % of frames) goes to targets the left part did
# not touch: it is drawn as it is. EDEN_TOTKVR_STEREO_DROPALL=1 restores dropping everything. Counters in the log.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def rd(p): return io.open(p, encoding='utf-8', newline='').read()
def wr(p, t): io.open(p, 'w', encoding='utf-8', newline='').write(t)
H = S + 'renderer_vulkan/totkvr_stereo.h'
t = rd(H); n = '\r\n' if '\r\n' in t else '\n'
tail = '} // namespace TotkvrStereo'
assert t.count(tail) == 1
add = '''// ---- Which of the game's right-part work is a duplicate of the left part ----
inline const bool drop_all = std::getenv("EDEN_TOTKVR_STEREO_DROPALL") != nullptr;
inline std::vector<unsigned long long> left_targets; ///< targets the left part drew or cleared this frame
inline unsigned long long left_target_last = 0;
inline std::atomic<unsigned> kept_right_draws{0};  ///< right-part draws issued: target not one of the left part's
inline std::atomic<unsigned> kept_right_clears{0};
inline unsigned long long TargetKey(unsigned long long color, unsigned long long depth) {
    return color != 0 ? color : depth | (1ULL << 63);
}
inline void NoteLeftTarget(unsigned long long key) {
    if (key == left_target_last) {
        return;
    }
    left_target_last = key;
    for (const unsigned long long seen : left_targets) {
        if (seen == key) {
            return;
        }
    }
    left_targets.push_back(key);
}
inline bool LeftDrewInto(unsigned long long key) {
    if (drop_all) {
        return true;
    }
    for (const unsigned long long seen : left_targets) {
        if (seen == key) {
            return true;
        }
    }
    return false;
}

} // namespace TotkvrStereo
'''
wr(H, t.replace(tail, add.rstrip('\n').replace('\n', n)))
V = S + 'renderer_vulkan/vk_rasterizer.cpp'
t = rd(V); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
key = ('TotkvrStereo::TargetKey(maxwell3d->regs.rt_control.count != 0 ? maxwell3d->regs.rt[0].Address() : 0, '
       'maxwell3d->regs.zeta.Address())')
old = ('    if (TotkvrStereo::enabled && TotkvrStereo::skip_now && TotkvrStereo::segment == 2) [[unlikely]] {\n'
       '        TotkvrStereo::skipped_draws.fetch_add(1, std::memory_order_relaxed);\n'
       "        return; // the game's own right eye is not drawn (totkvr_stereo.h)\n"
       '    }\n')
assert t.count(old) == 3, t.count(old)
new = ('    if (TotkvrStereo::enabled && TotkvrStereo::skip_right && TotkvrStereo::segment == 1) [[unlikely]] {\n'
       '        TotkvrStereo::NoteLeftTarget(' + key + ');\n'
       '    }\n'
       '    if (TotkvrStereo::enabled && TotkvrStereo::skip_now && TotkvrStereo::segment == 2) [[unlikely]] {\n'
       '        if (TotkvrStereo::LeftDrewInto(' + key + ')) {\n'
       '            TotkvrStereo::skipped_draws.fetch_add(1, std::memory_order_relaxed);\n'
       "            return; // a duplicate of the left eye's draw: the game's own right eye is not drawn\n"
       '        }\n'
       '        TotkvrStereo::kept_right_draws.fetch_add(1, std::memory_order_relaxed);\n'
       '        static u32 totkvr_kept_logged = 0;\n'
       '        if (totkvr_kept_logged < 40) {\n'
       '            ++totkvr_kept_logged;\n'
       '            LOG_INFO(HW_GPU, "TotK VR stereo: right-part draw kept (target not one of the left part\'s): rt0 {:#x} "\n'
       '                             "{}x{} depth {:#x}",\n'
       '                     maxwell3d->regs.rt[0].Address(), maxwell3d->regs.rt[0].width, maxwell3d->regs.rt[0].height,\n'
       '                     maxwell3d->regs.zeta.Address());\n'
       '        }\n'
       '    }\n')
t = t.replace(old, new)
old = ('    if (TotkvrStereo::enabled && TotkvrStereo::skip_now && TotkvrStereo::segment == 2 &&\n'
       '        totkvr_marker_tag < 0) {\n'
       '        TotkvrStereo::skipped_clears.fetch_add(1, std::memory_order_relaxed);\n'
       "        return; // the game's own right eye is not drawn\n"
       '    }\n')
assert t.count(old) == 1
t = t.replace(old,
       '    if (TotkvrStereo::enabled && TotkvrStereo::skip_right && TotkvrStereo::segment == 1 && totkvr_marker_tag < 0) {\n'
       '        TotkvrStereo::NoteLeftTarget(' + key + ');\n'
       '    }\n'
       '    if (TotkvrStereo::enabled && TotkvrStereo::skip_now && TotkvrStereo::segment == 2 &&\n'
       '        totkvr_marker_tag < 0) {\n'
       '        if (TotkvrStereo::LeftDrewInto(' + key + ')) {\n'
       '            TotkvrStereo::skipped_clears.fetch_add(1, std::memory_order_relaxed);\n'
       "            return; // the game's own right eye is not drawn\n"
       '        }\n'
       '        TotkvrStereo::kept_right_clears.fetch_add(1, std::memory_order_relaxed);\n'
       '    }\n')
old = '            if (totkvr_tag == 0) {\n                TotkvrStereo::LearnCamera('
assert t.count(old) == 1
t = t.replace(old, '            if (totkvr_tag == 0 && before != 1) {\n'
       '                TotkvrStereo::left_targets.clear();\n'
       '                TotkvrStereo::left_target_last = 0;\n'
       '            }\n' + old)
old = '                {\n                    std::string fams;\n'
assert t.count(old) == 1
t = t.replace(old, '                LOG_INFO(HW_GPU, "TotK VR stereo: right-part work kept because the left part did not draw into its target: {} "\n'
       '                                 "draws, {} clears; left-part targets this frame: {}",\n'
       '                         TotkvrStereo::kept_right_draws.exchange(0), TotkvrStereo::kept_right_clears.exchange(0),\n'
       '                         TotkvrStereo::left_targets.size());\n' + old)
old = '            if (TotkvrStereo::skip_tool && totkvr_tag == 0) {\n'
assert t.count(old) == 1
t = t.replace(old, '            if (TotkvrStereo::skip_tool && totkvr_tag == 0 && before != 1) {\n')
wr(V, t.replace('\n', n))
print('ok')
