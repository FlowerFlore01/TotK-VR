# Repairs string literals in vk_rasterizer.cpp that a shell heredoc broke across lines (a real newline where the
# C++ escape \n was meant).
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s = open(p, encoding="utf-8", newline="").read()
bs = chr(92)
n = 0
for brk in ("\r\n", "\n"):
    for a, b in (('"MARK {}' + brk + '", tag)', '"MARK {}' + bs + 'n", tag)'),
                 ('surface={:x}' + brk + '",', 'surface={:x}' + bs + 'n",'),
                 ("line += '" + brk + "';", "line += '" + bs + "n';")):
        c = s.count(a)
        n += c
        s = s.replace(a, b)
open(p, "w", encoding="utf-8", newline="").write(s)
print("fixed", n)
