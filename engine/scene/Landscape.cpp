#include "scene/Landscape.hpp"

#include "assets/Image.hpp"
#include "core/FileSystem.hpp"
#include "core/Log.hpp"
#include "scene/Scene.hpp"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace lumora {

namespace {

std::uint64_t mix(std::uint64_t h, std::uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h * 0xFF51AFD7ED558CCDull;
}
std::uint64_t mixFloat(std::uint64_t h, float f) {
    std::uint32_t bits = 0;
    static_assert(sizeof(bits) == sizeof(f));
    std::memcpy(&bits, &f, sizeof(bits));
    return mix(h, bits);
}
std::uint64_t mixString(std::uint64_t h, const std::string& s) {
    return mix(h, std::hash<std::string>{}(s));
}
std::uint64_t mixMatrix(std::uint64_t h, const glm::mat4& m) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) h = mixFloat(h, m[c][r]);
    }
    return h;
}

/// Lattice value in [0, 1) for integer coordinates.
float lattice(int x, int z, std::uint32_t seed) {
    std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393u + static_cast<std::uint32_t>(z) * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return static_cast<float>(h & 0xFFFFFFu) / static_cast<float>(0x1000000);
}

float valueNoise(float x, float z, std::uint32_t seed) {
    const float fx = std::floor(x), fz = std::floor(z);
    const int ix = static_cast<int>(fx), iz = static_cast<int>(fz);
    float tx = x - fx, tz = z - fz;
    tx = tx * tx * tx * (tx * (tx * 6.0f - 15.0f) + 10.0f);  // quintic fade
    tz = tz * tz * tz * (tz * (tz * 6.0f - 15.0f) + 10.0f);
    const float a = lattice(ix, iz, seed), b = lattice(ix + 1, iz, seed);
    const float c = lattice(ix, iz + 1, seed), d = lattice(ix + 1, iz + 1, seed);
    return (a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * tz;
}

/// Fractal hills in [0, 1].
float hills(float x, float z, std::uint32_t seed) {
    float sum = 0.0f, amplitude = 1.0f, total = 0.0f, frequency = 1.0f;
    for (int octave = 0; octave < 5; ++octave) {
        sum += valueNoise(x * frequency, z * frequency, seed + static_cast<std::uint32_t>(octave) * 101u) * amplitude;
        total += amplitude;
        amplitude *= 0.45f;
        frequency *= 2.03f;
    }
    return sum / total;
}

struct SplitMix {
    std::uint64_t state;
    std::uint64_t next() {
        std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    float uniform() { return static_cast<float>(next() >> 40) / static_cast<float>(1ull << 24); }
};

float brushFalloff(float dist, float radius, float hardness) {
    if (dist >= radius || radius <= 1e-6f) return 0.0f;
    const float h = std::clamp(hardness, 0.0f, 0.99f);
    const float t = dist / radius;
    if (t <= h) return 1.0f;
    const float u = (t - h) / std::max(1.0f - h, 1e-5f);
    return 0.5f * (1.0f + std::cos(u * glm::pi<float>()));
}

struct LiveTerrainEntry {
    std::uint64_t revision = 0;
    std::shared_ptr<const TerrainData> data;
};

std::mutex gLiveMutex;
std::unordered_map<std::string, LiveTerrainEntry> gLiveTerrains;
std::atomic<std::uint64_t> gLandscapeRevision{1};

std::string liveKey(const std::filesystem::path& projectRoot, const std::string& rel) {
    std::error_code ec;
    const auto p = std::filesystem::weakly_canonical(projectRoot / rel, ec);
    return (ec ? (projectRoot / rel) : p).generic_string();
}

} // namespace

float TerrainData::heightAt(float x, float z) const {
    const float cell = size / static_cast<float>(resolution - 1);
    const float gx = std::clamp((x + size * 0.5f) / cell, 0.0f, static_cast<float>(resolution - 1));
    const float gz = std::clamp((z + size * 0.5f) / cell, 0.0f, static_cast<float>(resolution - 1));
    const int x0 = std::min(static_cast<int>(gx), resolution - 2), z0 = std::min(static_cast<int>(gz), resolution - 2);
    const float tx = gx - static_cast<float>(x0), tz = gz - static_cast<float>(z0);
    auto h = [&](int ix, int iz) { return heights[static_cast<std::size_t>(iz) * static_cast<std::size_t>(resolution) + static_cast<std::size_t>(ix)]; };
    const float top = h(x0, z0) + (h(x0 + 1, z0) - h(x0, z0)) * tx;
    const float bottom = h(x0, z0 + 1) + (h(x0 + 1, z0 + 1) - h(x0, z0 + 1)) * tx;
    return top + (bottom - top) * tz;
}

glm::vec3 TerrainData::normalAt(float x, float z) const {
    const float e = size / static_cast<float>(resolution - 1);
    const float dx = heightAt(x + e, z) - heightAt(x - e, z);
    const float dz = heightAt(x, z + e) - heightAt(x, z - e);
    return glm::normalize(glm::vec3(-dx, 2.0f * e, -dz));
}

glm::vec3 TerrainData::vertex(int ix, int iz) const {
    const float cell = size / static_cast<float>(resolution - 1);
    return {-size * 0.5f + cell * static_cast<float>(ix),
            heights[static_cast<std::size_t>(iz) * static_cast<std::size_t>(resolution) + static_cast<std::size_t>(ix)],
            -size * 0.5f + cell * static_cast<float>(iz)};
}

glm::vec2 TerrainData::uvAt(float x, float z) const {
    const float inv = 1.0f / std::max(size, 1e-5f);
    return {std::clamp((x + size * 0.5f) * inv, 0.0f, 1.0f),
            std::clamp((z + size * 0.5f) * inv, 0.0f, 1.0f)};
}

void setLiveTerrainData(const std::filesystem::path& projectRoot, const std::string& heightmapRel,
                        const TerrainData& data) {
    if (heightmapRel.empty()) return;
    const std::string k = liveKey(projectRoot, heightmapRel);
    auto copy = std::make_shared<TerrainData>(data);
    const std::uint64_t rev = gLandscapeRevision.fetch_add(1, std::memory_order_relaxed) + 1;
    std::scoped_lock lock(gLiveMutex);
    gLiveTerrains[k] = LiveTerrainEntry{rev, std::move(copy)};
}

void clearLiveTerrainData(const std::filesystem::path& projectRoot, const std::string& heightmapRel) {
    if (heightmapRel.empty()) return;
    const std::string k = liveKey(projectRoot, heightmapRel);
    std::scoped_lock lock(gLiveMutex);
    gLiveTerrains.erase(k);
    gLandscapeRevision.fetch_add(1, std::memory_order_relaxed);
}

void invalidateLandscapeCache() {
    gLandscapeRevision.fetch_add(1, std::memory_order_relaxed);
}

std::uint64_t terrainKey(const TerrainComponent& t, const std::filesystem::path& projectRoot) {
    std::uint64_t h = 0x7E77A1Full;
    h = mix(h, gLandscapeRevision.load(std::memory_order_relaxed));
    h = mixFloat(h, t.size);
    h = mixFloat(h, t.height);
    h = mix(h, static_cast<std::uint64_t>(t.resolution));
    h = mix(h, static_cast<std::uint64_t>(t.seed));
    h = mixFloat(h, t.hillSize);
    h = mixString(h, t.heightmap);
    if (!t.heightmap.empty()) {
        h = mixString(h, projectRoot.generic_string());
        {
            std::scoped_lock lock(gLiveMutex);
            if (auto it = gLiveTerrains.find(liveKey(projectRoot, t.heightmap)); it != gLiveTerrains.end()) {
                h = mix(h, it->second.revision ^ 0xA11CE01ull);
            }
        }
        std::uint64_t mtime = 0;
        {
            struct StatCache {
                std::chrono::steady_clock::time_point checked{};
                std::uint64_t mtime = 0;
            };
            static std::mutex sStatMutex;
            static std::unordered_map<std::string, StatCache> sStatCache;
            const std::string key = liveKey(projectRoot, t.heightmap);
            const auto now = std::chrono::steady_clock::now();
            std::scoped_lock lock(sStatMutex);
            auto& entry = sStatCache[key];
            if (entry.checked.time_since_epoch().count() == 0 || (now - entry.checked) >= std::chrono::milliseconds(500)) {
                entry.checked = now;
                std::error_code ec;
                const auto time = std::filesystem::last_write_time(projectRoot / t.heightmap, ec);
                entry.mtime = ec ? 0ull : static_cast<std::uint64_t>(time.time_since_epoch().count());
            }
            mtime = entry.mtime;
        }
        if (mtime != 0ull) h = mix(h, mtime);
    }
    return h;
}

std::shared_ptr<const TerrainData> terrainData(const TerrainComponent& t, const std::filesystem::path& projectRoot) {
    if (!t.heightmap.empty() && !projectRoot.empty()) {
        std::scoped_lock lock(gLiveMutex);
        if (auto it = gLiveTerrains.find(liveKey(projectRoot, t.heightmap)); it != gLiveTerrains.end() && it->second.data) {
            if (it->second.data->resolution == std::clamp(t.resolution, 2, 1025) &&
                std::abs(it->second.data->size - std::max(t.size, 0.01f)) < 1e-4f) {
                return it->second.data;
            }
        }
    }
    static std::mutex mutex;
    static std::unordered_map<std::uint64_t, std::shared_ptr<const TerrainData>> cache;
    const std::uint64_t key = terrainKey(t, projectRoot);
    {
        std::scoped_lock lock(mutex);
        if (auto it = cache.find(key); it != cache.end()) return it->second;
    }
    auto data = std::make_shared<TerrainData>();
    data->resolution = std::clamp(t.resolution, 2, 1025);
    data->size = std::max(t.size, 0.01f);
    const int n = data->resolution;
    data->heights.assign(static_cast<std::size_t>(n) * static_cast<std::size_t>(n), 0.0f);
    std::optional<ImageData> image;
    if (!t.heightmap.empty() && !projectRoot.empty()) {  // (without a project: hills until it is known)
        auto loaded = loadImageFile(projectRoot / t.heightmap);
        if (loaded && loaded->width > 0 && loaded->height > 0) {
            image = std::move(*loaded);
        } else {
            log::warn("Terrain", "could not read heightmap '{}': using generated hills", t.heightmap);
        }
    }
    for (int iz = 0; iz < n; ++iz) {
        for (int ix = 0; ix < n; ++ix) {
            const float u = static_cast<float>(ix) / static_cast<float>(n - 1);
            const float v = static_cast<float>(iz) / static_cast<float>(n - 1);
            float h = 0.0f;
            if (image) {
                // Bilinear over the red channel (image rows go along +Z).
                const float px = u * static_cast<float>(image->width - 1), py = v * static_cast<float>(image->height - 1);
                const auto x0 = static_cast<std::uint32_t>(px), y0 = static_cast<std::uint32_t>(py);
                const std::uint32_t x1 = std::min(x0 + 1, image->width - 1), y1 = std::min(y0 + 1, image->height - 1);
                auto r = [&](std::uint32_t x, std::uint32_t y) {
                    return static_cast<float>(image->rgba[(static_cast<std::size_t>(y) * image->width + x) * 4]) / 255.0f;
                };
                const float tx = px - static_cast<float>(x0), ty = py - static_cast<float>(y0);
                const float top = r(x0, y0) + (r(x1, y0) - r(x0, y0)) * tx;
                const float bottom = r(x0, y1) + (r(x1, y1) - r(x0, y1)) * tx;
                h = top + (bottom - top) * ty;
            } else {
                const float scale = 1.0f / std::max(t.hillSize, 0.01f);
                const float x = (u - 0.5f) * data->size * scale, z = (v - 0.5f) * data->size * scale;
                h = hills(x, z, static_cast<std::uint32_t>(t.seed));
            }
            data->heights[static_cast<std::size_t>(iz) * static_cast<std::size_t>(n) + static_cast<std::size_t>(ix)] = h * t.height;
        }
    }
    std::scoped_lock lock(mutex);
    if (cache.size() > 32) cache.clear();
    return cache.emplace(key, std::move(data)).first->second;
}

Result<> saveTerrainHeightmap(const TerrainData& data, float maxHeight, const std::filesystem::path& file) {
    if (data.resolution < 2 || data.heights.size() != static_cast<std::size_t>(data.resolution) * static_cast<std::size_t>(data.resolution)) {
        return makeError("invalid TerrainData dimensions");
    }
    const float invMax = maxHeight > 1e-5f ? 1.0f / maxHeight : 0.0f;
    ImageData img;
    img.width = static_cast<std::uint32_t>(data.resolution);
    img.height = static_cast<std::uint32_t>(data.resolution);
    img.rgba.resize(static_cast<std::size_t>(img.width) * img.height * 4);
    for (std::size_t i = 0; i < data.heights.size(); ++i) {
        const float norm = std::clamp(data.heights[i] * invMax, 0.0f, 1.0f);
        const auto byte = static_cast<std::uint8_t>(std::lround(norm * 255.0f));
        img.rgba[i * 4 + 0] = byte;
        img.rgba[i * 4 + 1] = byte;
        img.rgba[i * 4 + 2] = byte;
        img.rgba[i * 4 + 3] = 255;
    }
    auto res = savePngFile(file, img);
    if (res) invalidateLandscapeCache();
    return res;
}

bool applyTerrainSculpt(TerrainData& data, float localX, float localZ, const TerrainBrush& brush, float dt) {
    const int n = data.resolution;
    if (n < 2 || data.heights.size() != static_cast<std::size_t>(n) * static_cast<std::size_t>(n)) return false;
    const float radius = std::max(brush.radius, 0.05f);
    const float cell = data.size / static_cast<float>(n - 1);
    const float half = data.size * 0.5f;
    const int xMin = std::max(0, static_cast<int>(std::floor((localX - radius + half) / cell)));
    const int xMax = std::min(n - 1, static_cast<int>(std::ceil((localX + radius + half) / cell)));
    const int zMin = std::max(0, static_cast<int>(std::floor((localZ - radius + half) / cell)));
    const int zMax = std::min(n - 1, static_cast<int>(std::ceil((localZ + radius + half) / cell)));
    if (xMin > xMax || zMin > zMax) return false;

    std::vector<float> source;
    if (brush.op == TerrainSculptOp::Smooth) source = data.heights;

    bool changed = false;
    const float step = std::max(dt, 1e-4f);
    for (int iz = zMin; iz <= zMax; ++iz) {
        const float vz = -half + cell * static_cast<float>(iz);
        for (int ix = xMin; ix <= xMax; ++ix) {
            const float vx = -half + cell * static_cast<float>(ix);
            const float dist = std::hypot(vx - localX, vz - localZ);
            const float w = brushFalloff(dist, radius, brush.hardness);
            if (w <= 0.0f) continue;

            float& h = data.heights[static_cast<std::size_t>(iz) * static_cast<std::size_t>(n) + static_cast<std::size_t>(ix)];
            const float before = h;
            switch (brush.op) {
                case TerrainSculptOp::Raise:
                    h += brush.strength * w * step;
                    break;
                case TerrainSculptOp::Lower:
                    h -= brush.strength * w * step;
                    break;
                case TerrainSculptOp::Smooth: {
                    float sum = 0.0f;
                    int cnt = 0;
                    for (int dz = -1; dz <= 1; ++dz) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            const int nx = std::clamp(ix + dx, 0, n - 1);
                            const int nz = std::clamp(iz + dz, 0, n - 1);
                            sum += source[static_cast<std::size_t>(nz) * static_cast<std::size_t>(n) + static_cast<std::size_t>(nx)];
                            ++cnt;
                        }
                    }
                    const float avg = sum / static_cast<float>(cnt);
                    const float alpha = std::clamp(brush.strength * 0.25f * w * step * 6.0f, 0.0f, 1.0f);
                    h = h + (avg - h) * alpha;
                    break;
                }
                case TerrainSculptOp::Flatten: {
                    const float alpha = std::clamp(brush.strength * 0.25f * w * step * 6.0f, 0.0f, 1.0f);
                    h = h + (brush.targetHeight - h) * alpha;
                    break;
                }
                case TerrainSculptOp::SetHeight:
                    h = h + (brush.targetHeight - h) * w;
                    break;
                case TerrainSculptOp::Noise: {
                    const float nVal = hills(vx * brush.noiseScale, vz * brush.noiseScale, brush.seed) * 2.0f - 1.0f;
                    h += nVal * brush.strength * w * step;
                    break;
                }
            }
            if (brush.maxHeight > 0.0f) h = std::clamp(h, 0.0f, brush.maxHeight);
            if (std::abs(h - before) > 1e-6f) changed = true;
        }
    }
    return changed;
}

