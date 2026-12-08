#include "runtime/Scripting.hpp"

#include "core/Log.hpp"
#include "input/InputState.hpp"
#include "runtime/AnimationSystem.hpp"
#include "runtime/AudioWorld.hpp"
#include "runtime/PlutoScript.hpp"
#include "runtime/VisualScript.hpp"
#include "runtime/Localization.hpp"
#include "runtime/TimelineSystem.hpp"
#include "runtime/Navigation.hpp"
#include "runtime/PhysicsWorld.hpp"
#include "runtime/net/NetSession.hpp"
#include "assets/Material.hpp"
#include "scene/DebugDraw.hpp"
#include "scene/Hud.hpp"
#include "scene/Particles.hpp"
#include "scene/Prefab.hpp"
#include "scene/Scene.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <charconv>
#include <format>
#include <system_error>

namespace lumora {

static_assert(static_cast<int>(Key::W) == static_cast<int>(script::Key::W) &&
                  static_cast<int>(Key::Escape) == static_cast<int>(script::Key::Escape) &&
                  static_cast<int>(Key::Enter) == static_cast<int>(script::Key::Enter) &&
                  static_cast<int>(Key::Z) == static_cast<int>(script::Key::Z) &&
                  static_cast<int>(Key::Count) == static_cast<int>(script::Key::Num9) + 1,
              "lumora::script::Key must list the engine's keys in the same order");

namespace {

entt::entity toEntity(script::Entity e) {
    return static_cast<entt::entity>(static_cast<std::underlying_type_t<entt::entity>>(e));
}

using Context = ScriptRunner::Context;
Context& context(void* c) { return *static_cast<Context*>(c); }

// ---- EngineApi callbacks (C ABI; never throw across the library boundary) ------------------

void apiLog(void* c, int level, const char* message) {
    (void)c;
    const std::string_view text = message != nullptr ? message : "";
    if (level >= 2) {
        log::error("Script", "{}", text);
    } else if (level == 1) {
        log::warn("Script", "{}", text);
    } else {
        log::info("Script", "{}", text);
    }
}

script::Entity apiFind(void* c, const char* name) {
    if (name == nullptr) return script::kNoEntity;
    for (auto [e, n] : context(c).scene->registry().view<NameComponent>().each()) {
        if (n.name == name) return static_cast<script::Entity>(entt::to_integral(e));
    }
    return script::kNoEntity;
}

int apiFindAll(void* c, const char* name, script::Entity* out, int capacity) {
    if (name == nullptr) return 0;
    int total = 0;
    for (auto [e, n] : context(c).scene->registry().view<NameComponent>().each()) {
        if (n.name != name) continue;
        if (out != nullptr && total < capacity) out[total] = static_cast<script::Entity>(entt::to_integral(e));
        ++total;
    }
    return total;
}

const char* apiName(void* c, script::Entity entity) {
    Context& ctx = context(c);
    const auto& reg = ctx.scene->registry();
    const entt::entity e = toEntity(entity);
    if (entity == script::kNoEntity || !reg.valid(e)) return nullptr;
    const auto* n = reg.try_get<NameComponent>(e);
    ctx.nameScratch = n != nullptr ? n->name : std::string();
    return ctx.nameScratch.c_str();
}

glm::vec3* transformField(void* c, script::Entity entity, int which) {
    auto& reg = context(c).scene->registry();
    const entt::entity e = toEntity(entity);
    if (entity == script::kNoEntity || !reg.valid(e)) return nullptr;
    auto* t = reg.try_get<TransformComponent>(e);
    if (t == nullptr) return nullptr;
    switch (which) {
        case 0: return &t->position;
        case 1: return &t->rotationDeg;
        case 2: return &t->scale;
        default: return nullptr;
    }
}

int apiGetTransform(void* c, script::Entity entity, int which, float* xyz) {
    const glm::vec3* v = transformField(c, entity, which);
    if (v == nullptr || xyz == nullptr) return 0;
    xyz[0] = v->x;
    xyz[1] = v->y;
    xyz[2] = v->z;
    return 1;
}

int apiSetTransform(void* c, script::Entity entity, int which, const float* xyz) {
    glm::vec3* v = transformField(c, entity, which);
    if (v == nullptr || xyz == nullptr) return 0;
    *v = glm::vec3(xyz[0], xyz[1], xyz[2]);
    return 1;
}

int apiKeyDown(void* c, int key) {
    const InputState* input = context(c).input;
    if (input == nullptr || key < 0 || key >= static_cast<int>(Key::Count)) return 0;
    return input->isDown(static_cast<Key>(key)) ? 1 : 0;
}

double apiTime(void* c) { return context(c).time; }

entt::entity liveEntity(void* c, script::Entity entity) {
    const entt::entity e = toEntity(entity);
    return entity != script::kNoEntity && context(c).scene->registry().valid(e) ? e : entt::null;
}

int apiGetVelocity(void* c, script::Entity entity, float* xyz) {
    PhysicsWorld* physics = context(c).physics;
    const entt::entity e = liveEntity(c, entity);
    if (physics == nullptr || e == entt::null || xyz == nullptr) return 0;
    const glm::vec3 v = physics->linearVelocity(e);
    xyz[0] = v.x;
    xyz[1] = v.y;
    xyz[2] = v.z;
    return 1;
}

int apiSetVelocity(void* c, script::Entity entity, const float* xyz) {
    PhysicsWorld* physics = context(c).physics;
    const entt::entity e = liveEntity(c, entity);
    if (physics == nullptr || e == entt::null || xyz == nullptr) return 0;
    return physics->setLinearVelocity(e, glm::vec3(xyz[0], xyz[1], xyz[2])) ? 1 : 0;
}

int apiAddForce(void* c, script::Entity entity, const float* xyz, int impulse) {
    PhysicsWorld* physics = context(c).physics;
    const entt::entity e = liveEntity(c, entity);
    if (physics == nullptr || e == entt::null || xyz == nullptr) return 0;
    return physics->addForce(e, glm::vec3(xyz[0], xyz[1], xyz[2]), impulse != 0) ? 1 : 0;
}

int apiRaycast(void* c, const float* origin, const float* direction, float maxDistance, script::RayHit* out) {
    PhysicsWorld* physics = context(c).physics;
    if (physics == nullptr || origin == nullptr || direction == nullptr || out == nullptr) return 0;
    const auto hit = physics->raycast(glm::vec3(origin[0], origin[1], origin[2]),
                                      glm::vec3(direction[0], direction[1], direction[2]), maxDistance);
    if (!hit) return 0;
    out->entity = hit->entity == entt::null ? script::kNoEntity : static_cast<script::Entity>(entt::to_integral(hit->entity));
    out->point = {hit->point.x, hit->point.y, hit->point.z};
    out->normal = {hit->normal.x, hit->normal.y, hit->normal.z};
    out->distance = hit->distance;
    return 1;
}

script::Entity apiClone(void* c, script::Entity source) {
    const entt::entity e = liveEntity(c, source);
    if (e == entt::null) return script::kNoEntity;
    Scene& scene = *context(c).scene;
    const entt::entity copy = scene.duplicateEntity(e);
    if (copy != entt::null) scene.registry().emplace_or_replace<net::SpawnOrigin>(copy, std::string(), scene.uuidOf(e));
    scene.updateWorldTransforms();  // physics creates the clone's body from its world pose
    return copy == entt::null ? script::kNoEntity : static_cast<script::Entity>(entt::to_integral(copy));
}

void apiDestroy(void* c, script::Entity entity) {
    const entt::entity e = liveEntity(c, entity);
    if (e != entt::null) context(c).pendingDestroy.push_back(e);
}

int apiMouseDown(void* c, int button) {
    const InputState* input = context(c).input;
    if (input == nullptr || button < 0 || button >= static_cast<int>(MouseButton::Count)) return 0;
    return input->isDown(static_cast<MouseButton>(button)) ? 1 : 0;
}

void apiMouseDelta(void* c, float* xy) {
    const InputState* input = context(c).input;
    if (xy == nullptr) return;
    const glm::vec2 d = input != nullptr ? input->mouseDelta() : glm::vec2(0.0f);
    xy[0] = d.x;
    xy[1] = d.y;
}

script::Entity apiSpawn(void* c, const char* prefab, const float* xyz) {
    Context& ctx = context(c);
    if (prefab == nullptr || ctx.projectRoot.empty()) return script::kNoEntity;
    auto& cached = ctx.prefabs[prefab];
    if (!cached) {
        const std::filesystem::path relative = std::filesystem::path(prefab).lexically_normal();
        if (relative.is_absolute() || relative.empty() || *relative.begin() == "..") {
            log::warn("Script", "spawn: '{}' must be a prefab inside the project", prefab);
            return script::kNoEntity;
        }
        auto loaded = loadPrefab(ctx.projectRoot / relative);
        if (!loaded) {
            log::warn("Script", "spawn: {}", loaded.error().message);
            return script::kNoEntity;
        }
        cached = std::make_shared<const nlohmann::json>(std::move(*loaded));
    }
    auto root = instantiatePrefab(*ctx.scene, *cached);
    if (!root) {
        log::warn("Script", "spawn {}: {}", prefab, root.error().message);
        return script::kNoEntity;
    }
    // (Network games make the same entity on every machine.)
    ctx.scene->registry().emplace_or_replace<net::SpawnOrigin>(*root, std::string(prefab), Uuid());
    if (xyz != nullptr) {
        ctx.scene->registry().get<TransformComponent>(*root).position = glm::vec3(xyz[0], xyz[1], xyz[2]);
        ctx.scene->updateWorldTransforms();
    }
    return static_cast<script::Entity>(entt::to_integral(*root));
}

int apiAnimation(void* c, script::Entity entity, const char* clip, int command) {
    AnimationSystem* animation = context(c).animation;
    const entt::entity e = liveEntity(c, entity);
    if (animation == nullptr || e == entt::null) return 0;
    switch (command) {
        case 0: animation->stop(e); return 1;
        case 1: return animation->play(e, clip != nullptr ? clip : "") ? 1 : 0;
        default: return animation->isPlaying(e) ? 1 : 0;
    }
}

int apiAnimationBlend(void* c, script::Entity entity, const char* clip, float seconds) {
    AnimationSystem* animation = context(c).animation;
    const entt::entity e = liveEntity(c, entity);
    if (animation == nullptr || e == entt::null || clip == nullptr) return 0;
    return animation->crossfade(e, clip, seconds) ? 1 : 0;
}

int apiNavigation(void* c, script::Entity entity, int command, const float* a, const float* b, float* out, int capacity) {
    NavigationWorld* nav = context(c).navigation;
    if (nav == nullptr) return 0;
    const entt::entity e = liveEntity(c, entity);
    switch (command) {
        case 0: {
            if (a == nullptr || b == nullptr) return 0;
            const auto path = nav->findPath({a[0], a[1], a[2]}, {b[0], b[1], b[2]});
            const int n = static_cast<int>(std::min<std::size_t>(path.size(), static_cast<std::size_t>(std::max(capacity, 0))));
            for (int i = 0; out != nullptr && i < n; ++i) {
                out[i * 3] = path[static_cast<std::size_t>(i)].x;
                out[i * 3 + 1] = path[static_cast<std::size_t>(i)].y;
                out[i * 3 + 2] = path[static_cast<std::size_t>(i)].z;
            }
            return n;
        }
        case 1: return e != entt::null && a != nullptr && nav->moveTo(e, {a[0], a[1], a[2]}) ? 1 : 0;
        case 2:
            if (e != entt::null) nav->stop(e);
            return 1;
        default: return e != entt::null && nav->isMoving(e) ? 1 : 0;
    }
}

int apiVehicle(void* c, script::Entity entity, int command, const float* input, float* out) {
    PhysicsWorld* physics = context(c).physics;
    const entt::entity e = liveEntity(c, entity);
    if (physics == nullptr || e == entt::null) return 0;
    if (command == 0) return input != nullptr && physics->driveVehicle(e, input[0], input[1], input[2], input[3]) ? 1 : 0;
    if (out != nullptr) out[0] = physics->vehicleSpeed(e);
    return 1;
}

int apiRagdoll(void* c, script::Entity entity, int command) {
    const entt::entity e = liveEntity(c, entity);
    if (e == entt::null) return 0;
    auto* ragdoll = context(c).scene->registry().try_get<RagdollComponent>(e);
    if (ragdoll == nullptr) return 0;
    if (command == 0 || command == 1) ragdoll->active = command == 1;
    return ragdoll->active ? 1 : 0;
}

int copyOut(std::string_view text, char* out, int capacity) {
    if (out != nullptr && capacity > 0) {
        const auto n = std::min<std::size_t>(text.size(), static_cast<std::size_t>(capacity - 1));
        std::copy_n(text.data(), n, out);
        out[n] = '\0';
    }
    return static_cast<int>(text.size());
}

int apiLocalize(void* c, int command, const char* key, char* out, int capacity) {
    Localization* texts = context(c).localization;
    const std::string_view k = key != nullptr ? key : "";
    if (texts == nullptr) return command == 0 ? copyOut(k, out, capacity) : (command == 1 ? 0 : copyOut({}, out, capacity));
    switch (command) {
        case 0: return copyOut(texts->text(k), out, capacity);
        case 1: return texts->setLanguage(k) ? 1 : 0;
        case 2: return copyOut(texts->language(), out, capacity);
        default: {
            std::string all;
            for (const std::string& code : texts->languages()) all += (all.empty() ? "" : ",") + code;
            return copyOut(all, out, capacity);
        }
    }
}

int apiTimeline(void* c, script::Entity entity, int command, const char* name, float* out) {
    TimelineSystem* timelines = context(c).timelines;
    if (timelines == nullptr) return 0;
    if (command == 4) return name != nullptr && timelines->eventFired(name) ? 1 : 0;
    const entt::entity e = liveEntity(c, entity);
    if (e == entt::null) return 0;
    switch (command) {
        case 0: return timelines->play(e) ? 1 : 0;
        case 1: timelines->stop(e); return 1;
        case 2: return timelines->isPlaying(e) ? 1 : 0;
        default:
            if (out != nullptr) out[0] = timelines->time(e);
            return 1;
    }
}

int apiGameMenu(void* c, int command) {
    if (command == 0 || command == 2) {
        context(c).menuRequested = command == 0 ? 1 : 2;
        return 1;
    }
    return context(c).menuOpen ? 1 : 0;
}

int apiCharacter(void* c, script::Entity entity, int command, const float* xyz) {
    PhysicsWorld* physics = context(c).physics;
    const entt::entity e = liveEntity(c, entity);
    if (physics == nullptr || e == entt::null) return 0;
    switch (command) {
        case 0: return xyz != nullptr && physics->moveCharacter(e, glm::vec3(xyz[0], xyz[1], xyz[2])) ? 1 : 0;
        case 1: return xyz != nullptr && physics->jumpCharacter(e, xyz[0]) ? 1 : 0;
        default: return physics->characterGrounded(e) ? 1 : 0;
    }
}

void apiDrawRect(void* c, const float* rect, const float* rgba) {
    HudCanvas* hud = context(c).hud;
    if (hud == nullptr || rect == nullptr || rgba == nullptr) return;
    hud->addRect({rect[0], rect[1]}, {rect[2], rect[3]}, {rgba[0], rgba[1], rgba[2], rgba[3]});
}

void apiDrawText(void* c, const char* text, const float* xysize, const float* rgba) {
    HudCanvas* hud = context(c).hud;
    if (hud == nullptr || text == nullptr || xysize == nullptr || rgba == nullptr) return;
    hud->addText({xysize[0], xysize[1]}, xysize[2], {rgba[0], rgba[1], rgba[2], rgba[3]}, text);
}

void apiScreenSize(void* c, float* wh) {
    const HudCanvas* hud = context(c).hud;
    if (wh == nullptr) return;
    wh[0] = hud != nullptr ? hud->screenSize.x : 0.0f;
    wh[1] = hud != nullptr ? hud->screenSize.y : 0.0f;
}

int apiSound(void* c, script::Entity entity, int command) {
    AudioWorld* audio = context(c).audio;
    const entt::entity e = liveEntity(c, entity);
    if (audio == nullptr || e == entt::null) return 0;
    switch (command) {
        case 0: return audio->stop(e) ? 1 : 0;
        case 1: return audio->play(e) ? 1 : 0;
        default: return audio->isPlaying(e) ? 1 : 0;
    }
}

int apiLoadScene(void* c, const char* path) {
    Context& ctx = context(c);
    if (path == nullptr) return 0;
    const std::filesystem::path relative = std::filesystem::path(path).lexically_normal();
    if (relative.is_absolute() || relative.empty() || *relative.begin() == ".." || relative.extension() != ".lscene") {
        log::warn("Script", "loadScene: '{}' must be a .lscene file inside the project", path);
        return 0;
    }
    std::error_code ec;
    if (!ctx.projectRoot.empty() && !std::filesystem::is_regular_file(ctx.projectRoot / relative, ec)) {
        log::warn("Script", "loadScene: {} does not exist", relative.generic_string());
        return 0;
    }
    ctx.pendingScene = relative.generic_string();
    return 1;
}

int apiSetMaterial(void* c, script::Entity entity, const char* path) {
    const entt::entity e = liveEntity(c, entity);
    if (e == entt::null || path == nullptr) return 0;
    auto* mesh = context(c).scene->registry().try_get<MeshRendererComponent>(e);
    if (mesh == nullptr) return 0;
    const std::string_view key(path);
    if (!key.empty() && !key.ends_with(kMaterialExtension)) {
        log::warn("Script", "setMaterial: '{}' is not a .lmat material", key);
        return 0;
    }
    mesh->material = key;
    return 1;
}

int apiSetColor(void* c, script::Entity entity, const float* rgb) {
    const entt::entity e = liveEntity(c, entity);
    if (e == entt::null || rgb == nullptr) return 0;
    auto* mesh = context(c).scene->registry().try_get<MeshRendererComponent>(e);
    if (mesh == nullptr) return 0;
    mesh->baseColor = glm::vec3(rgb[0], rgb[1], rgb[2]);
    return 1;
}

void apiMousePosition(void* c, float* xy) {
    if (xy == nullptr) return;
    const glm::vec2 m = context(c).ui.mouse();
    xy[0] = m.x;
    xy[1] = m.y;
}

int apiInputEdge(void* c, int kind, int code) {
    const GameUi& ui = context(c).ui;
    if (kind == 2) return code >= 0 && code < static_cast<int>(Key::Count) && ui.keyPressed(static_cast<Key>(code)) ? 1 : 0;
    if (code < 0 || code >= static_cast<int>(MouseButton::Count)) return 0;
    const auto button = static_cast<MouseButton>(code);
    return (kind == 0 ? ui.pressed(button) : ui.released(button)) ? 1 : 0;
}

int apiUi(void* c, int kind, const char* label, const float* rect, float* value, const float* range) {
    if (rect == nullptr) return 0;
    GameUi& ui = context(c).ui;
    const glm::vec4 r(rect[0], rect[1], rect[2], rect[3]);
    const std::string_view text = label != nullptr ? label : "";
    switch (kind) {
        case 0: return ui.button(text, r) ? 1 : 0;
        case 1: return ui.checkbox(text, value != nullptr && *value != 0.0f, r) ? 1 : 0;
        case 2: {
            if (value == nullptr || range == nullptr) return 0;
            return ui.slider(text, *value, range[0], range[1], r) ? 1 : 0;
        }
        case 3: ui.panel(r); return 1;
        case 4: {
            const int align = value != nullptr ? std::clamp(static_cast<int>(*value), 0, 2) : 0;
            ui.label(text, r, static_cast<HudCanvas::Align>(align), {1.0f, 1.0f, 1.0f, 1.0f});
            return 1;
        }
        default: return 0;
    }
}

void apiUiStyle(void* c, const float* accent, float fontSize) {
    GameUi::Style& style = context(c).ui.style();
    if (accent != nullptr) style.accent = glm::vec3(accent[0], accent[1], accent[2]);
    if (fontSize > 4.0f) style.fontSize = fontSize;
}

void apiDrawTextAligned(void* c, const char* text, const float* box, int align, const float* rgba) {
    HudCanvas* hud = context(c).hud;
    if (hud == nullptr || text == nullptr || box == nullptr || rgba == nullptr) return;
    const auto a = static_cast<HudCanvas::Align>(std::clamp(align, 0, 2));
    hud->addText({box[0], box[1]}, box[3], {rgba[0], rgba[1], rgba[2], rgba[3]}, text, a, box[2]);
}

int apiUiDocument(void* c, int command, const char* path, const char* name, float* value, const char* text, char* out,
                  int capacity) {
    Context& ctx = context(c);
    UiScreens& screens = ctx.screens;
    const std::string key = path != nullptr ? path : "";
    const std::string_view widgetName = name != nullptr ? name : "";
    switch (command) {
        case 0: return screens.open(ctx.projectRoot, key) ? 1 : 0;
        case 1: screens.close(key); return 1;
        case 2: return screens.isOpen(key) ? 1 : 0;
        case 3: return screens.clicked(widgetName) ? 1 : 0;
        case 4: return screens.changed(widgetName) ? 1 : 0;
        default: break;
    }
    UiWidget* w = screens.widget(widgetName);
    if (w == nullptr) return 0;
    switch (command) {
        case 5:  // value
            if (value != nullptr) *value = w->value;
            return 1;
        case 6:  // set value
            if (value != nullptr) w->value = std::clamp(*value, std::min(w->min, w->max), std::max(w->min, w->max));
            if (value != nullptr && w->type == UiWidget::Type::Checkbox) w->value = *value != 0.0f ? 1.0f : 0.0f;
            return 1;
        case 7:  // set text
            w->text = text != nullptr ? text : "";
            return 1;
        case 8:  // set visible
            w->visible = value == nullptr || *value != 0.0f;
            return 1;
        case 9: {  // text
            const int length = static_cast<int>(w->text.size());
            if (out != nullptr && capacity > 0) {
                const auto n = static_cast<std::size_t>(std::min(length, capacity - 1));
                std::copy_n(w->text.data(), n, out);
                out[n] = '\0';
            }
            return length;
        }
        default: return 0;
    }
}

void apiDrawImage(void* c, const char* texture, const float* rect, const float* uv, const float* rgba) {
    HudCanvas* hud = context(c).hud;
    if (hud == nullptr || texture == nullptr || rect == nullptr) return;
    const glm::vec4 tint = rgba != nullptr ? glm::vec4(rgba[0], rgba[1], rgba[2], rgba[3]) : glm::vec4(1.0f);
    const glm::vec4 part = uv != nullptr ? glm::vec4(uv[0], uv[1], uv[2], uv[3]) : glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
    hud->addImage({rect[0], rect[1]}, {rect[2], rect[3]}, texture, tint, part);
}

void apiDrawTextFont(void* c, const char* text, const float* box, int align, const float* rgba, const char* font) {
    HudCanvas* hud = context(c).hud;
    if (hud == nullptr || text == nullptr || box == nullptr || rgba == nullptr) return;
    const auto a = static_cast<HudCanvas::Align>(std::clamp(align, 0, 2));
    hud->addText({box[0], box[1]}, box[3], {rgba[0], rgba[1], rgba[2], rgba[3]}, text, a, box[2], font != nullptr ? font : "");
}

int apiParticles(void* c, script::Entity entity, int command, int count) {
    const entt::entity e = liveEntity(c, entity);
    if (e == entt::null) return 0;
    Scene& scene = *context(c).scene;
    auto* emitter = scene.registry().try_get<ParticleEmitterComponent>(e);
    if (emitter == nullptr) return 0;
    switch (command) {
        case 0: emitter->playing = false; return 1;
        case 1: emitter->playing = true; return 1;
        case 2: requestParticles(scene, static_cast<unsigned>(entt::to_integral(e)), count); return 1;
        default: {
            const auto* state = scene.registry().try_get<ParticleStateComponent>(e);
            return state != nullptr ? static_cast<int>(state->particles.size()) : 0;
        }
    }
}

void apiDebugDraw(void* c, int kind, const float* a, const float* b, const float* rgba) {
    DebugDraw* debug = context(c).debug;
    if (debug == nullptr || a == nullptr || b == nullptr || rgba == nullptr) return;
    const glm::vec3 p(a[0], a[1], a[2]);
    const glm::vec4 color(rgba[0], rgba[1], rgba[2], rgba[3]);
    constexpr std::size_t kMax = 20000;  // a runaway loop must not eat the memory
    switch (kind) {
        case 0:
            if (debug->lines.size() < kMax) debug->lines.push_back({p, {b[0], b[1], b[2]}, color});
            break;
        case 1:
            if (debug->boxes.size() < kMax) debug->boxes.push_back({p, glm::abs(glm::vec3(b[0], b[1], b[2])), color});
            break;
        case 2:
            if (debug->spheres.size() < kMax) debug->spheres.push_back({p, std::abs(b[0]), color});
            break;
        default:
            break;
    }
}

float apiInput(void* c, int kind, int code, const char* name) {
    Context& ctx = context(c);
    const InputState* input = ctx.input;
    const std::string_view n = name != nullptr ? name : "";
    const bool button = code >= 0 && code < static_cast<int>(GamepadButton::Count);
    switch (kind) {
        case 0: return ctx.actions.down(n) ? 1.0f : 0.0f;
        case 1: return ctx.actions.pressed(n) ? 1.0f : 0.0f;
        case 2: return ctx.actions.axis(n);
        case 3: return input != nullptr && input->gamepadConnected() ? 1.0f : 0.0f;
        case 4: return input != nullptr && button && input->isDown(static_cast<GamepadButton>(code)) ? 1.0f : 0.0f;
        case 5: return button && ctx.ui.padPressed(static_cast<GamepadButton>(code)) ? 1.0f : 0.0f;
        case 6:
            return input != nullptr && code >= 0 && code < static_cast<int>(GamepadAxis::Count)
                       ? input->axis(static_cast<GamepadAxis>(code))
                       : 0.0f;
        case 7: return input != nullptr ? static_cast<float>(input->touchCount()) : 0.0f;
        case 8: return input != nullptr && code >= 0 ? input->touchAt(static_cast<std::size_t>(code)).position.x : 0.0f;
        case 9: return input != nullptr && code >= 0 ? input->touchAt(static_cast<std::size_t>(code)).position.y : 0.0f;
        case 10: return input != nullptr && code >= 0 ? input->touchAt(static_cast<std::size_t>(code)).delta.x : 0.0f;
        case 11: return input != nullptr && code >= 0 ? input->touchAt(static_cast<std::size_t>(code)).delta.y : 0.0f;
        case 12: return input != nullptr ? input->pinchDelta() : 0.0f;
        case 13: return InputState::isMobilePlatform() ? 1.0f : 0.0f;
        default: return 0.0f;
    }
}

int apiSave(void* c, int command, const char* key, const char* text, double number, char* out, int capacity,
            double* outNumber) {
    SaveData* save = context(c).save;
    if (save == nullptr) return 0;
    const std::string_view k = key != nullptr ? key : "";
    switch (command) {
        case 0: save->setNumber(k, number); return 1;
        case 1: {
            const auto v = save->number(k);
            if (v && outNumber != nullptr) *outNumber = *v;
            return v ? 1 : 0;
        }
        case 2: save->setText(k, text != nullptr ? text : ""); return 1;
        case 3: {
            const auto v = save->text(k);
            if (!v) return -1;
            if (out != nullptr && capacity > 0) {
                const auto n = std::min<std::size_t>(v->size(), static_cast<std::size_t>(capacity - 1));
                std::copy_n(v->data(), n, out);
                out[n] = '\0';
            }
            return static_cast<int>(v->size());
        }
        case 4: return save->has(k) ? 1 : 0;
        case 5: save->erase(k); return 1;
        case 6: save->clear(); return 1;
        default: return 0;
    }
}

/// "speed=4, jump = 6.5; name=2" -> the number for `key`, or `fallback`.
double apiParameter(void* c, script::Entity entity, const char* key, double fallback) {
    const entt::entity e = liveEntity(c, entity);
    if (e == entt::null || key == nullptr) return fallback;
    const auto* script = context(c).scene->registry().try_get<ScriptComponent>(e);
    if (script == nullptr) return fallback;
    const std::string_view wanted(key);
    std::string_view rest(script->parameters);
    auto trim = [](std::string_view v) {
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.remove_suffix(1);
        return v;
    };
    while (!rest.empty()) {
        const std::size_t end = rest.find_first_of(",;");
        const std::string_view item = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
        const std::size_t eq = item.find('=');
        if (eq == std::string_view::npos || trim(item.substr(0, eq)) != wanted) continue;
        const std::string_view number = trim(item.substr(eq + 1));
        if (number.empty()) return fallback;
        const std::string numStr(number);
        char* endPtr = nullptr;
        const double value = std::strtod(numStr.c_str(), &endPtr);
        if (endPtr == numStr.c_str() || *endPtr != '\0') return fallback;
        return value;
    }
    return fallback;
}

int apiAnimatorParameter(void* c, script::Entity entity, int kind, const char* name, float value) {
    AnimationSystem* animation = context(c).animation;
    const entt::entity e = liveEntity(c, entity);
    if (animation == nullptr || e == entt::null || name == nullptr) return 0;
    return animation->setParameter(e, kind, name, value) ? 1 : 0;
}

int apiAnimatorState(void* c, script::Entity entity, char* out, int capacity) {
    AnimationSystem* animation = context(c).animation;
    const entt::entity e = liveEntity(c, entity);
    if (animation == nullptr || e == entt::null) return -1;
    const std::string state = animation->currentState(e);
    if (state.empty()) return -1;
    return copyOut(state, out, capacity);
}

float apiAudioBus(void* c, const char* bus, int command, float value) {
    AudioWorld* audio = context(c).audio;
    if (audio == nullptr || bus == nullptr) return command == 1 ? 1.0f : 0.0f;
    switch (command) {
        case 0: return audio->setBusVolume(bus, value) ? audio->busVolume(bus) : 0.0f;
        case 1: return audio->busVolume(bus);
        case 2: return audio->setBusMuted(bus, value != 0.0f) ? 1.0f : 0.0f;
        default: return audio->busMuted(bus) ? 1.0f : 0.0f;
    }
}

// ---- ABI 6: network games -------------------------------------------------------------------

int apiNetwork(void* c, int command, const char* text, const char* text2, int number, char* out, int capacity) {
    net::NetSession* n = context(c).net;
    if (n == nullptr) return command == 8 ? copyOut("", out, capacity) : 0;
    const std::string first = text != nullptr ? text : "";
    const std::string second = text2 != nullptr ? text2 : "";
    switch (command) {
        case 0: {
            const auto port = static_cast<std::uint16_t>(number > 0 && number < 65536 ? number : net::kDefaultPort);
            auto hosted = n->host(port, second);
            if (!hosted) log::error("Net", "cannot host a game: {}", hosted.error().message);
            return hosted ? 1 : 0;
        }
        case 1: {
            auto joined = n->join(first, second);
            if (!joined) log::error("Net", "cannot join {}: {}", first, joined.error().message);
            return joined ? 1 : 0;
        }
        case 2: n->leave(); return 1;
        case 3:
            switch (n->role()) {
                case net::NetRole::Offline: return 0;
                case net::NetRole::Connecting: return 1;
                case net::NetRole::Host: return 2;
                case net::NetRole::Client: return 3;
            }
            return 0;
        case 4: return static_cast<int>(n->localPeer());
        case 5: return static_cast<int>(n->peers().size());
        case 6: {
            const auto list = n->peers();
            return number >= 0 && static_cast<std::size_t>(number) < list.size() ? static_cast<int>(list[static_cast<std::size_t>(number)]) : -1;
        }
        case 7: return static_cast<int>(std::lround(n->roundTrip() * 1000.0));
        case 8: return copyOut(n->lastError(), out, capacity);
        default: return 0;
    }
}

/// kNoEntity is the whole game (entt::null); anything else must be alive.
bool netTarget(void* c, script::Entity entity, entt::entity& out) {
    if (entity == script::kNoEntity) {
        out = entt::null;
        return true;
    }
    out = liveEntity(c, entity);
    return out != entt::null;
}

int apiRpc(void* c, script::Entity entity, const char* name, const char* data, int size, int target) {
    net::NetSession* n = context(c).net;
    entt::entity e = entt::null;
    if (n == nullptr || name == nullptr || target < 0 || target > 3 || !netTarget(c, entity, e)) return 0;
    std::string body = data != nullptr && size > 0 ? std::string(data, static_cast<std::size_t>(size)) : std::string();
    return n->rpc(e, name, std::move(body), static_cast<net::RpcTarget>(target)) ? 1 : 0;
}

int apiNetEntity(void* c, script::Entity entity, int command, int value) {
    net::NetSession* n = context(c).net;
    const entt::entity e = liveEntity(c, entity);
    if (e == entt::null) return command == 0 ? -1 : 0;
    switch (command) {
        case 0: {
            const auto owner = n != nullptr ? n->owner(e) : std::nullopt;
            return owner ? static_cast<int>(*owner) : -1;
        }
        case 1: return n != nullptr && value >= 0 && n->setOwner(e, static_cast<net::PeerId>(value)) ? 1 : 0;
        case 2: return n == nullptr || n->hasAuthority(e) ? 1 : 0;
        case 3: return n != nullptr && n->networked(e) ? 1 : 0;
        default: return 0;
    }
}

int apiNetValue(void* c, script::Entity entity, int command, const char* key, const char* text, double number, char* out,
                int capacity, double* outNumber) {
    net::NetSession* n = context(c).net;
    entt::entity e = entt::null;
    if (n == nullptr || key == nullptr || !netTarget(c, entity, e)) return command == 3 ? -1 : 0;
    switch (command) {
        case 0: return n->setValue(e, key, {false, number, {}}) ? 1 : 0;
        case 2: return n->setValue(e, key, {true, 0.0, text != nullptr ? text : ""}) ? 1 : 0;
        case 1: {
            const net::NetValue* v = n->value(e, key);
            if (v == nullptr || v->isText) return 0;
            if (outNumber != nullptr) *outNumber = v->number;
            return 1;
        }
        case 3: {
            const net::NetValue* v = n->value(e, key);
            if (v == nullptr) return -1;
            return copyOut(v->isText ? v->text : std::format("{}", v->number), out, capacity);
        }
        case 4: return n->value(e, key) != nullptr ? 1 : 0;
        default: return 0;
    }
}

} // namespace

// ---- ScriptRunner ----------------------------------------------------------------------------

ScriptRunner::ScriptRunner(Scene& scene, const InputState* input) : scene_(scene) {
    context_.scene = &scene_;
    context_.input = input;
    api_.abi = LUMORA_SCRIPT_ABI;
    api_.context = &context_;
    api_.log = apiLog;
    api_.find = apiFind;
    api_.name = apiName;
    api_.getTransform = apiGetTransform;
    api_.setTransform = apiSetTransform;
    api_.keyDown = apiKeyDown;
    api_.time = apiTime;
    api_.getVelocity = apiGetVelocity;
    api_.setVelocity = apiSetVelocity;
    api_.addForce = apiAddForce;
    api_.raycast = apiRaycast;
    api_.clone = apiClone;
    api_.destroy = apiDestroy;
    api_.mouseDown = apiMouseDown;
    api_.mouseDelta = apiMouseDelta;
    api_.parameter = apiParameter;
    api_.sound = apiSound;
    api_.spawn = apiSpawn;
    api_.animation = apiAnimation;
    api_.character = apiCharacter;
    api_.drawRect = apiDrawRect;
    api_.drawText = apiDrawText;
    api_.screenSize = apiScreenSize;
    api_.findAll = apiFindAll;
    api_.loadScene = apiLoadScene;
    api_.setMaterial = apiSetMaterial;
    api_.setColor = apiSetColor;
    api_.mousePosition = apiMousePosition;
    api_.inputEdge = apiInputEdge;
    api_.ui = apiUi;
    api_.uiStyle = apiUiStyle;
    api_.drawTextAligned = apiDrawTextAligned;
    api_.particles = apiParticles;
    api_.debugDraw = apiDebugDraw;
    api_.animationBlend = apiAnimationBlend;
    api_.navigation = apiNavigation;
    api_.input = apiInput;
    api_.save = apiSave;
    api_.vehicle = apiVehicle;
    api_.ragdoll = apiRagdoll;
    api_.localize = apiLocalize;
    api_.gameMenu = apiGameMenu;
    api_.timeline = apiTimeline;
    api_.animatorParameter = apiAnimatorParameter;
    api_.animatorState = apiAnimatorState;
    api_.audioBus = apiAudioBus;
    api_.drawImage = apiDrawImage;
    api_.drawTextFont = apiDrawTextFont;
    api_.uiDocument = apiUiDocument;
    api_.network = apiNetwork;
    api_.rpc = apiRpc;
    api_.netEntity = apiNetEntity;
    api_.netValue = apiNetValue;
    api_.sprite2d = [](void* raw, script::Entity entity, int command, int a, int b, float f, int flag) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        const entt::entity e = toEntity(entity);
        if (c == nullptr || c->scene == nullptr || !c->scene->registry().valid(e)) return 0;
        auto& reg = c->scene->registry();
        switch (command) {
            case 0: {  // setFrame
                if (auto* anim = reg.try_get<SpriteAnimatorComponent>(e)) {
                    anim->currentFrame = std::max(a, 0);
                    anim->elapsed = 0.0f;
                    if (auto* sr = reg.try_get<SpriteRendererComponent>(e)) {
                        sr->uvRect = anim->frameUvRect(anim->currentFrame);
                    }
                    return 1;
                }
                return 0;
            }
            case 1: {  // getFrame
                if (const auto* anim = reg.try_get<SpriteAnimatorComponent>(e)) return anim->currentFrame;
                return -1;
            }
            case 2: {  // setFlip
                if (auto* sr = reg.try_get<SpriteRendererComponent>(e)) {
                    sr->flipX = (a != 0);
                    sr->flipY = (b != 0);
                    return 1;
                }
                return 0;
            }
            case 3: {  // playAnim
                auto& anim = reg.get_or_emplace<SpriteAnimatorComponent>(e);
                anim.startFrame = std::max(a, 0);
                anim.frameCount = std::max(b, 1);
                if (f > 0.0f) anim.fps = f;
                anim.loop = (flag != 0);
                anim.currentFrame = anim.startFrame;
                anim.elapsed = 0.0f;
                anim.playing = true;
                if (auto* sr = reg.try_get<SpriteRendererComponent>(e)) {
                    sr->uvRect = anim.frameUvRect(anim.currentFrame);
                }
                return 1;
            }
            case 4: {  // stopAnim
                if (auto* anim = reg.try_get<SpriteAnimatorComponent>(e)) {
                    anim->playing = false;
                    return 1;
                }
                return 0;
            }
            case 5: {  // shakeCamera2D (a = intensity * 1000, f = duration)
                entt::entity cam = c->scene->primaryCamera();
                if (cam == entt::null) {
                    for (auto [ce, cf] : reg.view<Camera2DFollowComponent>().each()) {
                        cam = ce;
                        break;
                    }
                }
                if (cam == entt::null) return 0;
                auto& follow = reg.get_or_emplace<Camera2DFollowComponent>(cam);
                follow.shakeIntensity = std::max(static_cast<float>(a) / 1000.0f, 0.0f);
                follow.shakeDuration = std::max(f, 0.0f);
                follow.shakeElapsed = 0.0f;
                return 1;
            }
            case 6: {  // setCamera2DTarget (entity = target entity)
                entt::entity cam = c->scene->primaryCamera();
                if (cam == entt::null) {
                    for (auto [ce, cf] : reg.view<Camera2DFollowComponent>().each()) {
                        cam = ce;
                        break;
                    }
                }
                if (cam == entt::null) return 0;
                auto& follow = reg.get_or_emplace<Camera2DFollowComponent>(cam);
                follow.targetName = c->scene->nameOf(e);
                return 1;
            }
            case 7: {  // setLight2D (a = intensity * 1000, f = radius)
                if (auto* l2d = reg.try_get<Light2DComponent>(e)) {
                    l2d->intensity = std::max(static_cast<float>(a) / 1000.0f, 0.0f);
                    if (f > 0.0f) l2d->radius = f;
                    return 1;
                }
                return 0;
            }
            case 8: {  // setJointMotor (f = motorSpeed, flag = motorForce * 1000)
                if (auto* jc = reg.try_get<JointComponent>(e)) {
                    jc->motorSpeed = f;
                    jc->motorForce = std::max(static_cast<float>(flag) / 1000.0f, 0.0f);
                    return 1;
                }
                return 0;
            }
            case 9: {  // attachJoint (a = JointType 0..4, b = targetEntityId (-1=world), f = maxDistance, flag = spring * 1000)
                auto& jc = reg.get_or_emplace<JointComponent>(e);
                jc.type = static_cast<JointType>(std::clamp(a, 0, 4));
                if (b >= 0) {
                    const entt::entity target = toEntity(static_cast<std::uint64_t>(static_cast<std::uint32_t>(b)));
                    jc.connectedTo = reg.valid(target) ? c->scene->nameOf(target) : std::string{};
                } else {
                    jc.connectedTo.clear();
                }
                if (f > 0.0f) jc.maxDistance = f;
                jc.spring = std::max(static_cast<float>(flag) / 1000.0f, 0.0f);
                return 1;
            }
            case 10: {  // breakJoint
                if (reg.all_of<JointComponent>(e)) {
                    reg.remove<JointComponent>(e);
                    return 1;
                }
                return 0;
            }
            default: return 0;
        }
    };
    api_.getTag = [](void* raw, script::Entity entity) -> const char* {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        const entt::entity e = toEntity(entity);
        if (c == nullptr || c->scene == nullptr || entity == script::kNoEntity || !c->scene->registry().valid(e)) {
            return nullptr;
        }
        c->nameScratch = c->scene->tagOf(e);
        return c->nameScratch.c_str();
    };
    api_.setTag = [](void* raw, script::Entity entity, const char* tag) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        const entt::entity e = toEntity(entity);
        if (c == nullptr || c->scene == nullptr || entity == script::kNoEntity || !c->scene->registry().valid(e)) {
            return 0;
        }
        c->scene->setTag(e, tag != nullptr ? std::string(tag) : std::string("Untagged"));
        return 1;
    };
    api_.findByTag = [](void* raw, const char* tag, script::Entity* out, int capacity) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr || tag == nullptr) return 0;
        const std::vector<entt::entity> found = c->scene->findAllByTag(tag);
        const int total = static_cast<int>(found.size());
        if (out != nullptr && capacity > 0) {
            const int n = std::min(total, capacity);
            for (int i = 0; i < n; ++i) {
                out[i] = static_cast<script::Entity>(entt::to_integral(found[static_cast<std::size_t>(i)]));
            }
        }
        return total;
    };
    api_.getLayer = [](void* raw, script::Entity entity) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        const entt::entity e = toEntity(entity);
        if (c == nullptr || c->scene == nullptr || entity == script::kNoEntity || !c->scene->registry().valid(e)) {
            return 0;
        }
        return static_cast<int>(c->scene->layerOf(e));
    };
    api_.setLayer = [](void* raw, script::Entity entity, int layer) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        const entt::entity e = toEntity(entity);
        if (c == nullptr || c->scene == nullptr || entity == script::kNoEntity || !c->scene->registry().valid(e)) {
            return 0;
        }
        if (layer < 0 || layer >= static_cast<int>(kMaxPhysicsLayers)) return 0;
        c->scene->setLayer(e, static_cast<std::uint8_t>(layer));
        return 1;
    };
    api_.findLayer = [](void* raw, const char* name) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr || name == nullptr) return -1;
        const auto idx = c->scene->findLayer(name);
        return idx ? static_cast<int>(*idx) : -1;
    };
    api_.getLayerName = [](void* raw, int layer) -> const char* {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr || layer < 0 || layer >= static_cast<int>(kMaxPhysicsLayers)) {
            return "";
        }
        c->nameScratch = std::string(c->scene->layerName(static_cast<std::uint8_t>(layer)));
        return c->nameScratch.c_str();
    };
    api_.getLayersCollide = [](void* raw, int a, int b) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr || a < 0 || b < 0 ||
            a >= static_cast<int>(kMaxPhysicsLayers) || b >= static_cast<int>(kMaxPhysicsLayers)) {
            return 0;
        }
        return c->scene->canLayersCollide(static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(b)) ? 1 : 0;
    };
    api_.setLayersCollide = [](void* raw, int a, int b, int collide) {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr || a < 0 || b < 0 ||
            a >= static_cast<int>(kMaxPhysicsLayers) || b >= static_cast<int>(kMaxPhysicsLayers)) {
            return;
        }
        c->scene->setLayersCollide(static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(b), collide != 0);
    };
    api_.raycastMasked = [](void* raw, const float origin[3], const float direction[3], float maxDistance,
                            std::uint32_t layerMask, script::RayHit* out) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->physics == nullptr || out == nullptr) return 0;
        const auto hit = c->physics->raycast(glm::vec3(origin[0], origin[1], origin[2]),
                                             glm::vec3(direction[0], direction[1], direction[2]),
                                             maxDistance, layerMask);
        if (!hit) return 0;
        out->entity = static_cast<script::Entity>(entt::to_integral(hit->entity));
        out->point = {hit->point.x, hit->point.y, hit->point.z};
        out->normal = {hit->normal.x, hit->normal.y, hit->normal.z};
        out->distance = hit->distance;
        return 1;
    };
    api_.createEntity = [](void* raw, const char* kind, script::Entity parent) -> script::Entity {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr) return script::kNoEntity;
        const std::string name = (kind != nullptr && kind[0] != '\0') ? std::string(kind) : std::string("Entity");
        std::string lower = name;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        const entt::entity parentEnt = (parent != script::kNoEntity && c->scene->registry().valid(toEntity(parent)))
                                           ? toEntity(parent)
                                           : entt::entity{entt::null};
        const entt::entity e = c->scene->createEntity(name, Uuid::generate(), parentEnt);
        auto& reg = c->scene->registry();
        if (lower == "cube" || lower == "box") {
            reg.emplace<MeshRendererComponent>(e).mesh = MeshPrimitive::Cube;
            reg.emplace<ColliderComponent>(e).shape = ColliderShape::Box;
        } else if (lower == "sphere") {
            reg.emplace<MeshRendererComponent>(e).mesh = MeshPrimitive::Sphere;
            reg.emplace<ColliderComponent>(e).shape = ColliderShape::Sphere;
        } else if (lower == "plane" || lower == "ground") {
            reg.emplace<MeshRendererComponent>(e).mesh = MeshPrimitive::Plane;
            auto& col = reg.emplace<ColliderComponent>(e);
            col.shape = ColliderShape::Box;
            col.size = {10.0f, 0.1f, 10.0f};
        } else if (lower == "cylinder") {
            reg.emplace<MeshRendererComponent>(e).mesh = MeshPrimitive::Cylinder;
        } else if (lower == "capsule") {
            reg.emplace<MeshRendererComponent>(e).mesh = MeshPrimitive::Capsule;
            reg.emplace<ColliderComponent>(e).shape = ColliderShape::Capsule;
        } else if (lower == "light" || lower == "pointlight" || lower == "directionallight" || lower == "spotlight") {
            auto& l = reg.emplace<LightComponent>(e);
            if (lower == "directionallight") l.type = LightType::Directional;
            else if (lower == "spotlight") l.type = LightType::Spot;
            else l.type = LightType::Point;
        } else if (lower == "camera") {
            reg.emplace<CameraComponent>(e);
        } else if (lower == "sprite") {
            reg.emplace<SpriteRendererComponent>(e);
        }
        c->scene->updateWorldTransforms();
        return static_cast<script::Entity>(entt::to_integral(e));
    };
    api_.setMesh = [](void* raw, script::Entity entity, const float* positions, int vertexCount, const float* normals,
                      const float* uvs, const std::uint32_t* indices, int indexCount) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr || positions == nullptr || vertexCount <= 0 || indices == nullptr ||
            indexCount <= 0 || (indexCount % 3) != 0) {
            return 0;
        }
        const entt::entity e = toEntity(entity);
        if (!c->scene->registry().valid(e)) return 0;

        MeshData data;
        data.vertices.resize(static_cast<std::size_t>(vertexCount));
        data.indices.assign(indices, indices + indexCount);
        for (const std::uint32_t idx : data.indices) {
            if (idx >= static_cast<std::uint32_t>(vertexCount)) return 0;
        }

        glm::vec3 bmin(positions[0], positions[1], positions[2]);
        glm::vec3 bmax = bmin;
        for (int i = 0; i < vertexCount; ++i) {
            Vertex& v = data.vertices[static_cast<std::size_t>(i)];
            v.position = {positions[i * 3 + 0], positions[i * 3 + 1], positions[i * 3 + 2]};
            bmin = glm::min(bmin, v.position);
            bmax = glm::max(bmax, v.position);
            if (normals != nullptr) {
                const glm::vec3 n(normals[i * 3 + 0], normals[i * 3 + 1], normals[i * 3 + 2]);
                const float len = glm::length(n);
                v.normal = len > 1e-6f ? (n / len) : glm::vec3(0.0f, 1.0f, 0.0f);
            } else {
                v.normal = {0.0f, 0.0f, 0.0f};
            }
            if (uvs != nullptr) {
                v.uv = {uvs[i * 2 + 0], uvs[i * 2 + 1]};
            }
        }
        if (normals == nullptr) {
            for (std::size_t t = 0; t + 2 < data.indices.size(); t += 3) {
                const glm::vec3& p0 = data.vertices[data.indices[t + 0]].position;
                const glm::vec3& p1 = data.vertices[data.indices[t + 1]].position;
                const glm::vec3& p2 = data.vertices[data.indices[t + 2]].position;
                const glm::vec3 fn = glm::cross(p1 - p0, p2 - p0);
                data.vertices[data.indices[t + 0]].normal += fn;
                data.vertices[data.indices[t + 1]].normal += fn;
                data.vertices[data.indices[t + 2]].normal += fn;
            }
            for (Vertex& v : data.vertices) {
                const float len = glm::length(v.normal);
                v.normal = len > 1e-6f ? (v.normal / len) : glm::vec3(0.0f, 1.0f, 0.0f);
            }
        }
        for (Vertex& v : data.vertices) {
            const glm::vec3 ref = std::abs(v.normal.y) < 0.99f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
            const glm::vec3 t = glm::normalize(glm::cross(ref, v.normal));
            v.tangent = {t.x, t.y, t.z, 1.0f};
        }
        data.bounds = {bmin, bmax};

        const std::string key = "runtime://mesh/" + std::to_string(entity);
        c->scene->setProceduralMesh(key, std::move(data));
        auto& reg = c->scene->registry();
        auto& mr = reg.all_of<MeshRendererComponent>(e) ? reg.get<MeshRendererComponent>(e) : reg.emplace<MeshRendererComponent>(e);
        mr.meshAsset = key;
        return 1;
    };
    api_.setInstances = [](void* raw, script::Entity entity, const float* matrices16, int count,
                           const float* colors3) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr || count < 0) return 0;
        const entt::entity e = toEntity(entity);
        if (!c->scene->registry().valid(e)) return 0;
        if (count == 0 || matrices16 == nullptr) {
            c->scene->clearProceduralInstances(e);
            return 1;
        }
        std::vector<Scene::ProceduralInstance> out(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) {
            glm::mat4 m(1.0f);
            std::memcpy(&m[0][0], matrices16 + static_cast<std::size_t>(i) * 16, sizeof(float) * 16);
            out[static_cast<std::size_t>(i)].world = m;
            if (colors3 != nullptr) {
                out[static_cast<std::size_t>(i)].color = {
                    colors3[i * 3 + 0], colors3[i * 3 + 1], colors3[i * 3 + 2]};
                out[static_cast<std::size_t>(i)].hasColor = true;
            }
        }
        c->scene->setProceduralInstances(e, std::move(out));
        auto& reg = c->scene->registry();
        if (!reg.all_of<MeshRendererComponent>(e)) reg.emplace<MeshRendererComponent>(e);
        return 1;
    };
    api_.setVisible = [](void* raw, script::Entity entity, int visible) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr) return 0;
        const entt::entity e = toEntity(entity);
        auto& reg = c->scene->registry();
        if (!reg.valid(e)) return 0;
        if (visible < 0) {
            if (const auto* mr = reg.try_get<MeshRendererComponent>(e)) return mr->visible ? 1 : 0;
            if (const auto* sr = reg.try_get<SpriteRendererComponent>(e)) return sr->visible ? 1 : 0;
            return 1;
        }
        const bool v = visible != 0;
        if (auto* mr = reg.try_get<MeshRendererComponent>(e)) mr->visible = v;
        if (auto* sr = reg.try_get<SpriteRendererComponent>(e)) sr->visible = v;
        return 1;
    };
    api_.setEnabled = [](void* raw, script::Entity entity, int enabled) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr) return 0;
        const entt::entity e = toEntity(entity);
        auto& reg = c->scene->registry();
        if (!reg.valid(e)) return 0;
        if (enabled < 0) {
            if (const auto* sc = reg.try_get<ScriptComponent>(e)) return sc->enabled ? 1 : 0;
            if (const auto* col = reg.try_get<ColliderComponent>(e)) return col->enabled ? 1 : 0;
            if (const auto* b2 = reg.try_get<BoxCollider2DComponent>(e)) return b2->enabled ? 1 : 0;
            if (const auto* c2 = reg.try_get<CircleCollider2DComponent>(e)) return c2->enabled ? 1 : 0;
            if (const auto* mr = reg.try_get<MeshRendererComponent>(e)) return mr->visible ? 1 : 0;
            return 1;
        }
        const bool on = enabled != 0;
        if (auto* mr = reg.try_get<MeshRendererComponent>(e)) mr->visible = on;
        if (auto* sr = reg.try_get<SpriteRendererComponent>(e)) sr->visible = on;
        if (auto* col = reg.try_get<ColliderComponent>(e)) col->enabled = on;
        if (auto* b2 = reg.try_get<BoxCollider2DComponent>(e)) b2->enabled = on;
        if (auto* c2 = reg.try_get<CircleCollider2DComponent>(e)) c2->enabled = on;
        if (auto* sc = reg.try_get<ScriptComponent>(e)) sc->enabled = on;
        return 1;
    };
    api_.cursor = [](void* raw, int command, int value) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr) return 0;
        switch (command) {
            case 0: c->scene->setCursorLocked(value != 0); return c->scene->cursorLocked() ? 1 : 0;
            case 1: return c->scene->cursorLocked() ? 1 : 0;
            case 2: c->scene->setCursorVisible(value != 0); return c->scene->cursorVisible() ? 1 : 0;
            case 3: return c->scene->cursorVisible() ? 1 : 0;
            default: return 0;
        }
    };
    api_.setParent = [](void* raw, script::Entity child, script::Entity parent) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr) return 0;
        const entt::entity childEnt = toEntity(child);
        if (!c->scene->registry().valid(childEnt)) return 0;
        const entt::entity parentEnt = (parent != script::kNoEntity && c->scene->registry().valid(toEntity(parent)))
                                           ? toEntity(parent)
                                           : entt::entity{entt::null};
        const bool ok = c->scene->setParent(childEnt, parentEnt);
        if (ok) c->scene->updateWorldTransforms();
        return ok ? 1 : 0;
    };
    api_.parentOf = [](void* raw, script::Entity entity) -> script::Entity {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr) return script::kNoEntity;
        const entt::entity e = toEntity(entity);
        if (!c->scene->registry().valid(e)) return script::kNoEntity;
        const entt::entity p = c->scene->parentOf(e);
        return p != entt::null ? static_cast<script::Entity>(entt::to_integral(p)) : script::kNoEntity;
    };
    api_.childrenOf = [](void* raw, script::Entity entity, script::Entity* out, int capacity) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr) return 0;
        const entt::entity e = toEntity(entity);
        if (!c->scene->registry().valid(e)) return 0;
        const auto& kids = c->scene->childrenOf(e);
        const int total = static_cast<int>(kids.size());
        if (out != nullptr && capacity > 0) {
            const int n = std::min(total, capacity);
            for (int i = 0; i < n; ++i) out[i] = static_cast<script::Entity>(entt::to_integral(kids[i]));
        }
        return total;
    };
    api_.worldPosition = [](void* raw, script::Entity entity, float* xyz) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr || xyz == nullptr) return 0;
        const entt::entity e = toEntity(entity);
        if (!c->scene->registry().valid(e)) return 0;
        const glm::mat4 m = c->scene->worldMatrix(e);
        xyz[0] = m[3][0];
        xyz[1] = m[3][1];
        xyz[2] = m[3][2];
        return 1;
    };
    api_.lightControl = [](void* raw, script::Entity entity, int command, const float* values) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr || values == nullptr) return 0;
        const entt::entity e = toEntity(entity);
        auto* l = c->scene->registry().try_get<LightComponent>(e);
        if (l == nullptr) return 0;
        switch (command) {
            case 0: l->color = {values[0], values[1], values[2]}; return 1;
            case 1: l->intensity = std::max(values[0], 0.0f); return 1;
            case 2: l->range = std::max(values[0], 0.01f); return 1;
            default: return 0;
        }
    };
    api_.cameraControl = [](void* raw, script::Entity entity, int command, float value) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr) return 0;
        const entt::entity e = toEntity(entity);
        auto* cam = c->scene->registry().try_get<CameraComponent>(e);
        if (cam == nullptr) return 0;
        switch (command) {
            case 0: cam->fovDeg = std::clamp(value, 5.0f, 175.0f); return 1;
            case 1: return static_cast<int>(std::lround(cam->fovDeg));
            case 2:
                for (auto [otherEnt, otherCam] : c->scene->registry().view<CameraComponent>().each()) {
                    otherCam.primary = (otherEnt == e);
                }
                return 1;
            default: return 0;
        }
    };
    api_.angularMotion = [](void* raw, script::Entity entity, int command, float* xyz) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->physics == nullptr || xyz == nullptr) return 0;
        const entt::entity e = toEntity(entity);
        switch (command) {
            case 0: {
                const glm::vec3 w = c->physics->angularVelocity(e);
                xyz[0] = w.x;
                xyz[1] = w.y;
                xyz[2] = w.z;
                return 1;
            }
            case 1: return c->physics->setAngularVelocity(e, {xyz[0], xyz[1], xyz[2]}) ? 1 : 0;
            case 2: return c->physics->addTorque(e, {xyz[0], xyz[1], xyz[2]}, false) ? 1 : 0;
            case 3: return c->physics->addTorque(e, {xyz[0], xyz[1], xyz[2]}, true) ? 1 : 0;
            default: return 0;
        }
    };
    api_.overlapSphere = [](void* raw, const float origin[3], float radius, std::uint32_t layerMask,
                            script::Entity* out, int capacity) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->physics == nullptr || origin == nullptr || radius <= 0.0f) return 0;
        const auto hits = c->physics->overlapSphere({origin[0], origin[1], origin[2]}, radius, layerMask);
        const int total = static_cast<int>(hits.size());
        if (out != nullptr && capacity > 0) {
            const int n = std::min(total, capacity);
            for (int i = 0; i < n; ++i) out[i] = static_cast<script::Entity>(entt::to_integral(hits[i]));
        }
        return total;
    };
    api_.soundControl = [](void* raw, script::Entity entity, int command, const char* clip, const float* pos,
                           float value) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr) return 0;
        if (command == 0) {
            if (c->audio == nullptr || clip == nullptr || clip[0] == '\0') return 0;
            const entt::entity e = c->scene->createEntity("__OneShotAudio");
            if (pos != nullptr) {
                c->scene->registry().get<TransformComponent>(e).position = {pos[0], pos[1], pos[2]};
            }
            auto& src = c->scene->registry().emplace<AudioSourceComponent>(e);
            src.clip = clip;
            src.spatial = pos != nullptr;
            src.loop = false;
            src.playOnStart = false;
            src.volume = std::max(value, 0.0f);
            c->scene->updateWorldTransforms();
            if (!c->audio->play(e)) {
                c->scene->destroyEntity(e);
                return 0;
            }
            c->oneShotAudio.push_back(e);
            return 1;
        }
        const entt::entity e = toEntity(entity);
        auto* src = c->scene->registry().try_get<AudioSourceComponent>(e);
        if (src == nullptr) return 0;
        if (command == 1) {
            src->volume = std::max(value, 0.0f);
            return 1;
        }
        if (command == 2) {
            src->pitch = std::clamp(value, 0.05f, 4.0f);
            return 1;
        }
        return 0;
    };
    api_.setTexture = [](void* raw, script::Entity entity, int width, int height, const std::uint8_t* rgba) -> int {
        auto* c = static_cast<ScriptRunner::Context*>(raw);
        if (c == nullptr || c->scene == nullptr || rgba == nullptr || width <= 0 || height <= 0 ||
            width > 4096 || height > 4096) {
            return 0;
        }
        const entt::entity e = toEntity(entity);
        auto& reg = c->scene->registry();
        if (!reg.valid(e)) return 0;
        const std::size_t bytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4;
        std::vector<std::uint8_t> copy(rgba, rgba + bytes);
        const std::string key = "runtime://tex/" + std::to_string(entity);
        c->scene->setProceduralTexture(key, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                                       std::move(copy));
        auto& mr = reg.all_of<MeshRendererComponent>(e) ? reg.get<MeshRendererComponent>(e)
                                                        : reg.emplace<MeshRendererComponent>(e);
        mr.baseColorTexture = key;
        return 1;
    };
}


