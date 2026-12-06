#include "scene/ComponentRegistry.hpp"

#include "scene/Components.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#if defined(__ANDROID__)
#include <locale>
#include <sstream>
#endif

namespace lumora {

const FieldDesc* ComponentDesc::findField(std::string_view fieldId) const {
    const auto it = std::ranges::find(fields, fieldId, &FieldDesc::id);
    return it == fields.end() ? nullptr : &*it;
}

namespace {

std::string categoryOf(std::string_view id) {
    static const std::pair<std::string_view, std::string_view> kCategories[] = {
        {"MeshRenderer", "Rendering"}, {"Light", "Rendering"},       {"Decal", "Rendering"},
        {"ParticleEmitter", "Rendering"}, {"ReflectionProbe", "Rendering"}, {"LightProbeVolume", "Rendering"}, {"Terrain", "Environment"},
        {"Water", "Environment"},      {"Foliage", "Environment"},   {"RigidBody", "Physics"},
        {"Collider", "Physics"},       {"CharacterController", "Physics"}, {"Joint", "Physics"},
        {"Ragdoll", "Physics"},        {"Vehicle", "Physics"},       {"Animator", "Animation"},
        {"Skin", "Animation"},         {"ModelNode", "Animation"},   {"NavAgent", "Navigation"},
        {"AudioSource", "Audio"},      {"Script", "Scripting"},    {"Timeline", "Animation"},
        {"NetworkIdentity", "Networking"},
    };
    for (const auto& [component, category] : kCategories) {
        if (component == id) return std::string(category);
    }
    return "Core";  // Transform, Camera, Rotator, Oscillator, and anything new
}

} // namespace

void ComponentRegistry::add(ComponentDesc desc) {
    if (desc.category == "Core") desc.category = categoryOf(desc.id);
    components_.push_back(std::move(desc));
}

const ComponentDesc* ComponentRegistry::find(std::string_view id) const {
    const auto it = std::ranges::find(components_, id, &ComponentDesc::id);
    return it == components_.end() ? nullptr : &*it;
}

namespace {

FieldDesc ranged(FieldDesc f, float min, float max, float step) {
    f.min = min;
    f.max = max;
    f.step = step;
    return f;
}

FieldDesc enumerated(FieldDesc f, std::vector<std::string> labels) {
    f.enumLabels = std::move(labels);
    return f;
}

ComponentRegistry makeBuiltin() {
    using R = ComponentRegistry;
    ComponentRegistry reg;

    {
        auto d = R::describe<TransformComponent>("Transform", "Transform");
        d.userAddable = false;
        d.removable = false;
        d.fields = {
            ranged(R::field(&TransformComponent::position, "position", "Position", FieldKind::Vec3), -1e6f, 1e6f, 0.1f),
            ranged(R::field(&TransformComponent::rotationDeg, "rotation", "Rotation", FieldKind::Vec3), -36000.0f, 36000.0f, 1.0f),
            ranged(R::field(&TransformComponent::scale, "scale", "Scale", FieldKind::Vec3), -1e4f, 1e4f, 0.05f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<MeshRendererComponent>("MeshRenderer", "Mesh Renderer");
        d.fields = {
            enumerated(R::field(&MeshRendererComponent::mesh, "mesh", "Mesh", FieldKind::Enum),
                       {"Cube", "Sphere", "Plane", "Cylinder"}),
            R::field(&MeshRendererComponent::meshAsset, "meshAsset", "Mesh Asset", FieldKind::Asset),
            R::field(&MeshRendererComponent::material, "material", "Material", FieldKind::Asset),
            R::field(&MeshRendererComponent::baseColor, "baseColor", "Base Color", FieldKind::Color),
            ranged(R::field(&MeshRendererComponent::metallic, "metallic", "Metallic", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&MeshRendererComponent::roughness, "roughness", "Roughness", FieldKind::Float), 0.02f, 1.0f, 0.01f),
            R::field(&MeshRendererComponent::emissive, "emissive", "Emissive", FieldKind::Color),
            ranged(R::field(&MeshRendererComponent::emissiveStrength, "emissiveStrength", "Emissive Strength", FieldKind::Float), 0.0f, 1000.0f, 0.1f),
            enumerated(R::field(&MeshRendererComponent::pattern, "pattern", "Pattern", FieldKind::Enum),
                       {"None", "Grid", "Checker"}),
            R::field(&MeshRendererComponent::baseColorTexture, "baseColorTexture", "Base Color Map", FieldKind::Asset),
            R::field(&MeshRendererComponent::metallicRoughnessTexture, "metallicRoughnessTexture", "Metal/Rough Map", FieldKind::Asset),
            R::field(&MeshRendererComponent::normalTexture, "normalTexture", "Normal Map", FieldKind::Asset),
            R::field(&MeshRendererComponent::emissiveTexture, "emissiveTexture", "Emissive Map", FieldKind::Asset),
            R::field(&MeshRendererComponent::occlusionTexture, "occlusionTexture", "Occlusion Map", FieldKind::Asset),
            ranged(R::field(&MeshRendererComponent::normalStrength, "normalStrength", "Normal Strength", FieldKind::Float), 0.0f, 4.0f, 0.05f),
            R::field(&MeshRendererComponent::visible, "visible", "Visible", FieldKind::Bool),
            ranged(R::field(&MeshRendererComponent::alphaCutoff, "alphaCutoff", "Alpha Cutoff (-1 = model)", FieldKind::Float), -1.0f, 1.0f, 0.01f),
            R::field(&MeshRendererComponent::doubleSided, "doubleSided", "Two-Sided", FieldKind::Bool),
            ranged(R::field(&MeshRendererComponent::opacity, "opacity", "Opacity", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&MeshRendererComponent::dirtAmount, "dirtAmount", "Dirt Level", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&MeshRendererComponent::dirtRoughness, "dirtRoughness", "Dirt Roughness", FieldKind::Float), 0.02f, 1.0f, 0.01f),
            R::field(&MeshRendererComponent::dirtColor, "dirtColor", "Dirt Color", FieldKind::Color),
            R::field(&MeshRendererComponent::dirtTexture, "dirtTexture", "Dirt Texture", FieldKind::Asset),
            ranged(R::field(&MeshRendererComponent::dirtTiling, "dirtTiling", "Dirt Tiling", FieldKind::Float), 0.05f, 50.0f, 0.1f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<LightComponent>("Light", "Light");
        d.fields = {
            enumerated(R::field(&LightComponent::type, "type", "Type", FieldKind::Enum), {"Directional", "Point", "Spot"}),
            R::field(&LightComponent::color, "color", "Color", FieldKind::Color),
            ranged(R::field(&LightComponent::intensity, "intensity", "Intensity", FieldKind::Float), 0.0f, 100000.0f, 0.1f),
            ranged(R::field(&LightComponent::range, "range", "Range", FieldKind::Float), 0.01f, 10000.0f, 0.1f),
            ranged(R::field(&LightComponent::spotAngleDeg, "spotAngle", "Spot Angle", FieldKind::Float), 1.0f, 89.0f, 0.5f),
            ranged(R::field(&LightComponent::spotSoftness, "spotSoftness", "Spot Softness", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            R::field(&LightComponent::castShadows, "castShadows", "Cast Shadows", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<CameraComponent>("Camera", "Camera");
        d.fields = {
            R::field(&CameraComponent::orthographic, "orthographic", "Orthographic (2D)", FieldKind::Bool),
            ranged(R::field(&CameraComponent::orthoSize, "orthoSize", "Ortho Size", FieldKind::Float), 0.1f, 500.0f, 0.25f),
            ranged(R::field(&CameraComponent::fovDeg, "fov", "Field of View", FieldKind::Float), 5.0f, 170.0f, 0.5f),
            ranged(R::field(&CameraComponent::nearPlane, "near", "Near Plane", FieldKind::Float), 0.001f, 100.0f, 0.01f),
            ranged(R::field(&CameraComponent::farPlane, "far", "Far Plane", FieldKind::Float), 1.0f, 100000.0f, 10.0f),
            R::field(&CameraComponent::primary, "primary", "Primary", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto vec2Part = [](auto member, int axis, std::string id, std::string label, float mn, float mx, float step) {
            using Comp = std::remove_reference_t<decltype(std::declval<SpriteRendererComponent>())>;
            (void)sizeof(Comp);
            FieldDesc f;
            f.id = std::move(id);
            f.label = std::move(label);
            f.kind = FieldKind::Float;
            f.min = mn;
            f.max = mx;
            f.step = step;
            f.get = [member, axis](const entt::registry& r, entt::entity e) -> FieldValue {
                return (r.get<SpriteRendererComponent>(e).*member)[axis];
            };
            f.set = [member, axis](entt::registry& r, entt::entity e, const FieldValue& v) {
                if (const float* fv = std::get_if<float>(&v)) (r.get<SpriteRendererComponent>(e).*member)[axis] = *fv;
            };
            return f;
        };
        auto d = R::describe<SpriteRendererComponent>("SpriteRenderer", "Sprite Renderer (2D)");
        d.category = "2D";
        d.fields = {
            R::field(&SpriteRendererComponent::texture, "texture", "Sprite Texture", FieldKind::Asset),
            R::field(&SpriteRendererComponent::normalTexture, "normalTexture", "Normal Map (2D)", FieldKind::Asset),
            ranged(R::field(&SpriteRendererComponent::normalStrength, "normalStrength", "Normal Strength", FieldKind::Float), 0.0f, 4.0f, 0.05f),
            R::field(&SpriteRendererComponent::receiveLight2D, "receiveLight2D", "Receive 2D Light", FieldKind::Bool),
            R::field(&SpriteRendererComponent::color, "color", "Color", FieldKind::Color),
            ranged(R::field(&SpriteRendererComponent::opacity, "opacity", "Opacity", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            R::field(&SpriteRendererComponent::flipX, "flipX", "Flip X", FieldKind::Bool),
            R::field(&SpriteRendererComponent::flipY, "flipY", "Flip Y", FieldKind::Bool),
            ranged(R::field(&SpriteRendererComponent::sortingLayer, "sortingLayer", "Sorting Layer", FieldKind::Int), -100, 100, 1),
            ranged(R::field(&SpriteRendererComponent::orderInLayer, "orderInLayer", "Order In Layer", FieldKind::Int), -1000, 1000, 1),
            ranged(R::field(&SpriteRendererComponent::pixelsPerUnit, "pixelsPerUnit", "Pixels Per Unit", FieldKind::Float), 1.0f, 2048.0f, 1.0f),
            vec2Part(&SpriteRendererComponent::size, 0, "sizeX", "Size X", 0.01f, 1000.0f, 0.1f),
            vec2Part(&SpriteRendererComponent::size, 1, "sizeY", "Size Y", 0.01f, 1000.0f, 0.1f),
            vec2Part(&SpriteRendererComponent::uvRect, 0, "uvU0", "UV Min X", 0.0f, 1.0f, 0.01f),
            vec2Part(&SpriteRendererComponent::uvRect, 1, "uvV0", "UV Min Y", 0.0f, 1.0f, 0.01f),
            vec2Part(&SpriteRendererComponent::uvRect, 2, "uvU1", "UV Max X", 0.0f, 1.0f, 0.01f),
            vec2Part(&SpriteRendererComponent::uvRect, 3, "uvV1", "UV Max Y", 0.0f, 1.0f, 0.01f),
            R::field(&SpriteRendererComponent::visible, "visible", "Visible", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<SpriteAnimatorComponent>("SpriteAnimator", "Sprite Animator (2D)");
        d.category = "2D";
        d.fields = {
            ranged(R::field(&SpriteAnimatorComponent::columns, "columns", "Columns", FieldKind::Int), 1, 64, 1),
            ranged(R::field(&SpriteAnimatorComponent::rows, "rows", "Rows", FieldKind::Int), 1, 64, 1),
            ranged(R::field(&SpriteAnimatorComponent::startFrame, "startFrame", "Start Frame", FieldKind::Int), 0, 4096, 1),
            ranged(R::field(&SpriteAnimatorComponent::frameCount, "frameCount", "Frame Count", FieldKind::Int), 1, 4096, 1),
            ranged(R::field(&SpriteAnimatorComponent::fps, "fps", "FPS", FieldKind::Float), 0.1f, 120.0f, 1.0f),
            R::field(&SpriteAnimatorComponent::loop, "loop", "Loop", FieldKind::Bool),
            R::field(&SpriteAnimatorComponent::playing, "playing", "Playing", FieldKind::Bool),
            ranged(R::field(&SpriteAnimatorComponent::currentFrame, "currentFrame", "Current Frame", FieldKind::Int), 0, 4096, 1),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<TilemapComponent>("Tilemap", "Tilemap (2D)");
        d.category = "2D";
        d.fields = {
            R::field(&TilemapComponent::tilesetTexture, "tilesetTexture", "Tileset Texture", FieldKind::Asset),
            ranged(R::field(&TilemapComponent::tileColumns, "tileColumns", "Tileset Columns", FieldKind::Int), 1, 64, 1),
            ranged(R::field(&TilemapComponent::tileRows, "tileRows", "Tileset Rows", FieldKind::Int), 1, 64, 1),
            ranged(R::field(&TilemapComponent::cellSize, "cellSize", "Cell Size", FieldKind::Float), 0.1f, 100.0f, 0.1f),
            ranged(R::field(&TilemapComponent::width, "width", "Grid Width", FieldKind::Int), 1, 256, 1),
            ranged(R::field(&TilemapComponent::height, "height", "Grid Height", FieldKind::Int), 1, 256, 1),
            ranged(R::field(&TilemapComponent::sortingLayer, "sortingLayer", "Sorting Layer", FieldKind::Int), -100, 100, 1),
            ranged(R::field(&TilemapComponent::orderInLayer, "orderInLayer", "Order In Layer", FieldKind::Int), -1000, 1000, 1),
            R::field(&TilemapComponent::tint, "tint", "Tint", FieldKind::Color),
            R::field(&TilemapComponent::tilesCsv, "tilesCsv", "Tiles CSV", FieldKind::String),
            R::field(&TilemapComponent::generateColliders, "generateColliders", "Generate Colliders", FieldKind::Bool),
            R::field(&TilemapComponent::autoTile, "autoTile", "Auto-Tile (Rule Tiles)", FieldKind::Bool),
            R::field(&TilemapComponent::castShadows2D, "castShadows2D", "Cast 2D Shadows", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<Light2DComponent>("Light2D", "Light 2D");
        d.category = "2D";
        using L = Light2DComponent;
        d.fields = {
            enumerated(R::field(&L::type, "type", "Type", FieldKind::Enum), {"Point", "Spot", "Ambient"}),
            R::field(&L::color, "color", "Color", FieldKind::Color),
            ranged(R::field(&L::intensity, "intensity", "Intensity", FieldKind::Float), 0.0f, 50.0f, 0.1f),
            ranged(R::field(&L::radius, "radius", "Radius", FieldKind::Float), 0.1f, 200.0f, 0.25f),
            ranged(R::field(&L::falloff, "falloff", "Falloff", FieldKind::Float), 0.2f, 8.0f, 0.1f),
            ranged(R::field(&L::innerAngleDeg, "innerAngleDeg", "Inner Angle", FieldKind::Float), 1.0f, 179.0f, 1.0f),
            ranged(R::field(&L::outerAngleDeg, "outerAngleDeg", "Outer Angle", FieldKind::Float), 1.0f, 180.0f, 1.0f),
            R::field(&L::castShadows, "castShadows", "Cast Shadows", FieldKind::Bool),
            ranged(R::field(&L::shadowSoftness, "shadowSoftness", "Shadow Softness", FieldKind::Float), 0.0f, 2.0f, 0.02f),
            ranged(R::field(&L::lightZ, "lightZ", "Normal Z Height", FieldKind::Float), 0.05f, 20.0f, 0.1f),
        };
        reg.add(std::move(d));
    }
    {
        auto scField = [](glm::vec2 ShadowCaster2DComponent::*member, int axis, std::string id, std::string label, float mn, float mx) {
            FieldDesc f;
            f.id = std::move(id);
            f.label = std::move(label);
            f.kind = FieldKind::Float;
            f.min = mn;
            f.max = mx;
            f.step = 0.05f;
            f.get = [member, axis](const entt::registry& r, entt::entity e) -> FieldValue {
                return (r.get<ShadowCaster2DComponent>(e).*member)[axis];
            };
            f.set = [member, axis](entt::registry& r, entt::entity e, const FieldValue& v) {
                if (const float* fv = std::get_if<float>(&v)) (r.get<ShadowCaster2DComponent>(e).*member)[axis] = *fv;
            };
            return f;
        };
        auto d = R::describe<ShadowCaster2DComponent>("ShadowCaster2D", "Shadow Caster 2D");
        d.category = "2D";
        d.fields = {
            scField(&ShadowCaster2DComponent::size, 0, "sizeX", "Size X", 0.05f, 500.0f),
            scField(&ShadowCaster2DComponent::size, 1, "sizeY", "Size Y", 0.05f, 500.0f),
            scField(&ShadowCaster2DComponent::offset, 0, "offsetX", "Offset X", -100.0f, 100.0f),
            scField(&ShadowCaster2DComponent::offset, 1, "offsetY", "Offset Y", -100.0f, 100.0f),
            R::field(&ShadowCaster2DComponent::selfShadow, "selfShadow", "Self Shadow", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto cfField = [](glm::vec2 Camera2DFollowComponent::*member, int axis, std::string id, std::string label, float mn, float mx) {
            FieldDesc f;
            f.id = std::move(id);
            f.label = std::move(label);
            f.kind = FieldKind::Float;
            f.min = mn;
            f.max = mx;
            f.step = 0.1f;
            f.get = [member, axis](const entt::registry& r, entt::entity e) -> FieldValue {
                return (r.get<Camera2DFollowComponent>(e).*member)[axis];
            };
            f.set = [member, axis](entt::registry& r, entt::entity e, const FieldValue& v) {
                if (const float* fv = std::get_if<float>(&v)) (r.get<Camera2DFollowComponent>(e).*member)[axis] = *fv;
            };
            return f;
        };
        auto d = R::describe<Camera2DFollowComponent>("Camera2DFollow", "Camera 2D Follow");
        d.category = "2D";
        using C = Camera2DFollowComponent;
        d.fields = {
            R::field(&C::targetName, "targetName", "Target Entity", FieldKind::String),
            ranged(R::field(&C::smoothSpeed, "smoothSpeed", "Smooth Speed", FieldKind::Float), 0.1f, 60.0f, 0.5f),
            cfField(&C::offset, 0, "offsetX", "Offset X", -100.0f, 100.0f),
            cfField(&C::offset, 1, "offsetY", "Offset Y", -100.0f, 100.0f),
            cfField(&C::deadzone, 0, "deadzoneX", "Deadzone X", 0.0f, 50.0f),
            cfField(&C::deadzone, 1, "deadzoneY", "Deadzone Y", 0.0f, 50.0f),
            R::field(&C::useConfiner, "useConfiner", "Use Confiner", FieldKind::Bool),
            cfField(&C::boundsMin, 0, "boundsMinX", "Bounds Min X", -10000.0f, 10000.0f),
            cfField(&C::boundsMin, 1, "boundsMinY", "Bounds Min Y", -10000.0f, 10000.0f),
            cfField(&C::boundsMax, 0, "boundsMaxX", "Bounds Max X", -10000.0f, 10000.0f),
            cfField(&C::boundsMax, 1, "boundsMaxY", "Bounds Max Y", -10000.0f, 10000.0f),
            ranged(R::field(&C::shakeIntensity, "shakeIntensity", "Shake Intensity", FieldKind::Float), 0.0f, 20.0f, 0.05f),
            ranged(R::field(&C::shakeDuration, "shakeDuration", "Shake Duration", FieldKind::Float), 0.0f, 30.0f, 0.05f),
            ranged(R::field(&C::shakeFrequency, "shakeFrequency", "Shake Frequency", FieldKind::Float), 1.0f, 120.0f, 1.0f),
        };
        reg.add(std::move(d));
    }
    {
        auto pxField = [](glm::vec2 Parallax2DComponent::*member, int axis, std::string id, std::string label, float mn, float mx) {
            FieldDesc f;
            f.id = std::move(id);
            f.label = std::move(label);
            f.kind = FieldKind::Float;
            f.min = mn;
            f.max = mx;
            f.step = 0.05f;
            f.get = [member, axis](const entt::registry& r, entt::entity e) -> FieldValue {
                return (r.get<Parallax2DComponent>(e).*member)[axis];
            };
            f.set = [member, axis](entt::registry& r, entt::entity e, const FieldValue& v) {
                if (const float* fv = std::get_if<float>(&v)) (r.get<Parallax2DComponent>(e).*member)[axis] = *fv;
            };
            return f;
        };
        auto d = R::describe<Parallax2DComponent>("Parallax2D", "Parallax Background 2D");
        d.category = "2D";
        using P = Parallax2DComponent;
        d.fields = {
            pxField(&P::factor, 0, "factorX", "Parallax X", -2.0f, 2.0f),
            pxField(&P::factor, 1, "factorY", "Parallax Y", -2.0f, 2.0f),
            pxField(&P::scrollSpeed, 0, "scrollX", "Scroll Speed X", -100.0f, 100.0f),
            pxField(&P::scrollSpeed, 1, "scrollY", "Scroll Speed Y", -100.0f, 100.0f),
            R::field(&P::repeatX, "repeatX", "Infinite Repeat X", FieldKind::Bool),
            R::field(&P::repeatY, "repeatY", "Infinite Repeat Y", FieldKind::Bool),
            ranged(R::field(&P::tileWidth, "tileWidth", "Tile Width", FieldKind::Float), 0.1f, 1000.0f, 0.5f),
            ranged(R::field(&P::tileHeight, "tileHeight", "Tile Height", FieldKind::Float), 0.1f, 1000.0f, 0.5f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<RigidBody2DComponent>("RigidBody2D", "Rigid Body 2D");
        d.category = "2D";
        d.fields = {
            enumerated(R::field(&RigidBody2DComponent::motion, "motion", "Motion", FieldKind::Enum),
                       {"Static", "Kinematic", "Dynamic"}),
            ranged(R::field(&RigidBody2DComponent::mass, "mass", "Mass (kg)", FieldKind::Float), 0.001f, 1e6f, 0.1f),
            ranged(R::field(&RigidBody2DComponent::friction, "friction", "Friction", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&RigidBody2DComponent::restitution, "restitution", "Bounciness", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&RigidBody2DComponent::linearDamping, "linearDamping", "Linear Damping", FieldKind::Float), 0.0f, 10.0f, 0.01f),
            ranged(R::field(&RigidBody2DComponent::angularDamping, "angularDamping", "Angular Damping", FieldKind::Float), 0.0f, 10.0f, 0.01f),
            ranged(R::field(&RigidBody2DComponent::gravityScale, "gravityScale", "Gravity Scale", FieldKind::Float), -10.0f, 10.0f, 0.05f),
            R::field(&RigidBody2DComponent::fixedRotation, "fixedRotation", "Fixed Rotation", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto boxField = [](glm::vec2 BoxCollider2DComponent::*member, int axis, std::string id, std::string label, float mn, float mx) {
            FieldDesc f;
            f.id = std::move(id);
            f.label = std::move(label);
            f.kind = FieldKind::Float;
            f.min = mn;
            f.max = mx;
            f.step = 0.05f;
            f.get = [member, axis](const entt::registry& r, entt::entity e) -> FieldValue {
                return (r.get<BoxCollider2DComponent>(e).*member)[axis];
            };
            f.set = [member, axis](entt::registry& r, entt::entity e, const FieldValue& v) {
                if (const float* fv = std::get_if<float>(&v)) (r.get<BoxCollider2DComponent>(e).*member)[axis] = *fv;
            };
            return f;
        };
        auto d = R::describe<BoxCollider2DComponent>("BoxCollider2D", "Box Collider 2D");
        d.category = "2D";
        d.fields = {
            boxField(&BoxCollider2DComponent::size, 0, "sizeX", "Size X", 0.01f, 1000.0f),
            boxField(&BoxCollider2DComponent::size, 1, "sizeY", "Size Y", 0.01f, 1000.0f),
            boxField(&BoxCollider2DComponent::offset, 0, "offsetX", "Offset X", -1000.0f, 1000.0f),
            boxField(&BoxCollider2DComponent::offset, 1, "offsetY", "Offset Y", -1000.0f, 1000.0f),
            R::field(&BoxCollider2DComponent::isTrigger, "isTrigger", "Is Trigger", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto circleField = [](glm::vec2 CircleCollider2DComponent::*member, int axis, std::string id, std::string label) {
            FieldDesc f;
            f.id = std::move(id);
            f.label = std::move(label);
            f.kind = FieldKind::Float;
            f.min = -1000.0f;
            f.max = 1000.0f;
            f.step = 0.05f;
            f.get = [member, axis](const entt::registry& r, entt::entity e) -> FieldValue {
                return (r.get<CircleCollider2DComponent>(e).*member)[axis];
            };
            f.set = [member, axis](entt::registry& r, entt::entity e, const FieldValue& v) {
                if (const float* fv = std::get_if<float>(&v)) (r.get<CircleCollider2DComponent>(e).*member)[axis] = *fv;
            };
            return f;
        };
        auto d = R::describe<CircleCollider2DComponent>("CircleCollider2D", "Circle Collider 2D");
        d.category = "2D";
        d.fields = {
            ranged(R::field(&CircleCollider2DComponent::radius, "radius", "Radius", FieldKind::Float), 0.01f, 1000.0f, 0.05f),
            circleField(&CircleCollider2DComponent::offset, 0, "offsetX", "Offset X"),
            circleField(&CircleCollider2DComponent::offset, 1, "offsetY", "Offset Y"),
            R::field(&CircleCollider2DComponent::isTrigger, "isTrigger", "Is Trigger", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<RigidBodyComponent>("RigidBody", "Rigid Body");
        d.fields = {
            enumerated(R::field(&RigidBodyComponent::motion, "motion", "Motion", FieldKind::Enum),
                       {"Static", "Kinematic", "Dynamic"}),
            ranged(R::field(&RigidBodyComponent::mass, "mass", "Mass (kg)", FieldKind::Float), 0.001f, 1e6f, 0.1f),
            ranged(R::field(&RigidBodyComponent::friction, "friction", "Friction", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&RigidBodyComponent::restitution, "restitution", "Bounciness", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&RigidBodyComponent::linearDamping, "linearDamping", "Linear Damping", FieldKind::Float), 0.0f, 10.0f, 0.01f),
            ranged(R::field(&RigidBodyComponent::angularDamping, "angularDamping", "Angular Damping", FieldKind::Float), 0.0f, 10.0f, 0.01f),
            ranged(R::field(&RigidBodyComponent::gravityFactor, "gravityFactor", "Gravity Factor", FieldKind::Float), -10.0f, 10.0f, 0.05f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<ColliderComponent>("Collider", "Collider");
        d.fields = {
            enumerated(R::field(&ColliderComponent::shape, "shape", "Shape", FieldKind::Enum), {"Box", "Sphere", "Capsule"}),
            ranged(R::field(&ColliderComponent::size, "size", "Box Size", FieldKind::Vec3), 0.001f, 1e5f, 0.05f),
            ranged(R::field(&ColliderComponent::radius, "radius", "Radius", FieldKind::Float), 0.001f, 1e5f, 0.01f),
            ranged(R::field(&ColliderComponent::height, "height", "Height", FieldKind::Float), 0.0f, 1e5f, 0.05f),
            R::field(&ColliderComponent::offset, "offset", "Offset", FieldKind::Vec3),
            R::field(&ColliderComponent::isTrigger, "isTrigger", "Is Trigger", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<AnimatorComponent>("Animator", "Animator");
        d.fields = {
            R::field(&AnimatorComponent::model, "model", "Model", FieldKind::String),
            R::field(&AnimatorComponent::clip, "clip", "Clip", FieldKind::String),
            ranged(R::field(&AnimatorComponent::speed, "speed", "Speed", FieldKind::Float), -10.0f, 10.0f, 0.05f),
            R::field(&AnimatorComponent::loop, "loop", "Loop", FieldKind::Bool),
            R::field(&AnimatorComponent::playOnStart, "playOnStart", "Play on Start", FieldKind::Bool),
            R::field(&AnimatorComponent::controller, "controller", "Controller (.lanim)", FieldKind::Asset),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<SkinComponent>("Skin", "Skin");
        d.fields = {
            ranged(R::field(&SkinComponent::skin, "skin", "Skin Index", FieldKind::Int), -1.0f, 1e6f, 1.0f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<MorphWeightsComponent>("MorphWeights", "Morph Weights");
        d.category = "Animation";
        // Saved and edited as a list of numbers ("0, 0.5, 1").
        FieldDesc weights;
        weights.id = "weights";
        weights.label = "Weights";
        weights.kind = FieldKind::String;
        weights.get = [](const entt::registry& r, entt::entity e) -> FieldValue {
            std::string text;
            for (const float w : r.get<MorphWeightsComponent>(e).weights) {
                if (!text.empty()) text += ", ";
                text += std::format("{}", w);
            }
            return text;
        };
        weights.set = [](entt::registry& r, entt::entity e, const FieldValue& value) {
            const std::string* text = std::get_if<std::string>(&value);
            if (text == nullptr) return;
            std::vector<float> parsed;
            const char* p = text->data();
            const char* end = p + text->size();
            while (p < end) {
                while (p < end && (*p == ' ' || *p == ',' || *p == '\t')) ++p;
                if (p >= end) break;
                float w = 0.0f;
#if defined(__ANDROID__)
                std::istringstream iss(std::string(p, end));
                iss.imbue(std::locale::classic());
                if (!(iss >> w)) break;
                parsed.push_back(w);
                const auto pos = iss.tellg();
                if (pos < 0) break;
                p += static_cast<std::ptrdiff_t>(pos);
#else
                const auto [next, ec] = std::from_chars(p, end, w);
                if (ec != std::errc{}) break;
                parsed.push_back(w);
                p = next;
#endif
            }
            r.get<MorphWeightsComponent>(e).weights = std::move(parsed);
        };
        d.fields = {std::move(weights)};
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<ModelNodeComponent>("ModelNode", "Model Node");
        d.fields = {
            ranged(R::field(&ModelNodeComponent::node, "node", "Node Index", FieldKind::Int), -1.0f, 1e6f, 1.0f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<AudioSourceComponent>("AudioSource", "Audio Source");
        d.fields = {
            R::field(&AudioSourceComponent::clip, "audioClip", "Clip", FieldKind::Asset),
            ranged(R::field(&AudioSourceComponent::volume, "volume", "Volume", FieldKind::Float), 0.0f, 4.0f, 0.01f),
            ranged(R::field(&AudioSourceComponent::pitch, "pitch", "Pitch", FieldKind::Float), 0.05f, 4.0f, 0.01f),
            R::field(&AudioSourceComponent::loop, "loop", "Loop", FieldKind::Bool),
            R::field(&AudioSourceComponent::playOnStart, "playOnStart", "Play on Start", FieldKind::Bool),
            R::field(&AudioSourceComponent::spatial, "spatial", "3D", FieldKind::Bool),
            ranged(R::field(&AudioSourceComponent::minDistance, "minDistance", "Min Distance", FieldKind::Float), 0.01f, 1000.0f, 0.1f),
            ranged(R::field(&AudioSourceComponent::maxDistance, "maxDistance", "Max Distance", FieldKind::Float), 0.1f, 10000.0f, 0.5f),
            enumerated(R::field(&AudioSourceComponent::bus, "bus", "Bus", FieldKind::Enum), {"Music", "SFX", "UI", "Voice", "Ambience"}),
            R::field(&AudioSourceComponent::stream, "stream", "Stream Music", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<CharacterControllerComponent>("CharacterController", "Character Controller");
        d.fields = {
            ranged(R::field(&CharacterControllerComponent::height, "height", "Height", FieldKind::Float), 0.2f, 20.0f, 0.05f),
            ranged(R::field(&CharacterControllerComponent::radius, "radius", "Radius", FieldKind::Float), 0.05f, 5.0f, 0.01f),
            ranged(R::field(&CharacterControllerComponent::maxSlopeDeg, "maxSlope", "Max Slope (deg)", FieldKind::Float), 0.0f, 89.0f, 1.0f),
            ranged(R::field(&CharacterControllerComponent::stepHeight, "stepHeight", "Step Height", FieldKind::Float), 0.0f, 2.0f, 0.01f),
            ranged(R::field(&CharacterControllerComponent::gravityFactor, "gravityFactor", "Gravity Factor", FieldKind::Float), -10.0f, 10.0f, 0.05f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<ScriptComponent>("Script", "Script");
        d.fields = {
            R::field(&ScriptComponent::behaviour, "behaviour", "Behaviour", FieldKind::String),
            R::field(&ScriptComponent::parameters, "parameters", "Parameters", FieldKind::String),
            R::field(&ScriptComponent::exportedJson, "exportedJson", "Exported Fields", FieldKind::String),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<JointComponent>("Joint", "Joint");
        using J = JointComponent;
        d.fields = {
            enumerated(R::field(&J::type, "type", "Type", FieldKind::Enum), {"Fixed", "Hinge", "Ball", "Slider", "Distance"}),
            R::field(&J::connectedTo, "connectedTo", "Connected To", FieldKind::String),
            R::field(&J::anchor, "anchor", "Anchor", FieldKind::Vec3),
            R::field(&J::axis, "axis", "Axis", FieldKind::Vec3),
            R::field(&J::limits, "limits", "Limits", FieldKind::Bool),
            ranged(R::field(&J::minLimit, "minLimit", "Min Limit", FieldKind::Float), -180.0f, 180.0f, 0.5f),
            ranged(R::field(&J::maxLimit, "maxLimit", "Max Limit", FieldKind::Float), -180.0f, 180.0f, 0.5f),
            ranged(R::field(&J::minDistance, "minDistance", "Min Distance", FieldKind::Float), 0.0f, 1000.0f, 0.05f),
            ranged(R::field(&J::maxDistance, "maxDistance", "Max Distance", FieldKind::Float), 0.0f, 1000.0f, 0.05f),
            ranged(R::field(&J::spring, "spring", "Spring (Hz)", FieldKind::Float), 0.0f, 100.0f, 0.1f),
            ranged(R::field(&J::motorSpeed, "motorSpeed", "Motor Speed", FieldKind::Float), -10000.0f, 10000.0f, 1.0f),
            ranged(R::field(&J::motorForce, "motorForce", "Motor Force", FieldKind::Float), 0.0f, 1e7f, 1.0f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<RagdollComponent>("Ragdoll", "Ragdoll");
        d.fields = {
            R::field(&RagdollComponent::active, "active", "Active", FieldKind::Bool),
            ranged(R::field(&RagdollComponent::mass, "mass", "Mass (kg)", FieldKind::Float), 0.1f, 10000.0f, 0.5f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<VehicleComponent>("Vehicle", "Vehicle");
        using V = VehicleComponent;
        d.fields = {
            ranged(R::field(&V::wheelRadius, "wheelRadius", "Wheel Radius", FieldKind::Float), 0.05f, 5.0f, 0.01f),
            ranged(R::field(&V::wheelWidth, "wheelWidth", "Wheel Width", FieldKind::Float), 0.02f, 3.0f, 0.01f),
            ranged(R::field(&V::suspensionLength, "suspensionLength", "Suspension", FieldKind::Float), 0.0f, 3.0f, 0.01f),
            ranged(R::field(&V::engineTorque, "engineTorque", "Engine Torque", FieldKind::Float), 0.0f, 100000.0f, 10.0f),
            ranged(R::field(&V::maxSteerDeg, "maxSteer", "Max Steer", FieldKind::Float), 0.0f, 80.0f, 0.5f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<NavAgentComponent>("NavAgent", "Nav Agent");
        d.fields = {
            ranged(R::field(&NavAgentComponent::speed, "speed", "Speed", FieldKind::Float), 0.0f, 100.0f, 0.1f),
            ranged(R::field(&NavAgentComponent::acceleration, "acceleration", "Acceleration", FieldKind::Float), 0.1f, 1000.0f, 0.1f),
            ranged(R::field(&NavAgentComponent::radius, "radius", "Radius", FieldKind::Float), 0.05f, 10.0f, 0.01f),
            ranged(R::field(&NavAgentComponent::height, "height", "Height", FieldKind::Float), 0.1f, 20.0f, 0.05f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<DecalComponent>("Decal", "PBR Decal");
        using D = DecalComponent;
        d.fields = {
            R::field(&D::texture, "decalTexture", "Albedo Texture", FieldKind::Asset),
            R::field(&D::normalTexture, "normalTexture", "Normal Texture", FieldKind::Asset),
            R::field(&D::color, "color", "Color", FieldKind::Color),
            ranged(R::field(&D::opacity, "opacity", "Opacity", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&D::roughness, "roughness", "Roughness", FieldKind::Float), 0.04f, 1.0f, 0.01f),
            ranged(R::field(&D::metallic, "metallic", "Metallic", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&D::normalStrength, "normalStrength", "Normal Strength", FieldKind::Float), 0.0f, 2.0f, 0.05f),
            ranged(R::field(&D::edgeFade, "edgeFade", "Edge Fade", FieldKind::Float), 0.0f, 0.5f, 0.01f),
            ranged(R::field(&D::angleFade, "angleFade", "Angle Fade", FieldKind::Float), 0.0f, 0.95f, 0.02f),
            ranged(R::field(&D::sortOrder, "sortOrder", "Sort Order", FieldKind::Int), -100.0f, 100.0f, 1.0f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<TerrainComponent>("Terrain", "Terrain");
        using T = TerrainComponent;
        d.fields = {
            ranged(R::field(&T::size, "size", "Size", FieldKind::Float), 1.0f, 100000.0f, 1.0f),
            ranged(R::field(&T::height, "height", "Height", FieldKind::Float), 0.0f, 10000.0f, 0.5f),
            ranged(R::field(&T::resolution, "resolution", "Resolution", FieldKind::Int), 2.0f, 1025.0f, 1.0f),
            R::field(&T::heightmap, "heightmap", "Heightmap", FieldKind::Asset),
            ranged(R::field(&T::seed, "seed", "Seed", FieldKind::Int), 0.0f, 1e6f, 1.0f),
            ranged(R::field(&T::hillSize, "hillSize", "Hill Size", FieldKind::Float), 1.0f, 100000.0f, 1.0f),
            R::field(&T::grassColor, "grassColor", "Grass Color", FieldKind::Color),
            R::field(&T::rockColor, "rockColor", "Rock Color", FieldKind::Color),
            R::field(&T::sandColor, "sandColor", "Sand Color", FieldKind::Color),
            R::field(&T::snowColor, "snowColor", "Snow Color", FieldKind::Color),
            R::field(&T::splatmap, "splatmap", "Splatmap", FieldKind::Asset),
            R::field(&T::texture, "texture", "Texture", FieldKind::Asset),
            ranged(R::field(&T::textureTiling, "textureTiling", "Texture Tiling", FieldKind::Float), 0.05f, 1000.0f, 0.1f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<WaterComponent>("Water", "Water");
        using W = WaterComponent;
        d.fields = {
            ranged(R::field(&W::width, "width", "Width", FieldKind::Float), 0.1f, 100000.0f, 1.0f),
            ranged(R::field(&W::length, "length", "Length", FieldKind::Float), 0.1f, 100000.0f, 1.0f),
            R::field(&W::shallowColor, "shallowColor", "Shallow Color", FieldKind::Color),
            R::field(&W::deepColor, "deepColor", "Deep Color", FieldKind::Color),
            ranged(R::field(&W::clarity, "clarity", "Clarity", FieldKind::Float), 0.05f, 1000.0f, 0.1f),
            ranged(R::field(&W::waveHeight, "waveHeight", "Wave Height", FieldKind::Float), 0.0f, 20.0f, 0.01f),
            ranged(R::field(&W::waveLength, "waveLength", "Wave Length", FieldKind::Float), 0.1f, 1000.0f, 0.1f),
            ranged(R::field(&W::waveSpeed, "waveSpeed", "Wave Speed", FieldKind::Float), 0.0f, 20.0f, 0.05f),
            ranged(R::field(&W::buoyancy, "buoyancy", "Buoyancy", FieldKind::Float), 0.0f, 10.0f, 0.05f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<ReflectionProbeComponent>("ReflectionProbe", "Reflection Probe");
        using P = ReflectionProbeComponent;
        d.fields = {
            ranged(R::field(&P::size, "size", "Size", FieldKind::Vec3), 0.1f, 1e5f, 0.1f),
            ranged(R::field(&P::blendDistance, "blendDistance", "Blend Distance", FieldKind::Float), 0.0f, 100.0f, 0.05f),
            R::field(&P::boxProjection, "boxProjection", "Box Projection", FieldKind::Bool),
            ranged(R::field(&P::intensity, "intensity", "Intensity", FieldKind::Float), 0.0f, 16.0f, 0.05f),
            ranged(R::field(&P::resolution, "resolution", "Resolution", FieldKind::Int), 16, 1024, 16),
            R::field(&P::baked, "baked", "Baked", FieldKind::Asset),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<LightProbeVolumeComponent>("LightProbeVolume", "Light Probe Volume");
        using V = LightProbeVolumeComponent;
        d.fields = {
            ranged(R::field(&V::size, "size", "Size", FieldKind::Vec3), 0.1f, 1e5f, 0.1f),
            ranged(R::field(&V::spacing, "spacing", "Probe Spacing", FieldKind::Float), 0.25f, 100.0f, 0.05f),
            ranged(R::field(&V::blendDistance, "blendDistance", "Blend Distance", FieldKind::Float), 0.0f, 100.0f, 0.05f),
            ranged(R::field(&V::intensity, "intensity", "Intensity", FieldKind::Float), 0.0f, 16.0f, 0.05f),
            ranged(R::field(&V::bounces, "bounces", "Bounces", FieldKind::Int), 1, 8, 1),
            R::field(&V::baked, "baked", "Baked", FieldKind::Asset),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<FoliageComponent>("Foliage", "Foliage");
        using F = FoliageComponent;
        d.fields = {
            enumerated(R::field(&F::mesh, "mesh", "Mesh", FieldKind::Enum), {"Cube", "Sphere", "Plane", "Cylinder"}),
            R::field(&F::meshAsset, "meshAsset", "Mesh Asset", FieldKind::Asset),
            R::field(&F::material, "material", "Material", FieldKind::Asset),
            R::field(&F::color, "color", "Color", FieldKind::Color),
            ranged(R::field(&F::count, "count", "Count", FieldKind::Int), 0.0f, 200000.0f, 1.0f),
            ranged(R::field(&F::radius, "radius", "Radius", FieldKind::Float), 0.1f, 100000.0f, 0.5f),
            ranged(R::field(&F::seed, "seed", "Seed", FieldKind::Int), 0.0f, 1e6f, 1.0f),
            ranged(R::field(&F::minScale, "minScale", "Min Scale", FieldKind::Float), 0.01f, 100.0f, 0.05f),
            ranged(R::field(&F::maxScale, "maxScale", "Max Scale", FieldKind::Float), 0.01f, 100.0f, 0.05f),
            R::field(&F::randomRotation, "randomRotation", "Random Rotation", FieldKind::Bool),
            R::field(&F::onTerrain, "onTerrain", "On Terrain", FieldKind::Bool),
            ranged(R::field(&F::maxSlope, "maxSlope", "Max Slope", FieldKind::Float), 0.0f, 90.0f, 1.0f),
            R::field(&F::paintedFile, "paintedFile", "Painted Foliage", FieldKind::Asset),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<TimelineComponent>("Timeline", "Timeline");
        d.fields = {
            R::field(&TimelineComponent::timeline, "timeline", "Timeline", FieldKind::Asset),
            R::field(&TimelineComponent::playOnStart, "playOnStart", "Play On Start", FieldKind::Bool),
            R::field(&TimelineComponent::loop, "loop", "Loop", FieldKind::Bool),
            ranged(R::field(&TimelineComponent::speed, "speed", "Speed", FieldKind::Float), 0.0f, 100.0f, 0.05f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<UiScreenComponent>("UiScreen", "UI Screen");
        d.fields = {
            R::field(&UiScreenComponent::document, "uiDocument", "UI Document (.lui)", FieldKind::Asset),
            R::field(&UiScreenComponent::showOnStart, "showOnStart", "Show On Start", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<ParticleEmitterComponent>("ParticleEmitter", "Particle Emitter");
        using P = ParticleEmitterComponent;
        d.fields = {
            R::field(&P::playing, "playing", "Playing", FieldKind::Bool),
            ranged(R::field(&P::rate, "rate", "Rate (/s)", FieldKind::Float), 0.0f, 100000.0f, 1.0f),
            ranged(R::field(&P::burst, "burst", "Burst", FieldKind::Int), 0.0f, 100000.0f, 1.0f),
            ranged(R::field(&P::maxParticles, "maxParticles", "Max Particles", FieldKind::Int), 1.0f, 100000.0f, 10.0f),
            ranged(R::field(&P::lifetime, "lifetime", "Lifetime (s)", FieldKind::Float), 0.01f, 120.0f, 0.05f),
            ranged(R::field(&P::lifetimeVariation, "lifetimeVariation", "Lifetime Variation", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&P::speed, "speed", "Speed", FieldKind::Float), 0.0f, 1000.0f, 0.05f),
            ranged(R::field(&P::speedVariation, "speedVariation", "Speed Variation", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&P::spreadDeg, "spread", "Spread", FieldKind::Float), 0.0f, 180.0f, 0.5f),
            enumerated(R::field(&P::shape, "shape", "Shape", FieldKind::Enum), {"Point", "Sphere", "Box"}),
            ranged(R::field(&P::shapeSize, "shapeSize", "Shape Size", FieldKind::Float), 0.0f, 1000.0f, 0.01f),
            ranged(R::field(&P::gravity, "gravity", "Gravity", FieldKind::Float), -10.0f, 10.0f, 0.01f),
            ranged(R::field(&P::drag, "drag", "Drag", FieldKind::Float), 0.0f, 100.0f, 0.01f),
            ranged(R::field(&P::startSize, "startSize", "Start Size", FieldKind::Float), 0.0f, 1000.0f, 0.01f),
            ranged(R::field(&P::endSize, "endSize", "End Size", FieldKind::Float), 0.0f, 1000.0f, 0.01f),
            R::field(&P::startColor, "startColor", "Start Color", FieldKind::Color),
            R::field(&P::endColor, "endColor", "End Color", FieldKind::Color),
            ranged(R::field(&P::startAlpha, "startAlpha", "Start Alpha", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&P::endAlpha, "endAlpha", "End Alpha", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&P::intensity, "intensity", "Intensity", FieldKind::Float), 0.0f, 1000.0f, 0.05f),
            enumerated(R::field(&P::blend, "blend", "Blend", FieldKind::Enum), {"Alpha", "Additive"}),
            R::field(&P::worldSpace, "worldSpace", "World Space", FieldKind::Bool),
            R::field(&P::gpuSimulation, "gpuSimulation", "GPU Compute", FieldKind::Bool),
            R::field(&P::depthCollision, "depthCollision", "Depth Collision", FieldKind::Bool),
            ranged(R::field(&P::bounce, "bounce", "Bounce", FieldKind::Float), 0.0f, 1.0f, 0.05f),
            R::field(&P::sortBackToFront, "sortBackToFront", "GPU Sort", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<OscillatorComponent>("Oscillator", "Oscillator");
        d.fields = {
            R::field(&OscillatorComponent::offset, "offset", "Offset", FieldKind::Vec3),
            ranged(R::field(&OscillatorComponent::period, "period", "Period (s)", FieldKind::Float), 0.05f, 600.0f, 0.1f),
            ranged(R::field(&OscillatorComponent::phase, "phase", "Phase", FieldKind::Float), 0.0f, 1.0f, 0.01f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<NetworkIdentityComponent>("NetworkIdentity", "Network Identity");
        d.fields = {
            R::field(&NetworkIdentityComponent::syncTransform, "syncTransform", "Sync Transform", FieldKind::Bool),
            R::field(&NetworkIdentityComponent::interpolate, "interpolate", "Interpolate", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<RotatorComponent>("Rotator", "Rotator");
        d.fields = {
            R::field(&RotatorComponent::axis, "axis", "Axis", FieldKind::Vec3),
            ranged(R::field(&RotatorComponent::speedDeg, "speed", "Speed (deg/s)", FieldKind::Float), -3600.0f, 3600.0f, 1.0f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<PrefabInstanceComponent>("PrefabInstance", "Prefab Instance");
        d.fields = {
            R::field(&PrefabInstanceComponent::sourcePath, "sourcePath", "Prefab Asset", FieldKind::Asset),
            R::field(&PrefabInstanceComponent::unpack, "unpack", "Unpack", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<PostProcessVolumeComponent>("PostProcessVolume", "Post-Process Volume");
        using V = PostProcessVolumeComponent;
        d.fields = {
            R::field(&V::halfExtents, "halfExtents", "Half Extents", FieldKind::Vec3),
            ranged(R::field(&V::blendDistance, "blendDistance", "Blend Distance", FieldKind::Float), 0.0f, 100.0f, 0.1f),
            ranged(R::field(&V::priority, "priority", "Priority", FieldKind::Int), -100.0f, 100.0f, 1.0f),
            R::field(&V::isGlobal, "isGlobal", "Global", FieldKind::Bool),
            ranged(R::field(&V::exposure, "exposure", "Exposure", FieldKind::Float), 0.01f, 16.0f, 0.05f),
            ranged(R::field(&V::bloomIntensity, "bloomIntensity", "Bloom", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&V::vignette, "vignette", "Vignette", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&V::contrast, "contrast", "Contrast", FieldKind::Float), 0.2f, 3.0f, 0.01f),
            ranged(R::field(&V::saturation, "saturation", "Saturation", FieldKind::Float), 0.0f, 3.0f, 0.01f),
            ranged(R::field(&V::temperature, "temperature", "Temperature", FieldKind::Float), -1.0f, 1.0f, 0.01f),
            ranged(R::field(&V::tint, "tint", "Tint", FieldKind::Float), -1.0f, 1.0f, 0.01f),
            ranged(R::field(&V::chromaticAberration, "chromaticAberration", "Chromatic Aberration", FieldKind::Float), 0.0f, 0.05f, 0.0005f),
            ranged(R::field(&V::lensFlare, "lensFlare", "Lens Flare", FieldKind::Float), 0.0f, 2.0f, 0.01f),
            ranged(R::field(&V::filmGrain, "filmGrain", "Film Grain", FieldKind::Float), 0.0f, 0.2f, 0.005f),
            ranged(R::field(&V::fogDensity, "fogDensity", "Fog Density", FieldKind::Float), 0.0f, 0.5f, 0.001f),
            R::field(&V::fogColor, "fogColor", "Fog Color", FieldKind::Color),
            ranged(R::field(&V::rainWetness, "rainWetness", "Rain Wetness", FieldKind::Float), 0.0f, 1.0f, 0.01f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<FractureComponent>("Fracture", "Fracture / Destruction");
        using F = FractureComponent;
        d.fields = {
            R::field(&F::fractured, "fractured", "Fractured", FieldKind::Bool),
            ranged(R::field(&F::pieceCount, "pieceCount", "Piece Count", FieldKind::Int), 2.0f, 32.0f, 1.0f),
            ranged(R::field(&F::impulseThreshold, "impulseThreshold", "Impulse Threshold", FieldKind::Float), 0.1f, 500.0f, 0.5f),
            ranged(R::field(&F::scatterImpulse, "scatterImpulse", "Scatter Impulse", FieldKind::Float), 0.0f, 100.0f, 0.25f),
            ranged(R::field(&F::pieceLifetime, "pieceLifetime", "Piece Lifetime (s)", FieldKind::Float), 0.5f, 120.0f, 0.5f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<ClothComponent>("Cloth", "Cloth (Verlet)");
        using C = ClothComponent;
        d.fields = {
            ranged(R::field(&C::width, "width", "Grid Width", FieldKind::Int), 2.0f, 64.0f, 1.0f),
            ranged(R::field(&C::height, "height", "Grid Height", FieldKind::Int), 2.0f, 64.0f, 1.0f),
            ranged(R::field(&C::spacing, "spacing", "Spacing (m)", FieldKind::Float), 0.02f, 2.0f, 0.01f),
            ranged(R::field(&C::stiffness, "stiffness", "Stiffness", FieldKind::Float), 0.1f, 1.0f, 0.01f),
            ranged(R::field(&C::damping, "damping", "Damping", FieldKind::Float), 0.8f, 1.0f, 0.005f),
            R::field(&C::wind, "wind", "Wind", FieldKind::Vec3),
            R::field(&C::pinTopRow, "pinTopRow", "Pin Top Row", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<ReverbZoneComponent>("ReverbZone", "Audio Reverb Zone");
        using Z = ReverbZoneComponent;
        d.fields = {
            R::field(&Z::halfExtents, "halfExtents", "Half Extents", FieldKind::Vec3),
            enumerated(R::field(&Z::preset, "preset", "Preset", FieldKind::Enum), {"Room", "Hall", "Cave", "Outdoor"}),
            ranged(R::field(&Z::decaySeconds, "decaySeconds", "Decay (s)", FieldKind::Float), 0.1f, 10.0f, 0.1f),
            ranged(R::field(&Z::wetMix, "wetMix", "Wet Mix", FieldKind::Float), 0.0f, 1.0f, 0.01f),
            ranged(R::field(&Z::occlusionStrength, "occlusionStrength", "Occlusion", FieldKind::Float), 0.0f, 1.0f, 0.01f),
        };
        reg.add(std::move(d));
    }
    {
        auto d = R::describe<NavObstacleComponent>("NavObstacle", "NavMesh Obstacle");
        using N = NavObstacleComponent;
        d.fields = {
            R::field(&N::halfExtents, "halfExtents", "Half Extents", FieldKind::Vec3),
            R::field(&N::carve, "carve", "Carve NavMesh", FieldKind::Bool),
            R::field(&N::blocksSight, "blocksSight", "Blocks Sight", FieldKind::Bool),
        };
        reg.add(std::move(d));
    }
    return reg;
}

} // namespace

const ComponentRegistry& ComponentRegistry::builtin() {
    static const ComponentRegistry registry = makeBuiltin();
    return registry;
}

} // namespace lumora