TerrainSplatData loadTerrainSplat(const std::filesystem::path& file, int fallbackSize) {
    if (!file.empty()) {
        if (auto img = loadImageFile(file); img && img->width > 0 && img->height > 0) {
            TerrainSplatData splat;
            splat.width = static_cast<int>(img->width);
            splat.height = static_cast<int>(img->height);
            splat.rgba = std::move(img->rgba);
            return splat;
        }
    }
    TerrainSplatData splat;
    splat.width = std::clamp(fallbackSize, 16, 2048);
    splat.height = splat.width;
    splat.rgba.resize(static_cast<std::size_t>(splat.width) * static_cast<std::size_t>(splat.height) * 4, 0);
    for (std::size_t i = 0; i < splat.rgba.size(); i += 4) splat.rgba[i] = 255;  // 100% Grass
    return splat;
}

TerrainSplatData generateAutoTerrainSplat(const TerrainData& data, float maxHeight, int resolution) {
    TerrainSplatData splat;
    splat.width = std::clamp(resolution, 16, 2048);
    splat.height = splat.width;
    splat.rgba.resize(static_cast<std::size_t>(splat.width) * static_cast<std::size_t>(splat.height) * 4, 0);
    const float invMax = maxHeight > 1e-5f ? 1.0f / maxHeight : 0.0f;
    for (int py = 0; py < splat.height; ++py) {
        const float v = static_cast<float>(py) / static_cast<float>(splat.height - 1);
        const float z = (v - 0.5f) * data.size;
        for (int px = 0; px < splat.width; ++px) {
            const float u = static_cast<float>(px) / static_cast<float>(splat.width - 1);
            const float x = (u - 0.5f) * data.size;
            const float hNorm = std::clamp(data.heightAt(x, z) * invMax, 0.0f, 1.0f);
            const glm::vec3 n = data.normalAt(x, z);
            const float slope = 1.0f - std::clamp(n.y, 0.0f, 1.0f);

            float wRock = std::clamp((slope - 0.18f) / 0.18f, 0.0f, 1.0f);
            float wSnow = std::clamp((hNorm - 0.72f) / 0.15f, 0.0f, 1.0f) * (1.0f - wRock * 0.7f);
            float wSand = std::clamp((0.20f - hNorm) / 0.12f, 0.0f, 1.0f) * (1.0f - wRock);
            float wGrass = std::max(0.0f, 1.0f - wRock - wSnow - wSand);
            const float sum = std::max(wGrass + wRock + wSand + wSnow, 1e-5f);

            const std::size_t idx = (static_cast<std::size_t>(py) * static_cast<std::size_t>(splat.width) +
                                     static_cast<std::size_t>(px)) * 4;
            splat.rgba[idx + 0] = static_cast<std::uint8_t>(std::lround((wGrass / sum) * 255.0f));
            splat.rgba[idx + 1] = static_cast<std::uint8_t>(std::lround((wRock / sum) * 255.0f));
            splat.rgba[idx + 2] = static_cast<std::uint8_t>(std::lround((wSand / sum) * 255.0f));
            splat.rgba[idx + 3] = static_cast<std::uint8_t>(std::lround((wSnow / sum) * 255.0f));
        }
    }
    return splat;
}