ScriptRunner::~ScriptRunner() { destroyInstances(); }

ScriptRunner::Kind ScriptRunner::kindOf(std::string_view behaviour) noexcept {
    if (behaviour.ends_with(".pluto") || behaviour.ends_with(".lua")) return Kind::Pluto;
    if (behaviour.ends_with(".lgraph")) return Kind::Graph;
    return Kind::Unsupported;
}

ScriptRunner::Instance::Instance(std::uint64_t e, std::string b, Kind k) : entity(e), behaviour(std::move(b)), kind(k) {}
ScriptRunner::Instance::Instance(Instance&&) noexcept = default;
ScriptRunner::Instance& ScriptRunner::Instance::operator=(Instance&&) noexcept = default;
ScriptRunner::Instance::~Instance() = default;

std::string ScriptRunner::errorOf(const Instance& instance) const {
    switch (instance.kind) {
        case Kind::Pluto: return instance.pluto ? instance.pluto->error() : std::string("?");
        case Kind::Graph: return instance.graph ? instance.graph->error() : std::string("?");
        case Kind::Unsupported: break;
    }
    return "unsupported script type (use .pluto, .lua, or .lgraph)";
}

void ScriptRunner::reportFailure(const Instance& instance, const char* phase) {
    const std::string message = errorOf(instance);
    log::error("Script", "{}.{} on '{}' failed: {} - behaviour disabled", instance.behaviour, phase,
               apiName(&context_, instance.entity) != nullptr ? context_.nameScratch : std::string("?"), message);
}

