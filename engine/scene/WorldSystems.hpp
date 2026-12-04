#pragma once

#include "scene/Components.hpp"

#include <entt/entity/entity.hpp>
#include <glm/vec3.hpp>

#include <vector>

namespace lumora {

class Scene;

/// Computed physical sun & sky state for a given time of day (hours in [0, 24)).
struct DayNightState {
    glm::vec3 sunDirection{0.0f, 1.0f, 0.0f};  // points TOWARDS the sun/moon
    glm::vec3 sunColor{1.0f};
    float sunIntensity = 3.0f;
    glm::vec3 skyZenith{0.07f, 0.20f, 0.56f};
    glm::vec3 skyHorizon{0.56f, 0.67f, 0.82f};
    glm::vec3 groundColor{0.16f, 0.14f, 0.12f};
    float ambientIntensity = 0.5f;
    bool isNight = false;
};

/// Evaluates sun arc, twilight/night color grading, and sky colors for `hours` (0..24).
[[nodiscard]] DayNightState computeDayNightState(float hours) noexcept;

/// Evaluates effective EnvironmentSettings at `cameraPos`, applying dynamicTimeOfDay (if enabled)
/// and smoothly blending all overlapping PostProcessVolumeComponent boxes by priority and distance.
[[nodiscard]] EnvironmentSettings evaluateEnvironmentAt(const Scene& scene, const glm::vec3& cameraPos);

/// Shatters an entity with a FractureComponent into `pieceCount` physics-enabled debris shards
/// and disables/hides the original intact mesh. Returns the newly spawned shard entities.
std::vector<entt::entity> fractureEntity(Scene& scene, entt::entity entity, const glm::vec3& impactPoint);

/// Real-time Verlet cloth grid simulator with structural + shear distance constraints.
class ClothSimulator {
public:
    struct Particle {
        glm::vec3 position{0.0f};
        glm::vec3 previous{0.0f};
        bool pinned = false;
    };

    void initialize(const ClothComponent& cfg, const glm::vec3& worldOrigin);
    void step(const ClothComponent& cfg, float dt, int iterations = 4);

    [[nodiscard]] const std::vector<Particle>& particles() const noexcept { return particles_; }
    [[nodiscard]] std::int32_t width() const noexcept { return width_; }
    [[nodiscard]] std::int32_t height() const noexcept { return height_; }

private:
    void solveDistance(int a, int b, float restLen, float stiffness);

    std::int32_t width_ = 0;
    std::int32_t height_ = 0;
    std::vector<Particle> particles_;
};

/// Evaluated spatial 3D audio reverb parameters at a listener world position.
struct ReverbEvaluation {
    bool active = false;
    ReverbPreset preset = ReverbPreset::Room;
    float decaySeconds = 0.0f;
    float wetMix = 0.0f;
    float occlusionStrength = 0.0f;
};

/// Evaluates the strongest ReverbZoneComponent containing `listenerPos`.
[[nodiscard]] ReverbEvaluation evaluateReverbAt(const Scene& scene, const glm::vec3& listenerPos);

} // namespace lumora