bool applyTerrainSplat(TerrainSplatData& splat, float u, float v, int layer, float radiusNorm, float strength,
                       float hardness) {
    if (splat.width < 2 || splat.height < 2 || layer < 0 || layer > 3) return false;
    if (splat.rgba.size() != static_cast<std::size_t>(splat.width) * static_cast<std::size_t>(splat.height) * 4) return false;
    const float r = std::max(radiusNorm, 1e-4f);
    const int xMin = std::max(0, static_cast<int>(std::floor((u - r) * static_cast<float>(splat.width - 1))));
    const int xMax = std::min(splat.width - 1, static_cast<int>(std::ceil((u + r) * static_cast<float>(splat.width - 1))));
    const int yMin = std::max(0, static_cast<int>(std::floor((v - r) * static_cast<float>(splat.height - 1))));
    const int yMax = std::min(splat.height - 1, static_cast<int>(std::ceil((v + r) * static_cast<float>(splat.height - 1))));
    if (xMin > xMax || yMin > yMax) return false;

    bool changed = false;
    const float s = std::clamp(strength, 0.01f, 1.0f);
    for (int py = yMin; py <= yMax; ++py) {
        const float pv = static_cast<float>(py) / static_cast<float>(splat.height - 1);
        for (int px = xMin; px <= xMax; ++px) {
            const float pu = static_cast<float>(px) / static_cast<float>(splat.width - 1);
            const float dist = std::hypot(pu - u, pv - v);
            const float w = brushFalloff(dist, r, hardness) * s;
            if (w <= 0.0f) continue;

            const std::size_t idx = (static_cast<std::size_t>(py) * static_cast<std::size_t>(splat.width) +
                                     static_cast<std::size_t>(px)) * 4;
            float c[4] = {splat.rgba[idx + 0] / 255.0f, splat.rgba[idx + 1] / 255.0f,
                          splat.rgba[idx + 2] / 255.0f, splat.rgba[idx + 3] / 255.0f};
            for (int k = 0; k < 4; ++k) {
                const float target = (k == layer) ? 1.0f : 0.0f;
                c[k] = c[k] + (target - c[k]) * w;
            }
            const float sum = std::max(c[0] + c[1] + c[2] + c[3], 1e-5f);
            for (int k = 0; k < 4; ++k) {
                const auto b = static_cast<std::uint8_t>(std::lround(std::clamp(c[k] / sum, 0.0f, 1.0f) * 255.0f));
                if (b != splat.rgba[idx + static_cast<std::size_t>(k)]) {
                    splat.rgba[idx + static_cast<std::size_t>(k)] = b;
                    changed = true;
                }
            }
        }
    }
    return changed;
}

