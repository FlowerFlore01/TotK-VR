# stereo8a.py: draw-skip tool for finding the draw that makes something (EDEN_TOTKVR_STEREO_SKIPTOOL=1).
# TotKVR_skipdraw.txt in the working directory: "<from> <to> [list]". Draw calls number <from> .. <to>-1 of the left
# part are not issued (so neither eye gets them); with a third value 1 the calls in that range are described in
# TotKVR_pairlog.txt once. The file is read again every 4 frames.
import io
S = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/'
def rd(p): return io.open(p, encoding='utf-8', newline='').read()
def wr(p, t): io.open(p, 'w', encoding='utf-8', newline='').write(t)
H = S + 'renderer_vulkan/totkvr_stereo.h'
t = rd(H); n = '\r\n' if '\r\n' in t else '\n'
tail = '} // namespace TotkvrStereo'
assert t.count(tail) == 1
add = '''// ---- Draw-skip tool (EDEN_TOTKVR_STEREO_SKIPTOOL=1) ----
inline const bool skip_tool = std::getenv("EDEN_TOTKVR_STEREO_SKIPTOOL") != nullptr;
inline unsigned left_draw_index = 0;
inline unsigned skip_from = 0;
inline unsigned skip_to = 0;
inline unsigned skip_list = 0;
inline void SkipToolFrame() {
    static unsigned frame = 0;
    left_draw_index = 0;
    if (skip_list == 2) {
        skip_list = 0;
    }
    if (++frame % 4 != 0) {
        return;
    }
    unsigned from = 0;
    unsigned to = 0;
    unsigned list = 0;
    if (std::FILE* const file = std::fopen("TotKVR_skipdraw.txt", "r"); file != nullptr) {
        if (std::fscanf(file, "%u %u %u", &from, &to, &list) < 2) {
            from = to = 0;
        }
        std::fclose(file);
    }
    if (list == 1 && (from != skip_from || to != skip_to || skip_list == 0)) {
        skip_list = 1; // described during the next frame, once
    } else if (list == 0) {
        skip_list = 0;
    }
    skip_from = from;
    skip_to = to;
}

} // namespace TotkvrStereo
'''
wr(H, t.replace(tail, add.rstrip('\n').replace('\n', n)))
V = S + 'renderer_vulkan/vk_rasterizer.cpp'
t = rd(V); n = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
def sub(old, new):
    global t
    assert t.count(old) == 1, old[:70]
    t = t.replace(old, new)
tool = ('    if (TotkvrStereo::skip_tool && TotkvrStereo::enabled && TotkvrStereo::segment == 1) [[unlikely]] {\n'
        '        const unsigned totkvr_index = TotkvrStereo::left_draw_index++;\n'
        '        if (totkvr_index >= TotkvrStereo::skip_from && totkvr_index < TotkvrStereo::skip_to) {\n'
        '            if (TotkvrStereo::skip_list == 1) {\n'
        '                const auto& regs = maxwell3d->regs;\n'
        '                const auto& draw = maxwell3d->draw_manager.draw_state;\n'
        '                TotkvrStereo::PairNote("DRAW index kind count", totkvr_index, %s,\n'
        '                                       %s);\n'
        '                TotkvrStereo::PairNote("  vs fs topology", regs.pipelines[1].offset, regs.pipelines[5].offset,\n'
        '                                       static_cast<u32>(draw.topology));\n'
        '                TotkvrStereo::PairNote("  rt0 size zeta", regs.rt[0].Address(),\n'
        '                                       (u64{regs.rt[0].width} << 32) | regs.rt[0].height, regs.zeta.Address());\n'
        '            }\n'
        '            return;\n'
        '        }\n'
        '    }\n')
sub('void RasterizerVulkan::Draw(bool is_indexed, u32 instance_count) {\n',
    'void RasterizerVulkan::Draw(bool is_indexed, u32 instance_count) {\n' +
    tool % ('is_indexed ? 1U : 0U', 'is_indexed ? draw.index_buffer.count : draw.vertex_buffer.count'))
sub('void RasterizerVulkan::DrawIndirect() {\n', 'void RasterizerVulkan::DrawIndirect() {\n' + tool % ('2U', '0U'))
sub('            if (totkvr_tag == 0) {\n                TotkvrStereo::LearnCamera(',
    '            if (TotkvrStereo::skip_tool && totkvr_tag == 0) {\n'
    '                if (TotkvrStereo::skip_list == 1 && TotkvrStereo::left_draw_index != 0) {\n'
    '                    TotkvrStereo::PairNote("LISTED left draws in frame", TotkvrStereo::left_draw_index);\n'
    '                    TotkvrStereo::skip_list = 2;\n'
    '                }\n'
    '                TotkvrStereo::SkipToolFrame();\n'
    '            }\n'
    '            if (totkvr_tag == 0) {\n                TotkvrStereo::LearnCamera(')
wr(V, t.replace('\n', n))
print('ok')
