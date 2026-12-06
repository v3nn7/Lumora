#include "editor/EditorViewportClient.hpp"

#include "editor/EditorContext.hpp"
#include "editor/LandscapeEditorPanel.hpp"
#include "editor/TilemapPalettePanel.hpp"
#include "scene/Picking.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/euler_angles.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <algorithm>
#include <cmath>
#include "scene/Scene.hpp"

#include <QObject>

#include <glm/common.hpp>
#include <glm/matrix.hpp>

#include <algorithm>

namespace lumora::editor {

namespace {

/// Local transform from a matrix (no shear): translation, Euler YXZ degrees, scale.
void setTransformFromMatrix(TransformComponent& t, const glm::mat4& m) {
    t.position = glm::vec3(m[3]);
    const glm::vec3 scale(glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2])));
    glm::mat4 rotation(1.0f);
    for (int c = 0; c < 3; ++c) rotation[c] = glm::vec4(glm::vec3(m[c]) / std::max(scale[c], 1e-8f), 0.0f);
    float y = 0.0f, x = 0.0f, z = 0.0f;
    glm::extractEulerAngleYXZ(rotation, y, x, z);
    t.rotationDeg = glm::degrees(glm::vec3(x, y, z));
    t.scale = scale;
}

std::optional<glm::vec2> rayToXYPlane(const Ray& ray, float planeZ = 0.0f) {
    if (std::abs(ray.direction.z) < 1e-6f) return std::nullopt;
    const float t = (planeZ - ray.origin.z) / ray.direction.z;
    const glm::vec3 p = ray.origin + ray.direction * t;
    return glm::vec2(p.x, p.y);
}

} // namespace

EditorViewportClient::EditorViewportClient(EditorContext& ctx) : ctx_(ctx) {
    camera_.keyboardFlight = true;  // WASD/QE fly whenever the viewport has the keyboard
    camera_.setPosition({0.0f, 3.0f, 8.0f});
    camera_.lookAt({0.0f, 0.5f, 0.0f});
}

void EditorViewportClient::setMode2D(bool enabled) {
    mode2D = enabled;
    gizmo_.setMode2D(enabled);
}

bool EditorViewportClient::viewingThroughSceneCamera() const {
    return ctx_.isPlaying() && pilotSceneCamera && ctx_.scene() != nullptr &&
           ctx_.scene()->primaryCamera() != entt::null;
}

bool EditorViewportClient::gizmoVisible() const {
    if (landscape != nullptr && landscape->isBrushActive()) return false;
    if (mode2D && tilemap != nullptr && tilemap->isPaintActive()) return false;
    return !ctx_.isPlaying() && ctx_.scene() != nullptr && ctx_.selectedEntity() != entt::null;
}