Result<> saveTerrainSplat(const TerrainSplatData& splat, const std::filesystem::path& file) {
    ImageData img;
    img.width = static_cast<std::uint32_t>(splat.width);
    img.height = static_cast<std::uint32_t>(splat.height);
    img.rgba = splat.rgba;
    auto res = savePngFile(file, img);
    if (res) invalidateLandscapeCache();
    return res;
}

MeshData buildTerrainMesh(const TerrainData& data, float textureTiling) {
    MeshData mesh;
    const int n = data.resolution;
    const float tiling = std::max(textureTiling, 1e-3f);
    const float invN = 1.0f / static_cast<float>(std::max(n - 1, 1));
    mesh.vertices.reserve(static_cast<std::size_t>(n) * static_cast<std::size_t>(n));
    for (int iz = 0; iz < n; ++iz) {
        for (int ix = 0; ix < n; ++ix) {
            Vertex v;
            v.position = data.vertex(ix, iz);
            v.normal = data.normalAt(v.position.x, v.position.z);
            v.uv = glm::vec2(v.position.x, v.position.z) / tiling;
            v.uv1 = glm::vec2(static_cast<float>(ix) * invN, static_cast<float>(iz) * invN);
            mesh.vertices.push_back(v);
        }
    }
    mesh.indices.reserve(static_cast<std::size_t>(n - 1) * static_cast<std::size_t>(n - 1) * 6);
    for (int iz = 0; iz + 1 < n; ++iz) {
        for (int ix = 0; ix + 1 < n; ++ix) {
            const auto v00 = static_cast<std::uint32_t>(iz * n + ix), v10 = v00 + 1;
            const auto v01 = v00 + static_cast<std::uint32_t>(n), v11 = v01 + 1;
            mesh.indices.insert(mesh.indices.end(), {v00, v01, v10, v10, v01, v11});
        }
    }
    generateTangents(mesh);
    mesh.bounds = computeBounds(mesh.vertices);
    return mesh;
}