bool ScriptRunner::callStart(Instance& instance) {
    switch (instance.kind) {
        case Kind::Pluto: return instance.pluto->start();
        case Kind::Graph: return instance.graph->start();
        case Kind::Unsupported: return false;
    }
    return false;
}

bool ScriptRunner::callUpdate(Instance& instance, float dt) {
    switch (instance.kind) {
        case Kind::Pluto: return instance.pluto->update(dt);
        case Kind::Graph: return instance.graph->update(dt);
        case Kind::Unsupported: return false;
    }
    return false;
}

bool ScriptRunner::callCollision(Instance& instance, std::uint64_t other) {
    switch (instance.kind) {
        case Kind::Pluto: return instance.pluto->collision(other);
        case Kind::Graph: return instance.graph->collision(other);
        case Kind::Unsupported: return false;
    }
    return false;
}

bool ScriptRunner::callNetwork(Instance& instance, const net::NetScriptEvent& event) {
    switch (instance.kind) {
        case Kind::Pluto: return instance.pluto->network(event);
        case Kind::Graph: return instance.graph->network(event);
        case Kind::Unsupported: return false;
    }
    return false;
}

void ScriptRunner::release(Instance& instance) {
    instance.pluto.reset();
    instance.graph.reset();
}

std::shared_ptr<const visual::Graph> ScriptRunner::graph(const std::string& file, std::string& error) {
    if (const auto it = graphs_.find(file); it != graphs_.end()) {
        if (!it->second.graph) error = std::format("{} failed to load (fix it and save)", file);
        return it->second.graph;
    }
    const std::filesystem::path path = context_.projectRoot / file;
    std::error_code ec;
    GraphEntry entry{nullptr, std::filesystem::last_write_time(path, ec)};
    std::vector<std::string> warnings;
    auto loaded = visual::Graph::load(path, &warnings);
    for (const std::string& w : warnings) log::warn("Script", "{}: {}", file, w);
    if (loaded) {
        entry.graph = *loaded;
    } else {
        error = loaded.error().message;
    }
    graphs_[file] = entry;
    return entry.graph;
}

