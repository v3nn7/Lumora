#include "core/Profiler.hpp"

#include <algorithm>

namespace lumora::profiler {

namespace {
constexpr std::size_t kMaxRecentZones = 512;
} // namespace

CpuProfiler& CpuProfiler::instance() {
    static CpuProfiler profiler;
    return profiler;
}

void CpuProfiler::markFrame() {
    const std::uint64_t completed = frameIndex_.fetch_add(1, std::memory_order_relaxed);
    if (!enabled_.load(std::memory_order_relaxed)) return;

    const auto now = std::chrono::steady_clock::now();
    std::scoped_lock lock(mutex_);
    if (hasLastFrameTime_) {
        currentFrame_.frameMs = std::chrono::duration<double, std::milli>(now - lastFrameTime_).count();
    }
    currentFrame_.frameIndex = completed;
    lastFrameTime_ = now;
    hasLastFrameTime_ = true;
    lastCompletedFrame_ = std::move(currentFrame_);
    currentFrame_ = CpuFrameSummary{};
    currentFrame_.frameIndex = completed + 1;
}

void CpuProfiler::recordZone(std::string_view name, double durationMs) {
    if (!enabled_.load(std::memory_order_relaxed)) return;

    const std::uint64_t frame = frameIndex_.load(std::memory_order_relaxed);
    std::scoped_lock lock(mutex_);
    CpuZoneSample sample{std::string(name), durationMs, frame};
    currentFrame_.zones.push_back(sample);
    if (recentZones_.size() >= kMaxRecentZones) {
        recentZones_.erase(recentZones_.begin());
    }
    recentZones_.push_back(std::move(sample));
}

void CpuProfiler::recordPlot(std::string_view name, double value) {
    if (!enabled_.load(std::memory_order_relaxed)) return;

    std::scoped_lock lock(mutex_);
    for (auto& [k, v] : plots_) {
        if (k == name) {
            v = value;
            return;
        }
    }
    plots_.emplace_back(std::string(name), value);
}

CpuFrameSummary CpuProfiler::lastFrame() const {
    std::scoped_lock lock(mutex_);
    return lastCompletedFrame_;
}

std::vector<CpuZoneSample> CpuProfiler::recentZones(std::size_t maxCount) const {
    std::scoped_lock lock(mutex_);
    if (recentZones_.size() <= maxCount) return recentZones_;
    return std::vector<CpuZoneSample>(recentZones_.end() - static_cast<std::ptrdiff_t>(maxCount), recentZones_.end());
}

double CpuProfiler::lastPlotValue(std::string_view name) const {
    std::scoped_lock lock(mutex_);
    for (const auto& [k, v] : plots_) {
        if (k == name) return v;
    }
    return 0.0;
}

void CpuProfiler::reset() {
    std::scoped_lock lock(mutex_);
    frameIndex_.store(0, std::memory_order_relaxed);
    hasLastFrameTime_ = false;
    currentFrame_ = CpuFrameSummary{};
    lastCompletedFrame_ = CpuFrameSummary{};
    recentZones_.clear();
    plots_.clear();
}

} // namespace lumora::profiler