void terrainTriangles(const TerrainData& data, const glm::mat4& world, std::vector<glm::vec3>& vertices,
                      std::vector<std::uint32_t>& indices) {
    const int n = data.resolution;
    const auto first = static_cast<std::uint32_t>(vertices.size());
    for (int iz = 0; iz < n; ++iz) {
        for (int ix = 0; ix < n; ++ix) vertices.emplace_back(world * glm::vec4(data.vertex(ix, iz), 1.0f));
    }
    for (int iz = 0; iz + 1 < n; ++iz) {
        for (int ix = 0; ix + 1 < n; ++ix) {
            const auto v00 = first + static_cast<std::uint32_t>(iz * n + ix), v10 = v00 + 1;
            const auto v01 = v00 + static_cast<std::uint32_t>(n), v11 = v01 + 1;
            indices.insert(indices.end(), {v00, v01, v10, v10, v01, v11});
        }
    }
}

std::optional<GroundHit> terrainGroundAt(const Scene& scene, float x, float z, const std::filesystem::path& projectRoot) {
    std::optional<GroundHit> best;
    for (auto [e, terrain] : scene.registry().view<TerrainComponent>().each()) {
        const glm::mat4 world = scene.worldMatrix(e);
        const glm::mat4 inverse = glm::inverse(world);
        // The point on the terrain's plane (local y = 0) below (x, z).
        const glm::vec3 local(inverse * glm::vec4(x, world[3].y, z, 1.0f));
        const float half = std::max(terrain.size, 0.01f) * 0.5f;
        if (std::abs(local.x) > half || std::abs(local.z) > half) continue;
        const auto data = terrainData(terrain, projectRoot);
        const glm::vec3 surface(world * glm::vec4(local.x, data->heightAt(local.x, local.z), local.z, 1.0f));
        const glm::vec3 normal = glm::normalize(glm::mat3(glm::transpose(inverse)) * data->normalAt(local.x, local.z));
        if (!best || surface.y > best->height) best = GroundHit{surface.y, normal};
    }
    return best;
}

