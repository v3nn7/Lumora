#pragma once

#include <entt/entity/entity.hpp>
#include <glm/vec3.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lumora {

class Scene;

/// Plays glTF/FBX node animations (AnimatorComponent) during the simulation: supports single clips,
/// crossfades, 1D/2D blend trees (from .lanim controllers), layered animations with bone masks
/// (override or additive), and optional root motion extraction.
class AnimationSystem {
public:
    struct LayerConfig {
        std::string name;
        std::string clip;
        float weight = 1.0f;
        bool loop = true;
        float speed = 1.0f;
        bool additive = false;
        std::vector<std::string> boneMask;  // empty = full skeleton; named bones include their subtrees
    };

    AnimationSystem(Scene& scene, std::filesystem::path projectRoot);
    ~AnimationSystem();
    AnimationSystem(const AnimationSystem&) = delete;
    AnimationSystem& operator=(const AnimationSystem&) = delete;

    void update(float dt);
    /// Starts a clip (by name; empty = the first) from the beginning. False if there is none.
    bool play(entt::entity animator, std::string_view clip);
    /// Starts a clip and blends into it from the current pose over `seconds`.
    bool crossfade(entt::entity animator, std::string_view clip, float seconds);
    /// 0..1 while a crossfade runs, 1 when the current clip plays alone.
    [[nodiscard]] float blendWeight(entt::entity animator) const;
    void stop(entt::entity animator);
    [[nodiscard]] bool isPlaying(entt::entity animator) const;
    /// Seconds into the current clip.
    [[nodiscard]] float time(entt::entity animator) const;

    /// Animator controller parameter (kind 0 float, 1 bool, 2 trigger).
    bool setParameter(entt::entity animator, int kind, std::string_view name, float value);
    /// Name of the controller's current state; empty without a controller.
    [[nodiscard]] std::string currentState(entt::entity animator) const;

    /// Adds or updates a blended animation layer with an optional bone mask.
    bool setLayer(entt::entity animator, const LayerConfig& layer);
    bool setLayerWeight(entt::entity animator, std::string_view name, float weight);
    bool removeLayer(entt::entity animator, std::string_view name);

    /// Enables root motion extraction from a root node (empty = node 0). When `applyToEntity` is
    /// true, the extracted translation delta moves the animator entity's Transform automatically.
    void setRootMotion(entt::entity animator, bool enabled, std::string_view rootNode = {}, bool applyToEntity = true);
    /// Translation delta extracted during the latest step (cleared after reading).
    [[nodiscard]] glm::vec3 takeRootMotionDelta(entt::entity animator);

    [[nodiscard]] static bool sceneHasAnimators(const Scene& scene);

private:
    bool start(entt::entity animator, std::string_view clip);  // play, keeping a crossfade's source
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lumora
