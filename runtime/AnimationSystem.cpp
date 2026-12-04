#include "runtime/AnimationSystem.hpp"

#include "runtime/AnimatorStateMachine.hpp"

#include "assets/AssetLibrary.hpp"
#include "core/Log.hpp"
#include "scene/Scene.hpp"

#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/euler_angles.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace lumora {

struct AnimationSystem::Impl {
    Scene& scene;
    AssetLibrary assets;

    struct LayerState {
        std::string name;
        const ImportedAnimation* clip = nullptr;
        std::string clipName;
        float weight = 1.0f;
        float time = 0.0f;
        bool loop = true;
        float speed = 1.0f;
        bool additive = false;
        std::vector<std::string> boneMask;
        std::vector<bool> nodeMask;  // resolved per model node index (includes descendants)
    };

    struct State {
        const ImportedModel* model = nullptr;
        const ImportedAnimation* clip = nullptr;
        std::string clipName;  // as requested, to notice edits
        std::string modelKey;
        float time = 0.0f;
        bool playing = false;
        bool started = false;
        bool failed = false;
        std::vector<entt::entity> nodeEntities;  // by model node index
        std::vector<NodePose> poses;
        std::vector<NodePose> scratchPoses;
        std::vector<std::uint8_t> animated;  // per node: bit0 translation, bit1 rotation, bit2 scale, bit3 morph weights
        // Crossfade: the clip being left, still advancing, and how far the blend is.
        const ImportedAnimation* previous = nullptr;
        float previousTime = 0.0f;
        bool previousLoop = true;
        float blendDuration = 0.0f;
        float blendElapsed = 0.0f;
        std::vector<NodePose> previousPoses;
        // Animator controller (.lanim), when the component names one.
        std::optional<AnimatorStateMachine> machine;
        std::string controllerKey;
        // Layered animations (override / additive with bone masks).
        std::vector<LayerState> layers;
        // Root motion extraction.
        bool rootMotion = false;
        bool applyRootMotion = true;
        std::string rootNodeName;
        int rootNodeIndex = -1;
        bool hasPrevRootPos = false;
        glm::vec3 prevRootPos{0.0f};
        glm::vec3 rootMotionDelta{0.0f};
    };
    std::unordered_map<entt::entity, State> states;

    Impl(Scene& s, std::filesystem::path root) : scene(s), assets(std::move(root)) {}

    const ImportedAnimation* findClip(const ImportedModel* model, std::string_view name) const {
        if (model == nullptr) return nullptr;
        for (const ImportedAnimation& a : model->animations) {
            if (name.empty() || a.name == name) return &a;
        }
        return nullptr;
    }

    void resolveNodeMask(const ImportedModel* model, LayerState& layer) const {
        if (model == nullptr) return;
        const std::size_t n = model->nodes.size();
        if (layer.boneMask.empty()) {
            layer.nodeMask.assign(n, true);
            return;
        }
        layer.nodeMask.assign(n, false);
        for (std::size_t i = 0; i < n; ++i) {
            const std::string& nodeName = model->nodes[i].name;
            for (const std::string& mask : layer.boneMask) {
                if (nodeName == mask || (!mask.empty() && nodeName.starts_with(mask))) {
                    layer.nodeMask[i] = true;
                    break;
                }
            }
        }
        // Propagate mask down to all descendants via parent pointers.
        for (std::size_t i = 0; i < n; ++i) {
            if (layer.nodeMask[i]) continue;
            int p = model->nodes[i].parent;
            int guard = 0;
            while (p >= 0 && static_cast<std::size_t>(p) < n && guard++ < static_cast<int>(n)) {
                if (layer.nodeMask[static_cast<std::size_t>(p)]) {
                    layer.nodeMask[i] = true;
                    break;
                }
                p = model->nodes[static_cast<std::size_t>(p)].parent;
            }
        }
    }

    int resolveRootNode(const State& state) const {
        if (state.model == nullptr || state.model->nodes.empty()) return -1;
        if (!state.rootNodeName.empty()) {
            for (std::size_t i = 0; i < state.model->nodes.size(); ++i) {
                if (state.model->nodes[i].name == state.rootNodeName) return static_cast<int>(i);
            }
        }
        return 0;
    }

