#pragma once

#include "assets/Image.hpp"
#include "assets/MeshData.hpp"
#include "core/Error.hpp"

#include <entt/entity/entity.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lumora {

class Scene;
struct TerrainComponent;
struct FoliageComponent;

/// Heights of a terrain on a square grid centred on its entity (local metres).
struct TerrainData {
    int resolution = 2;
    float size = 1.0f;
    std::vector<float> heights;  // resolution x resolution, rows along +Z

    /// Bilinear height at a local position (clamped to the edges).
    [[nodiscard]] float heightAt(float x, float z) const;
    [[nodiscard]] glm::vec3 normalAt(float x, float z) const;
    [[nodiscard]] glm::vec3 vertex(int ix, int iz) const;
    /// Normalized [0, 1] terrain UV for a local (x, z) point.
    [[nodiscard]] glm::vec2 uvAt(float x, float z) const;
};

/// Changes whenever anything that shapes the terrain changes (fields, heightmap file time, live edits).
[[nodiscard]] std::uint64_t terrainKey(const TerrainComponent& terrain, const std::filesystem::path& projectRoot);
/// The terrain's heights: its heightmap (project-relative image, red channel), live editor buffer,
/// or generated hills. Shared and cached: the renderer, physics and navigation get the same data.
[[nodiscard]] std::shared_ptr<const TerrainData> terrainData(const TerrainComponent& terrain,
                                                             const std::filesystem::path& projectRoot);
/// Publishes an in-memory sculpted terrain buffer for immediate 60fps preview while dragging a brush.
void setLiveTerrainData(const std::filesystem::path& projectRoot, const std::string& heightmapRel,
                        const TerrainData& data);
/// Clears a live in-memory terrain buffer (e.g. after saving to disk or switching scenes).
void clearLiveTerrainData(const std::filesystem::path& projectRoot, const std::string& heightmapRel);
/// Forces terrain and foliage caches to refresh on next query (bumps revision counter).
void invalidateLandscapeCache();

/// Writes a TerrainData heightfield to a grayscale RGBA PNG (normalized by maxHeight).
[[nodiscard]] Result<> saveTerrainHeightmap(const TerrainData& data, float maxHeight, const std::filesystem::path& file);

/// Sculpting operations supported by the interactive terrain brush.
enum class TerrainSculptOp { Raise, Lower, Smooth, Flatten, Noise, SetHeight };

struct TerrainBrush {
    TerrainSculptOp op = TerrainSculptOp::Raise;
    float radius = 12.0f;       // metres
    float strength = 4.0f;      // metres/sec (or 0..1 blend for Smooth/Flatten)
    float hardness = 0.35f;     // 0 = soft cosine falloff, 1 = flat plateau inside radius
    float targetHeight = 0.0f;  // local metres (Flatten / SetHeight)
    float maxHeight = 25.0f;    // clamp ceiling (0..maxHeight)
    float noiseScale = 0.15f;   // spatial frequency for Noise op
    std::uint32_t seed = 1;
};

/// Applies one terrain sculpt dab centred at local (localX, localZ). Returns true if any vertex moved.
bool applyTerrainSculpt(TerrainData& data, float localX, float localZ, const TerrainBrush& brush, float dt);

/// 4-layer terrain splatmap (RGBA8: R = Grass, G = Rock, B = Sand, A = Snow).
struct TerrainSplatData {
    int width = 256;
    int height = 256;
    std::vector<std::uint8_t> rgba;  // width * height * 4
};

/// Loads an existing splatmap PNG or returns a default grass-filled splatmap on error.
[[nodiscard]] TerrainSplatData loadTerrainSplat(const std::filesystem::path& file, int fallbackSize = 256);
/// Generates a natural 4-layer splatmap from terrain slope & altitude (grass, rock on slopes, sand low, snow high).
[[nodiscard]] TerrainSplatData generateAutoTerrainSplat(const TerrainData& data, float maxHeight, int resolution = 256);
/// Paints one splat-layer dab at normalized terrain UV (u, v) in [0, 1]. `layer`: 0=Grass, 1=Rock, 2=Sand, 3=Snow.
bool applyTerrainSplat(TerrainSplatData& splat, float u, float v, int layer, float radiusNorm, float strength,
                       float hardness);
