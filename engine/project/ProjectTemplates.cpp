#include "project/ProjectTemplates.hpp"

#include <format>

namespace lumora {

namespace {

entt::entity addSun(Scene& scene) {
    const entt::entity sun = scene.createEntity("Sun");
    auto& t = scene.registry().get<TransformComponent>(sun);
    t.position = {0.0f, 10.0f, 0.0f};
    t.rotationDeg = {-38.0f, 40.0f, 0.0f};
    auto& light = scene.registry().emplace<LightComponent>(sun);
    light.type = LightType::Directional;
    light.color = {1.0f, 0.93f, 0.84f};
    light.intensity = 3.6f;
    return sun;
}

entt::entity addCamera(Scene& scene, glm::vec3 position, glm::vec3 rotationDeg) {
    const entt::entity cam = scene.createEntity("Main Camera");
    auto& t = scene.registry().get<TransformComponent>(cam);
    t.position = position;
    t.rotationDeg = rotationDeg;
    scene.registry().emplace<CameraComponent>(cam);
    return cam;
}

entt::entity addMesh(Scene& scene, std::string_view name, MeshPrimitive prim, glm::vec3 pos, glm::vec3 color,
                     float metallic, float roughness, entt::entity parent = entt::null) {
    const entt::entity e = scene.createEntity(name, Uuid::generate(), parent);
    scene.registry().get<TransformComponent>(e).position = pos;
    auto& m = scene.registry().emplace<MeshRendererComponent>(e);
    m.mesh = prim;
    m.baseColor = color;
    m.metallic = metallic;
    m.roughness = roughness;
    return e;
}

entt::entity addGround(Scene& scene, float size) {
    const entt::entity ground = addMesh(scene, "Ground", MeshPrimitive::Plane, {0, 0, 0}, {0.42f, 0.42f, 0.43f}, 0.0f, 0.85f);
    scene.registry().get<TransformComponent>(ground).scale = {size, 1.0f, size};
    scene.registry().get<MeshRendererComponent>(ground).pattern = SurfacePattern::Grid;
    auto& collider = scene.registry().emplace<ColliderComponent>(ground);  // static ground for physics
    collider.size = {1.0f, 0.02f, 1.0f};
    collider.offset = {0.0f, -0.01f, 0.0f};
    return ground;
}

} // namespace

std::unique_ptr<Scene> createTemplateScene(ProjectTemplate templ) {
    auto scene = std::make_unique<Scene>("Main");
    switch (templ) {
        case ProjectTemplate::Empty: {
            addSun(*scene);
            addCamera(*scene, {0.0f, 2.0f, 6.0f}, {-12.0f, 0.0f, 0.0f});
            break;
        }
        case ProjectTemplate::BasicScene: {
            addSun(*scene);
            addCamera(*scene, {0.0f, 2.5f, 7.0f}, {-15.0f, 0.0f, 0.0f});
            addGround(*scene, 1000.0f);
            const entt::entity group = scene->createEntity("Props");
            const entt::entity cube = addMesh(*scene, "Cube", MeshPrimitive::Cube, {-1.8f, 0.5f, 0.0f},
                                              {0.85f, 0.25f, 0.18f}, 0.0f, 0.4f, group);
            scene->registry().get<TransformComponent>(cube).rotationDeg = {0.0f, 25.0f, 0.0f};
            scene->registry().emplace<RotatorComponent>(cube);
            addMesh(*scene, "Sphere", MeshPrimitive::Sphere, {0.0f, 0.75f, 0.0f}, {0.95f, 0.78f, 0.35f}, 1.0f,
                    0.25f, group);
            scene->registry().get<TransformComponent>(scene->childrenOf(group).back()).scale = glm::vec3(1.5f);
            addMesh(*scene, "Cylinder", MeshPrimitive::Cylinder, {1.8f, 0.6f, 0.0f}, {0.2f, 0.45f, 0.85f}, 0.0f,
                    0.6f, group);
            scene->registry().get<TransformComponent>(scene->childrenOf(group).back()).scale = {1.0f, 1.2f, 1.0f};
            const entt::entity lamp = scene->createEntity("Fill Light");
            scene->registry().get<TransformComponent>(lamp).position = {2.5f, 2.0f, 2.5f};
            auto& l = scene->registry().emplace<LightComponent>(lamp);
            l.type = LightType::Point;
            l.color = {0.4f, 0.6f, 1.0f};
            l.intensity = 12.0f;
            l.range = 8.0f;
            break;
        }
        case ProjectTemplate::MaterialShowcase: {
            addSun(*scene);
            addCamera(*scene, {0.0f, 3.2f, 9.5f}, {-14.0f, 0.0f, 0.0f});
            addGround(*scene, 1000.0f);
            const entt::entity grid = scene->createEntity("Material Grid");
            constexpr int kCount = 6;
            for (int row = 0; row < 2; ++row) {
                for (int i = 0; i < kCount; ++i) {
                    const float t = static_cast<float>(i) / (kCount - 1);
                    const float metallic = row == 0 ? 0.0f : 1.0f;
                    const glm::vec3 color = row == 0 ? glm::vec3(0.75f, 0.12f, 0.10f) : glm::vec3(0.95f, 0.80f, 0.45f);
                    addMesh(*scene, std::format("Sphere M{:.0f} R{:.1f}", metallic, std::max(t, 0.05f)),
                            MeshPrimitive::Sphere, {(i - (kCount - 1) * 0.5f) * 1.25f, 0.5f + row * 1.25f, 0.0f},
                            color, metallic, std::max(t, 0.05f), grid);
                }
            }
            break;
        }
        case ProjectTemplate::PhysicsPlayground: {
            addSun(*scene);
            addCamera(*scene, {7.0f, 4.5f, 9.0f}, {-20.0f, 38.0f, 0.0f});
            addGround(*scene, 1000.0f);
            auto body = [&](entt::entity e, ColliderShape shape, float mass) {
                auto& c = scene->registry().emplace<ColliderComponent>(e);
                c.shape = shape;
                auto& rb = scene->registry().emplace<RigidBodyComponent>(e);
                rb.mass = mass;
            };
            // Tower of crates.
            const entt::entity tower = scene->createEntity("Crate Tower");
            for (int level = 0; level < 6; ++level) {
                for (int i = 0; i < 2; ++i) {
                    const bool alongX = level % 2 == 0;
                    const float offset = (static_cast<float>(i) - 0.5f) * 1.02f;
                    const glm::vec3 pos = alongX ? glm::vec3(offset, 0.5f + 1.0f * static_cast<float>(level), 0.0f)
                                                 : glm::vec3(0.0f, 0.5f + 1.0f * static_cast<float>(level), offset);
                    const entt::entity crate = addMesh(*scene, std::format("Crate {}-{}", level, i), MeshPrimitive::Cube, pos,
                                                       {0.50f, 0.33f, 0.18f}, 0.0f, 0.8f, tower);
                    body(crate, ColliderShape::Box, 8.0f);
                }
            }
            // Balls dropped from above.
            const entt::entity balls = scene->createEntity("Balls");
            for (int i = 0; i < 5; ++i) {
                const entt::entity ball = addMesh(*scene, std::format("Ball {}", i), MeshPrimitive::Sphere,
                                                  {-3.0f + 0.35f * static_cast<float>(i), 4.0f + 1.4f * static_cast<float>(i), -1.5f + 0.6f * static_cast<float>(i)},
                                                  {0.95f, 0.45f - 0.07f * static_cast<float>(i), 0.12f}, 0.0f, 0.35f, balls);
                body(ball, ColliderShape::Sphere, 2.0f);
                scene->registry().get<RigidBodyComponent>(ball).restitution = 0.45f;
            }
            // Kinematic paddle sweeping through the tower.
            const entt::entity paddle = addMesh(*scene, "Spinning Paddle", MeshPrimitive::Cube, {0.0f, 0.6f, 0.0f},
                                                {0.85f, 0.85f, 0.9f}, 1.0f, 0.3f);
            auto& pt = scene->registry().get<TransformComponent>(paddle);
            pt.position = {3.3f, 0.6f, 0.0f};
            pt.scale = {6.0f, 0.5f, 0.4f};
            body(paddle, ColliderShape::Box, 1.0f);
            scene->registry().get<RigidBodyComponent>(paddle).motion = BodyMotion::Kinematic;
            scene->registry().emplace<RotatorComponent>(paddle).speedDeg = 40.0f;
            break;
        }
        case ProjectTemplate::Platformer: {
            addSun(*scene);
            scene->environment().fogDensity = 0.004f;
            addGround(*scene, 60.0f);
            auto solid = [&](std::string_view name, glm::vec3 center, glm::vec3 size, glm::vec3 color) {
                const entt::entity e = addMesh(*scene, name, MeshPrimitive::Cube, center, color, 0.0f, 0.7f);
                scene->registry().get<TransformComponent>(e).scale = size;
                scene->registry().emplace<ColliderComponent>(e);  // unit box, scaled with the entity
                return e;
            };
            // Platforms rising like stairs, then a bridge.
            const glm::vec3 stone{0.55f, 0.52f, 0.48f};
            solid("Platform 1", {3.0f, 0.5f, -3.0f}, {3.0f, 1.0f, 3.0f}, stone);
            solid("Platform 2", {6.5f, 1.2f, -6.0f}, {3.0f, 1.0f, 3.0f}, stone);
            solid("Platform 3", {3.0f, 2.0f, -9.5f}, {3.0f, 1.0f, 3.0f}, stone);
            solid("Bridge", {-3.0f, 2.0f, -9.5f}, {9.0f, 0.4f, 1.6f}, {0.45f, 0.30f, 0.18f});
            solid("Tower", {-9.0f, 1.5f, -9.5f}, {3.0f, 3.0f, 3.0f}, stone);
            // Coins to collect (the Player script finds every entity named "Coin").
            const glm::vec3 coins[] = {{0.0f, 1.0f, -4.0f},  {3.0f, 1.8f, -3.0f},  {6.5f, 2.5f, -6.0f}, {3.0f, 3.3f, -9.5f},
                                       {-1.0f, 3.0f, -9.5f}, {-5.0f, 3.0f, -9.5f}, {-9.0f, 3.8f, -9.5f}, {-4.0f, 1.0f, 2.0f}};
            const entt::entity coinGroup = scene->createEntity("Coins");
            for (const glm::vec3& p : coins) {
                const entt::entity coin = addMesh(*scene, "Coin", MeshPrimitive::Cylinder, p, {1.0f, 0.78f, 0.25f}, 1.0f, 0.25f, coinGroup);
                auto& t = scene->registry().get<TransformComponent>(coin);
                t.scale = {0.6f, 0.12f, 0.6f};
                t.rotationDeg = {90.0f, 0.0f, 0.0f};
                auto& shine = scene->registry().get<MeshRendererComponent>(coin);  // easy to spot
                shine.emissive = {1.0f, 0.7f, 0.2f};
                shine.emissiveStrength = 0.8f;
                auto& spin = scene->registry().emplace<RotatorComponent>(coin);
                spin.axis = {0.0f, 1.0f, 0.0f};
                spin.speedDeg = 120.0f;
            }
            // The player: a character controller standing on its origin, with a body to see.
            const entt::entity player = scene->createEntity("Player");
            scene->registry().get<TransformComponent>(player).position = {0.0f, 0.1f, 3.0f};
            scene->registry().emplace<CharacterControllerComponent>(player);
            scene->registry().emplace<ScriptComponent>(player) = ScriptComponent{"Scripts/Player.lua", "speed=5, jump=6.5"};
            const entt::entity body = addMesh(*scene, "Body", MeshPrimitive::Cylinder, {0.0f, 0.9f, 0.0f},
                                              {0.20f, 0.45f, 0.95f}, 0.0f, 0.5f, player);
            scene->registry().get<TransformComponent>(body).scale = {0.6f, 1.8f, 0.6f};
            const entt::entity camera = addCamera(*scene, {0.0f, 4.5f, 10.0f}, {-22.0f, 0.0f, 0.0f});
            scene->registry().emplace<ScriptComponent>(camera).behaviour = "Scripts/FollowCamera.lua";
            break;
        }
    }
    scene->updateWorldTransforms();
    return scene;
}

std::vector<std::pair<std::string, std::string>> templateScripts(ProjectTemplate templ) {
    if (templ != ProjectTemplate::Platformer) return {};
    return {
        {"Player.lua", R"lua(-- The Platformer template's player controller.
-- Edit and save: Lua scripts reload automatically, even while you play.
local Player = Behaviour:extend()

function Player:start()
    self.spawn = self:position()
    self.total = #self:findAll("Coin")
    self.collected = 0
end

function Player:update(dt)
    local speed = self:param("speed", 5.0)
    local walk = vec3(0, 0, 0)
    if self:keyDown("W") or self:keyDown("Up") then walk.z = walk.z - speed end
    if self:keyDown("S") or self:keyDown("Down") then walk.z = walk.z + speed end
    if self:keyDown("A") or self:keyDown("Left") then walk.x = walk.x - speed end
    if self:keyDown("D") or self:keyDown("Right") then walk.x = walk.x + speed end
    self:move(walk)
    if self:keyDown("Space") and self:grounded() then
        self:jump(self:param("jump", 6.5))
    end

    -- Coins within reach of the body are collected.
    local chest = self:position() + vec3(0, 0.9, 0)
    for _, coin in ipairs(self:findAll("Coin")) do
        if (self:positionOf(coin) - chest):length() < 1.1 then
            self:destroy(coin)
            self.collected = self.collected + 1
        end
    end
    if self:position().y < -10.0 then
        self:setPosition(self.spawn)  -- fell off the world
    end

    self:drawRect(16, 16, 230, 44, vec3(0.05, 0.06, 0.08), 0.6)
    self:drawText(string.format("Coins: %d / %d", self.collected, self.total), 28, 24, 26, vec3(1.0, 0.85, 0.35))
    if self.total > 0 and self.collected == self.total then
        local sw, sh = self:screenSize()
        self:drawTextCentered("All coins collected!", sw * 0.5, sh * 0.4, 48)
    end
end

return Player
)lua"},
        {"FollowCamera.lua", R"lua(-- Keeps the camera smoothly behind and above the player.
local FollowCamera = Behaviour:extend()

function FollowCamera:update(dt)
    local player = self:find("Player")
    if not player then return end
    local target = self:positionOf(player) + vec3(0, 4.5, 7.5)
    local follow = 1.0 - math.exp(-6.0 * dt)  -- frame-rate independent smoothing
    self:setPosition(self:position():lerp(target, follow))
end

return FollowCamera
)lua"},
    };
}

} // namespace lumora
