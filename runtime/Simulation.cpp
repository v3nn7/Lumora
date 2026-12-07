#include "runtime/Simulation.hpp"

#include "runtime/AnimationSystem.hpp"
#include "runtime/AudioWorld.hpp"
#include "runtime/PhysicsWorld.hpp"
#include "runtime/Localization.hpp"
#include "runtime/TimelineSystem.hpp"
#include "runtime/Navigation.hpp"
#include "runtime/SaveData.hpp"
#include "runtime/Scripting.hpp"
#include "runtime/net/NetSession.hpp"
#include "core/Log.hpp"
#include "core/Profiler.hpp"
#include "scene/Scene.hpp"
#include "scene/Particles.hpp"
#include "scene/SceneSerializer.hpp"

#include <nlohmann/json.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/euler_angles.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace lumora {

namespace {

/// Rotates entities with a RotatorComponent around their (local) axis.
void runRotatorSystem(Scene& scene, float dt) {
    auto view = scene.registry().view<RotatorComponent, TransformComponent>();
    for (auto [e, rotator, transform] : view.each()) {
        const float len = glm::length(rotator.axis);
        if (len < 1e-6f || rotator.speedDeg == 0.0f) continue;
        const glm::vec3 axis = rotator.axis / len;
        const glm::vec3 r = glm::radians(transform.rotationDeg);
        const glm::mat4 current = glm::eulerAngleYXZ(r.y, r.x, r.z);
        const glm::mat4 delta = glm::mat4_cast(glm::angleAxis(glm::radians(rotator.speedDeg * dt), axis));
        float y = 0.0f, x = 0.0f, z = 0.0f;
        glm::extractEulerAngleYXZ(current * delta, y, x, z);
        transform.rotationDeg = glm::degrees(glm::vec3(x, y, z));
    }
}

/// Advances frame-based 2D sprite sheet animations (SpriteAnimatorComponent -> SpriteRendererComponent::uvRect).
void runSpriteAnimatorSystem(Scene& scene, float dt) {
    auto view = scene.registry().view<SpriteAnimatorComponent, SpriteRendererComponent>();
    for (auto [e, anim, sprite] : view.each()) {
        const std::int32_t count = std::max(anim.frameCount, 1);
        if (anim.playing && anim.fps > 0.0f && count > 1) {
            anim.elapsed += dt;
            const float frameDur = 1.0f / anim.fps;
            while (anim.elapsed >= frameDur) {
                anim.elapsed -= frameDur;
                const std::int32_t rel = anim.currentFrame - anim.startFrame + 1;
                if (rel >= count) {
                    if (anim.loop) {
                        anim.currentFrame = anim.startFrame;
                    } else {
                        anim.currentFrame = anim.startFrame + count - 1;
                        anim.playing = false;
                        break;
                    }
                } else {
                    anim.currentFrame = anim.startFrame + std::max(rel, 0);
                }
            }
        }
        sprite.uvRect = anim.frameUvRect(anim.currentFrame);
    }
}

/// Updates 2D cameras with Camera2DFollowComponent: deadzone tracking, exponential smoothing,
/// optional world-bounds confiner, and drift-free procedural screen shake.
bool runCamera2DFollowSystem(Scene& scene, float dt) {
    auto& reg = scene.registry();
    auto view = reg.view<Camera2DFollowComponent, TransformComponent>();
    bool moved = false;
    for (auto [e, follow, tr] : view.each()) {
        // Remove previous frame's shake offset so shake never causes camera position drift.
        tr.position.x -= follow.lastShakeOffset.x;
        tr.position.y -= follow.lastShakeOffset.y;
        follow.lastShakeOffset = {0.0f, 0.0f};

        glm::vec2 camXY(tr.position.x, tr.position.y);
        if (!follow.targetName.empty()) {
            entt::entity target = entt::null;
            for (auto [te, name] : reg.view<NameComponent>().each()) {
                if (name.name == follow.targetName) {
                    target = te;
                    break;
                }
            }
            if (target != entt::null && reg.all_of<WorldTransformComponent>(target)) {
                const glm::mat4& tm = reg.get<WorldTransformComponent>(target).matrix;
                const glm::vec2 goal(tm[3][0] + follow.offset.x, tm[3][1] + follow.offset.y);
                glm::vec2 desired = camXY;
                const glm::vec2 dz = glm::max(follow.deadzone, glm::vec2(0.0f));
                const glm::vec2 diff = goal - camXY;
                if (std::abs(diff.x) > dz.x) desired.x = goal.x - std::copysign(dz.x, diff.x);
                if (std::abs(diff.y) > dz.y) desired.y = goal.y - std::copysign(dz.y, diff.y);
                const float alpha = 1.0f - std::exp(-std::max(follow.smoothSpeed, 0.1f) * dt);
                camXY = glm::mix(camXY, desired, alpha);
            }
        }

        if (follow.useConfiner) {
            float halfH = 0.0f;
            float halfW = 0.0f;
            if (const auto* cc = reg.try_get<CameraComponent>(e); cc != nullptr && cc->orthographic) {
                halfH = std::max(cc->orthoSize, 0.1f);
                halfW = halfH * (16.0f / 9.0f);
            }
            const float minX = follow.boundsMin.x + halfW;
            const float maxX = follow.boundsMax.x - halfW;
            const float minY = follow.boundsMin.y + halfH;
            const float maxY = follow.boundsMax.y - halfH;
            camXY.x = (minX <= maxX) ? std::clamp(camXY.x, minX, maxX) : (follow.boundsMin.x + follow.boundsMax.x) * 0.5f;
            camXY.y = (minY <= maxY) ? std::clamp(camXY.y, minY, maxY) : (follow.boundsMin.y + follow.boundsMax.y) * 0.5f;
        }

        if (follow.shakeDuration > 0.0f && follow.shakeIntensity > 0.0f) {
            follow.shakeElapsed += dt;
            follow.shakeDuration = std::max(0.0f, follow.shakeDuration - dt);
            const float freq = std::max(follow.shakeFrequency, 1.0f);
            const float sx = std::sin(follow.shakeElapsed * freq * 6.2831853f) * follow.shakeIntensity;
            const float sy = std::cos(follow.shakeElapsed * freq * 4.7123890f + 1.3f) * follow.shakeIntensity;
            follow.lastShakeOffset = {sx, sy};
            if (follow.shakeDuration <= 0.0f) {
                follow.shakeIntensity = 0.0f;
                follow.shakeElapsed = 0.0f;
            }
        }

        tr.position.x = camXY.x + follow.lastShakeOffset.x;
        tr.position.y = camXY.y + follow.lastShakeOffset.y;
        moved = true;
    }
    return moved;
}

} // namespace

