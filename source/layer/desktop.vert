// TotK VR desktop pass (BetterVR's "desktop pass", cemu/capture.cpp OnHud): one triangle over the window.
// Compiled at build time by glslang into desktop_vs.h (g_desktop_vs).
#version 450
layout(location = 0) out vec2 uv;
void main() {
    uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2); // (0,0) (2,0) (0,2): uv 0..1 covers the window
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