std::optional<TerrainRayHit> raycastTerrain(const Scene& scene, const glm::vec3& origin, const glm::vec3& direction,
                                            const std::filesystem::path& projectRoot, float maxDistance) {
    const float dirLen = glm::length(direction);
    if (dirLen < 1e-6f || maxDistance <= 0.0f) return std::nullopt;
    const glm::vec3 dir = direction / dirLen;

    std::optional<TerrainRayHit> best;
    for (auto [e, terrain] : scene.registry().view<TerrainComponent>().each()) {
        const glm::mat4 world = scene.worldMatrix(e);
        const glm::mat4 inv = glm::inverse(world);
        const glm::vec3 ro = glm::vec3(inv * glm::vec4(origin, 1.0f));
        const glm::vec3 rd = glm::vec3(inv * glm::vec4(dir, 0.0f));
        const auto data = terrainData(terrain, projectRoot);
        const float half = data->size * 0.5f;
        const float minY = -1.0f;
        const float maxY = std::max(terrain.height, 1.0f) + 5.0f;

        // Slab intersection with local terrain AABB [-half, half] x [minY, maxY] x [-half, half].
        float tMin = 0.0f;
        float tMax = maxDistance;
        const glm::vec3 bMin(-half, minY, -half);
        const glm::vec3 bMax(half, maxY, half);
        bool hitBox = true;
        for (int a = 0; a < 3; ++a) {
            if (std::abs(rd[a]) < 1e-7f) {
                if (ro[a] < bMin[a] || ro[a] > bMax[a]) {
                    hitBox = false;
                    break;
                }
            } else {
                float t0 = (bMin[a] - ro[a]) / rd[a];
                float t1 = (bMax[a] - ro[a]) / rd[a];
                if (t0 > t1) std::swap(t0, t1);
                tMin = std::max(tMin, t0);
                tMax = std::min(tMax, t1);
                if (tMin > tMax) {
                    hitBox = false;
                    break;
                }
            }
        }
        if (!hitBox) continue;

        const float cell = data->size / static_cast<float>(std::max(data->resolution - 1, 1));
        const float step = std::clamp(cell * 0.45f, 0.15f, 2.5f);
        float prevT = tMin;
        glm::vec3 prevP = ro + rd * prevT;
        float prevDiff = prevP.y - data->heightAt(prevP.x, prevP.z);

        for (float t = tMin + step; t <= tMax + step; t += step) {
            const float ct = std::min(t, tMax);
            const glm::vec3 p = ro + rd * ct;
            const float diff = p.y - data->heightAt(p.x, p.z);
            if (diff <= 0.0f && prevDiff >= 0.0f) {
                // Binary refine crossing.
                float lo = prevT, hi = ct;
                for (int iter = 0; iter < 12; ++iter) {
                    const float mid = 0.5f * (lo + hi);
                    const glm::vec3 mp = ro + rd * mid;
                    if (mp.y - data->heightAt(mp.x, mp.z) > 0.0f) lo = mid;
                    else hi = mid;
                }
                const float hitT = 0.5f * (lo + hi);
                glm::vec3 lp = ro + rd * hitT;
                lp.y = data->heightAt(lp.x, lp.z);
                if (std::abs(lp.x) <= half + 1e-3f && std::abs(lp.z) <= half + 1e-3f) {
                    const glm::vec3 wp = glm::vec3(world * glm::vec4(lp, 1.0f));
                    const float worldDist = glm::length(wp - origin);
                    if (!best || worldDist < best->distance) {
                        const glm::vec3 wn = glm::normalize(glm::mat3(glm::transpose(inv)) * data->normalAt(lp.x, lp.z));
                        best = TerrainRayHit{e, wp, lp, wn, worldDist};
                    }
                }
                break;
            }
            prevT = ct;
            prevDiff = diff;
            if (ct >= tMax) break;
        }
    }
    return best;
}