void Simulation::runOscillators(float dt) {
    auto& reg = scene_.registry();
    std::erase_if(oscillatorOrigins_, [&](const auto& entry) {
        return !reg.valid(entry.first) || !reg.all_of<OscillatorComponent>(entry.first);
    });
    const double t = simulatedSeconds() + dt;  // the pose at the end of this step
    constexpr double kTwoPi = 6.283185307179586;
    for (auto [e, osc, transform] : reg.view<OscillatorComponent, TransformComponent>().each()) {
        // The start position is where the entity was when the simulation first saw it.
        const auto [it, inserted] = oscillatorOrigins_.try_emplace(e, transform.position);
        if (osc.period <= 0.0f) continue;
        const auto s = static_cast<float>(std::sin(kTwoPi * (t / osc.period + osc.phase)));
        transform.position = it->second + osc.offset * s;
    }
}

Simulation::Simulation(Scene& scene, double fixedStep)
    : scene_(scene), fixedStep_(fixedStep > 0.0 ? fixedStep : kDefaultFixedStep),
      navigation_(std::make_unique<NavigationWorld>(scene)), rvoCrowd_(std::make_unique<RvoCrowd>()),
      localization_(std::make_unique<Localization>()),
      timelines_(std::make_unique<TimelineSystem>(scene, std::filesystem::path())) {
    if (PhysicsWorld::sceneHasColliders(scene_)) physics_ = std::make_unique<PhysicsWorld>(scene_);
    net::NetSession::Hooks hooks;
    hooks.loadScene = [this](const std::string& path) {
        auto loaded = loadScene(path);
        if (!loaded) log::error("Net", "{}", loaded.error().message);
        return loaded.has_value();
    };
    hooks.deliver = [this](const net::NetScriptEvent& event) {
        if (scripts_) scripts_->dispatchNetwork(event);
    };
    hooks.physics = [this] { return physics_.get(); };
    net_ = std::make_unique<net::NetSession>(scene_, std::move(hooks));
}