bool ScriptRunner::createInstance(entt::entity e, const ScriptComponent& script) {
    const auto id = static_cast<script::Entity>(entt::to_integral(e));
    scripted_.insert(id);
    if (script.behaviour.empty()) return false;
    auto entityName = [&] { return apiName(&context_, id) != nullptr ? context_.nameScratch : std::string("?"); };
    Instance instance(id, script.behaviour, kindOf(script.behaviour));
    std::string error;
    switch (instance.kind) {
        case Kind::Pluto:
            if (!pluto_) pluto_ = std::make_unique<PlutoHost>(&api_, context_.projectRoot);
            instance.pluto = pluto_->create(script.behaviour, id, error);
            if (!instance.pluto) {
                log::error("Script", "{} (entity '{}'): {}", script.behaviour, entityName(), error);
                return false;
            }
            pluto_->applyExports(*instance.pluto, script.parameters, script.exportedJson,
                               [this](std::string_view ref) -> script::Entity {
                                   if (context_.scene == nullptr || ref.empty()) return script::kNoEntity;
                                   if (auto uuid = Uuid::parse(ref)) {
                                       const entt::entity found = context_.scene->findByUuid(*uuid);
                                       if (found != entt::null) {
                                           return static_cast<script::Entity>(entt::to_integral(found));
                                       }
                                   }
                                   for (auto ent : context_.scene->registry().view<NameComponent>()) {
                                       if (context_.scene->nameOf(ent) == ref) {
                                           return static_cast<script::Entity>(entt::to_integral(ent));
                                       }
                                   }
                                   return script::kNoEntity;
                               });
            break;
        case Kind::Graph: {
            auto g = graph(script.behaviour, error);
            if (!g) {
                log::error("Script", "{} (entity '{}'): {}", script.behaviour, entityName(), error);
                return false;
            }
            instance.graph = std::make_unique<visual::GraphInstance>(std::move(g), &api_, id);
            break;
        }
        case Kind::Unsupported:
            log::warn("Script", "'{}' (entity '{}') is not a Pluto (.pluto/.lua) or Visual Script (.lgraph) file",
                      script.behaviour, entityName());
            return false;
    }
    instances_.push_back(std::move(instance));
    return true;
}

