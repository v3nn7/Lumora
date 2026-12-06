#include "editor/ColliderGizmo.hpp"

#include "scene/Picking.hpp"
#include "scene/Scene.hpp"

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace lumora::editor {

namespace {

constexpr float kPickTolerance = 0.04f;
constexpr float kMinHalfExtent = 0.02f;

std::optional<glm::vec2> toScreen(const CameraView& view, const glm::vec3& p) {
    const glm::vec4 clip = view.projection * view.view * glm::vec4(p, 1.0f);
    if (clip.w <= 1e-4f) return std::nullopt;
    return glm::vec2(clip.x / clip.w * view.aspect, clip.y / clip.w);
}

glm::vec2 mouseScreen(const CameraView& view, glm::vec2 ndc) { return {ndc.x * view.aspect, ndc.y}; }

void decomposeAxes(const glm::mat4& world, glm::vec3 axes[3], glm::vec3& scale) {
    for (int i = 0; i < 3; ++i) {
        const glm::vec3 v(world[i]);
        const float len = glm::length(v);
        scale[i] = std::max(len, 1e-4f);
        axes[i] = len > 1e-6f ? (v / len) : glm::vec3(i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f, i == 2 ? 1.0f : 0.0f);
    }
}

float snapDelta(float d, float step) { return std::round(d / step) * step; }

} // namespace

std::vector<ColliderGizmo::Handle> ColliderGizmo::collectHandles(const Scene& scene, entt::entity target) const {
    std::vector<Handle> handles;
    if (target == entt::null || !scene.registry().valid(target)) return handles;
    const auto& reg = scene.registry();
    const glm::mat4 world = scene.worldMatrix(target);
    glm::vec3 axes[3];
    glm::vec3 s(1.0f);
    decomposeAxes(world, axes, s);

    if (const auto* c = reg.try_get<ColliderComponent>(target)) {
        const glm::vec3 center = glm::vec3(world * glm::vec4(c->offset, 1.0f));
        switch (c->shape) {
            case ColliderShape::Box:
                for (int a = 0; a < 3; ++a) {
                    const float half = std::max(c->size[a] * s[a] * 0.5f, kMinHalfExtent);
                    for (float sign : {-1.0f, 1.0f}) {
                        handles.push_back({TargetKind::Box3D, a, sign, center + axes[a] * (half * sign), axes[a] * sign});
                    }
                }
                break;
            case ColliderShape::Sphere: {
                const float r = std::max(c->radius * std::max({s.x, s.y, s.z}), kMinHalfExtent);
                for (int a = 0; a < 3; ++a) {
                    for (float sign : {-1.0f, 1.0f}) {
                        handles.push_back({TargetKind::Sphere3D, a, sign, center + axes[a] * (r * sign), axes[a] * sign});
                    }
                }
                break;
            }
            case ColliderShape::Capsule: {
                const float r = std::max(c->radius * std::max(s.x, s.z), kMinHalfExtent);
                const float h = std::max(c->height * s.y * 0.5f, kMinHalfExtent);
                for (int a : {0, 2}) {
                    for (float sign : {-1.0f, 1.0f}) {
                        handles.push_back({TargetKind::Capsule3D, a, sign, center + axes[a] * (r * sign), axes[a] * sign});
                    }
                }
                for (float sign : {-1.0f, 1.0f}) {
                    handles.push_back(
                        {TargetKind::Capsule3D, 1, sign, center + axes[1] * ((h + r) * sign), axes[1] * sign});
                }
                break;
            }
        }
    }

    if (const auto* b2 = reg.try_get<BoxCollider2DComponent>(target)) {
        const glm::vec3 center = glm::vec3(world * glm::vec4(b2->offset.x, b2->offset.y, 0.0f, 1.0f));
        for (int a = 0; a < 2; ++a) {
            const float half = std::max(b2->size[a] * s[a] * 0.5f, kMinHalfExtent);
            for (float sign : {-1.0f, 1.0f}) {
                handles.push_back({TargetKind::Box2D, a, sign, center + axes[a] * (half * sign), axes[a] * sign});
            }
        }
    }

    if (const auto* c2 = reg.try_get<CircleCollider2DComponent>(target)) {
        const glm::vec3 center = glm::vec3(world * glm::vec4(c2->offset.x, c2->offset.y, 0.0f, 1.0f));
        const float r = std::max(c2->radius * std::max(s.x, s.y), kMinHalfExtent);
        for (int a = 0; a < 2; ++a) {
            for (float sign : {-1.0f, 1.0f}) {
                handles.push_back({TargetKind::Circle2D, a, sign, center + axes[a] * (r * sign), axes[a] * sign});
            }
        }
    }

    return handles;
}

int ColliderGizmo::pick(const std::vector<Handle>& handles, const CameraView& view, glm::vec2 ndc) const {
    const glm::vec2 mouse = mouseScreen(view, ndc);
    int best = -1;
    float bestDist = kPickTolerance;
    for (int i = 0; i < static_cast<int>(handles.size()); ++i) {
        const auto s = toScreen(view, handles[static_cast<std::size_t>(i)].worldPos);
        if (!s) continue;
        const float d = glm::length(mouse - *s);
        if (d < bestDist) {
            bestDist = d;
            best = i;
        }
    }
    return best;
}

std::optional<float> ColliderGizmo::axisParameter(const glm::vec3& origin, const glm::vec3& axis,
                                                  const CameraView& view, glm::vec2 ndc) {
    const Ray ray = rayFromNdc(view, ndc);
    const glm::vec3 w0 = ray.origin - origin;
    const float a = glm::dot(ray.direction, ray.direction);
    const float b = glm::dot(ray.direction, axis);
    const float c = glm::dot(axis, axis);
    const float d = glm::dot(ray.direction, w0);
    const float e = glm::dot(axis, w0);
    const float denom = a * c - b * b;
    if (std::abs(denom) < 1e-6f) return std::nullopt;
    return (a * e - b * d) / denom;
}

void ColliderGizmo::build(const Scene& scene, entt::entity target, const CameraView& view,
                          render::OverlayGeometry& out) const {
    const std::vector<Handle> handles = collectHandles(scene, target);
    if (handles.empty()) return;
    const glm::vec3 forward = -glm::normalize(glm::vec3(glm::inverse(view.view)[2]));
    render::OverlayBuilder b(out, forward);
    const glm::vec4 baseCol{0.35f, 0.96f, 0.45f, 0.98f};
    const glm::vec4 hoverCol{1.0f, 0.86f, 0.22f, 1.0f};
    for (int i = 0; i < static_cast<int>(handles.size()); ++i) {
        const Handle& h = handles[static_cast<std::size_t>(i)];
        const float size = view.orthographic ? std::max(view.orthoSize * 0.018f, 0.025f)
                                             : std::max(glm::length(h.worldPos - view.position) * 0.012f, 0.02f);
        const bool highlighted = (i == activeIndex_ || (activeIndex_ < 0 && i == hoveredIndex_));
        const glm::vec4 col = highlighted ? hoverCol : baseCol;
        const glm::vec3 half[3] = {{size, 0, 0}, {0, size, 0}, {0, 0, size}};
        b.solidBox(h.worldPos, half, col);
    }
}

bool ColliderGizmo::hover(const Scene& scene, entt::entity target, const CameraView& view, glm::vec2 ndc) {
    if (active()) return false;
    const int next = pick(collectHandles(scene, target), view, ndc);
    if (next == hoveredIndex_) return false;
    hoveredIndex_ = next;
    return true;
}

bool ColliderGizmo::begin(const Scene& scene, entt::entity target, const CameraView& view, glm::vec2 ndc) {
    const std::vector<Handle> handles = collectHandles(scene, target);
    const int idx = pick(handles, view, ndc);
    if (idx < 0) return false;
    const Handle& h = handles[static_cast<std::size_t>(idx)];
    const auto param = axisParameter(h.worldPos, h.worldDir, view, ndc);
    if (!param) return false;

    activeIndex_ = idx;
    hoveredIndex_ = idx;
    activeKind_ = h.kind;
    activeHandle_ = h;
    startParam_ = *param;

    glm::vec3 axes[3];
    decomposeAxes(scene.worldMatrix(target), axes, entityScale_);

    const auto& reg = scene.registry();
    start3D_.reset();
    startBox2D_.reset();
    startCircle2D_.reset();
    if (const auto* c = reg.try_get<ColliderComponent>(target)) start3D_ = *c;
    if (const auto* b2 = reg.try_get<BoxCollider2DComponent>(target)) startBox2D_ = *b2;
    if (const auto* c2 = reg.try_get<CircleCollider2DComponent>(target)) startCircle2D_ = *c2;
    return true;
}

void ColliderGizmo::drag(Scene& scene, entt::entity target, const CameraView& view, glm::vec2 ndc, bool snap) {
    if (!active() || target == entt::null || !scene.registry().valid(target)) return;
    const auto param = axisParameter(activeHandle_.worldPos, activeHandle_.worldDir, view, ndc);
    if (!param) return;
    float deltaWorld = *param - startParam_;
    if (snap) deltaWorld = snapDelta(deltaWorld, 0.05f);

    auto& reg = scene.registry();
    const int ax = activeHandle_.axis;
    const float sign = activeHandle_.sign;

    switch (activeKind_) {
        case TargetKind::Box3D:
            if (start3D_ && reg.all_of<ColliderComponent>(target)) {
                auto& c = reg.get<ColliderComponent>(target);
                c = *start3D_;
                const float localDelta = deltaWorld / std::max(entityScale_[ax], 1e-4f);
                const float nextSize = std::max(start3D_->size[ax] + localDelta, 0.04f);
                const float applied = nextSize - start3D_->size[ax];
                c.size[ax] = nextSize;
                c.offset[ax] = start3D_->offset[ax] + sign * applied * 0.5f;
            }
            break;
        case TargetKind::Sphere3D:
            if (start3D_ && reg.all_of<ColliderComponent>(target)) {
                auto& c = reg.get<ColliderComponent>(target);
                c = *start3D_;
                const float maxS = std::max({entityScale_.x, entityScale_.y, entityScale_.z, 1e-4f});
                c.radius = std::max(start3D_->radius + deltaWorld / maxS, 0.02f);
            }
            break;
        case TargetKind::Capsule3D:
            if (start3D_ && reg.all_of<ColliderComponent>(target)) {
                auto& c = reg.get<ColliderComponent>(target);
                c = *start3D_;
                if (ax == 1) {
                    const float localDelta = deltaWorld / std::max(entityScale_.y, 1e-4f);
                    const float nextH = std::max(start3D_->height + localDelta, 0.04f);
                    const float applied = nextH - start3D_->height;
                    c.height = nextH;
                    c.offset.y = start3D_->offset.y + sign * applied * 0.5f;
                } else {
                    const float maxXZ = std::max({entityScale_.x, entityScale_.z, 1e-4f});
                    c.radius = std::max(start3D_->radius + deltaWorld / maxXZ, 0.02f);
                }
            }
            break;
        case TargetKind::Box2D:
            if (startBox2D_ && reg.all_of<BoxCollider2DComponent>(target)) {
                auto& b2 = reg.get<BoxCollider2DComponent>(target);
                b2 = *startBox2D_;
                const float localDelta = deltaWorld / std::max(entityScale_[ax], 1e-4f);
                const float nextSize = std::max(startBox2D_->size[ax] + localDelta, 0.04f);
                const float applied = nextSize - startBox2D_->size[ax];
                b2.size[ax] = nextSize;
                b2.offset[ax] = startBox2D_->offset[ax] + sign * applied * 0.5f;
            }
            break;
        case TargetKind::Circle2D:
            if (startCircle2D_ && reg.all_of<CircleCollider2DComponent>(target)) {
                auto& c2 = reg.get<CircleCollider2DComponent>(target);
                c2 = *startCircle2D_;
                const float maxXY = std::max({entityScale_.x, entityScale_.y, 1e-4f});
                c2.radius = std::max(startCircle2D_->radius + deltaWorld / maxXY, 0.02f);
            }
            break;
        case TargetKind::None:
            break;
    }
}

void ColliderGizmo::end() noexcept {
    activeIndex_ = -1;
    activeKind_ = TargetKind::None;
}

} // namespace lumora::editor
