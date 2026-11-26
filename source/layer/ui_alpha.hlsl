// TotK VR: UI panel alpha. TotK's UI is drawn on black (3D/UI split), so its colours are already
// premultiplied; alpha is estimated from brightness so black is see-through and drawn UI shows.
// Diagnostic: counts the visible pixels (alpha > 0.1) into u1 for the "HUD coverage" log.
// Compiled at build time by fxc into ui_alpha_cs.h (g_ui_alpha_cs).
#define RS "DescriptorTable(SRV(t0), UAV(u0, numDescriptors = 2))"

Texture2D<float4> src : register(t0);
RWTexture2D<float4> dst : register(u0);
RWByteAddressBuffer coverage : register(u1);

groupshared uint g_count;

[RootSignature(RS)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
    if (gi == 0) {
        g_count = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    const float4 c = src.Load(int3(id.xy, 0));
    const float a = saturate(max(c.r, max(c.g, c.b)) * 2.0);
    dst[id.xy] = float4(c.rgb, a);
    if (a > 0.1) {
        InterlockedAdd(g_count, 1);
    }
    GroupMemoryBarrierWithGroupSync();
    if (gi == 0 && g_count) {
        coverage.InterlockedAdd(0, g_count);
    }
}