    void collectNodes(State& state, entt::entity e) {
        for (entt::entity child : scene.childrenOf(e)) {
            if (const auto* node = scene.registry().try_get<ModelNodeComponent>(child)) {
                if (node->node >= 0 && static_cast<std::size_t>(node->node) < state.nodeEntities.size()) {
                    state.nodeEntities[static_cast<std::size_t>(node->node)] = child;
                }
            }
            collectNodes(state, child);
        }
    }

    /// (Re)binds an animator to its model and clip; false if they cannot be used.
    bool bind(entt::entity e, const AnimatorComponent& animator, State& state) {
        if (state.failed && state.modelKey == animator.model && state.clipName == animator.clip) return false;
        state.failed = true;
        state.modelKey = animator.model;
        state.clipName = animator.clip;
        auto file = assets.filePath(animator.model);
        if (!file) return false;
        auto model = assets.model(*file);
        if (!model) {
            log::warn("Animation", "{}", model.error().message);
            return false;
        }
        state.model = *model;
        state.clip = findClip(state.model, animator.clip);
        if (state.clip == nullptr) {
            log::warn("Animation", "'{}' has no animation named '{}'", animator.model, animator.clip);
            return false;
        }
        const std::size_t nodes = state.model->nodes.size();
        state.nodeEntities.assign(nodes, entt::null);
        collectNodes(state, e);
        state.poses.assign(nodes, NodePose{});
        state.animated.assign(nodes, 0);
        markAnimated(state, *state.clip);
        if (state.previous != nullptr) markAnimated(state, *state.previous);
        if (state.machine) {
            for (const auto& s : state.machine->states()) {
                for (const auto& ch : s.blendTree.children) {
                    if (const ImportedAnimation* c = findClip(state.model, ch.clip)) markAnimated(state, *c);
                }
            }
        }
        for (LayerState& layer : state.layers) {
            layer.clip = findClip(state.model, layer.clipName);
            resolveNodeMask(state.model, layer);
            if (layer.clip != nullptr) markAnimated(state, *layer.clip);
        }
        state.rootNodeIndex = resolveRootNode(state);
        state.failed = false;
        return true;
    }

    static void markAnimated(State& state, const ImportedAnimation& clip) {
        for (const AnimationChannel& ch : clip.channels) {
            if (ch.node < 0 || static_cast<std::size_t>(ch.node) >= state.animated.size()) continue;
            state.animated[static_cast<std::size_t>(ch.node)] |= static_cast<std::uint8_t>(1u << static_cast<int>(ch.path));
        }
    }

    /// Rest pose of every node, then the clip's channels on top.
    void samplePose(const State& state, const ImportedAnimation& clip, float time, std::vector<NodePose>& out) const {
        out.resize(state.model->nodes.size());
        for (std::size_t i = 0; i < out.size(); ++i) {
            const ImportedNode& n = state.model->nodes[i];
            out[i].translation = n.translation;
            out[i].rotation = n.rotation;
            out[i].scale = n.scale;
            out[i].weights.clear();
        }
        sampleAnimation(clip, time, out);
    }

