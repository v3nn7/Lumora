#pragma once

#include "common/ModuleExport.hpp"
#include "renderer/Overlay.hpp"
#include "scene/Camera.hpp"
#include "scene/Components.hpp"

#include <entt/entity/entity.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <optional>
#include <vector>

namespace lumora {
class Scene;
}

namespace lumora::editor {

/// Interactive viewport handle manipulator for 3D ColliderComponent (Box, Sphere, Capsule)
/// and 2D BoxCollider2DComponent / CircleCollider2DComponent bounds.
class LUMORA_EDITOR_API ColliderGizmo {
public:
    enum class TargetKind { None, Box3D, Sphere3D, Capsule3D, Box2D, Circle2D };

    void build(const Scene& scene, entt::entity target, const CameraView& view, render::OverlayGeometry& out) const;
    bool hover(const Scene& scene, entt::entity target, const CameraView& view, glm::vec2 ndc);
    bool begin(const Scene& scene, entt::entity target, const CameraView& view, glm::vec2 ndc);
    void drag(Scene& scene, entt::entity target, const CameraView& view, glm::vec2 ndc, bool snap);
    void end() noexcept;

    [[nodiscard]] bool active() const noexcept { return activeIndex_ >= 0; }
    [[nodiscard]] TargetKind activeKind() const noexcept { return activeKind_; }
    [[nodiscard]] const std::optional<ColliderComponent>& startCollider3D() const noexcept { return start3D_; }
    [[nodiscard]] const std::optional<BoxCollider2DComponent>& startBox2D() const noexcept { return startBox2D_; }
    [[nodiscard]] const std::optional<CircleCollider2DComponent>& startCircle2D() const noexcept {
        return startCircle2D_;
    }

private:
    struct Handle {
        TargetKind kind = TargetKind::None;
        int axis = 0;        // 0=X, 1=Y, 2=Z
        float sign = 1.0f;   // +1 or -1
        glm::vec3 worldPos{0.0f};
        glm::vec3 worldDir{1.0f, 0.0f, 0.0f};
    };

    [[nodiscard]] std::vector<Handle> collectHandles(const Scene& scene, entt::entity target) const;
    [[nodiscard]] int pick(const std::vector<Handle>& handles, const CameraView& view, glm::vec2 ndc) const;
    [[nodiscard]] static std::optional<float> axisParameter(const glm::vec3& origin, const glm::vec3& axis,
                                                            const CameraView& view, glm::vec2 ndc);

    int hoveredIndex_ = -1;
    int activeIndex_ = -1;
    TargetKind activeKind_ = TargetKind::None;
    Handle activeHandle_{};
    glm::vec3 entityScale_{1.0f};
    float startParam_ = 0.0f;

    std::optional<ColliderComponent> start3D_;
    std::optional<BoxCollider2DComponent> startBox2D_;
    std::optional<CircleCollider2DComponent> startCircle2D_;
};

} // namespace lumora::editor