void EditorViewportClient::viewportTick(float dt, const InputState& input, bool hasFocus) {
    if (!viewingThroughSceneCamera()) {
        if (mode2D) {
            // 2D orthographic XY navigation: block 3D orbit, allow smooth RMB/MMB pan + zoom toward cursor.
            const float dpr = std::max(pixelRatio, 1.0f);
            const float vpW = std::max(viewportPixels.x / dpr, 1.0f);
            const float vpH = std::max(viewportPixels.y / dpr, 1.0f);
            if (input.isDown(MouseButton::Right) || input.isDown(MouseButton::Middle)) {
                const float worldPerPixel = (2.0f * orthoSize2D) / vpH;
                camera2DPos.x -= input.mouseDelta().x * worldPerPixel;
                camera2DPos.y += input.mouseDelta().y * worldPerPixel;
            } else if (input.touchCount() == 1) {
                const TouchPoint tp = input.touchAt(0);
                const float worldPerPixel = (2.0f * orthoSize2D) / vpH;
                camera2DPos.x -= tp.delta.x * worldPerPixel;
                camera2DPos.y += tp.delta.y * worldPerPixel;
            }
            const float scroll = input.scrollDelta();
            if (std::abs(scroll) > 1e-4f) {
                const float ndcX = (input.mousePosition().x / vpW) * 2.0f - 1.0f;
                const float ndcY = 1.0f - (input.mousePosition().y / vpH) * 2.0f;
                const glm::vec2 beforeWorld = camera2DPos + glm::vec2(ndcX * orthoSize2D * lastAspect_, ndcY * orthoSize2D);
                orthoSize2D = std::clamp(orthoSize2D * std::pow(0.88f, scroll), 0.25f, 200.0f);
                const glm::vec2 afterWorld = camera2DPos + glm::vec2(ndcX * orthoSize2D * lastAspect_, ndcY * orthoSize2D);
                camera2DPos += (beforeWorld - afterWorld);
            }
            if (hasFocus) {
                glm::vec2 move(0.0f);
                if (input.isDown(Key::A) || input.isDown(Key::Left)) move.x -= 1.0f;
                if (input.isDown(Key::D) || input.isDown(Key::Right)) move.x += 1.0f;
                if (input.isDown(Key::W) || input.isDown(Key::Up)) move.y += 1.0f;
                if (input.isDown(Key::S) || input.isDown(Key::Down)) move.y -= 1.0f;
                if (glm::length(move) > 1e-4f) {
                    const float speed = orthoSize2D * (input.isDown(Key::LeftShift) ? 2.4f : 1.1f);
                    camera2DPos += glm::normalize(move) * (speed * dt);
                }
            }
        } else {
            camera_.update(input, dt);
        }
    }
    if (onSimulate) onSimulate(dt);
    Scene* scene = ctx_.scene();
    if (scene != nullptr) scene->updateWorldTransforms();
    overlay_.clear();
    const CameraView activeView = viewportCamera(lastAspect_);
    if (scene != nullptr && !remoteMarkers.empty() && !viewingThroughSceneCamera()) drawRemoteMarkers(*scene);
    sprites_.clear();
    if (scene != nullptr && showIcons && !ctx_.isPlaying() && !viewingThroughSceneCamera()) {
        std::vector<entt::entity> selected;
        for (Uuid id : ctx_.selection()) selected.push_back(scene->findByUuid(id));
        icons_.build(*scene, activeView.position, selected, pixelRatio, sprites_);
    }
    if (scene != nullptr && !ctx_.isPlaying() && landscape != nullptr && landscape->isBrushActive()) {
        if (brushDragging_ && brushHover_) {
            if (landscape->mode() == LandscapeMode::Sculpt) {
                landscape->continueStroke(*brushHover_, dt, (brushModifiers_ & Qt::ShiftModifier) != 0);
                if (auto hit = terrainGroundAt(*scene, brushHover_->worldPoint.x, brushHover_->worldPoint.z, projectRoot)) {
                    brushHover_->worldPoint.y = hit->height;
                    brushHover_->normal = hit->normal;
                }
            }
        }
        drawLandscapeBrush(*scene);
    } else {
        brushHover_.reset();
        brushDragging_ = false;
    }
    if (gizmoVisible()) {
        drawLightOf(*scene, ctx_.selectedEntity());
        drawColliderOf(*scene, ctx_.selectedEntity());
        colliderGizmo_.build(*scene, ctx_.selectedEntity(), activeView, overlay_);
        gizmo_.build(*scene, ctx_.selectedEntity(), activeView, overlay_);
    }
}

void EditorViewportClient::drawLandscapeBrush(const Scene&) {
    if (!brushHover_ || landscape == nullptr || !landscape->isBrushActive()) return;
    const CameraView view = camera_.view(lastAspect_);
    const glm::vec3 forward = -glm::normalize(glm::vec3(glm::inverse(view.view)[2]));
    render::OverlayBuilder b(overlay_, forward);
    const glm::vec3 center = brushHover_->worldPoint + brushHover_->normal * 0.08f;
    const float radius = landscape->brushRadius();
    const float dist = glm::distance(view.position, center);
    const float line = std::max(dist * 0.0022f, 0.03f);
    glm::vec4 color{0.25f, 0.92f, 0.58f, 0.95f};  // Sculpt: emerald
    if (landscape->mode() == LandscapeMode::PaintLayers) {
        color = {0.35f, 0.78f, 1.0f, 0.95f};      // Paint Layers: cyan
    } else if (landscape->mode() == LandscapeMode::PaintFoliage) {
        const bool erase = landscape->foliageErase() != ((brushModifiers_ & Qt::ShiftModifier) != 0);
        color = erase ? glm::vec4{0.96f, 0.36f, 0.32f, 0.95f} : glm::vec4{0.62f, 0.96f, 0.30f, 0.95f};
    }
    const glm::vec3 up = glm::length(brushHover_->normal) > 1e-4f ? glm::normalize(brushHover_->normal) : glm::vec3(0, 1, 0);
    b.torus(center, up, radius, line, color, 48, 4);
    const float innerR = radius * std::clamp(landscape->brushHardness(), 0.05f, 0.95f);
    b.torus(center, up, innerR, line * 0.65f, color * glm::vec4(1, 1, 1, 0.5f), 36, 4);
    b.cylinder(center, center + up * std::clamp(radius * 0.25f, 0.4f, 4.0f), line * 0.8f, color, 6);
}

