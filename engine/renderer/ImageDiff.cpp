#include "renderer/ImageDiff.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace lumora::render {

namespace {

double luma(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept {
    return 0.2126 * static_cast<double>(r) + 0.7152 * static_cast<double>(g) + 0.0722 * static_cast<double>(b);
}

} // namespace

ImageDiffMetrics compareRgba8(std::span<const std::uint8_t> actual, std::uint32_t actualW, std::uint32_t actualH,
                              std::span<const std::uint8_t> expected, std::uint32_t expectedW,
                              std::uint32_t expectedH, std::uint8_t channelTolerance) {
    ImageDiffMetrics m;
    if (actualW == 0 || actualH == 0 || actualW != expectedW || actualH != expectedH) {
        return m;
    }
    const std::size_t pixels = static_cast<std::size_t>(actualW) * static_cast<std::size_t>(actualH);
    const std::size_t bytes = pixels * 4;
    if (actual.size() < bytes || expected.size() < bytes) {
        return m;
    }

    m.dimensionsMatch = true;
    m.totalPixels = pixels;

    double sumSq = 0.0;
    double sumAbs = 0.0;
    double meanX = 0.0;
    double meanY = 0.0;

    for (std::size_t p = 0; p < pixels; ++p) {
        const std::size_t i = p * 4;
        std::uint8_t pixelMax = 0;
        for (std::size_t c = 0; c < 4; ++c) {
            const int d = std::abs(static_cast<int>(actual[i + c]) - static_cast<int>(expected[i + c]));
            const auto du8 = static_cast<std::uint8_t>(d);
            pixelMax = std::max(pixelMax, du8);
            m.maxChannelDiff = std::max(m.maxChannelDiff, du8);
            sumAbs += static_cast<double>(d);
            sumSq += static_cast<double>(d) * static_cast<double>(d);
        }
        if (pixelMax > channelTolerance) ++m.differingPixels;
        meanX += luma(actual[i], actual[i + 1], actual[i + 2]);
        meanY += luma(expected[i], expected[i + 1], expected[i + 2]);
    }

    const double invPixels = 1.0 / static_cast<double>(pixels);
    meanX *= invPixels;
    meanY *= invPixels;

    double varX = 0.0;
    double varY = 0.0;
    double covXY = 0.0;
    for (std::size_t p = 0; p < pixels; ++p) {
        const std::size_t i = p * 4;
        const double dx = luma(actual[i], actual[i + 1], actual[i + 2]) - meanX;
        const double dy = luma(expected[i], expected[i + 1], expected[i + 2]) - meanY;
        varX += dx * dx;
        varY += dy * dy;
        covXY += dx * dy;
    }
    varX *= invPixels;
    varY *= invPixels;
    covXY *= invPixels;

    // Standard SSIM constants for 8-bit dynamic range L = 255.
    constexpr double c1 = (0.01 * 255.0) * (0.01 * 255.0);
    constexpr double c2 = (0.03 * 255.0) * (0.03 * 255.0);
    const double num = (2.0 * meanX * meanY + c1) * (2.0 * covXY + c2);
    const double den = (meanX * meanX + meanY * meanY + c1) * (varX + varY + c2);
    m.ssim = den > 0.0 ? std::clamp(num / den, -1.0, 1.0) : 1.0;

    m.mse = sumSq / static_cast<double>(bytes);
    m.meanAbsDiff = sumAbs / static_cast<double>(bytes);
    m.psnrDb = m.mse <= 1e-12 ? std::numeric_limits<double>::infinity()
                              : 10.0 * std::log10((255.0 * 255.0) / m.mse);
    m.percentPixelsAboveThreshold = 100.0 * static_cast<double>(m.differingPixels) * invPixels;
    return m;
}

bool passesVisualThresholds(const ImageDiffMetrics& metrics, const ImageDiffThresholds& thresholds) noexcept {
    if (!metrics.dimensionsMatch) return false;
    if (metrics.psnrDb < thresholds.minPsnrDb) return false;
    if (metrics.ssim < thresholds.minSsim) return false;
    if (metrics.percentPixelsAboveThreshold > thresholds.maxPercentDiffering) return false;
    return true;
}

std::vector<std::uint8_t> makeDiffHeatmapRgba8(std::span<const std::uint8_t> actual,
                                               std::span<const std::uint8_t> expected, std::uint32_t width,
                                               std::uint32_t height, float gain) {
    const std::size_t pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const std::size_t bytes = pixels * 4;
    if (bytes == 0 || actual.size() < bytes || expected.size() < bytes) return {};

    std::vector<std::uint8_t> out(bytes, 0);
    for (std::size_t p = 0; p < pixels; ++p) {
        const std::size_t i = p * 4;
        int maxD = 0;
        for (std::size_t c = 0; c < 4; ++c) {
            maxD = std::max(maxD, std::abs(static_cast<int>(actual[i + c]) - static_cast<int>(expected[i + c])));
        }
        const float scaled = std::clamp(static_cast<float>(maxD) * gain, 0.0f, 255.0f);
        out[i + 0] = static_cast<std::uint8_t>(scaled);
        out[i + 1] = static_cast<std::uint8_t>(std::max(0.0f, scaled - 128.0f) * 2.0f);
        out[i + 2] = 0;
        out[i + 3] = 255;
    }
    return out;
}

} // namespace lumora::render