std::vector<PaintedFoliageInstance> loadPaintedFoliage(const std::filesystem::path& file) {
    std::vector<PaintedFoliageInstance> out;
    if (file.empty()) return out;
    auto text = fs::readTextFile(file);
    if (!text) return out;
    const auto doc = nlohmann::json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return out;
    const auto it = doc.find("instances");
    if (it == doc.end() || !it->is_array()) return out;
    out.reserve(it->size());
    for (const auto& entry : *it) {
        if (!entry.is_array() || entry.size() < 5) continue;
        PaintedFoliageInstance inst;
        inst.position = {entry[0].get<float>(), entry[1].get<float>(), entry[2].get<float>()};
        inst.yaw = entry[3].get<float>();
        inst.scale = entry[4].get<float>();
        out.push_back(inst);
    }
    return out;
}

Result<> savePaintedFoliage(const std::filesystem::path& file, const std::vector<PaintedFoliageInstance>& instances) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& inst : instances) {
        arr.push_back({inst.position.x, inst.position.y, inst.position.z, inst.yaw, inst.scale});
    }
    const nlohmann::json doc{{"version", 1}, {"instances", std::move(arr)}};
    if (file.has_parent_path()) {
        if (std::error_code ec; !std::filesystem::create_directories(file.parent_path(), ec) && ec) {
            return makeError("{}: {}", file.parent_path().string(), ec.message());
        }
    }
    auto res = fs::writeTextFileAtomic(file, doc.dump());
    if (res) invalidateLandscapeCache();
    return res;
}

int paintFoliageBrush(std::vector<PaintedFoliageInstance>& instances, const Scene& scene, const glm::vec3& centerWorld,
                      const FoliageBrush& brush, const std::filesystem::path& projectRoot) {
    const float radius = std::max(brush.radius, 0.1f);
    const float minSpacingSq = std::max(brush.minSpacing, 0.05f) * std::max(brush.minSpacing, 0.05f);
    const float cosMaxSlope = std::cos(glm::radians(std::clamp(brush.maxSlopeDeg, 0.0f, 90.0f)));
    const float lo = std::min(brush.minScale, brush.maxScale);
    const float hi = std::max(brush.minScale, brush.maxScale);
    const bool hasTerrain = brush.snapToTerrain && !scene.registry().view<TerrainComponent>().empty();
    SplitMix rng{static_cast<std::uint64_t>(brush.seed) * 0x2545F4914F6CDD1Dull ^
                 static_cast<std::uint64_t>(instances.size() + 1) * 0x9E3779B97F4A7C15ull};

    int added = 0;
    const int attempts = std::clamp(brush.density, 1, 512);
    for (int i = 0; i < attempts; ++i) {
        const float angle = rng.uniform() * glm::two_pi<float>();
        const float r = std::sqrt(rng.uniform()) * radius;
        const float x = centerWorld.x + std::cos(angle) * r;
        const float z = centerWorld.z + std::sin(angle) * r;
        float y = centerWorld.y;
        if (hasTerrain) {
            const auto hit = terrainGroundAt(scene, x, z, projectRoot);
            if (!hit || hit->normal.y < cosMaxSlope) continue;
            y = hit->height;
        }
        bool tooClose = false;
        for (const auto& existing : instances) {
            const float dx = existing.position.x - x;
            const float dz = existing.position.z - z;
            if (dx * dx + dz * dz < minSpacingSq) {
                tooClose = true;
                break;
            }
        }
        if (tooClose) continue;
        PaintedFoliageInstance inst;
        inst.position = {x, y, z};
        inst.yaw = brush.randomRotation ? rng.uniform() * glm::two_pi<float>() : 0.0f;
        inst.scale = lo + (hi - lo) * rng.uniform();
        instances.push_back(inst);
        ++added;
    }
    return added;
}

int eraseFoliageBrush(std::vector<PaintedFoliageInstance>& instances, const glm::vec3& centerWorld, float radius) {
    const float rSq = std::max(radius, 0.05f) * std::max(radius, 0.05f);
    const auto removed = std::erase_if(instances, [&](const PaintedFoliageInstance& inst) {
        const float dx = inst.position.x - centerWorld.x;
        const float dz = inst.position.z - centerWorld.z;
        return dx * dx + dz * dz <= rSq;
    });
    return static_cast<int>(removed);
}