void EditorViewportClient::drawColliderOf(const Scene& scene, entt::entity e) {
    const CameraView view = viewportCamera(lastAspect_);
    const glm::vec3 forward = -glm::normalize(glm::vec3(glm::inverse(view.view)[2]));
    render::OverlayBuilder b(overlay_, forward);
    const glm::mat4 world = scene.worldMatrix(e);
    glm::vec3 axes[3];
    glm::vec3 scale;
    for (int i = 0; i < 3; ++i) {
        scale[i] = glm::length(glm::vec3(world[i]));
        axes[i] = scale[i] > 1e-8f ? glm::vec3(world[i]) / scale[i] : glm::vec3(0.0f);
    }
    const glm::vec4 solidEdge{0.35f, 0.95f, 0.45f, 0.92f};
    const glm::vec4 solidFill{0.35f, 0.95f, 0.45f, 0.08f};
    const glm::vec4 triggerEdge{0.20f, 0.88f, 1.0f, 0.94f};
    const glm::vec4 triggerFill{0.20f, 0.88f, 1.0f, 0.12f};
    const glm::vec3 s = glm::abs(scale);

    // 2D Box Collider outline + subtle fill
    if (const auto* box2d = scene.registry().try_get<BoxCollider2DComponent>(e)) {
        const glm::vec4 edge = box2d->isTrigger ? triggerEdge : solidEdge;
        const glm::vec4 fill = box2d->isTrigger ? triggerFill : solidFill;
        const glm::vec3 center = glm::vec3(world * glm::vec4(box2d->offset.x, box2d->offset.y, 0.0f, 1.0f));
        const float line = view.orthographic ? std::max(view.orthoSize * 0.004f, 0.003f)
                                             : std::max(glm::length(center - view.position) * 0.0014f, 0.002f);
        const glm::vec3 half[3] = {axes[0] * box2d->size.x * s.x * 0.5f,
                                   axes[1] * box2d->size.y * s.y * 0.5f,
                                   axes[2] * 0.01f};
        b.solidBox(center, half, fill);
        b.wireBox(center, half, line, edge);
    }
    // 2D Circle Collider outline
    if (const auto* circle2d = scene.registry().try_get<CircleCollider2DComponent>(e)) {
        const glm::vec4 edge = circle2d->isTrigger ? triggerEdge : solidEdge;
        const glm::vec3 center = glm::vec3(world * glm::vec4(circle2d->offset.x, circle2d->offset.y, 0.0f, 1.0f));
        const float line = view.orthographic ? std::max(view.orthoSize * 0.004f, 0.003f)
                                             : std::max(glm::length(center - view.position) * 0.0014f, 0.002f);
        const float r = std::max(circle2d->radius * std::max(s.x, s.y), 1e-3f);
        b.torus(center, axes[2], r, line, edge, 48, 4);
    }
    // 2D Tilemap solid collider cells outline
    if (const auto* tm = scene.registry().try_get<TilemapComponent>(e);
        tm != nullptr && tm->generateColliders && tm->width > 0 && tm->height > 0) {
        const auto tiles = tm->decodeTiles();
        const float cell = std::max(tm->cellSize, 0.05f);
        const float line = view.orthographic ? std::max(view.orthoSize * 0.003f, 0.002f)
                                             : std::max(glm::length(glm::vec3(world[3]) - view.position) * 0.0012f, 0.002f);
        const glm::vec3 half[3] = {axes[0] * cell * s.x * 0.5f,
                                   axes[1] * cell * s.y * 0.5f,
                                   axes[2] * 0.01f};
        std::size_t drawn = 0;
        constexpr std::size_t kMaxCells = 512;
        for (std::int32_t y = 0; y < tm->height && drawn < kMaxCells; ++y) {
            for (std::int32_t x = 0; x < tm->width && drawn < kMaxCells; ++x) {
                const std::int32_t id = tiles[static_cast<std::size_t>(y) * static_cast<std::size_t>(tm->width) +
                                              static_cast<std::size_t>(x)];
                if (id < 0) continue;
                const glm::vec3 center = glm::vec3(
                    world * glm::vec4((static_cast<float>(x) + 0.5f) * cell, (static_cast<float>(y) + 0.5f) * cell, 0.0f, 1.0f));
                b.wireBox(center, half, line, solidEdge);
                ++drawn;
            }
        }
    }

    const auto* collider = scene.registry().try_get<ColliderComponent>(e);
    if (collider == nullptr) return;
    const glm::vec4 edge = collider->isTrigger ? triggerEdge : solidEdge;
    const glm::vec4 fill = collider->isTrigger ? triggerFill : solidFill;
    const glm::vec3 center = glm::vec3(world * glm::vec4(collider->offset, 1.0f));
    const float distance = glm::length(center - view.position);
    const float line = std::max(distance * 0.0012f, 0.002f);
    switch (collider->shape) {
        case ColliderShape::Box: {
            const glm::vec3 half[3] = {axes[0] * collider->size.x * s.x * 0.5f, axes[1] * collider->size.y * s.y * 0.5f,
                                       axes[2] * collider->size.z * s.z * 0.5f};
            b.solidBox(center, half, fill);
            b.wireBox(center, half, line, edge);
            break;
        }
        case ColliderShape::Sphere: {
            const float r = std::max(collider->radius * std::max({s.x, s.y, s.z}), 1e-3f);
            for (const glm::vec3& axis : axes) b.torus(center, axis, r, line, edge, 48, 4);
            break;
        }
        case ColliderShape::Capsule: {
            const float r = std::max(collider->radius * std::max(s.x, s.z), 1e-3f);
            const float h = collider->height * s.y * 0.5f;
            const glm::vec3 up = axes[1];
            for (const float side : {-1.0f, 1.0f}) {
                b.torus(center + up * (h * side), up, r, line, edge, 48, 4);
                // Hemisphere outlines in both perpendicular planes through the cap centre.
                b.torus(center + up * (h * side), axes[0], r, line, edge * glm::vec4(1, 1, 1, 0.55f), 48, 4);
                b.torus(center + up * (h * side), axes[2], r, line, edge * glm::vec4(1, 1, 1, 0.55f), 48, 4);
            }
            for (const glm::vec3& side : {axes[0], -axes[0], axes[2], -axes[2]}) {
                b.cylinder(center + side * r - up * h, center + side * r + up * h, line, edge, 6);
            }
            break;
        }
    }
}

