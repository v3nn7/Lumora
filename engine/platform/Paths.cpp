#include "platform/Paths.hpp"

#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>

#if defined(LUMORA_PLATFORM_WINDOWS)
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace lumora::paths {

namespace {

std::filesystem::path envPath(const char* name) {
    if (const char* value = std::getenv(name); value != nullptr && *value != '\0') {
        return std::filesystem::path(value);
    }
    return {};
}

std::filesystem::path homeDir() {
#if defined(LUMORA_PLATFORM_WINDOWS)
    if (auto p = envPath("USERPROFILE"); !p.empty()) return p;
#else
    if (auto p = envPath("HOME"); !p.empty()) return p;
#endif
    return std::filesystem::current_path();
}

std::filesystem::path ensure(std::filesystem::path dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

struct AndroidDirs {
    std::mutex mutex;
    bool overridden = false;
    std::filesystem::path config;
    std::filesystem::path cache;
    std::filesystem::path log;
    std::filesystem::path projects;
    std::filesystem::path shaders;
};

AndroidDirs& androidDirs() {
    static AndroidDirs d;
    return d;
}

#if defined(__ANDROID__)
std::filesystem::path androidFallbackFilesDir() {
    std::ifstream in("/proc/self/cmdline", std::ios::binary);
    std::string pkg;
    if (in) {
        std::getline(in, pkg, '\0');
    }
    if (!pkg.empty()) {
        std::error_code ec;
        std::filesystem::path p = std::filesystem::path("/data/user/0") / pkg / "files";
        if (std::filesystem::is_directory(p.parent_path(), ec)) return p;
        p = std::filesystem::path("/data/data") / pkg / "files";
        if (std::filesystem::is_directory(p.parent_path(), ec)) return p;
    }
    if (auto tmp = envPath("TMPDIR"); !tmp.empty()) return tmp / "lumora";
    return "/data/local/tmp/lumora";
}
#endif

} // namespace

std::filesystem::path executableDir() {
#if defined(LUMORA_PLATFORM_WINDOWS)
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (len == 0) return std::filesystem::current_path();
        if (len < buffer.size()) { buffer.resize(len); break; }
        buffer.resize(buffer.size() * 2);
    }
    return std::filesystem::path(buffer).parent_path();
#else
    std::error_code ec;
    auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (ec) return std::filesystem::current_path();
    return exe.parent_path();
#endif
}

std::filesystem::path userConfigDir() {
#if defined(LUMORA_PLATFORM_WINDOWS)
    auto base = envPath("APPDATA");
    if (base.empty()) base = homeDir();
    return ensure(base / "Lumora");
#elif defined(__ANDROID__)
    {
        std::scoped_lock lock(androidDirs().mutex);
        if (androidDirs().overridden && !androidDirs().config.empty()) return ensure(androidDirs().config);
    }
    return ensure(androidFallbackFilesDir() / "config");
#else
    auto base = envPath("XDG_CONFIG_HOME");
    if (base.empty()) base = homeDir() / ".config";
    return ensure(base / "Lumora");
#endif
}

std::filesystem::path userCacheDir() {
#if defined(LUMORA_PLATFORM_WINDOWS)
    auto base = envPath("LOCALAPPDATA");
    if (base.empty()) base = homeDir();
    return ensure(base / "Lumora" / "Cache");
#elif defined(__ANDROID__)
    {
        std::scoped_lock lock(androidDirs().mutex);
        if (androidDirs().overridden && !androidDirs().cache.empty()) return ensure(androidDirs().cache);
    }
    return ensure(androidFallbackFilesDir() / "cache");
#else
    auto base = envPath("XDG_CACHE_HOME");
    if (base.empty()) base = homeDir() / ".cache";
    return ensure(base / "Lumora");
#endif
}

std::filesystem::path userLogDir() {
#if defined(LUMORA_PLATFORM_WINDOWS)
    auto base = envPath("LOCALAPPDATA");
    if (base.empty()) base = homeDir();
    return ensure(base / "Lumora" / "Logs");
#elif defined(__ANDROID__)
    {
        std::scoped_lock lock(androidDirs().mutex);
        if (androidDirs().overridden && !androidDirs().log.empty()) return ensure(androidDirs().log);
    }
    return ensure(androidFallbackFilesDir() / "logs");
#else
    auto base = envPath("XDG_STATE_HOME");
    if (base.empty()) base = homeDir() / ".local" / "state";
    return ensure(base / "Lumora" / "logs");
#endif
}

std::filesystem::path shaderDir() {
    if (auto overridden = envPath("LUMORA_SHADER_DIR"); !overridden.empty()) {
        return overridden;
    }
#if defined(__ANDROID__)
    {
        std::scoped_lock lock(androidDirs().mutex);
        if (androidDirs().overridden && !androidDirs().shaders.empty()) return androidDirs().shaders;
    }
    return androidFallbackFilesDir() / "shaders";
#else
    return executableDir() / "shaders";
#endif
}

std::filesystem::path defaultProjectsDir() {
#if defined(__ANDROID__)
    {
        std::scoped_lock lock(androidDirs().mutex);
        if (androidDirs().overridden && !androidDirs().projects.empty()) return ensure(androidDirs().projects);
    }
    return ensure(androidFallbackFilesDir() / "Projects");
#else
    auto docs = homeDir() / "Documents";
    std::error_code ec;
    if (std::filesystem::is_directory(docs, ec)) {
        return docs / "Lumora Projects";
    }
    return homeDir() / "Lumora Projects";
#endif
}

void setAndroidAppDirs(std::filesystem::path configDir, std::filesystem::path cacheDir,
                       std::filesystem::path logDir, std::filesystem::path projectsDir,
                       std::filesystem::path shaderDir) {
    std::scoped_lock lock(androidDirs().mutex);
    androidDirs().overridden = true;
    androidDirs().config = std::move(configDir);
    androidDirs().cache = std::move(cacheDir);
    androidDirs().log = std::move(logDir);
    androidDirs().projects = std::move(projectsDir);
    androidDirs().shaders = std::move(shaderDir);
}

} // namespace lumora::paths