    void sampleCurrentState(State& state, std::vector<NodePose>& out) {
        if (state.machine && state.machine->current()->blendTree.type != AnimatorStateMachine::BlendTree::Type::None) {
            const auto weighted = state.machine->currentBlend();
            const float refDur = state.clip != nullptr && state.clip->duration > 0.0f ? state.clip->duration : 1.0f;
            const float phase = std::fmod(std::max(state.time, 0.0f) / refDur, 1.0f);
            bool first = true;
            float accumWeight = 0.0f;
            for (const auto& wc : weighted) {
                const ImportedAnimation* c = findClip(state.model, wc.clip);
                if (c == nullptr || wc.weight <= 1e-4f) continue;
                const float sampleT = c->duration > 0.0f ? phase * c->duration : 0.0f;
                if (first) {
                    samplePose(state, *c, sampleT, out);
                    accumWeight = wc.weight;
                    first = false;
                } else {
                    samplePose(state, *c, sampleT, state.scratchPoses);
                    accumWeight += wc.weight;
                    const float blend = wc.weight / accumWeight;
                    for (std::size_t i = 0; i < out.size(); ++i) {
                        out[i].translation = glm::mix(out[i].translation, state.scratchPoses[i].translation, blend);
                        out[i].rotation = glm::slerp(out[i].rotation, state.scratchPoses[i].rotation, blend);
                        out[i].scale = glm::mix(out[i].scale, state.scratchPoses[i].scale, blend);
                        if (!state.scratchPoses[i].weights.empty() && out[i].weights.size() == state.scratchPoses[i].weights.size()) {
                            for (std::size_t k = 0; k < out[i].weights.size(); ++k) {
                                out[i].weights[k] += (state.scratchPoses[i].weights[k] - out[i].weights[k]) * blend;
                            }
                        }
                    }
                }
            }
            if (!first) return;
        }
        samplePose(state, *state.clip, state.time, out);
    }

    void applyLayers(State& state) {
        for (LayerState& layer : state.layers) {
            if (layer.clip == nullptr || layer.weight <= 1e-4f) continue;
            samplePose(state, *layer.clip, layer.time, state.scratchPoses);
            const float w = std::clamp(layer.weight, 0.0f, 1.0f);
            for (std::size_t i = 0; i < state.poses.size(); ++i) {
                if (i < layer.nodeMask.size() && !layer.nodeMask[i]) continue;
                NodePose& dst = state.poses[i];
                const NodePose& src = state.scratchPoses[i];
                if (layer.additive) {
                    const ImportedNode& rest = state.model->nodes[i];
                    dst.translation += (src.translation - rest.translation) * w;
                    const glm::quat deltaRot = src.rotation * glm::inverse(rest.rotation);
                    dst.rotation = glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), deltaRot, w) * dst.rotation;
                    dst.scale *= glm::mix(glm::vec3(1.0f), src.scale / glm::max(rest.scale, glm::vec3(1e-5f)), w);
                } else {
                    dst.translation = glm::mix(dst.translation, src.translation, w);
                    dst.rotation = glm::slerp(dst.rotation, src.rotation, w);
                    dst.scale = glm::mix(dst.scale, src.scale, w);
                }
            }
        }
    }

    void apply(entt::entity owner, State& state, bool looped) {
        sampleCurrentState(state, state.poses);
        if (state.previous != nullptr && state.blendDuration > 0.0f) {
            samplePose(state, *state.previous, state.previousTime, state.previousPoses);
            const float w = std::clamp(state.blendElapsed / state.blendDuration, 0.0f, 1.0f);
            for (std::size_t i = 0; i < state.poses.size(); ++i) {
                NodePose& p = state.poses[i];
                const NodePose& from = state.previousPoses[i];
                p.translation = glm::mix(from.translation, p.translation, w);
                p.rotation = glm::slerp(from.rotation, p.rotation, w);
                p.scale = glm::mix(from.scale, p.scale, w);
                if (!from.weights.empty() && from.weights.size() == p.weights.size()) {
                    for (std::size_t k = 0; k < p.weights.size(); ++k) p.weights[k] = from.weights[k] + (p.weights[k] - from.weights[k]) * w;
                }
            }
        }
        applyLayers(state);

        // Root motion extraction.
        if (state.rootMotion && state.rootNodeIndex >= 0 &&
            static_cast<std::size_t>(state.rootNodeIndex) < state.poses.size()) {
            const std::size_t ridx = static_cast<std::size_t>(state.rootNodeIndex);
            const glm::vec3 curRoot = state.poses[ridx].translation;
            const glm::vec3 restRoot = state.model->nodes[ridx].translation;
            if (state.hasPrevRootPos && !looped) {
                const glm::vec3 delta = curRoot - state.prevRootPos;
                state.rootMotionDelta += delta;
                if (state.applyRootMotion) {
                    if (auto* t = scene.registry().try_get<TransformComponent>(owner)) {
                        const glm::quat rot = glm::quat(glm::radians(t->rotationDeg));
                        t->position += rot * delta;
                    }
                }
            }
            state.prevRootPos = curRoot;
            state.hasPrevRootPos = true;
            // Keep the visual root bone anchored in XZ so the skeleton doesn't drift away from its entity.
            state.poses[ridx].translation.x = restRoot.x;
            state.poses[ridx].translation.z = restRoot.z;
        }

        auto& reg = scene.registry();
        for (std::size_t i = 0; i < state.nodeEntities.size(); ++i) {
            const entt::entity e = state.nodeEntities[i];
            if (state.animated[i] == 0 || e == entt::null || !reg.valid(e)) continue;
            auto& t = reg.get<TransformComponent>(e);
            const NodePose& pose = state.poses[i];
            if (state.animated[i] & 1u) t.position = pose.translation;
            if (state.animated[i] & 2u) {
                float y = 0.0f, x = 0.0f, z = 0.0f;
                glm::extractEulerAngleYXZ(glm::mat4_cast(pose.rotation), y, x, z);
                t.rotationDeg = glm::degrees(glm::vec3(x, y, z));
            }
            if (state.animated[i] & 4u) t.scale = pose.scale;
            if ((state.animated[i] & 8u) && !pose.weights.empty()) {
                auto write = [&](entt::entity target) {
                    if (auto* morph = reg.try_get<MorphWeightsComponent>(target)) morph->weights = pose.weights;
                };
                write(e);
                for (entt::entity child : scene.childrenOf(e)) {
                    if (!reg.all_of<ModelNodeComponent>(child)) write(child);
                }
            }
        }
    }
};