void EditorViewportClient::drawLightOf(const Scene& scene, entt::entity e) {
    const auto* light = scene.registry().try_get<LightComponent>(e);
    if (light == nullptr) return;
    const CameraView view = camera_.view(lastAspect_);
    const glm::vec3 forward = -glm::normalize(glm::vec3(glm::inverse(view.view)[2]));
    render::OverlayBuilder b(overlay_, forward);
    const glm::mat4 world = scene.worldMatrix(e);
    const glm::vec3 position(world[3]);
    const glm::vec3 axisX = glm::normalize(glm::vec3(world[0]));
    const glm::vec3 axisY = glm::normalize(glm::vec3(world[1]));
    const glm::vec3 dir = -glm::normalize(glm::vec3(world[2]));  // lights shine along local -Z
    const float line = std::max(glm::distance(view.position, position) * 0.0012f, 0.002f);
    const glm::vec4 color(glm::mix(light->color / std::max({light->color.r, light->color.g, light->color.b, 1e-4f}),
                                   glm::vec3(1.0f), 0.3f),
                          0.85f);
    switch (light->type) {
        case LightType::Point:
            for (const glm::vec3 axis : {glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1)}) {
                b.torus(position, axis, light->range, line, color, 64, 4);
            }
            break;
        case LightType::Spot: {
            const float angle = glm::radians(std::clamp(light->spotAngleDeg, 1.0f, 89.0f));
            const glm::vec3 end = position + dir * light->range * std::cos(angle);
            const float radius = light->range * std::sin(angle);
            b.torus(end, dir, radius, line, color, 64, 4);
            for (const glm::vec3 side : {axisX, -axisX, axisY, -axisY}) b.cylinder(position, end + side * radius, line, color, 6);
            break;
        }
        case LightType::Directional: {
            // An arrow along the light's direction, a few metres long.
            const float length = std::max(glm::distance(view.position, position) * 0.15f, 0.5f);
            const glm::vec3 tip = position + dir * length;
            b.cylinder(position, tip - dir * (length * 0.2f), line * 1.5f, color, 8);
            b.cone(tip - dir * (length * 0.2f), tip, length * 0.06f, color);
            break;
        }
    }
}

