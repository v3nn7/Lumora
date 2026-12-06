#include "core/CrashHandler.hpp"

#include "core/Version.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <exception>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>

#if defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>
#else
#    include <csignal>
#    if !defined(__ANDROID__)
#        include <execinfo.h>
#    endif
#    include <unistd.h>
#endif

namespace lumora {

namespace {

std::mutex gMutex;
std::filesystem::path gCrashDir;
CrashHandler::Callback gOnCrash;
std::atomic<bool> gInCrash{false};

std::string timestampString() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

void writeStackTrace(std::ostream& out) {
#if defined(_WIN32)
    void* frames[64]{};
    const USHORT captured = CaptureStackBackTrace(0, 64, frames, nullptr);
    out << "Stack frames (" << captured << "):\n";
    for (USHORT i = 0; i < captured; ++i) {
        out << "  [" << std::setw(2) << i << "] 0x" << std::hex << reinterpret_cast<std::uintptr_t>(frames[i])
            << std::dec << '\n';
    }
#elif defined(__ANDROID__)
    out << "Stack frames: (see Android logcat / tombstone on API 26+)\n";
#else
    void* frames[64]{};
    const int captured = backtrace(frames, 64);
    char** syms = backtrace_symbols(frames, captured);
    out << "Stack frames (" << captured << "):\n";
    for (int i = 0; i < captured; ++i) {
        out << "  [" << std::setw(2) << i << "] " << (syms && syms[i] ? syms[i] : "<unknown>") << '\n';
    }
    if (syms) std::free(syms);
#endif
}

void handleFatal(std::string_view reason) {
    if (gInCrash.exchange(true)) return;
    const auto report = CrashHandler::writeReport(reason);
    if (!report.empty()) {
        std::fprintf(stderr, "[Lumora CrashHandler] Fatal error (%.*s). Report saved to: %s\n",
                     static_cast<int>(reason.size()), reason.data(), report.string().c_str());
    }
    CrashHandler::Callback cb;
    {
        std::scoped_lock lock(gMutex);
        cb = gOnCrash;
    }
    if (cb) {
        try {
            cb(report);
        } catch (...) {
        }
    }
}

void terminateHandler() {
    std::string reason = "std::terminate";
    if (const auto ex = std::current_exception()) {
        try {
            std::rethrow_exception(ex);
        } catch (const std::exception& e) {
            reason += ": ";
            reason += e.what();
        } catch (...) {
            reason += ": unknown exception";
        }
    }
    handleFatal(reason);
    std::abort();
}

#if defined(_WIN32)
LONG WINAPI windowsExceptionFilter(EXCEPTION_POINTERS* info) {
    char buf[96];
    const DWORD code = info && info->ExceptionRecord ? info->ExceptionRecord->ExceptionCode : 0u;
    std::snprintf(buf, sizeof(buf), "Windows SEH exception 0x%08lX", static_cast<unsigned long>(code));
    handleFatal(buf);
    return EXCEPTION_EXECUTE_HANDLER;
}
#else
void posixSignalHandler(int sig) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "POSIX signal %d", sig);
    handleFatal(buf);
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}
#endif

} // namespace

void CrashHandler::install(std::filesystem::path crashDir, Callback onCrash) {
    {
        std::scoped_lock lock(gMutex);
        gCrashDir = std::move(crashDir);
        gOnCrash = std::move(onCrash);
    }
    std::set_terminate(terminateHandler);
#if defined(_WIN32)
    SetUnhandledExceptionFilter(windowsExceptionFilter);
#else
    for (int sig : {SIGSEGV, SIGABRT, SIGFPE, SIGILL}) {
        struct sigaction sa{};
        sa.sa_handler = posixSignalHandler;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESETHAND;
        sigaction(sig, &sa, nullptr);
    }
#endif
}

std::filesystem::path CrashHandler::writeReport(std::string_view reason, const std::filesystem::path& overrideDir) {
    std::filesystem::path dir = overrideDir;
    if (dir.empty()) {
        std::scoped_lock lock(gMutex);
        dir = gCrashDir;
    }
    if (dir.empty()) return {};

    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) return {};

    const std::filesystem::path path = dir / ("crash_" + timestampString() + ".log");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return {};

    out << "Lumora Engine Crash Report\n";
    out << "==========================\n";
    out << "Version: " << version::kString << " (" << version::kChannel << ")\n";
#if defined(_WIN32)
    out << "Platform: Windows\n";
#elif defined(__APPLE__)
    out << "Platform: macOS\n";
#else
    out << "Platform: Linux\n";
#endif
    out << "Reason: " << reason << "\n\n";
    writeStackTrace(out);
    out.flush();
    return path;
}

std::filesystem::path CrashHandler::crashDirectory() {
    std::scoped_lock lock(gMutex);
    return gCrashDir;
}

} // namespace lumora
