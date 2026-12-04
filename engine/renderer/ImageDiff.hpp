#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace lumora::render {

struct ImageDiffMetrics {
    bool dimensionsMatch = false;
    double mse = 0.0;
    double psnrDb = 0.0;
    double ssim = 0.0;
    double meanAbsDiff = 0.0;
    std::uint8_t maxChannelDiff = 0;
    double percentPixelsAboveThreshold = 0.0;
    std::size_t differingPixels = 0;
    std::size_t totalPixels = 0;
};

struct ImageDiffThresholds {
    double minPsnrDb = 35.0;
    double minSsim = 0.98;
    double maxPercentDiffering = 1.0;
    std::uint8_t pixelChannelTolerance = 2;
};

/// Compares two tightly packed RGBA8 images using MSE, PSNR, global luminance SSIM, and per-pixel
/// channel delta thresholds.
[[nodiscard]] ImageDiffMetrics compareRgba8(std::span<const std::uint8_t> actual, std::uint32_t actualW,
                                            std::uint32_t actualH, std::span<const std::uint8_t> expected,
                                            std::uint32_t expectedW, std::uint32_t expectedH,
                                            std::uint8_t channelTolerance = 2);

/// Returns true if `metrics` satisfies every threshold in `thresholds`.
[[nodiscard]] bool passesVisualThresholds(const ImageDiffMetrics& metrics,
                                          const ImageDiffThresholds& thresholds = {}) noexcept;

/// Builds an RGBA8 heatmap highlighting per-pixel differences (amplified by `gain`).
/// Returns an empty vector if dimensions do not match.
[[nodiscard]] std::vector<std::uint8_t> makeDiffHeatmapRgba8(std::span<const std::uint8_t> actual,
                                                             std::span<const std::uint8_t> expected,
                                                             std::uint32_t width, std::uint32_t height,
                                                             float gain = 8.0f);

} // namespace lumora::render
