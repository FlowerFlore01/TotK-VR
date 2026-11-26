# The stereo trace ends at a tag-0 marker only after a tag-2 marker was seen (a whole frame).
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s = open(p, encoding="utf-8", newline="").read()
a = "inline u32 frames_checked = 0;"
assert s.count(a) == 1
s = s.replace(a, a + "\ninline bool saw_tag2 = false;".replace("\n", "\r\n" if "\r\n" in s else "\n"))
a = "        if (active) {"
i = s.index("inline void OnMarker(int tag) {")
j = s.index(a, i)
s = s[:j] + "        if (active && saw_tag2) {" + s[j + len(a):]
a = "                active = true;"
assert s.count(a) == 1
s = s.replace(a, a + " saw_tag2 = false;")
a = "    if (active) {"
j = s.index(a, i)
s = s[:j] + "    if (active && tag == 2) { saw_tag2 = true; }\n".replace("\n", "\r\n" if "\r\n" in s else "\n") + s[j:]
# the "else if" that starts a trace must not run while one is active
a = "        } else if ((++frames_checked & 15) == 0) {"
assert s.count(a) == 1
s = s.replace(a, "        } else if (!active && (++frames_checked & 15) == 0) {")
open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