Simulation::~Simulation() = default;

int Simulation::advance(double frameSeconds) {
    accumulator_ += std::clamp(frameSeconds, 0.0, fixedStep_ * kMaxStepsPerFrame);
    int executed = 0;
    // Small tolerance so accumulated rounding error never drops a whole step.
    constexpr double kTolerance = 1e-9;
    while (accumulator_ + kTolerance >= fixedStep_ && executed < kMaxStepsPerFrame) {
        step();
        accumulator_ = std::max(0.0, accumulator_ - fixedStep_);
        ++executed;
    }
    return executed;
}

void Simulation::ensureScripts() {
    if (scripts_) return;
    scripts_ = std::make_unique<ScriptRunner>(scene_, scriptInput_);
    scripts_->setHud(&hud_);
    scripts_->setDebugDraw(&debug_);
    scripts_->setPhysics(physics_.get());
    scripts_->setAudio(audio_.get());
    scripts_->setProjectRoot(projectRoot_);
    scripts_->setAnimation(animation_.get());
    scripts_->setSaveData(save_.get());
    scripts_->setNavigation(navigation_.get());
    scripts_->setLocalization(localization_.get());
    scripts_->setTimelines(timelines_.get());
    scripts_->setNetwork(net_.get());
}

void Simulation::setScripts(const InputState* input) {
    scriptInput_ = input;
    scriptsEnabled_ = true;
    // Lua/visual-script behaviours and scene-placed UI screens (.lui) run in ScriptRunner.
    const bool scripted = !scene_.registry().view<ScriptComponent>().empty() ||
                          !scene_.registry().view<UiScreenComponent>().empty();
    if (scripts_) {
        scripts_->setInput(input);
        scripts_->restart();
    } else if (scripted) {
        ensureScripts();
    }
}

bool Simulation::openUiDocument(const std::string& key, UiDocument document) {
    ensureScripts();
    return scripts_->openUiDocument(key, std::move(document));
}

int Simulation::takeGameMenuRequest() { return scripts_ ? scripts_->takeMenuRequest() : 0; }

void Simulation::setGameMenuOpen(bool open) {
    if (scripts_) scripts_->setMenuOpen(open);
}

void Simulation::setSaveFile(std::filesystem::path file) {
    save_ = std::make_unique<SaveData>(std::move(file));
    if (scripts_) scripts_->setSaveData(save_.get());
}

void Simulation::setProjectRoot(std::filesystem::path root) {
    projectRoot_ = std::move(root);
    net_->setProjectRoot(projectRoot_);
    if (scripts_) scripts_->setProjectRoot(projectRoot_);
    if (physics_) physics_->setProjectRoot(projectRoot_);
    navigation_->setProjectRoot(projectRoot_);
    localization_->load(projectRoot_);
    timelines_ = std::make_unique<TimelineSystem>(scene_, projectRoot_);
    if (scripts_) scripts_->setTimelines(timelines_.get());
    if (AnimationSystem::sceneHasAnimators(scene_)) {
        animation_ = std::make_unique<AnimationSystem>(scene_, projectRoot_);
        if (scripts_) scripts_->setAnimation(animation_.get());
    }
}

void Simulation::setAudio(std::unique_ptr<AudioWorld> audio) {
    audio_ = std::move(audio);
    if (audio_) {
        audioDevice_ = audio_->usesDevice();
        audio_->setPhysics(physics_.get());
    }
    if (scripts_) scripts_->setAudio(audio_.get());
}

