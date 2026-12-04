#pragma once

#include "assets/TextureTransform.hpp"
#include "core/Error.hpp"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace lumora {

/// A material asset (.lmat, JSON): the surface of a Mesh Renderer, shared by every entity that
/// references it, replacing the renderer's own settings (and those of an imported model). The
/// first fields match the Mesh Renderer's (and their JSON names); the rest match glTF materials
/// and their extensions, so an imported material can be written out without losing anything.
struct MaterialAsset {
    glm::vec3 baseColor{0.8f};
    float metallic = 0.0f;
    float roughness = 0.5f;
    glm::vec3 emissive{0.0f};
    float emissiveStrength = 0.0f;
    std::int32_t pattern = 0;  // SurfacePattern
    std::string baseColorTexture;
    std::string metallicRoughnessTexture;
    std::string normalTexture;
    std::string emissiveTexture;
    std::string occlusionTexture;  // ambient occlusion (red channel)
    float normalStrength = 1.0f;

    /// Opaque; cut out where the base colour map's alpha is below `alphaCutoff`; or see-through
    /// (blended, `opacity` times the map's alpha).
    enum class AlphaMode : std::int32_t { Opaque = 0, CutOut = 1, Transparent = 2 };
    AlphaMode alphaMode = AlphaMode::Opaque;
    float alphaCutoff = 0.5f;
    float opacity = 1.0f;
    bool doubleSided = false;

    // Texture placement (every map): tiling, offset, rotation in degrees.
    glm::vec2 uvScale{1.0f};
    glm::vec2 uvOffset{0.0f};
    float uvRotation = 0.0f;

    // glTF material extensions (see ImportedMaterial).
    float ior = 1.5f;
    float specularFactor = 1.0f;
    glm::vec3 specularColor{1.0f};
    float clearcoat = 0.0f;
    float clearcoatRoughness = 0.0f;
    glm::vec3 sheenColor{0.0f};
    float sheenRoughness = 0.0f;
    float transmission = 0.0f;
    float thickness = 0.0f;
    float attenuationDistance = 0.0f;  // 0 = clear
    glm::vec3 attenuationColor{1.0f};

    // Surface dirt / grime / blood / mud overlay: raises roughness and perturbs normals so
    // reflections become blurry/imprecise where dirty while clean areas stay sharp.
    float dirtAmount = 0.0f;           // 0 = clean, 1 = fully covered
    float dirtRoughness = 0.85f;       // high (~0.85-0.95) for dry mud/dust, lower (~0.15-0.3) for wet blood
    glm::vec3 dirtColor{0.25f, 0.20f, 0.14f};
    std::string dirtTexture;           // optional RGBA texture (RGB = tint, A/luma = mask); empty = procedural grime
    float dirtTiling = 1.0f;

    /// A material graph (.lmgraph) computes the surface instead of the fields above (except
    /// alpha mode, cutoff and two sides, which come from its output node).
    std::shared_ptr<const struct MaterialProgram> program;

    [[nodiscard]] TextureTransform uvTransform() const;

    friend bool operator==(const MaterialAsset&, const MaterialAsset&) = default;
};

inline constexpr const char* kMaterialExtension = ".lmat";
/// A material an entity can use: a .lmat or a material graph (.lmgraph).
[[nodiscard]] inline bool isMaterialFile(const std::filesystem::path& file) {
    return file.extension() == ".lmat" || file.extension() == ".lmgraph";
}

[[nodiscard]] nlohmann::json materialToJson(const MaterialAsset& material);
/// Missing fields keep their defaults; wrong types are errors.
[[nodiscard]] Result<MaterialAsset> materialFromJson(const nlohmann::json& json);
/// A .lmat, or a material graph (.lmgraph), compiled.
[[nodiscard]] Result<MaterialAsset> loadMaterial(const std::filesystem::path& file);
/// Atomic write (temporary file + rename): the renderer never reads half a file.
[[nodiscard]] Result<> saveMaterial(const MaterialAsset& material, const std::filesystem::path& file);

} // namespace lumora