AnimationSystem::AnimationSystem(Scene& scene, std::filesystem::path projectRoot)
    : impl_(std::make_unique<Impl>(scene, std::move(projectRoot))) {}
AnimationSystem::~AnimationSystem() = default;

bool AnimationSystem::sceneHasAnimators(const Scene& scene) {
    return !scene.registry().view<AnimatorComponent>().empty();
}

void AnimationSystem::update(float dt) {
    Impl& w = *impl_;
    auto& reg = w.scene.registry();
    std::erase_if(w.states, [&](const auto& entry) { return !reg.valid(entry.first) || !reg.all_of<AnimatorComponent>(entry.first); });
    std::vector<std::pair<entt::entity, AnimatorStateMachine::Change>> changes;
    for (auto [e, animator] : reg.view<AnimatorComponent>().each()) {
        Impl::State& state = w.states[e];
        if (state.controllerKey != animator.controller) {
            state.controllerKey = animator.controller;
            state.machine.reset();
            if (!animator.controller.empty()) {
                auto file = w.assets.filePath(animator.controller);
                auto machine = file ? AnimatorStateMachine::load(*file)
                                    : Result<AnimatorStateMachine>(std::unexpected(file.error()));
                if (machine) {
                    state.machine = std::move(*machine);
                    const AnimatorStateMachine::State* entry = state.machine->entry();
                    animator.clip = entry->clip;
                    animator.loop = entry->loop;
                    animator.speed = entry->speed;
                    // Load any controller-defined layers.
                    state.layers.clear();
                    for (const auto& ld : state.machine->layers()) {
                        Impl::LayerState ls;
                        ls.name = ld.name;
                        ls.clipName = ld.clip;
                        ls.weight = ld.weight;
                        ls.loop = ld.loop;
                        ls.speed = ld.speed;
                        ls.additive = ld.additive;
                        ls.boneMask = ld.boneMask;
                        state.layers.push_back(std::move(ls));
                    }
                } else {
                    log::warn("Animation", "{}", machine.error().message);
                }
            }
        }
        if (state.clip == nullptr || state.modelKey != animator.model || state.clipName != animator.clip) {
            if (!w.bind(e, animator, state)) continue;
        }
        if (!state.started) {
            state.started = true;
            state.playing = animator.playOnStart;
        }
        if (!state.playing) continue;
        if (const auto* ragdoll = reg.try_get<RagdollComponent>(e); ragdoll != nullptr && ragdoll->active) continue;
        if (state.previous != nullptr) {
            state.blendElapsed += dt;
            const float duration = state.previous->duration;
            state.previousTime += dt * animator.speed;
            if (duration > 0.0f) {
                state.previousTime = state.previousLoop ? std::fmod(std::max(state.previousTime, 0.0f), duration)
                                                        : std::clamp(state.previousTime, 0.0f, duration);
            }
            if (state.blendElapsed >= state.blendDuration) state.previous = nullptr;
        }
        for (Impl::LayerState& layer : state.layers) {
            if (layer.clip == nullptr) continue;
            layer.time += dt * layer.speed;
            if (layer.clip->duration > 0.0f) {
                if (layer.loop) {
                    layer.time = std::fmod(layer.time, layer.clip->duration);
                    if (layer.time < 0.0f) layer.time += layer.clip->duration;
                } else {
                    layer.time = std::clamp(layer.time, 0.0f, layer.clip->duration);
                }
            }
        }
        const float prevTime = state.time;
        state.time += dt * animator.speed;
        bool looped = false;
        const float duration = state.clip->duration;
        if (duration > 0.0f) {
            if (animator.loop) {
                if (state.time >= duration || state.time < 0.0f) looped = true;
                state.time = std::fmod(state.time, duration);
                if (state.time < 0.0f) state.time += duration;
            } else if (state.time >= duration || state.time <= 0.0f) {
                state.time = std::clamp(state.time, 0.0f, duration);
                state.playing = false;
            }
        }
        (void)prevTime;
        w.apply(e, state, looped);
        if (state.machine) {
            const float length = state.clip->duration;
            const float normalized = length > 0.0f ? state.time / length : 1.0f;
            if (auto change = state.machine->update(normalized, !state.playing)) changes.emplace_back(e, *change);
        }
    }
    for (const auto& [e, change] : changes) {
        auto& animator = reg.get<AnimatorComponent>(e);
        animator.speed = change.state->speed;
        if (change.fadeSeconds > 0.0f) {
            crossfade(e, change.state->clip, change.fadeSeconds);
        } else {
            play(e, change.state->clip);
        }
        animator.loop = change.state->loop;
    }
}