void EditorViewportClient::drawRemoteMarkers(const Scene& scene) {
    const CameraView view = camera_.view(lastAspect_);
    const glm::vec3 eye(glm::inverse(view.view)[3]);
    const glm::vec3 viewForward = -glm::normalize(glm::vec3(glm::inverse(view.view)[2]));
    render::OverlayBuilder b(overlay_, viewForward);
    for (const RemoteMarker& m : remoteMarkers) {
        // What they have selected: a wire box around its bounds.
        if (const entt::entity e = scene.findByUuid(m.selection); e != entt::null) {
            const Aabb box = localBounds(scene, e, assets).value_or(Aabb{glm::vec3(-0.5f), glm::vec3(0.5f)});
            const glm::mat4 world = scene.worldMatrix(e);
            const glm::vec3 localCenter = (box.min + box.max) * 0.5f;
            const glm::vec3 half = (box.max - box.min) * 0.5f + glm::vec3(0.02f);
            const glm::vec3 center(world * glm::vec4(localCenter, 1.0f));
            const glm::vec3 axes[3] = {glm::vec3(world[0]) * half.x, glm::vec3(world[1]) * half.y,
                                       glm::vec3(world[2]) * half.z};
            const float line = std::max(glm::distance(eye, center) * 0.0015f, 0.003f);
            b.wireBox(center, axes, line, m.color);
        }
        // Their camera: a small body with a lens, sized to stay readable at any distance.
        if (!m.hasPose) continue;
        const float distance = glm::distance(eye, m.position);
        if (distance < 0.3f) continue;  // we are standing in it
        const float s = std::clamp(distance * 0.03f, 0.08f, 3.0f);
        const glm::vec3 f = glm::length(m.forward) > 1e-4f ? glm::normalize(m.forward) : glm::vec3(0, 0, -1);
        const glm::vec3 up0 = std::abs(f.y) > 0.98f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
        const glm::vec3 r = glm::normalize(glm::cross(f, up0));
        const glm::vec3 u = glm::cross(r, f);
        const glm::vec3 body[3] = {r * (0.35f * s), u * (0.25f * s), f * (0.45f * s)};
        b.solidBox(m.position - f * (0.2f * s), body, m.color * glm::vec4(0.85f, 0.85f, 0.85f, 1.0f));
        b.cone(m.position + f * (0.9f * s), m.position + f * (0.2f * s), 0.35f * s, m.color * glm::vec4(1, 1, 1, 0.75f));
    }
}

bool EditorViewportClient::viewportMousePressed(glm::vec2 ndc, Qt::MouseButton button, Qt::KeyboardModifiers modifiers) {
    pressModifiers_ = modifiers;
    brushModifiers_ = modifiers;
    if (button == Qt::LeftButton && !ctx_.isPlaying() && ctx_.scene() != nullptr && mode2D &&
        tilemap != nullptr && tilemap->isPaintActive()) {
        const Ray ray = rayFromNdc(viewportCamera(lastAspect_), ndc);
        if (auto xy = rayToXYPlane(ray)) {
            tilemap->paintAtWorldXY(*xy, (modifiers & Qt::ShiftModifier) != 0);
            tilePainting_ = true;
        }
        return true;
    }
    if (button == Qt::LeftButton && !ctx_.isPlaying() && ctx_.scene() != nullptr && landscape != nullptr &&
        landscape->isBrushActive()) {
        const Ray ray = rayFromNdc(viewportCamera(lastAspect_), ndc);
        brushHover_ = raycastTerrain(*ctx_.scene(), ray.origin, ray.direction, projectRoot);
        if (brushHover_ && landscape->beginStroke(*brushHover_, (modifiers & Qt::ShiftModifier) != 0)) {
            brushDragging_ = true;
            return true;
        }
        return true;  // keep brush mode active instead of picking objects
    }
    if (button != Qt::LeftButton || !gizmoVisible()) return false;
    Scene& scene = *ctx_.scene();
    if (colliderGizmo_.begin(scene, ctx_.selectedEntity(), viewportCamera(lastAspect_), ndc)) {
        dragTarget_ = ctx_.selectedUuid();
        return true;
    }
    if (!gizmo_.begin(scene, ctx_.selectedEntity(), viewportCamera(lastAspect_), ndc)) return false;
    dragTarget_ = ctx_.selectedUuid();
    // The rest of the selection follows the primary as a group.
    groupStart_.clear();
    primaryWorldStart_ = scene.worldMatrix(ctx_.selectedEntity());
    for (entt::entity e : ctx_.selectedRoots()) {
        if (e == ctx_.selectedEntity()) continue;
        groupStart_.push_back({scene.uuidOf(e), scene.registry().get<TransformComponent>(e), scene.worldMatrix(e)});
    }
    return true;
}

