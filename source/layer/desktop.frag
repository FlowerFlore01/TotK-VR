// TotK VR desktop pass: puts the 3D world back under the HUD in the image Lichii shows in its window, as BetterVR
// does after its HUD capture (vulkan_imgui.cpp Render: renderMainBackground, then renderHUDBackground with alpha).
// hud  = the window image as Lichii made it: TotK's UI drawn on black (3D/UI split), colours already premultiplied.
// world = the left eye's 3D image captured at the marker (raw sRGB-encoded bytes through a UNORM view).
// The UI's alpha is estimated from brightness exactly as the headset's UI panel does (ui_alpha.hlsl).
// Compiled at build time by glslang into desktop_fs.h (g_desktop_fs).
#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 colour;
layout(set = 0, binding = 0) uniform sampler2D world;
layout(set = 0, binding = 1) uniform sampler2D hud;
layout(push_constant) uniform Push {
    vec4 rect; // where the game image sits in the window, in window uv: offset xy, size zw
} pc;
void main() {
    const vec3 h = texture(hud, uv).rgb;
    const float a = clamp(max(h.r, max(h.g, h.b)) * 2.0, 0.0, 1.0);
    const vec2 w = (uv - pc.rect.xy) / pc.rect.zw;
    vec3 c = vec3(0.0);
    if (w.x >= 0.0 && w.y >= 0.0 && w.x <= 1.0 && w.y <= 1.0) {
        c = texture(world, w).rgb;
    }
    colour = vec4(h + c * (1.0 - a), 1.0);
}