bool AnimationSystem::setParameter(entt::entity animator, int kind, std::string_view name, float value) {
    const auto it = impl_->states.find(animator);
    return it != impl_->states.end() && it->second.machine && it->second.machine->setParameter(name, kind, value);
}

std::string AnimationSystem::currentState(entt::entity animator) const {
    const auto it = impl_->states.find(animator);
    if (it == impl_->states.end() || !it->second.machine) return {};
    return it->second.machine->current()->name;
}

bool AnimationSystem::setLayer(entt::entity animator, const LayerConfig& layer) {
    Impl& w = *impl_;
    Impl::State& state = w.states[animator];
    if (state.model == nullptr) {
        const auto* comp = w.scene.registry().try_get<AnimatorComponent>(animator);
        if (comp == nullptr || !w.bind(animator, *comp, state)) return false;
    }
    const ImportedAnimation* clip = w.findClip(state.model, layer.clip);
    if (clip == nullptr) return false;
    auto it = std::ranges::find(state.layers, layer.name, &Impl::LayerState::name);
    Impl::LayerState& ls = (it != state.layers.end()) ? *it : state.layers.emplace_back();
    ls.name = layer.name;
    ls.clipName = layer.clip;
    ls.clip = clip;
    ls.weight = std::clamp(layer.weight, 0.0f, 1.0f);
    ls.loop = layer.loop;
    ls.speed = layer.speed;
    ls.additive = layer.additive;
    ls.boneMask = layer.boneMask;
    ls.time = 0.0f;
    w.resolveNodeMask(state.model, ls);
    Impl::markAnimated(state, *clip);
    return true;
}

bool AnimationSystem::setLayerWeight(entt::entity animator, std::string_view name, float weight) {
    const auto it = impl_->states.find(animator);
    if (it == impl_->states.end()) return false;
    for (Impl::LayerState& ls : it->second.layers) {
        if (ls.name == name) {
            ls.weight = std::clamp(weight, 0.0f, 1.0f);
            return true;
        }
    }
    return false;
}