void ScriptRunner::startFrom(std::size_t first) {
    // start() after every instance exists, so behaviours can find each other's entities.
    for (std::size_t i = first; i < instances_.size();) {
        if (!callStart(instances_[i])) {
            reportFailure(instances_[i], "start");
            release(instances_[i]);
            instances_.erase(instances_.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

void ScriptRunner::createInstances() {
    created_ = true;
    scripted_.clear();
    const std::size_t first = instances_.size();
    for (auto [e, script] : scene_.registry().view<ScriptComponent>().each()) createInstance(e, script);
    startFrom(first);
}

void ScriptRunner::startNewInstances() {
    std::vector<entt::entity> fresh;
    for (auto [e, script] : scene_.registry().view<ScriptComponent>().each()) {
        if (!scripted_.contains(static_cast<std::uint64_t>(entt::to_integral(e)))) fresh.push_back(e);
    }
    if (fresh.empty()) return;
    const std::size_t first = instances_.size();
    for (entt::entity e : fresh) createInstance(e, scene_.registry().get<ScriptComponent>(e));
    startFrom(first);
}

void ScriptRunner::finishStep() {
    // Entities destroyed by scripts go now, outside any behaviour's update.
    auto pending = std::exchange(context_.pendingDestroy, {});
    for (entt::entity e : pending) {
        if (scene_.registry().valid(e)) scene_.destroyEntity(e);
    }
    if (context_.audio != nullptr && !context_.oneShotAudio.empty()) {
        std::erase_if(context_.oneShotAudio, [&](entt::entity e) {
            if (!scene_.registry().valid(e)) return true;
            if (!context_.audio->isPlaying(e)) {
                scene_.destroyEntity(e);
                return true;
            }
            return false;
        });
    }
    // Their instances (and those of destroyed children) stop.
    for (auto it = instances_.begin(); it != instances_.end();) {
        if (!scene_.registry().valid(toEntity(it->entity))) {
            release(*it);
            scripted_.erase(it->entity);
            it = instances_.erase(it);
        } else {
            ++it;
        }
    }
    startNewInstances();  // clones made this step
}

void ScriptRunner::dispatchCollisions(const std::vector<std::pair<entt::entity, entt::entity>>& pairs) {
    if (pairs.empty() || instances_.empty()) return;
    auto notify = [&](entt::entity self, entt::entity other) {
        const auto selfId = static_cast<std::uint64_t>(entt::to_integral(self));
        const auto otherId = static_cast<script::Entity>(entt::to_integral(other));
        for (std::size_t i = 0; i < instances_.size(); ++i) {
            if (instances_[i].entity != selfId) continue;
            if (!callCollision(instances_[i], otherId)) {
                reportFailure(instances_[i], "onCollision");
                release(instances_[i]);
                instances_.erase(instances_.begin() + static_cast<std::ptrdiff_t>(i));
            }
            return;
        }
    };
    for (const auto& [a, b] : pairs) {
        notify(a, b);
        notify(b, a);
    }
    finishStep();  // collision handlers may destroy or clone too
}

void ScriptRunner::dispatchNetwork(const net::NetScriptEvent& event) {
    if (!created_) createInstances();  // (events can come before the first update)
    const bool targeted = event.kind == net::NetScriptEvent::Kind::Rpc && event.entity != entt::null;
    const auto target = static_cast<std::uint64_t>(entt::to_integral(event.entity));
    const char* phase = event.kind == net::NetScriptEvent::Kind::Rpc ? "onRpc" : "a network event";
    for (std::size_t i = 0; i < instances_.size();) {
        Instance& instance = instances_[i];
        if ((targeted && instance.entity != target) || !scene_.registry().valid(toEntity(instance.entity))) {
            ++i;
            continue;
        }
        if (!callNetwork(instance, event)) {
            reportFailure(instance, phase);
            release(instance);
            instances_.erase(instances_.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
    finishStep();  // handlers may destroy or clone too
}

void ScriptRunner::destroyInstances() {
    for (Instance& instance : instances_) release(instance);
    instances_.clear();
    scripted_.clear();
}

void ScriptRunner::restartBehaviour(const std::string& behaviour) {
    std::size_t rebound = 0;
    std::size_t restarted = 0;
    std::unordered_set<std::uint64_t> preserved;
    for (auto it = instances_.begin(); it != instances_.end();) {
        if (it->behaviour == behaviour) {
            if (it->kind == Kind::Pluto && it->pluto && pluto_) {
                std::string err;
                if (pluto_->rebindInstance(*it->pluto, err)) {
                    if (!it->pluto->onReload()) reportFailure(*it, "onReload");
                    preserved.insert(it->entity);
                    ++rebound;
                    ++it;
                    continue;
                }
                log::warn("Script", "hot-reload failed for {} (keeping live state): {}", behaviour, err);
                preserved.insert(it->entity);
                ++it;
                continue;
            }
            release(*it);
            it = instances_.erase(it);
            ++restarted;
        } else {
            ++it;
        }
    }
    // Entities whose behaviour failed to load before (not in `preserved`) get another chance too.
    for (auto [e, script] : scene_.registry().view<ScriptComponent>().each()) {
        const auto id = static_cast<std::uint64_t>(entt::to_integral(e));
        if (script.behaviour == behaviour && !preserved.contains(id)) scripted_.erase(id);
    }
    if (rebound > 0) {
        log::info("Script", "hot-reloaded {} ({} live instances preserved)", behaviour, rebound);
    } else {
        log::info("Script", "reloaded {} ({} instances)", behaviour, restarted);
    }
}

void ScriptRunner::checkScriptFiles(double now) {
    if (now < nextFileCheck_) return;
    nextFileCheck_ = now + 0.5;
    context_.screens.reloadModified();
    std::vector<std::string> changed;
    if (pluto_) changed = pluto_->changedFiles();
    for (auto it = graphs_.begin(); it != graphs_.end();) {
        std::error_code ec;
        const auto modified = std::filesystem::last_write_time(context_.projectRoot / it->first, ec);
        if (!ec && modified != it->second.modified) {
            changed.push_back(it->first);
            it = graphs_.erase(it);
        } else {
            ++it;
        }
    }
    if (changed.empty()) return;
    for (const std::string& file : changed) restartBehaviour(file);
    startNewInstances();
}

bool ScriptRunner::reloadScript(const std::filesystem::path& file) {
    if (file.empty()) return false;
    std::error_code ec;
    std::filesystem::path rel = file;
    if (file.is_absolute() && !context_.projectRoot.empty()) {
        const auto r = std::filesystem::relative(file, context_.projectRoot, ec);
        if (!ec && !r.empty()) rel = r;
    }
    const std::string key = rel.generic_string();
    if (kindOf(key) != Kind::Pluto) return false;
    if (!pluto_) pluto_ = std::make_unique<PlutoHost>(&api_, context_.projectRoot);

    // Check whether any entity in the scene directly references this script.
    bool directlyUsed = false;
    for (auto [e, script] : scene_.registry().view<ScriptComponent>().each()) {
        if (script.behaviour == key) {
            directlyUsed = true;
            break;
        }
    }

    if (directlyUsed) {
        pluto_->invalidateFile(key);
        restartBehaviour(key);
        startNewInstances();
        return true;
    }

    // Shared require() module changed: invalidate all cached Pluto scripts and reload active behaviours.
    const auto allFiles = pluto_->invalidateAll();
    if (allFiles.empty()) return false;
    for (const std::string& f : allFiles) restartBehaviour(f);
    startNewInstances();
    return true;
}

void ScriptRunner::syncSceneUiScreens() {
    auto& reg = scene_.registry();
    // Close screens whose entity was removed, lost UiScreenComponent, changed document, or disabled showOnStart.
    for (auto it = sceneUiScreens_.begin(); it != sceneUiScreens_.end();) {
        const entt::entity e = toEntity(it->first);
        const auto* ui = reg.valid(e) ? reg.try_get<UiScreenComponent>(e) : nullptr;
        if (ui == nullptr || !ui->showOnStart || ui->document != it->second) {
            const std::string oldDoc = it->second;
            it = sceneUiScreens_.erase(it);
            const bool stillUsed = std::ranges::any_of(sceneUiScreens_, [&](const auto& p) { return p.second == oldDoc; });
            if (!stillUsed && !oldDoc.empty()) context_.screens.close(oldDoc);
        } else {
            ++it;
        }
    }
    // Open any newly added or re-enabled UiScreenComponent documents.
    for (auto [e, ui] : reg.view<UiScreenComponent>().each()) {
        if (!ui.showOnStart || ui.document.empty()) continue;
        const auto id = static_cast<std::uint64_t>(entt::to_integral(e));
        if (sceneUiScreens_.contains(id)) continue;
        if (context_.screens.open(context_.projectRoot, ui.document)) {
            sceneUiScreens_.emplace(id, ui.document);
        }
    }
}

void ScriptRunner::update(float dt, double simulatedSeconds) {
    context_.time = simulatedSeconds;
    context_.actions.beginStep(context_.input);
    const InputActions& actions = context_.actions;
    context_.ui.beginStep(context_.input, context_.hud,
                          {actions.pressed("Up"), actions.pressed("Down"), actions.pressed("Left"),
                           actions.pressed("Right"), actions.pressed("Submit")});
    syncSceneUiScreens();
    // Open UI documents first: behaviours see their clicks in this step.
    if (context_.hud != nullptr) context_.screens.draw(context_.ui, *context_.hud, context_.input, context_.localization);
    if (!created_) {
        createInstances();
    } else {
        checkScriptFiles(simulatedSeconds);
    }
    // Index loop: behaviours may clone entities (appending instances only in finishStep).
    const auto tUpdateStart = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < instances_.size();) {
        Instance& instance = instances_[i];
        const entt::entity ent = toEntity(instance.entity);
        if (!scene_.registry().valid(ent)) {
            ++i;  // removed by finishStep
            continue;
        }
        if (const auto* sc = scene_.registry().try_get<ScriptComponent>(ent); sc != nullptr && !sc->enabled) {
            ++i;
            continue;
        }
        if (!callUpdate(instance, dt)) {
            reportFailure(instance, "update");
            release(instance);
            instances_.erase(instances_.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
    finishStep();
    const auto tGcStart = std::chrono::steady_clock::now();
    // Hybrid C++-managed GC: bounded generational sweep at frame end keeps frame times smooth.
    if (pluto_) pluto_->stepGarbageCollector(32);
    const auto tEnd = std::chrono::steady_clock::now();
    stats_.updateMs = std::chrono::duration<double, std::milli>(tGcStart - tUpdateStart).count();
    stats_.gcMs = std::chrono::duration<double, std::milli>(tEnd - tGcStart).count();
    stats_.gcMemoryKiB = pluto_ ? pluto_->gcMemoryKiB() : 0.0;
    stats_.instanceCount = instances_.size();
}

void ScriptRunner::setProjectRoot(std::filesystem::path root) {
    if (root != context_.projectRoot) {
        // Pluto classes and graphs are cached per project.
        destroyInstances();
        pluto_.reset();
        graphs_.clear();
    }
    context_.projectRoot = std::move(root);
    auto actions = InputActions::forProject(context_.projectRoot);
    if (actions) {
        context_.actions = std::move(*actions);
    } else {
        log::error("Input", "{} - using the default input settings", actions.error().message);
        context_.actions = InputActions::defaults();
    }
}

void ScriptRunner::restart() {
    destroyInstances();
    if (pluto_) pluto_->collectGarbage();
    context_.pendingDestroy.clear();
    context_.pendingScene.clear();
    context_.screens.close({});
    sceneUiScreens_.clear();
    created_ = false;
}

bool ScriptRunner::runPluto(const std::string& code, std::string& error) {
    if (!pluto_) pluto_ = std::make_unique<PlutoHost>(&api_, context_.projectRoot);
    return pluto_->run(code, error);
}

} // namespace lumora
