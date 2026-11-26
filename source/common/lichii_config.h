// TotK VR: reading Lichii's own files (user dir, qt-config.ini). Read-only.
// Every rule here mirrors Lichii build 160 source; references are in the comments.
#pragma once

#include <windows.h>
#include <shlobj.h>

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace totkvr {

// TotK (regular Switch release) program ID.
inline constexpr uint64_t kTotKTitleId = 0x0100F2C0115B6000ull;
inline constexpr char kTotKTitleIdHex[] = "0100F2C0115B6000";
// Folder name under load/<title id>/ and the name shown in the Add-ons tab.
inline constexpr char kModName[] = "TotK VR";
inline constexpr wchar_t kModNameW[] = L"TotK VR";

inline std::filesystem::path ExeDir() {
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    buf.resize(n);
    return std::filesystem::path(buf).parent_path();
}

// Lichii's user dir: "user" next to the exe if it is a directory (portable), else
// %APPDATA%\lichii. Mirrors src/common/fs/path_util.cpp:120-124 and fs_paths.h (EDEN_DIR "lichii").
inline std::filesystem::path LichiiUserDir(const std::filesystem::path& lichii_dir) {
    std::error_code ec;
    const auto portable = lichii_dir / L"user";
    if (std::filesystem::is_directory(portable, ec)) {
        return portable;
    }
    std::filesystem::path out;
    PWSTR appdata = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata))) {
        out = std::filesystem::path(appdata) / L"lichii";
    }
    CoTaskMemFree(appdata);
    return out;
}

inline bool IsPortable(const std::filesystem::path& lichii_dir) {
    std::error_code ec;
    return std::filesystem::is_directory(lichii_dir / L"user", ec);
}

struct QtIni {
    // section -> key -> value (raw strings as Qt wrote them)
    std::map<std::string, std::map<std::string, std::string>> sections;
    bool loaded = false;

    static QtIni Load(const std::filesystem::path& path) {
        QtIni ini;
        std::ifstream f(path, std::ios::binary);
        if (!f) {
            return ini;
        }
        ini.loaded = true;
        std::string line, section;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (line.empty()) {
                continue;
            }
            if (line.front() == '[' && line.back() == ']') {
                section = line.substr(1, line.size() - 2);
                continue;
            }
            const auto eq = line.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            ini.sections[section][line.substr(0, eq)] = line.substr(eq + 1);
        }
        return ini;
    }

    const std::string* Get(const std::string& section, const std::string& key) const {
        const auto s = sections.find(section);
        if (s == sections.end()) {
            return nullptr;
        }
        const auto k = s->second.find(key);
        return k == s->second.end() ? nullptr : &k->second;
    }
};

inline std::filesystem::path QtConfigPath(const std::filesystem::path& user_dir) {
    return user_dir / L"config" / L"qt-config.ini";
}

template <class T>
std::optional<T> ParseNumber(const std::string* s) {
    if (!s) {
        return std::nullopt;
    }
    T v{};
    const auto r = std::from_chars(s->data(), s->data() + s->size(), v);
    if (r.ec != std::errc{}) {
        return std::nullopt;
    }
    return v;
}

// Renderer backend. ENUM(RendererBackend, OpenGL_GLSL, Vulkan, Null, OpenGL_GLASM, OpenGL_SPIRV)
// in src/common/settings_enums.h:137, so 1 = Vulkan.
inline constexpr int kBackendVulkan = 1;
inline std::optional<int> ReadRendererBackend(const QtIni& ini) {
    for (const auto& [section, keys] : ini.sections) {
        if (const auto it = keys.find("backend"); it != keys.end()) {
            return ParseNumber<int>(&it->second);
        }
    }
    return std::nullopt;
}

// Add-ons tab state. Lichii stores Settings::values.disabled_addons in [DisabledAddOns]:
//   N\title_id=<decimal>, N\disabled\size=K, N\disabled\M\d=<mod name>   (M = 1..K)
// A mod is enabled unless its name is in its title's disabled list
// (src/core/file_sys/patch_manager.cpp:1199).
struct AddonState {
    bool config_found = false;
    bool disabled = false;
};

inline AddonState ReadAddonState(const QtIni& ini, uint64_t title_id, std::string_view mod_name) {
    AddonState st;
    st.config_found = ini.loaded;
    const auto s = ini.sections.find("DisabledAddOns");
    if (s == ini.sections.end()) {
        return st;
    }
    const auto count = ParseNumber<int>(ini.Get("DisabledAddOns", "size")).value_or(0);
    for (int n = 1; n <= count; ++n) {
        const auto prefix = std::to_string(n) + "\\";
        const auto tid = ParseNumber<uint64_t>(ini.Get("DisabledAddOns", prefix + "title_id"));
        if (!tid || *tid != title_id) {
            continue;
        }
        const auto k =
            ParseNumber<int>(ini.Get("DisabledAddOns", prefix + "disabled\\size")).value_or(0);
        for (int m = 1; m <= k; ++m) {
            const auto* name =
                ini.Get("DisabledAddOns", prefix + "disabled\\" + std::to_string(m) + "\\d");
            if (name && *name == mod_name) {
                st.disabled = true;
            }
        }
    }
    return st;
}

} // namespace totkvr
