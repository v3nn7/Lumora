#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace lumora {

/// Cross-platform fatal crash handler (Windows SEH + Linux POSIX signals + std::terminate).
/// Writes timestamped diagnostic crash reports with stack traces to `crashDir` and invokes
/// an optional emergency callback (e.g. flushing logs or saving a recovery snapshot).
class CrashHandler {
public:
    using Callback = std::function<void(const std::filesystem::path& reportPath)>;

    /// Installs OS-level fatal exception/signal handlers and `std::set_terminate`.
    static void install(std::filesystem::path crashDir, Callback onCrash = {});

    /// Writes a formatted diagnostic crash report (with current stack trace) into the configured
    /// crash directory (or `overrideDir` if provided). Returns the written file path, or empty on failure.
    [[nodiscard]] static std::filesystem::path writeReport(std::string_view reason,
                                                           const std::filesystem::path& overrideDir = {});

    /// Returns the configured crash report directory.
    [[nodiscard]] static std::filesystem::path crashDirectory();
};

} // namespace lumora