void EditorViewportClient::moveGroup(Scene& scene) {
    if (groupStart_.empty()) return;
    const entt::entity primary = scene.findByUuid(dragTarget_);
    if (primary == entt::null) return;
    scene.updateWorldTransforms();
    const glm::mat4 delta = scene.worldMatrix(primary) * glm::inverse(primaryWorldStart_);
    for (const GroupMember& m : groupStart_) {
        const entt::entity e = scene.findByUuid(m.id);
        if (e == entt::null) continue;
        glm::mat4 local = delta * m.world;
        const entt::entity parent = scene.parentOf(e);
        if (parent != entt::null) local = glm::inverse(scene.worldMatrix(parent)) * local;
        setTransformFromMatrix(scene.registry().get<TransformComponent>(e), local);
    }
}

void EditorViewportClient::viewportMouseMoved(glm::vec2 ndc, Qt::KeyboardModifiers modifiers) {
    Scene* scene = ctx_.scene();
    brushModifiers_ = modifiers;
    if (scene != nullptr && !ctx_.isPlaying() && tilePainting_ && mode2D && tilemap != nullptr) {
        const Ray ray = rayFromNdc(viewportCamera(lastAspect_), ndc);
        if (auto xy = rayToXYPlane(ray)) {
            tilemap->paintAtWorldXY(*xy, (modifiers & Qt::ShiftModifier) != 0);
        }
        return;
    }
    if (scene != nullptr && !ctx_.isPlaying() && landscape != nullptr && landscape->isBrushActive()) {
        const Ray ray = rayFromNdc(viewportCamera(lastAspect_), ndc);
        brushHover_ = raycastTerrain(*scene, ray.origin, ray.direction, projectRoot);
        if (brushDragging_ && brushHover_) {
            landscape->continueStroke(*brushHover_, 1.0f / 60.0f, (modifiers & Qt::ShiftModifier) != 0);
        }
        return;
    }
    if (!gizmoVisible()) return;
    if (colliderGizmo_.active()) {
        const entt::entity target = scene->findByUuid(dragTarget_);
        colliderGizmo_.drag(*scene, target, viewportCamera(lastAspect_), ndc, (modifiers & Qt::ControlModifier) != 0);
        ctx_.notifyValuesChanged(nullptr);
    } else if (gizmo_.active()) {
        const entt::entity target = scene->findByUuid(dragTarget_);
        gizmo_.drag(*scene, target, viewportCamera(lastAspect_), ndc, (modifiers & Qt::ControlModifier) != 0);
        moveGroup(*scene);
        ctx_.notifyValuesChanged(nullptr);  // live inspector values; recorded once on release
    } else {
        colliderGizmo_.hover(*scene, ctx_.selectedEntity(), viewportCamera(lastAspect_), ndc);
        gizmo_.hover(*scene, ctx_.selectedEntity(), viewportCamera(lastAspect_), ndc);
    }
}

