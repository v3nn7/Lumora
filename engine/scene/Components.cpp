#include "scene/Components.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/euler_angles.hpp>

#include <algorithm>
#include <cstdlib>
#include <sstream>

namespace lumora {

glm::mat4 TransformComponent::localMatrix() const {
    if (rotationDeg.x == 0.0f && rotationDeg.y == 0.0f && rotationDeg.z == 0.0f) {
        glm::mat4 m(0.0f);
        m[0][0] = scale.x;
        m[1][1] = scale.y;
        m[2][2] = scale.z;
        m[3] = glm::vec4(position, 1.0f);
        return m;
    }
    const glm::vec3 r = glm::radians(rotationDeg);
    glm::mat4 m = glm::eulerAngleYXZ(r.y, r.x, r.z);
    m[0] *= scale.x;
    m[1] *= scale.y;
    m[2] *= scale.z;
    m[3] = glm::vec4(position, 1.0f);
    return m;
}

glm::vec4 SpriteAnimatorComponent::frameUvRect(std::int32_t frameIndex) const noexcept {
    const std::int32_t cols = std::max(columns, 1);
    const std::int32_t rws = std::max(rows, 1);
    const std::int32_t total = cols * rws;
    const std::int32_t clamped = std::clamp(frameIndex, 0, total - 1);
    const std::int32_t col = clamped % cols;
    const std::int32_t row = clamped / cols;
    const float du = 1.0f / static_cast<float>(cols);
    const float dv = 1.0f / static_cast<float>(rws);
    return {static_cast<float>(col) * du, static_cast<float>(row) * dv,
            static_cast<float>(col + 1) * du, static_cast<float>(row + 1) * dv};
}

std::vector<std::int32_t> TilemapComponent::decodeTiles() const {
    const std::size_t count = static_cast<std::size_t>(std::max(width, 0)) * static_cast<std::size_t>(std::max(height, 0));
    std::vector<std::int32_t> out(count, -1);
    if (tilesCsv.empty() || count == 0) return out;
    std::size_t idx = 0;
    const char* p = tilesCsv.c_str();
    while (*p != '\0' && idx < count) {
        char* end = nullptr;
        const long val = std::strtol(p, &end, 10);
        if (end == p) {
            ++p;
            continue;
        }
        out[idx++] = static_cast<std::int32_t>(val);
        p = end;
        if (*p == ',') ++p;
    }
    return out;
}

void TilemapComponent::encodeTiles(const std::vector<std::int32_t>& tiles) {
    std::ostringstream oss;
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        if (i > 0) oss << ',';
        oss << tiles[i];
    }
    tilesCsv = oss.str();
}

std::int32_t TilemapComponent::tileAt(std::int32_t x, std::int32_t y) const {
    if (x < 0 || y < 0 || x >= width || y >= height) return -1;
    const auto tiles = decodeTiles();
    return tiles[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
}

void TilemapComponent::setTile(std::int32_t x, std::int32_t y, std::int32_t tileId) {
    if (x < 0 || y < 0 || x >= width || y >= height) return;
    auto tiles = decodeTiles();
    tiles[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = tileId;
    encodeTiles(tiles);
}

std::int32_t TilemapComponent::autoTileMask(std::int32_t x, std::int32_t y) const {
    if (x < 0 || y < 0 || x >= width || y >= height) return -1;
    const auto tiles = decodeTiles();
    auto occupied = [&](std::int32_t cx, std::int32_t cy) {
        if (cx < 0 || cy < 0 || cx >= width || cy >= height) return false;
        return tiles[static_cast<std::size_t>(cy) * static_cast<std::size_t>(width) + static_cast<std::size_t>(cx)] >= 0;
    };
    if (!occupied(x, y)) return -1;
    std::int32_t mask = 0;
    if (occupied(x, y + 1)) mask |= 1;  // North (+Y)
    if (occupied(x + 1, y)) mask |= 2;  // East (+X)
    if (occupied(x, y - 1)) mask |= 4;  // South (-Y)
    if (occupied(x - 1, y)) mask |= 8;  // West (-X)
    return mask;
}

void TilemapComponent::applyAutoTiling() {
    if (width <= 0 || height <= 0) return;
    const auto src = decodeTiles();
    auto dst = src;
    auto occupied = [&](std::int32_t cx, std::int32_t cy) {
        if (cx < 0 || cy < 0 || cx >= width || cy >= height) return false;
        return src[static_cast<std::size_t>(cy) * static_cast<std::size_t>(width) + static_cast<std::size_t>(cx)] >= 0;
    };
    for (std::int32_t y = 0; y < height; ++y) {
        for (std::int32_t x = 0; x < width; ++x) {
            if (!occupied(x, y)) continue;
            std::int32_t mask = 0;
            if (occupied(x, y + 1)) mask |= 1;
            if (occupied(x + 1, y)) mask |= 2;
            if (occupied(x, y - 1)) mask |= 4;
            if (occupied(x - 1, y)) mask |= 8;
            dst[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = mask;
        }
    }
    encodeTiles(dst);
}

} // namespace lumora
