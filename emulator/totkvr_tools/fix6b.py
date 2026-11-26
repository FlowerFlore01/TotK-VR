import io
H = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/renderer_vulkan/totkvr_stereo.h'
t = io.open(H, encoding='utf-8', newline='').read()
for nl in ('\r\n', '\n'):
    bad = '"%s %llx %llx %llx' + nl + '", text, a, b, c);'
    if bad in t:
        t = t.replace(bad, '"%s %llx %llx %llx\\n", text, a, b, c);')
        break
else:
    raise SystemExit('not found')
io.open(H, 'w', encoding='utf-8', newline='').write(t)
print('ok')