void EditorViewportClient::viewportMouseReleased(glm::vec2, Qt::MouseButton button) {
    if (button == Qt::LeftButton && tilePainting_) {
        tilePainting_ = false;
        return;
    }
    if (button == Qt::LeftButton && brushDragging_) {
        brushDragging_ = false;
        if (landscape != nullptr) landscape->endStroke();
        return;
    }
    if (button == Qt::LeftButton && colliderGizmo_.active()) {
        const auto kind = colliderGizmo_.activeKind();
        const auto prev3D = colliderGizmo_.startCollider3D();
        const auto prevBox2D = colliderGizmo_.startBox2D();
        const auto prevCircle2D = colliderGizmo_.startCircle2D();
        colliderGizmo_.end();
        if (Scene* scene = ctx_.scene()) {
            const entt::entity target = scene->findByUuid(dragTarget_);
            if (target != entt::null) {
                if ((kind == ColliderGizmo::TargetKind::Box3D || kind == ColliderGizmo::TargetKind::Sphere3D ||
                     kind == ColliderGizmo::TargetKind::Capsule3D) &&
                    prev3D && scene->registry().all_of<ColliderComponent>(target)) {
                    const ColliderComponent after = scene->registry().get<ColliderComponent>(target);
                    scene->registry().get<ColliderComponent>(target) = *prev3D;
                    ctx_.edit(QObject::tr("Resize Collider"), [id = dragTarget_, after](Scene& s) {
                        const entt::entity e = s.findByUuid(id);
                        if (e != entt::null && s.registry().all_of<ColliderComponent>(e)) {
                            s.registry().get<ColliderComponent>(e) = after;
                        }
                    });
                } else if (kind == ColliderGizmo::TargetKind::Box2D && prevBox2D &&
                           scene->registry().all_of<BoxCollider2DComponent>(target)) {
                    const BoxCollider2DComponent after = scene->registry().get<BoxCollider2DComponent>(target);
                    scene->registry().get<BoxCollider2DComponent>(target) = *prevBox2D;
                    ctx_.edit(QObject::tr("Resize Box Collider 2D"), [id = dragTarget_, after](Scene& s) {
                        const entt::entity e = s.findByUuid(id);
                        if (e != entt::null && s.registry().all_of<BoxCollider2DComponent>(e)) {
                            s.registry().get<BoxCollider2DComponent>(e) = after;
                        }
                    });
                } else if (kind == ColliderGizmo::TargetKind::Circle2D && prevCircle2D &&
                           scene->registry().all_of<CircleCollider2DComponent>(target)) {
                    const CircleCollider2DComponent after = scene->registry().get<CircleCollider2DComponent>(target);
                    scene->registry().get<CircleCollider2DComponent>(target) = *prevCircle2D;
                    ctx_.edit(QObject::tr("Resize Circle Collider 2D"), [id = dragTarget_, after](Scene& s) {
                        const entt::entity e = s.findByUuid(id);
                        if (e != entt::null && s.registry().all_of<CircleCollider2DComponent>(e)) {
                            s.registry().get<CircleCollider2DComponent>(e) = after;
                        }
                    });
                }
            }
        }
        dragTarget_ = Uuid{};
        return;
    }
    if (button != Qt::LeftButton || !gizmo_.active()) return;
    gizmo_.end();
    static const char* kNames[] = {"Move", "Rotate", "Scale"};
    const QString text = QObject::tr(kNames[static_cast<int>(gizmo_.mode())]);
    if (groupStart_.empty()) {
        ctx_.commitTransform(dragTarget_, text, gizmo_.startTransform());
    } else {
        std::vector<std::pair<Uuid, TransformComponent>> before{{dragTarget_, gizmo_.startTransform()}};
        for (const GroupMember& m : groupStart_) before.emplace_back(m.id, m.transform);
        ctx_.commitTransforms(text, before);
    }
    groupStart_.clear();
    dragTarget_ = Uuid{};
}

const Scene* EditorViewportClient::viewportScene() const { return ctx_.scene(); }

CameraView EditorViewportClient::viewportCamera(float aspect) const {
    lastAspect_ = aspect;
    if (viewingThroughSceneCamera()) return sceneCameraView(*ctx_.scene(), aspect);
    if (mode2D) {
        const glm::mat4 world = glm::translate(glm::mat4(1.0f), glm::vec3(camera2DPos.x, camera2DPos.y, 10.0f));
        return makeOrthoCameraView(world, orthoSize2D, 0.05f, 1000.0f, aspect);
    }
    return camera_.view(aspect);
}