std::uint64_t foliageKey(const Scene& scene, entt::entity entity, const std::filesystem::path& projectRoot) {
    const auto& f = scene.registry().get<FoliageComponent>(entity);
    std::uint64_t h = 0xF01A6Eull;
    h = mix(h, gLandscapeRevision.load(std::memory_order_relaxed));
    h = mix(h, static_cast<std::uint64_t>(f.count));
    h = mixFloat(h, f.radius);
    h = mix(h, static_cast<std::uint64_t>(f.seed));
    h = mixFloat(h, f.minScale);
    h = mixFloat(h, f.maxScale);
    h = mix(h, (f.randomRotation ? 1u : 0u) | (f.onTerrain ? 2u : 0u));
    h = mixFloat(h, f.maxSlope);
    h = mixString(h, f.paintedFile);
    if (!f.paintedFile.empty() && !projectRoot.empty()) {
        std::error_code ec;
        const auto time = std::filesystem::last_write_time(projectRoot / f.paintedFile, ec);
        if (!ec) h = mix(h, static_cast<std::uint64_t>(time.time_since_epoch().count()));
    }
    h = mixMatrix(h, scene.worldMatrix(entity));
    if (f.onTerrain) {
        for (auto [e, terrain] : scene.registry().view<TerrainComponent>().each()) {
            h = mix(h, terrainKey(terrain, projectRoot));
            h = mixMatrix(h, scene.worldMatrix(e));
        }
    }
    return h;
}

std::vector<glm::mat4> foliageInstances(const Scene& scene, entt::entity entity, const std::filesystem::path& projectRoot) {
    const auto& f = scene.registry().get<FoliageComponent>(entity);
    const glm::vec3 centre(scene.worldMatrix(entity)[3]);
    const float cosMaxSlope = std::cos(glm::radians(std::clamp(f.maxSlope, 0.0f, 90.0f)));
    const bool anyTerrain = f.onTerrain && !scene.registry().view<TerrainComponent>().empty();
    SplitMix rng{static_cast<std::uint64_t>(f.seed) * 0x2545F4914F6CDD1Dull + 1};
    std::vector<glm::mat4> out;
    const int count = std::clamp(f.count, 0, 200000);
    out.reserve(static_cast<std::size_t>(count));
    const float lo = std::min(f.minScale, f.maxScale), hi = std::max(f.minScale, f.maxScale);
    for (int i = 0; i < count; ++i) {
        // Always draw the same numbers per copy, so changing one setting does not reshuffle all.
        const float x = centre.x + (rng.uniform() * 2.0f - 1.0f) * f.radius;
        const float z = centre.z + (rng.uniform() * 2.0f - 1.0f) * f.radius;
        const float yaw = rng.uniform() * glm::two_pi<float>();
        const float scale = lo + (hi - lo) * rng.uniform();
        float y = centre.y;
        if (anyTerrain) {
            const auto ground = terrainGroundAt(scene, x, z, projectRoot);
            if (ground) {
                if (ground->normal.y < cosMaxSlope) continue;  // too steep
                y = ground->height;
            }
        }
        glm::mat4 m = glm::translate(glm::mat4(1.0f), glm::vec3(x, y, z));
        if (f.randomRotation) m = glm::rotate(m, yaw, glm::vec3(0.0f, 1.0f, 0.0f));
        out.push_back(glm::scale(m, glm::vec3(scale)));
    }
    if (!f.paintedFile.empty() && !projectRoot.empty()) {
        for (const PaintedFoliageInstance& inst : loadPaintedFoliage(projectRoot / f.paintedFile)) {
            float y = inst.position.y;
            if (anyTerrain) {
                if (const auto ground = terrainGroundAt(scene, inst.position.x, inst.position.z, projectRoot)) {
                    y = ground->height;
                }
            }
            glm::mat4 m = glm::translate(glm::mat4(1.0f), glm::vec3(inst.position.x, y, inst.position.z));
            if (inst.yaw != 0.0f) m = glm::rotate(m, inst.yaw, glm::vec3(0.0f, 1.0f, 0.0f));
            out.push_back(glm::scale(m, glm::vec3(std::max(inst.scale, 0.01f))));
        }
    }
    return out;
}

MeshData buildWaterGrid(int cells) {
    MeshData mesh;
    const int n = std::clamp(cells, 1, 1024) + 1;
    for (int iz = 0; iz < n; ++iz) {
        for (int ix = 0; ix < n; ++ix) {
            Vertex v;
            v.position = {static_cast<float>(ix) / static_cast<float>(n - 1) - 0.5f, 0.0f,
                          static_cast<float>(iz) / static_cast<float>(n - 1) - 0.5f};
            v.uv = {v.position.x + 0.5f, v.position.z + 0.5f};
            mesh.vertices.push_back(v);
        }
    }
    for (int iz = 0; iz + 1 < n; ++iz) {
        for (int ix = 0; ix + 1 < n; ++ix) {
            const auto v00 = static_cast<std::uint32_t>(iz * n + ix), v10 = v00 + 1;
            const auto v01 = v00 + static_cast<std::uint32_t>(n), v11 = v01 + 1;
            mesh.indices.insert(mesh.indices.end(), {v00, v01, v10, v10, v01, v11});
        }
    }
    generateTangents(mesh);
    mesh.bounds = computeBounds(mesh.vertices);
    return mesh;
}

} // namespace lumora