void Simulation::setWorldStreamer(std::filesystem::path sectorRoot, StreamingConfig config) {
    if (sectorRoot.empty()) {
        worldStreamer_.reset();
        return;
    }
    worldStreamer_ = std::make_unique<WorldStreamer>(std::move(sectorRoot), config);
}

std::size_t Simulation::scriptInstances() const noexcept { return scripts_ ? scripts_->instanceCount() : 0; }

Simulation::ScriptTelemetry Simulation::scriptTelemetry() const noexcept {
    if (!scripts_) return {};
    const auto s = scripts_->stats();
    return {s.updateMs, s.gcMs, s.gcMemoryKiB, s.instanceCount};
}

bool Simulation::reloadUi(const std::filesystem::path& file) { return scripts_ ? scripts_->reloadUi(file) : false; }

bool Simulation::reloadScript(const std::filesystem::path& file) {
    return scripts_ ? scripts_->reloadScript(file) : false;
}

void Simulation::step() {
    LUMORA_PROFILE_ZONE_NAMED("Simulation::step");
    const auto dt = static_cast<float>(fixedStep_);
    // What other players sent (scene changes, spawns, RPCs) before the behaviours run.
    net_->beginStep(fixedStep_, simulatedSeconds());
    // Behaviours first, so physics and rendering see what they did this step. They redraw the
    // HUD every step.
    if (!scripts_ && scriptsEnabled_ &&
        (!scene_.registry().view<ScriptComponent>().empty() || !scene_.registry().view<UiScreenComponent>().empty())) {
        ensureScripts();
    }
    if (scripts_) {
        hud_.clear();
        debug_.clear();
        scripts_->update(dt, simulatedSeconds());
    }
    runRotatorSystem(scene_, dt);
    runOscillators(dt);
    runSpriteAnimatorSystem(scene_, dt);
    if (auto& env = scene_.environment(); env.dynamicTimeOfDay && env.daySpeedHoursPerMin != 0.0f) {
        env.timeOfDayHours = std::fmod(
            std::fmod(env.timeOfDayHours + (dt / 60.0f) * env.daySpeedHoursPerMin, 24.0f) + 24.0f, 24.0f);
    }
    timelines_->update(dt, animation_.get(), audio_.get());
    if (animation_) animation_->update(dt);
    if (rvoCrowd_ && rvoCrowd_->agentCount() > 0) rvoCrowd_->step(dt);
    scene_.updateWorldTransforms();
    if (!physics_ && PhysicsWorld::sceneHasColliders(scene_)) {
        // Colliders appeared during play (a script cloned one): start the physics world now.
        physics_ = std::make_unique<PhysicsWorld>(scene_);
        physics_->setProjectRoot(projectRoot_);
        if (scripts_) scripts_->setPhysics(physics_.get());
        if (audio_) audio_->setPhysics(physics_.get());
    }
    navigation_->update(dt, physics_.get());  // agents' steps go into this physics step
    if (physics_) {
        physics_->step(dt);
        scene_.updateWorldTransforms();
        if (scripts_) scripts_->dispatchCollisions(physics_->takeContacts());
    }
    if (runCamera2DFollowSystem(scene_, dt)) {
        scene_.updateWorldTransforms();
    }
    if (worldStreamer_) worldStreamer_->commitReadySectors(scene_);
    if (save_) save_->flushIfDue();
    updateParticles(scene_, dt);  // after physics: emitters on moving bodies emit from where they are
    // Shared entities: updates out, smoothed movement of what others move in.
    net_->endStep(fixedStep_, simulatedSeconds() + fixedStep_);
    if (audio_) audio_->update();
    ++steps_;
    if (scripts_) {
        if (const std::string next = scripts_->takeSceneRequest(); !next.empty()) {
            if (net_->role() == net::NetRole::Client || net_->role() == net::NetRole::Connecting) {
                log::warn("Simulation", "loadScene({}): in a network game only the host changes scenes", next);
            } else if (auto loaded = loadScene(next); !loaded) {
                log::error("Simulation", "{}", loaded.error().message);
            }
        }
    }
}