render::RenderSettings EditorViewportClient::viewportSettings() const {
    render::RenderSettings s;
    s.temporalAntiAliasing = !mode2D;
    s.renderScale = mode2D ? 1.0f : renderScale;
    s.screenSpaceReflections = screenSpaceReflections && !mode2D;
    s.gpuOcclusionCulling = gpuOcclusionCulling;
    s.sdfGlobalIllumination = sdfGlobalIllumination;
    s.restirDirectLighting = restirDirectLighting;
    s.tonemapper = tonemapper;
    s.showGrid = showGrid && !viewingThroughSceneCamera();
    s.grid2D = mode2D;
    s.gridCellSize = mode2D ? (100.0f / std::max(pixelsPerUnit, 1.0f)) : 1.0f;
    s.selected = ctx_.isPlaying() ? entt::entity{entt::null} : ctx_.selectedEntity();
    if (!ctx_.isPlaying() && ctx_.scene() != nullptr && ctx_.selection().size() > 1) {
        for (Uuid id : ctx_.selection()) {
            const entt::entity e = ctx_.scene()->findByUuid(id);
            if (e != entt::null && e != s.selected) s.alsoSelected.push_back(e);
        }
    }
    s.overlay = overlay_.empty() ? nullptr : &overlay_;
    s.sprites = sprites_.empty() ? nullptr : &sprites_;
    s.assets = assets;
    s.hud = ctx_.isPlaying() ? hud : nullptr;
    s.debug = ctx_.isPlaying() ? debug : nullptr;
    return s;
}

Ray EditorViewportClient::rayAt(glm::vec2 ndc) const { return rayFromNdc(viewportCamera(lastAspect_), ndc); }

void EditorViewportClient::viewportClicked(glm::vec2 ndc) {
    const Scene* scene = ctx_.scene();
    // While playing, clicks belong to the game (its buttons); select in the Hierarchy instead.
    if (scene == nullptr || ctx_.isPlaying()) return;
    if (landscape != nullptr && landscape->isBrushActive()) return;
    if (mode2D && tilemap != nullptr && tilemap->isPaintActive()) return;
    const Ray ray = rayFromNdc(viewportCamera(lastAspect_), ndc);
    entt::entity hit = entt::null;
    if (!sprites_.empty() && viewportPixels.x > 0.0f) {  // icons are on top, so they win
        const glm::vec2 pixel((ndc.x * 0.5f + 0.5f) * viewportPixels.x, (ndc.y * 0.5f + 0.5f) * viewportPixels.y);
        hit = SceneIcons::pick(sprites_, viewportCamera(lastAspect_), viewportPixels, pixel);
    }
    if (hit == entt::null) hit = pickEntity(*scene, ray, assets);
    if (pressModifiers_ & (Qt::ControlModifier | Qt::ShiftModifier)) {
        if (hit != entt::null) ctx_.toggleSelected(scene->uuidOf(hit));  // add to / remove from the selection
        return;
    }
    ctx_.select(hit == entt::null ? Uuid{} : scene->uuidOf(hit));
}

void EditorViewportClient::frameEntity(entt::entity e) {
    const Scene* scene = ctx_.scene();
    if (scene == nullptr || e == entt::null) return;
    const glm::mat4 world = scene->worldMatrix(e);
    const glm::vec3 center(world[3]);
    const float size = std::max({glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])),
                                 glm::length(glm::vec3(world[2])), 0.5f});
    if (mode2D) {
        camera2DPos = {center.x, center.y};
        orthoSize2D = std::clamp(size * 2.5f, 1.0f, 60.0f);
        return;
    }
    const float distance = std::clamp(size * 2.5f, 1.5f, 200.0f);
    camera_.setPosition(center - camera_.forward() * distance);
    camera_.lookAt(center);
}

void EditorViewportClient::frameSelection() { frameEntity(ctx_.selectedEntity()); }

bool EditorViewportClient::viewportKeyPressed(int key, Qt::KeyboardModifiers modifiers) {
    if (!ctx_.isPlaying() && mode2D && tilemap != nullptr && tilemap->isPaintActive() && key == Qt::Key_Escape) {
        tilemap->setPaintActive(false);
        return true;
    }
    if (!ctx_.isPlaying() && landscape != nullptr && landscape->isBrushActive()) {
        if (key == Qt::Key_BracketLeft) {
            landscape->adjustBrushRadius(0.85f);
            return true;
        }
        if (key == Qt::Key_BracketRight) {
            landscape->adjustBrushRadius(1.18f);
            return true;
        }
        if (key == Qt::Key_Escape) {
            landscape->setMode(LandscapeMode::Off);
            return true;
        }
    }
    return onShortcut ? onShortcut(key, modifiers) : false;
}

} // namespace lumora::editor
