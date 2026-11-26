import io
H = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/totkvr_stereo.h'
t = io.open(H, encoding='utf-8', newline='').read()
n = '\r\n' if '\r\n' in t else '\n'
anchor = '// ---- Write trace for the blocks rewritten in place'
assert t.count(anchor) == 1 and 'inline void PairNote' not in t
fn = '''/// Notes for traces: TotKVR_pairlog.txt in the working directory, at most 20000 lines.
inline void PairNote(const char* text, unsigned long long a = 0, unsigned long long b = 0,
                     unsigned long long c = 0) {
    static std::FILE* file = nullptr;
    static unsigned lines = 0;
    if (lines >= 20000) {
        return;
    }
    if (file == nullptr) {
        file = std::fopen("TotKVR_pairlog.txt", "w");
        if (file == nullptr) {
            return;
        }
    }
    ++lines;
    std::fprintf(file, "%s %llx %llx %llx\\n", text, a, b, c);
    std::fflush(file);
}
'''
io.open(H, 'w', encoding='utf-8', newline='').write(t.replace(anchor, fn.replace('\n', n) + anchor))
print('ok')
