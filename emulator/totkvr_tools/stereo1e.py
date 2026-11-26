import io
p = "src/video_core/renderer_vulkan/vk_scheduler.cpp"
s = io.open(p, encoding="utf-8", newline="").read()
nl = "\r\n" if "\r\n" in s else "\n"
old = """    TotkvrStereo::replayed_draws.fetch_add(totkvr_draws, std::memory_order_relaxed);
""".replace("\n", nl)
assert s.count(old) == 1
s = s.replace(old, old + """    // Test switch EDEN_TOTKVR_STEREO_MODE: 1 = no right pass at all (siblings and seeds only),
    // 2 = an empty right pass, 3 = only the first N commands (EDEN_TOTKVR_STEREO_LIMIT); else everything.
    static const int mode = [] {
        const char* const value = std::getenv("EDEN_TOTKVR_STEREO_MODE");
        return value != nullptr ? std::atoi(value) : 0;
    }();
    static const size_t limit = [] {
        const char* const value = std::getenv("EDEN_TOTKVR_STEREO_LIMIT");
        return value != nullptr ? static_cast<size_t>(std::atoi(value)) : size_t{0};
    }();
    if (mode == 1) {
        totkvr_list.clear();
        return;
    }
    if (mode == 2) {
        totkvr_list.clear();
    } else if (mode == 3 && totkvr_list.size() > limit) {
        totkvr_list.resize(limit);
    }
""".replace("\n", nl))
io.open(p, "w", encoding="utf-8", newline="").write(s)
print("ok")