/// Saves a splatmap atomically as an RGBA PNG file.
[[nodiscard]] Result<> saveTerrainSplat(const TerrainSplatData& splat, const std::filesystem::path& file);

/// Render mesh of a terrain (local space; uv in metres / tiling; uv1 in [0, 1] for splatmap).
[[nodiscard]] MeshData buildTerrainMesh(const TerrainData& data, float textureTiling);
/// The terrain's triangles in world space (counter-clockwise seen from above).
void terrainTriangles(const TerrainData& data, const glm::mat4& world, std::vector<glm::vec3>& vertices,
                      std::vector<std::uint32_t>& indices);

struct GroundHit {
    float height = 0.0f;
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
};
/// Terrain surface below a world point (x, z), if a terrain covers it.
[[nodiscard]] std::optional<GroundHit> terrainGroundAt(const Scene& scene, float x, float z,
                                                       const std::filesystem::path& projectRoot);

struct TerrainRayHit {
    entt::entity entity = entt::null;
    glm::vec3 worldPoint{0.0f};
    glm::vec3 localPoint{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    float distance = 0.0f;
};
/// Intersects a world ray with all Terrain components in `scene` and returns the closest hit.
[[nodiscard]] std::optional<TerrainRayHit> raycastTerrain(const Scene& scene, const glm::vec3& origin,
                                                          const glm::vec3& direction,
                                                          const std::filesystem::path& projectRoot,
                                                          float maxDistance = 2000.0f);

/// One brush-painted foliage instance stored in a `.lfoliage` file (world space).
struct PaintedFoliageInstance {
    glm::vec3 position{0.0f};
    float yaw = 0.0f;   // radians
    float scale = 1.0f;
};

struct FoliageBrush {
    float radius = 8.0f;      // metres
    int density = 8;          // candidate placements per dab
    float minSpacing = 1.2f;  // metres between instances
    float minScale = 0.7f;
    float maxScale = 1.3f;
    float maxSlopeDeg = 35.0f;
    bool randomRotation = true;
    bool snapToTerrain = true;
    std::uint32_t seed = 1;
};

[[nodiscard]] std::vector<PaintedFoliageInstance> loadPaintedFoliage(const std::filesystem::path& file);
[[nodiscard]] Result<> savePaintedFoliage(const std::filesystem::path& file,
                                          const std::vector<PaintedFoliageInstance>& instances);
/// Scatters new painted foliage instances inside a brush circle on terrain; returns how many were added.
int paintFoliageBrush(std::vector<PaintedFoliageInstance>& instances, const Scene& scene, const glm::vec3& centerWorld,
                      const FoliageBrush& brush, const std::filesystem::path& projectRoot);
/// Erases painted foliage instances within `radius` (XZ distance) of `centerWorld`; returns how many were removed.
int eraseFoliageBrush(std::vector<PaintedFoliageInstance>& instances, const glm::vec3& centerWorld, float radius);

/// Changes whenever the scattered or painted copies would (fields, transform, terrains, paintedFile mtime).
[[nodiscard]] std::uint64_t foliageKey(const Scene& scene, entt::entity entity, const std::filesystem::path& projectRoot);
/// World matrices of a Foliage component's copies (procedural scatter + brush-painted `.lfoliage` instances).
[[nodiscard]] std::vector<glm::mat4> foliageInstances(const Scene& scene, entt::entity entity,
                                                      const std::filesystem::path& projectRoot);

/// Unit water grid (-0.5..0.5 on X and Z, y = 0) with `cells` x `cells` quads.
[[nodiscard]] MeshData buildWaterGrid(int cells);

} // namespace lumora
