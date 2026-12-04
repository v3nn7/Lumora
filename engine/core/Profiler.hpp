#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#if defined(LUMORA_TRACY_ENABLED) && LUMORA_TRACY_ENABLED
#include <tracy/Tracy.hpp>
#endif

namespace lumora::profiler {

struct CpuZoneSample {
    std::string name;
    double durationMs = 0.0;
    std::uint64_t frameIndex = 0;
};

struct CpuFrameSummary {
    std::uint64_t frameIndex = 0;
    double frameMs = 0.0;
    std::vector<CpuZoneSample> zones;
};

/// Lightweight always-available CPU profiler ring buffer (active when enabled at runtime;
/// near-zero overhead atomic check when disabled). Works alongside Tracy when compiled with
/// LUMORA_ENABLE_TRACY=ON.
class CpuProfiler {
public:
    static CpuProfiler& instance();

    void setEnabled(bool enabled) noexcept { enabled_.store(enabled, std::memory_order_relaxed); }
    [[nodiscard]] bool isEnabled() const noexcept { return enabled_.load(std::memory_order_relaxed); }

    void markFrame();
    void recordZone(std::string_view name, double durationMs);
    void recordPlot(std::string_view name, double value);

    [[nodiscard]] std::uint64_t frameCount() const noexcept {
        return frameIndex_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] CpuFrameSummary lastFrame() const;
    [[nodiscard]] std::vector<CpuZoneSample> recentZones(std::size_t maxCount = 64) const;
    [[nodiscard]] double lastPlotValue(std::string_view name) const;
    void reset();

    [[nodiscard]] static constexpr bool hasTracy() noexcept {
#if defined(LUMORA_TRACY_ENABLED) && LUMORA_TRACY_ENABLED
        return true;
#else
        return false;
#endif
    }

private:
    CpuProfiler() = default;

    std::atomic<bool> enabled_{false};
    std::atomic<std::uint64_t> frameIndex_{0};
    mutable std::mutex mutex_;
    std::chrono::steady_clock::time_point lastFrameTime_{};
    bool hasLastFrameTime_ = false;
    CpuFrameSummary currentFrame_{};
    CpuFrameSummary lastCompletedFrame_{};
    std::vector<CpuZoneSample> recentZones_;
    std::vector<std::pair<std::string, double>> plots_;
};

class ScopedCpuZone {
public:
    explicit ScopedCpuZone(const char* name) noexcept : name_(name) {
        if (CpuProfiler::instance().isEnabled()) {
            active_ = true;
            start_ = std::chrono::steady_clock::now();
        }
    }

    ~ScopedCpuZone() {
        if (active_) {
            const auto end = std::chrono::steady_clock::now();
            const double ms = std::chrono::duration<double, std::milli>(end - start_).count();
            CpuProfiler::instance().recordZone(name_, ms);
        }
    }

    ScopedCpuZone(const ScopedCpuZone&) = delete;
    ScopedCpuZone& operator=(const ScopedCpuZone&) = delete;

private:
    const char* name_;
    std::chrono::steady_clock::time_point start_{};
    bool active_ = false;
};

} // namespace lumora::profiler

#define LUMORA_PROFILER_CONCAT_IMPL(a, b) a##b
#define LUMORA_PROFILER_CONCAT(a, b) LUMORA_PROFILER_CONCAT_IMPL(a, b)

#if defined(LUMORA_TRACY_ENABLED) && LUMORA_TRACY_ENABLED
#define LUMORA_PROFILE_FRAME()                                                 \
    do {                                                                       \
        FrameMark;                                                             \
        ::lumora::profiler::CpuProfiler::instance().markFrame();               \
    } while (0)
#define LUMORA_PROFILE_FRAME_NAMED(name)                                       \
    do {                                                                       \
        FrameMarkNamed(name);                                                  \
        ::lumora::profiler::CpuProfiler::instance().markFrame();               \
    } while (0)
#define LUMORA_PROFILE_ZONE()                                                  \
    ZoneScoped;                                                                \
    ::lumora::profiler::ScopedCpuZone LUMORA_PROFILER_CONCAT(_lumora_zone_, __LINE__)(__func__)
#define LUMORA_PROFILE_ZONE_NAMED(name)                                        \
    ZoneScopedN(name);                                                         \
    ::lumora::profiler::ScopedCpuZone LUMORA_PROFILER_CONCAT(_lumora_zone_, __LINE__)(name)
#define LUMORA_PROFILE_ZONE_COLOR(name, color)                                 \
    ZoneScopedNC(name, color);                                                 \
    ::lumora::profiler::ScopedCpuZone LUMORA_PROFILER_CONCAT(_lumora_zone_, __LINE__)(name)
#define LUMORA_PROFILE_PLOT(name, value)                                       \
    do {                                                                       \
        TracyPlot(name, value);                                                \
        ::lumora::profiler::CpuProfiler::instance().recordPlot(name, static_cast<double>(value)); \
    } while (0)
#define LUMORA_PROFILE_ALLOC(ptr, size) TracyAlloc(ptr, size)
#define LUMORA_PROFILE_FREE(ptr) TracyFree(ptr)
#define LUMORA_PROFILE_THREAD(name) ::tracy::SetThreadName(name)
#else
#define LUMORA_PROFILE_FRAME()                                                 \
    ::lumora::profiler::CpuProfiler::instance().markFrame()
#define LUMORA_PROFILE_FRAME_NAMED(name)                                       \
    ::lumora::profiler::CpuProfiler::instance().markFrame()
#define LUMORA_PROFILE_ZONE()                                                  \
    ::lumora::profiler::ScopedCpuZone LUMORA_PROFILER_CONCAT(_lumora_zone_, __LINE__)(__func__)
#define LUMORA_PROFILE_ZONE_NAMED(name)                                        \
    ::lumora::profiler::ScopedCpuZone LUMORA_PROFILER_CONCAT(_lumora_zone_, __LINE__)(name)
#define LUMORA_PROFILE_ZONE_COLOR(name, color)                                 \
    ::lumora::profiler::ScopedCpuZone LUMORA_PROFILER_CONCAT(_lumora_zone_, __LINE__)(name)
#define LUMORA_PROFILE_PLOT(name, value)                                       \
    ::lumora::profiler::CpuProfiler::instance().recordPlot(name, static_cast<double>(value))
#define LUMORA_PROFILE_ALLOC(ptr, size) ((void)0)
#define LUMORA_PROFILE_FREE(ptr) ((void)0)
#define LUMORA_PROFILE_THREAD(name) ((void)0)
#endif
