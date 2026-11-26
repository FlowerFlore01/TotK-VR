import io
p = "src/video_core/texture_cache/texture_cache.h"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = """        sibling.left_handle = left_image_handle;
        sibling.valid = false;
    }
""".replace("\n", nl)
assert s.count(old) == 1
s = s.replace(old, """        sibling.left_handle = left_image_handle;
        sibling.valid = false;
        // A new host image is in no layout yet: the same one-time transition the cache gives its own.
        runtime.TransitionImageLayout(*sibling.image);
    }
""".replace("\n", nl))
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
