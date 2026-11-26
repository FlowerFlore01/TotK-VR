# stereo7b.py: trace only (EDEN_TOTKVR_STEREO_WTRACE=1). Which route changes the blocks the game rewrites in place
# between the eyes: the addresses bound in fragment slot 13 and vertex slot 6 are watched; for three frames every
# CPU write notice, DMA copy / clear and inline write that touches one is written to TotKVR_pairlog.txt with the
# frame part it came in.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def rd(p): return io.open(p, encoding='utf-8', newline='').read()
def wr(p, t): io.open(p, 'w', encoding='utf-8', newline='').write(t)
H = S + 'renderer_vulkan/totkvr_stereo.h'
t = rd(H); n = '\r\n' if '\r\n' in t else '\n'
tail = '} // namespace TotkvrStereo'
assert t.count(tail) == 1
add = '''// ---- Write trace for the blocks rewritten in place (EDEN_TOTKVR_STEREO_WTRACE=1) ----
inline const bool wtrace = std::getenv("EDEN_TOTKVR_STEREO_WTRACE") != nullptr;
inline std::atomic<unsigned> wtrace_frame{0};
struct WatchRange {
    unsigned long long addr;
    unsigned size;
};
inline std::vector<WatchRange> watch_ranges;
inline bool WtraceLive() {
    const unsigned frame = wtrace_frame.load(std::memory_order_relaxed);
    return frame >= 300 && frame < 303;
}
inline void WatchAdd(unsigned long long addr, unsigned size) {
    if (wtrace_frame.load(std::memory_order_relaxed) >= 300 || watch_ranges.size() >= 48 || addr == 0) {
        return;
    }
    for (const WatchRange& range : watch_ranges) {
        if (range.addr == addr) {
            return;
        }
    }
    watch_ranges.push_back(WatchRange{addr, size});
}
inline void WatchNote(const char* how, unsigned long long addr, unsigned long long size, unsigned long long extra = 0) {
    if (!WtraceLive()) {
        return;
    }
    for (const WatchRange& range : watch_ranges) {
        if (addr < range.addr + range.size && range.addr < addr + size) {
            PairNote(how, addr, (size << 8) | static_cast<unsigned>(segment), extra);
            return;
        }
    }
}

} // namespace TotkvrStereo
'''
wr(H, t.replace(tail, add.rstrip('\n').replace('\n', n)))

B = S + 'buffer_cache/buffer_cache.h'
t = rd(B); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
def sub(old, new):
    global t
    assert t.count(old) == 1, old[:70]
    t = t.replace(old, new)
sub('                                 bool engine_write) {\n    Nx2NoteListHostWrite(device_addr, size);\n',
    '                                 bool engine_write) {\n'
    '    if (TotkvrStereo::wtrace) [[unlikely]] {\n        TotkvrStereo::WatchNote(engine_write ? "write-engine" : "write-cpu", device_addr, size);\n    }\n'
    '    Nx2NoteListHostWrite(device_addr, size);\n')
sub('void BufferCache<P>::CachedWriteMemory(DAddr device_addr, u64 size) {\n',
    'void BufferCache<P>::CachedWriteMemory(DAddr device_addr, u64 size) {\n'
    '    if (TotkvrStereo::wtrace) [[unlikely]] {\n        TotkvrStereo::WatchNote("write-cached", device_addr, size);\n    }\n')
sub('bool BufferCache<P>::OnCPUWrite(DAddr device_addr, u64 size) {\n',
    'bool BufferCache<P>::OnCPUWrite(DAddr device_addr, u64 size) {\n'
    '    if (TotkvrStereo::wtrace) [[unlikely]] {\n        TotkvrStereo::WatchNote("on-cpu-write", device_addr, size);\n    }\n')
sub('    const std::optional<DAddr> cpu_dest_address = gpu_memory->GpuToCpuAddress(dest_address);\n    if (!cpu_src_address || !cpu_dest_address) {\n        return false;\n',
    '    const std::optional<DAddr> cpu_dest_address = gpu_memory->GpuToCpuAddress(dest_address);\n'
    '    if (TotkvrStereo::wtrace && cpu_src_address && cpu_dest_address) [[unlikely]] {\n'
    '        TotkvrStereo::WatchNote("dma-copy to", *cpu_dest_address, amount, *cpu_src_address);\n'
    '        TotkvrStereo::WatchNote("dma-copy from", *cpu_src_address, amount, *cpu_dest_address);\n    }\n'
    '    if (!cpu_src_address || !cpu_dest_address) {\n        return false;\n')
sub('    const std::optional<DAddr> cpu_dst_address = gpu_memory->GpuToCpuAddress(dst_address);\n    if (!cpu_dst_address) {\n        return false;\n    }\n    // amount counts words',
    '    const std::optional<DAddr> cpu_dst_address = gpu_memory->GpuToCpuAddress(dst_address);\n    if (!cpu_dst_address) {\n        return false;\n    }\n'
    '    if (TotkvrStereo::wtrace) [[unlikely]] {\n        TotkvrStereo::WatchNote("dma-clear", *cpu_dst_address, amount * 4);\n    }\n'
    '    // amount counts words')
sub('                if (stage == 0 && index == 4) {\n                    TotkvrStereo::NoteCamera(totkvr_binding.device_addr);\n                }\n',
    '                if (stage == 0 && index == 4) {\n                    TotkvrStereo::NoteCamera(totkvr_binding.device_addr);\n                }\n'
    '                if (TotkvrStereo::wtrace && ((stage == 4 && index == 13) || (stage == 0 && index == 6))) [[unlikely]] {\n'
    '                    TotkvrStereo::WatchAdd(totkvr_binding.device_addr, totkvr_size);\n'
    '                    if (TotkvrStereo::WtraceLive()) {\n'
    '                        u32 totkvr_words[4]{};\n'
    '                        device_memory.ReadBlockUnsafe(totkvr_binding.device_addr + (index == 13 ? 144 * 4 : 16 * 4),\n'
    '                                                      totkvr_words, sizeof(totkvr_words));\n'
    '                        TotkvrStereo::PairNote(index == 13 ? " bind13" : " bind6", totkvr_binding.device_addr,\n'
    '                                               (u64{totkvr_words[0]} << 32) | totkvr_words[1],\n'
    '                                               static_cast<unsigned>(TotkvrStereo::segment));\n'
    '                    }\n'
    '                }\n')
wr(B, t.replace('\n', n))
V = S + 'renderer_vulkan/vk_rasterizer.cpp'
t = rd(V); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
sub('    if (TotkvrStereo::enabled && !TotkvrStereo::no_in_place && cpu_addr &&\n',
    '    if (TotkvrStereo::wtrace && cpu_addr) [[unlikely]] {\n        TotkvrStereo::WatchNote("inline", *cpu_addr, copy_size);\n    }\n'
    '    if (TotkvrStereo::enabled && !TotkvrStereo::no_in_place && cpu_addr &&\n')
sub('        TotkvrTrace::OnMarker(totkvr_tag);\n',
    '        TotkvrTrace::OnMarker(totkvr_tag);\n'
    '        if (TotkvrStereo::wtrace) [[unlikely]] {\n'
    '            if (totkvr_tag == 0) {\n                TotkvrStereo::wtrace_frame.fetch_add(1, std::memory_order_relaxed);\n            }\n'
    '            if (TotkvrStereo::WtraceLive()) {\n                TotkvrStereo::PairNote("MARK", static_cast<unsigned>(totkvr_tag));\n            }\n'
    '        }\n')
wr(V, t.replace('\n', n))
print('ok')
