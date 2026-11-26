// TotK VR: shared log writer for the launcher and the layer.
// Both processes append to the same TotKVR_log.txt, like BetterVR_log.txt.
#pragma once

#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <format>
#include <mutex>
#include <string>
#include <string_view>

namespace totkvr {

inline std::string WideToUtf8(std::wstring_view w) {
    if (w.empty()) {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr,
                                      0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr,
                        nullptr);
    return s;
}

// Accepts paths, std::wstring and wide literals (all convert to path).
inline std::string ToUtf8(const std::filesystem::path& p) {
    return WideToUtf8(p.native());
}

namespace log {

inline std::mutex g_mutex;
inline std::filesystem::path g_path;
inline bool g_console = false;

// truncate=true starts a fresh log (launcher does this once per run).
inline void Init(const std::filesystem::path& path, bool truncate, bool console) {
    std::scoped_lock lock{g_mutex};
    g_path = path;
    g_console = console;
    if (truncate && !g_path.empty()) {
        HANDLE h = CreateFileW(g_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
}

inline void Write(std::string_view tag, std::string_view level, std::string_view msg) {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    const std::string line = std::format("[{}] [{:02}:{:02}:{:02}.{:03}] [{:<5}] {}\r\n", tag,
                                         t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, level, msg);
    std::scoped_lock lock{g_mutex};
    if (!g_path.empty()) {
        // Open/append/close per line: two processes share this file and traffic is low.
        HANDLE h = CreateFileW(g_path.c_str(), FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
            CloseHandle(h);
        }
    }
    if (g_console) {
        std::fwrite(line.data(), 1, line.size() - 1, stdout); // drop '\r'
        std::fflush(stdout);
    }
}

template <class... A>
void Warn(std::string_view tag, std::format_string<A...> f, A&&... a) {
    Write(tag, "WARN", std::format(f, std::forward<A>(a)...));
}
template <class... A>
void Error(std::string_view tag, std::format_string<A...> f, A&&... a) {
    Write(tag, "ERROR", std::format(f, std::forward<A>(a)...));
}

} // namespace log
} // namespace totkvr
