p = "src/video_core/buffer_cache/buffer_cache.h"
s = open(p, encoding="utf-8", newline="").read()
old = '            out += fmt::format(" u{}.{}={:x}+{:x}:{:016x}", stage, index, binding.device_addr, size, hash);'
assert s.count(old) == 1
nl = "\r\n" if "\r\n" in s else "\n"
new = old + nl + """            // The first 256 bytes too, as hex after a slash.
            out += '/';
            const u32 shown = (std::min)(read, 256U);
            static constexpr char digits[] = "0123456789abcdef";
            for (u32 i = 0; i < shown; ++i) {
                out += digits[bytes[i] >> 4];
                out += digits[bytes[i] & 15];
            }""".replace("\n", nl)
s = s.replace(old, new)
open(p, "w", encoding="utf-8", newline="").write(s)
