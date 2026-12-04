#include "scene/WorldSystems.hpp"

#include "scene/Scene.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace lumora {

namespace {

float smoothstep01(float edge0, float edge1, float x) noexcept {
    const float t = std::clamp((x - edge0) / std::max(edge1 - edge0, 1e-5f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

DayNightState computeDayNightState(float hours) noexcept {
    const float wrapped = std::fmod(std::fmod(hours, 24.0f) + 24.0f, 24.0f);
    // 6:00 = sunrise (0 rad), 12:00 = noon (pi/2), 18:00 = sunset (pi), 0:00 = midnight (-pi/2)
    const float angle = ((wrapped - 6.0f) / 24.0f) * glm::two_pi<float>();
    const float elev = std::sin(angle);
    const float horiz = std::cos(angle);

    DayNightState out{};
    out.isNight = elev < -0.05f;
    // Slight seasonal tilt along Z so shadows sweep naturally across the scene.
    const glm::vec3 sunDir = glm::normalize(glm::vec3(horiz, elev, 0.28f));
    out.sunDirection = out.isNight ? glm::normalize(glm::vec3(-horiz, std::max(-elev, 0.18f), -0.28f)) : sunDir;

    const float dayFactor = smoothstep01(-0.08f, 0.25f, elev);
    const float noonFactor = smoothstep01(0.15f, 0.75f, elev);
    const float twilight = smoothstep01(-0.18f, 0.05f, elev) * (1.0f - smoothstep01(0.05f, 0.35f, elev));

    const glm::vec3 nightZenith(0.012f, 0.018f, 0.048f);
    const glm::vec3 twilightZenith(0.09f, 0.11f, 0.28f);
    const glm::vec3 dayZenith(0.07f, 0.20f, 0.56f);

    const glm::vec3 nightHorizon(0.025f, 0.035f, 0.075f);
    const glm::vec3 twilightHorizon(0.88f, 0.38f, 0.18f);
    const glm::vec3 dayHorizon(0.56f, 0.67f, 0.82f);

    out.skyZenith = glm::mix(nightZenith, dayZenith, dayFactor);
    out.skyZenith = glm::mix(out.skyZenith, twilightZenith, twilight * 0.7f);

    out.skyHorizon = glm::mix(nightHorizon, dayHorizon, dayFactor);
    out.skyHorizon = glm::mix(out.skyHorizon, twilightHorizon, twilight * 0.85f);

    out.groundColor = glm::mix(glm::vec3(0.02f, 0.025f, 0.04f), glm::vec3(0.16f, 0.14f, 0.12f), dayFactor);
    out.ambientIntensity = glm::mix(0.12f, 0.55f, dayFactor);

    if (out.isNight) {
        // Cool silvery moonlight.
        out.sunColor = glm::vec3(0.55f, 0.68f, 0.95f);
        out.sunIntensity = 0.45f;
    } else {
        const glm::vec3 sunriseSun(1.0f, 0.48f, 0.22f);
        const glm::vec3 noonSun(1.0f, 0.96f, 0.90f);
        out.sunColor = glm::mix(sunriseSun, noonSun, noonFactor);
        out.sunIntensity = glm::mix(0.6f, 3.6f, dayFactor);
    }
    return out;
}

EnvironmentSettings evaluateEnvironmentAt(const Scene& scene, const glm::vec3& cameraPos) {
    EnvironmentSettings result = scene.environment();

    if (result.dynamicTimeOfDay) {
        const DayNightState dn = computeDayNightState(result.timeOfDayHours);
        result.skyZenithColor = dn.skyZenith;
        result.skyHorizonColor = dn.skyHorizon;
        result.groundColor = dn.groundColor;
        result.ambientIntensity = dn.ambientIntensity;
    }

    struct ActiveVol {
        int priority = 0;
        float weight = 0.0f;
        const PostProcessVolumeComponent* vol = nullptr;
    };
    std::vector<ActiveVol> active;
    const entt::registry& reg = scene.registry();
    for (auto [entity, vol, world] : reg.view<PostProcessVolumeComponent, WorldTransformComponent>().each()) {
        (void)entity;
        float w = 0.0f;
        if (vol.isGlobal) {
            w = 1.0f;
        } else {
            const glm::vec3 center(world.matrix[3]);
            const glm::vec3 half = glm::max(vol.halfExtents, glm::vec3(0.01f));
            const glm::vec3 delta = glm::abs(cameraPos - center) - half;
            const float dist = glm::length(glm::max(delta, glm::vec3(0.0f)));
            if (dist <= 0.0f) {
                w = 1.0f;
            } else if (vol.blendDistance > 1e-4f && dist < vol.blendDistance) {
                w = 1.0f - (dist / vol.blendDistance);
                w = w * w * (3.0f - 2.0f * w);
            }
        }
        if (w > 1e-4f) {
            active.push_back({vol.priority, w, &vol});
        }
    }

    std::stable_sort(active.begin(), active.end(), [](const ActiveVol& a, const ActiveVol& b) {
        return a.priority < b.priority;
    });

    for (const ActiveVol& a : active) {
        const float w = a.weight;
        const PostProcessVolumeComponent& v = *a.vol;
        result.exposure = glm::mix(result.exposure, v.exposure, w);
        result.bloomIntensity = glm::mix(result.bloomIntensity, v.bloomIntensity, w);
        result.vignette = glm::mix(result.vignette, v.vignette, w);
        result.contrast = glm::mix(result.contrast, v.contrast, w);
        result.saturation = glm::mix(result.saturation, v.saturation, w);
        result.temperature = glm::mix(result.temperature, v.temperature, w);
        result.tint = glm::mix(result.tint, v.tint, w);
        result.chromaticAberration = glm::mix(result.chromaticAberration, v.chromaticAberration, w);
        result.lensFlare = glm::mix(result.lensFlare, v.lensFlare, w);
        result.filmGrain = glm::mix(result.filmGrain, v.filmGrain, w);
        result.fogDensity = glm::mix(result.fogDensity, v.fogDensity, w);
        result.fogColor = glm::mix(result.fogColor, v.fogColor, w);
        result.rainWetness = glm::mix(result.rainWetness, v.rainWetness, w);
    }

    return result;
}

std::vector<entt::entity> fractureEntity(Scene& scene, entt::entity entity, const glm::vec3& impactPoint) {
    std::vector<entt::entity> shards;
    entt::registry& reg = scene.registry();
    if (!reg.valid(entity) || !reg.all_of<FractureComponent, TransformComponent>(entity)) {
        return shards;
    }
    auto& frac = reg.get<FractureComponent>(entity);
    if (frac.fractured) {
        return shards;
    }
    frac.fractured = true;

    const glm::mat4 world = scene.worldMatrix(entity);
    const glm::vec3 origin(world[3]);
    const glm::vec3 parentScale = reg.get<TransformComponent>(entity).scale;
    const MeshRendererComponent* srcMesh = reg.try_get<MeshRendererComponent>(entity);
    if (auto* mr = reg.try_get<MeshRendererComponent>(entity)) {
        mr->visible = false;
    }
    if (auto* rb = reg.try_get<RigidBodyComponent>(entity)) {
        rb->motion = BodyMotion::Static;
    }

    const int count = std::clamp(frac.pieceCount, 2, 32);
    const int grid = std::max(2, static_cast<int>(std::ceil(std::cbrt(static_cast<double>(count)))));
    const glm::vec3 shardScale = glm::max(parentScale / static_cast<float>(grid), glm::vec3(0.08f));
    const std::string baseName = scene.nameOf(entity);

    int spawned = 0;
    for (int z = 0; z < grid && spawned < count; ++z) {
        for (int y = 0; y < grid && spawned < count; ++y) {
            for (int x = 0; x < grid && spawned < count; ++x) {
                const glm::vec3 fracOffset(
                    (static_cast<float>(x) + 0.5f) / static_cast<float>(grid) - 0.5f,
                    (static_cast<float>(y) + 0.5f) / static_cast<float>(grid) - 0.5f,
                    (static_cast<float>(z) + 0.5f) / static_cast<float>(grid) - 0.5f);
                const glm::vec3 shardPos = origin + fracOffset * parentScale;

                const entt::entity shard = scene.createEntity(baseName + "_Shard" + std::to_string(spawned));
                auto& tr = reg.get<TransformComponent>(shard);
                tr.position = shardPos;
                tr.scale = shardScale * 0.92f;

                auto& mr = reg.emplace<MeshRendererComponent>(shard);
                if (srcMesh != nullptr) {
                    mr = *srcMesh;
                    mr.mesh = MeshPrimitive::Cube;
                    mr.meshAsset.clear();
                    mr.visible = true;
                }

                auto& col = reg.emplace<ColliderComponent>(shard);
                col.shape = ColliderShape::Box;
                col.size = glm::vec3(1.0f);

                auto& rb = reg.emplace<RigidBodyComponent>(shard);
                rb.motion = BodyMotion::Dynamic;
                rb.mass = std::max(0.25f, 4.0f / static_cast<float>(count));
                glm::vec3 pushDir = shardPos - impactPoint;
                if (glm::dot(pushDir, pushDir) < 1e-5f) {
                    pushDir = glm::vec3(fracOffset.x, std::abs(fracOffset.y) + 0.5f, fracOffset.z);
                }
                tr.position += glm::normalize(pushDir) * (frac.scatterImpulse * 0.02f);

                shards.push_back(shard);
                ++spawned;
            }
        }
    }
    scene.updateWorldTransforms();
    return shards;
}

void ClothSimulator::initialize(const ClothComponent& cfg, const glm::vec3& worldOrigin) {
    width_ = std::clamp(cfg.width, 2, 64);
    height_ = std::clamp(cfg.height, 2, 64);
    const float spacing = std::max(cfg.spacing, 0.02f);
    particles_.assign(static_cast<std::size_t>(width_ * height_), Particle{});

    for (int y = 0; y < height_; ++y) {
        for (int x = 0; x < width_; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y * width_ + x);
            const glm::vec3 pos = worldOrigin + glm::vec3(static_cast<float>(x) * spacing,
                                                          -static_cast<float>(y) * spacing, 0.0f);
            particles_[idx].position = pos;
            particles_[idx].previous = pos;
            particles_[idx].pinned = cfg.pinTopRow && (y == 0);
        }
    }
}

void ClothSimulator::solveDistance(int a, int b, float restLen, float stiffness) {
    Particle& pa = particles_[static_cast<std::size_t>(a)];
    Particle& pb = particles_[static_cast<std::size_t>(b)];
    if (pa.pinned && pb.pinned) return;

    const glm::vec3 delta = pb.position - pa.position;
    const float dist = glm::length(delta);
    if (dist <= 1e-6f) return;

    const float diff = (dist - restLen) / dist;
    const glm::vec3 corr = delta * (diff * stiffness);
    if (!pa.pinned && !pb.pinned) {
        pa.position += corr * 0.5f;
        pb.position -= corr * 0.5f;
    } else if (!pa.pinned) {
        pa.position += corr;
    } else {
        pb.position -= corr;
    }
}

void ClothSimulator::step(const ClothComponent& cfg, float dt, int iterations) {
    if (width_ < 2 || height_ < 2 || particles_.empty() || dt <= 0.0f) return;
    const float clampedDt = std::min(dt, 1.0f / 30.0f);
    const float dt2 = clampedDt * clampedDt;
    const float damping = std::clamp(cfg.damping, 0.8f, 1.0f);
    const float stiffness = std::clamp(cfg.stiffness, 0.1f, 1.0f);
    const float spacing = std::max(cfg.spacing, 0.02f);
    const float diagSpacing = spacing * 1.41421356f;
    const glm::vec3 accel = glm::vec3(0.0f, -9.81f, 0.0f) + cfg.wind;

    for (Particle& p : particles_) {
        if (p.pinned) continue;
        const glm::vec3 vel = (p.position - p.previous) * damping;
        p.previous = p.position;
        p.position += vel + accel * dt2;
    }

    const int iters = std::clamp(iterations, 1, 16);
    for (int iter = 0; iter < iters; ++iter) {
        for (int y = 0; y < height_; ++y) {
            for (int x = 0; x < width_; ++x) {
                const int idx = y * width_ + x;
                if (x + 1 < width_) solveDistance(idx, idx + 1, spacing, stiffness);
                if (y + 1 < height_) solveDistance(idx, idx + width_, spacing, stiffness);
                if (x + 1 < width_ && y + 1 < height_) {
                    solveDistance(idx, idx + width_ + 1, diagSpacing, stiffness * 0.5f);
                    solveDistance(idx + 1, idx + width_, diagSpacing, stiffness * 0.5f);
                }
            }
        }
    }
}

ReverbEvaluation evaluateReverbAt(const Scene& scene, const glm::vec3& listenerPos) {
    ReverbEvaluation best{};
    const entt::registry& reg = scene.registry();
    for (auto [entity, zone, world] : reg.view<ReverbZoneComponent, WorldTransformComponent>().each()) {
        (void)entity;
        const glm::vec3 center(world.matrix[3]);
        const glm::vec3 half = glm::max(zone.halfExtents, glm::vec3(0.05f));
        const glm::vec3 delta = glm::abs(listenerPos - center);
        if (delta.x <= half.x && delta.y <= half.y && delta.z <= half.z) {
            if (!best.active || zone.wetMix > best.wetMix) {
                best.active = true;
                best.preset = zone.preset;
                best.decaySeconds = zone.decaySeconds;
                best.wetMix = zone.wetMix;
                best.occlusionStrength = zone.occlusionStrength;
            }
        }
    }
    return best;
}

} // namespace lumora