bool AnimationSystem::removeLayer(entt::entity animator, std::string_view name) {
    const auto it = impl_->states.find(animator);
    if (it == impl_->states.end()) return false;
    const auto removed = std::erase_if(it->second.layers, [&](const Impl::LayerState& ls) { return ls.name == name; });
    return removed > 0;
}

void AnimationSystem::setRootMotion(entt::entity animator, bool enabled, std::string_view rootNode, bool applyToEntity) {
    Impl::State& state = impl_->states[animator];
    state.rootMotion = enabled;
    state.applyRootMotion = applyToEntity;
    state.rootNodeName = std::string(rootNode);
    state.rootNodeIndex = impl_->resolveRootNode(state);
    state.hasPrevRootPos = false;
    state.rootMotionDelta = glm::vec3(0.0f);
}

glm::vec3 AnimationSystem::takeRootMotionDelta(entt::entity animator) {
    const auto it = impl_->states.find(animator);
    if (it == impl_->states.end()) return glm::vec3(0.0f);
    const glm::vec3 d = it->second.rootMotionDelta;
    it->second.rootMotionDelta = glm::vec3(0.0f);
    return d;
}

bool AnimationSystem::play(entt::entity animator, std::string_view clip) {
    if (auto it = impl_->states.find(animator); it != impl_->states.end()) it->second.previous = nullptr;
    return start(animator, clip);
}

bool AnimationSystem::start(entt::entity animator, std::string_view clip) {
    Impl& w = *impl_;
    auto* component = w.scene.registry().try_get<AnimatorComponent>(animator);
    if (component == nullptr) return false;
    if (!clip.empty()) component->clip = std::string(clip);
    Impl::State& state = w.states[animator];
    state.clipName.clear();
    if (!w.bind(animator, *component, state)) return false;
    state.started = true;
    state.playing = true;
    state.hasPrevRootPos = false;
    state.time = component->speed < 0.0f ? state.clip->duration : 0.0f;
    w.apply(animator, state, false);
    return true;
}

bool AnimationSystem::crossfade(entt::entity animator, std::string_view clip, float seconds) {
    Impl& w = *impl_;
    auto it = w.states.find(animator);
    const bool canBlend = seconds > 0.0f && it != w.states.end() && it->second.clip != nullptr && it->second.playing;
    const ImportedAnimation* from = canBlend ? it->second.clip : nullptr;
    const float fromTime = canBlend ? it->second.time : 0.0f;
    const auto* component = w.scene.registry().try_get<AnimatorComponent>(animator);
    const bool fromLoop = component != nullptr ? component->loop : true;
    if (canBlend) {
        it->second.previous = from;
    }
    if (!start(animator, clip)) {
        if (canBlend) it->second.previous = nullptr;
        return false;
    }
    Impl::State& state = w.states[animator];
    state.previous = from;
    state.previousTime = fromTime;
    state.previousLoop = fromLoop;
    state.blendDuration = canBlend ? seconds : 0.0f;
    state.blendElapsed = 0.0f;
    if (from == state.clip) state.previous = nullptr;
    w.apply(animator, state, false);
    return true;
}

float AnimationSystem::blendWeight(entt::entity animator) const {
    const auto it = impl_->states.find(animator);
    if (it == impl_->states.end() || it->second.previous == nullptr || it->second.blendDuration <= 0.0f) return 1.0f;
    return std::clamp(it->second.blendElapsed / it->second.blendDuration, 0.0f, 1.0f);
}

void AnimationSystem::stop(entt::entity animator) {
    if (auto it = impl_->states.find(animator); it != impl_->states.end()) it->second.playing = false;
}

bool AnimationSystem::isPlaying(entt::entity animator) const {
    const auto it = impl_->states.find(animator);
    return it != impl_->states.end() && it->second.playing;
}

float AnimationSystem::time(entt::entity animator) const {
    const auto it = impl_->states.find(animator);
    return it != impl_->states.end() ? it->second.time : 0.0f;
}

} // namespace lumora