Result<> Simulation::loadScene(const std::filesystem::path& relativePath) {
    const std::filesystem::path relative = relativePath.lexically_normal();
    if (relative.is_absolute() || relative.empty() || *relative.begin() == "..") {
        return makeError("loadScene: {} is not inside the project", relativePath.generic_string());
    }
    auto loaded = SceneSerializer::load(projectRoot_ / relative);
    if (!loaded) return makeError("loadScene {}: {}", relative.generic_string(), loaded.error().message);
    // Systems that hold on to entities go first, the behaviours (their destructors) before all.
    if (scripts_) scripts_->restart();
    if (audio_) audio_->setPhysics(nullptr);
    physics_.reset();
    animation_.reset();
    const bool hadAudio = audio_ != nullptr;
    audio_.reset();
    std::optional<std::pair<std::filesystem::path, StreamingConfig>> streamerCfg;
    if (worldStreamer_) {
        streamerCfg.emplace(worldStreamer_->sectorRoot(), worldStreamer_->config());
        worldStreamer_.reset();
    }
    oscillatorOrigins_.clear();
    hud_.clear();
    debug_.clear();
    navigation_ = std::make_unique<NavigationWorld>(scene_);
    navigation_->setProjectRoot(projectRoot_);
    rvoCrowd_ = std::make_unique<RvoCrowd>();
    timelines_ = std::make_unique<TimelineSystem>(scene_, projectRoot_);
    if (scripts_) scripts_->setTimelines(timelines_.get());
    if (auto replaced = SceneSerializer::loadInto(scene_, SceneSerializer::toJson(**loaded)); !replaced) {
        return makeError("loadScene {}: {}", relative.generic_string(), replaced.error().message);
    }
    scene_.updateWorldTransforms();
    if (PhysicsWorld::sceneHasColliders(scene_)) {
        physics_ = std::make_unique<PhysicsWorld>(scene_);
        physics_->setProjectRoot(projectRoot_);
    }
    if (!projectRoot_.empty() && AnimationSystem::sceneHasAnimators(scene_)) {
        animation_ = std::make_unique<AnimationSystem>(scene_, projectRoot_);
    }
    if (AudioWorld::sceneHasAudio(scene_) || hadAudio) {
        auto audio = AudioWorld::create(scene_, {projectRoot_, audioDevice_});
        if (audio) {
            audio_ = std::move(*audio);
        } else {
            log::warn("Simulation", "{} - no sound in {}", audio.error().message, relative.generic_string());
        }
    }
    if (audio_) audio_->setPhysics(physics_.get());
    if (streamerCfg.has_value()) {
        worldStreamer_ = std::make_unique<WorldStreamer>(std::move(streamerCfg->first), streamerCfg->second);
    }
    if (scripts_) {
        scripts_->setPhysics(physics_.get());
        scripts_->setAnimation(animation_.get());
        scripts_->setAudio(audio_.get());
        scripts_->setNavigation(navigation_.get());
    }
    steps_ = 0;
    accumulator_ = 0.0;
    loadedScene_ = relative;
    ++sceneLoads_;
    net_->sceneLoaded(relative.generic_string());  // a host takes its players along
    log::info("Simulation", "loaded scene {}", relative.generic_string());
    return {};
}

Result<SubSceneId> Simulation::loadSceneAdditive(const std::filesystem::path& relativePath, std::string nameOverride) {
    std::filesystem::path file = relativePath;
    if (file.is_relative() && !projectRoot_.empty()) file = projectRoot_ / file;
    return multiScene_.loadAdditive(scene_, file, std::move(nameOverride));
}

Result<> Simulation::unloadSubScene(SubSceneId id) {
    return multiScene_.unloadSubScene(scene_, id);
}

bool Simulation::runPluto(const std::string& code, std::string& error) {
    if (!scripts_) {
        error = "script runner is not active";
        return false;
    }
    return scripts_->runPluto(code, error);
}

} // namespace lumora
