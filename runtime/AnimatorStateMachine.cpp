#include "runtime/AnimatorStateMachine.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>

namespace lumora {

Result<AnimatorStateMachine> AnimatorStateMachine::parse(const nlohmann::json& doc) {
    if (!doc.is_object()) return makeError("an animator controller must be a JSON object");
    AnimatorStateMachine m;
    if (const auto it = doc.find("parameters"); it != doc.end() && it->is_array()) {
        for (const auto& p : *it) {
            if (!p.is_object() || !p.contains("name") || !p["name"].is_string()) continue;
            Param param;
            const std::string type = p.value("type", std::string("float"));
            param.type = type == "bool" ? ParamType::Bool : type == "trigger" ? ParamType::Trigger : ParamType::Float;
            if (p.contains("value")) {
                const auto& v = p["value"];
                param.value = v.is_boolean() ? (v.get<bool>() ? 1.0f : 0.0f) : v.is_number() ? v.get<float>() : 0.0f;
            }
            if (param.type == ParamType::Trigger) param.value = 0.0f;
            m.params_[p["name"].get<std::string>()] = param;
        }
    }
    std::unordered_map<std::string, int> index;
    if (const auto it = doc.find("states"); it != doc.end() && it->is_array()) {
        for (const auto& s : *it) {
            if (!s.is_object() || !s.contains("name") || !s["name"].is_string()) continue;
            State state;
            state.name = s["name"].get<std::string>();
            state.clip = s.value("clip", state.name);
            state.loop = s.value("loop", true);
            state.speed = s.value("speed", 1.0f);
            if (const auto bt = s.find("blendTree"); bt != s.end() && bt->is_object()) {
                const std::string kind = bt->value("type", std::string("1d"));
                state.blendTree.type = (kind == "2d" || kind == "2D") ? BlendTree::Type::TwoD : BlendTree::Type::OneD;
                state.blendTree.parameterX = bt->value("parameterX", bt->value("parameter", std::string()));
                state.blendTree.parameterY = bt->value("parameterY", std::string());
                if (state.blendTree.parameterX.empty() || !m.params_.contains(state.blendTree.parameterX)) {
                    return makeError("blendTree in state '{}' uses unknown parameter '{}'", state.name,
                                     state.blendTree.parameterX);
                }
                if (state.blendTree.type == BlendTree::Type::TwoD &&
                    (state.blendTree.parameterY.empty() || !m.params_.contains(state.blendTree.parameterY))) {
                    return makeError("2D blendTree in state '{}' uses unknown parameterY '{}'", state.name,
                                     state.blendTree.parameterY);
                }
                if (const auto ch = bt->find("children"); ch != bt->end() && ch->is_array()) {
                    for (const auto& c : *ch) {
                        if (!c.is_object() || !c.contains("clip") || !c["clip"].is_string()) continue;
                        BlendChild child;
                        child.clip = c["clip"].get<std::string>();
                        child.threshold = c.value("threshold", 0.0f);
                        if (c.contains("pos") && c["pos"].is_array() && c["pos"].size() >= 2 &&
                            c["pos"][0].is_number() && c["pos"][1].is_number()) {
                            child.pos = {c["pos"][0].get<float>(), c["pos"][1].get<float>()};
                        } else {
                            child.pos = {c.value("x", child.threshold), c.value("y", 0.0f)};
                        }
                        state.blendTree.children.push_back(std::move(child));
                    }
                }
                if (state.blendTree.children.empty()) {
                    return makeError("blendTree in state '{}' needs at least one child clip", state.name);
                }
                if (state.blendTree.type == BlendTree::Type::OneD) {
                    std::sort(state.blendTree.children.begin(), state.blendTree.children.end(),
                              [](const BlendChild& a, const BlendChild& b) { return a.threshold < b.threshold; });
                }
                if (!s.contains("clip")) state.clip = state.blendTree.children.front().clip;
            }
            if (index.contains(state.name)) return makeError("animator state '{}' is defined twice", state.name);
            index[state.name] = static_cast<int>(m.states_.size());
            m.states_.push_back(std::move(state));
        }
    }
    if (m.states_.empty()) return makeError("an animator controller needs at least one state");
    if (doc.contains("entry") && doc["entry"].is_string()) {
        const auto it = index.find(doc["entry"].get<std::string>());
        if (it == index.end()) return makeError("entry state '{}' does not exist", doc["entry"].get<std::string>());
        m.entry_ = it->second;
    }
    if (const auto it = doc.find("transitions"); it != doc.end() && it->is_array()) {
        for (const auto& t : *it) {
            if (!t.is_object()) continue;
            Transition tr;
            const std::string from = t.value("from", std::string("*"));
            const std::string to = t.value("to", std::string());
            if (from != "*") {
                const auto f = index.find(from);
                if (f == index.end()) return makeError("transition from unknown state '{}'", from);
                tr.from = f->second;
            }
            const auto target = index.find(to);
            if (target == index.end()) return makeError("transition to unknown state '{}'", to);
            tr.to = target->second;
            tr.duration = std::max(0.0f, t.value("duration", 0.2f));
            tr.exitTime = std::max(0.0f, t.value("exitTime", 0.0f));
            if (const auto c = t.find("conditions"); c != t.end() && c->is_array()) {
                for (const auto& cond : *c) {
                    if (!cond.is_object()) continue;
                    Condition condition;
                    condition.parameter = cond.value("parameter", std::string());
                    condition.op = cond.value("op", std::string("true"));
                    condition.value = cond.contains("value") && cond["value"].is_number() ? cond["value"].get<float>() : 0.0f;
                    if (!m.params_.contains(condition.parameter)) {
                        return makeError("condition uses unknown parameter '{}'", condition.parameter);
                    }
                    tr.conditions.push_back(std::move(condition));
                }
            }
            m.transitions_.push_back(std::move(tr));
        }
    }
    if (const auto it = doc.find("layers"); it != doc.end() && it->is_array()) {
        for (const auto& l : *it) {
            if (!l.is_object()) continue;
            LayerDef layer;
            layer.name = l.value("name", std::string("Layer"));
            layer.clip = l.value("clip", std::string());
            layer.weight = std::clamp(l.value("weight", 1.0f), 0.0f, 1.0f);
            layer.loop = l.value("loop", true);
            layer.speed = l.value("speed", 1.0f);
            layer.additive = l.value("additive", false);
            if (const auto mask = l.find("boneMask"); mask != l.end() && mask->is_array()) {
                for (const auto& b : *mask) {
                    if (b.is_string()) layer.boneMask.push_back(b.get<std::string>());
                }
            }
            m.layers_.push_back(std::move(layer));
        }
    }
    m.current_ = m.entry_;
    return m;
}

Result<AnimatorStateMachine> AnimatorStateMachine::load(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return makeError("cannot open {}", file.string());
    const nlohmann::json doc = nlohmann::json::parse(in, nullptr, false);
    if (doc.is_discarded()) return makeError("{} is not valid JSON", file.string());
    auto machine = parse(doc);
    if (!machine) return makeError("{}: {}", file.filename().string(), machine.error().message);
    return machine;
}

const AnimatorStateMachine::State* AnimatorStateMachine::entry() const noexcept { return &states_[static_cast<std::size_t>(entry_)]; }
const AnimatorStateMachine::State* AnimatorStateMachine::current() const noexcept {
    return &states_[static_cast<std::size_t>(current_)];
}

bool AnimatorStateMachine::setParameter(std::string_view name, int kind, float value) {
    const auto it = params_.find(std::string(name));
    if (it == params_.end()) return false;
    if (kind == 2 || it->second.type == ParamType::Trigger) {
        it->second.value = 1.0f;
    } else if (kind == 1 || it->second.type == ParamType::Bool) {
        it->second.value = value != 0.0f ? 1.0f : 0.0f;
    } else {
        it->second.value = value;
    }
    return true;
}

float AnimatorStateMachine::parameter(std::string_view name) const {
    const auto it = params_.find(std::string(name));
    return it != params_.end() ? it->second.value : 0.0f;
}

std::vector<AnimatorStateMachine::WeightedClip> AnimatorStateMachine::evaluateBlendTree(const State& state) const {
    if (state.blendTree.type == BlendTree::Type::None || state.blendTree.children.empty()) {
        return {{state.clip, 1.0f}};
    }
    const auto& children = state.blendTree.children;
    if (children.size() == 1) return {{children[0].clip, 1.0f}};

    if (state.blendTree.type == BlendTree::Type::OneD) {
        const float x = parameter(state.blendTree.parameterX);
        if (x <= children.front().threshold) return {{children.front().clip, 1.0f}};
        if (x >= children.back().threshold) return {{children.back().clip, 1.0f}};
        for (std::size_t i = 0; i + 1 < children.size(); ++i) {
            const float a = children[i].threshold;
            const float b = children[i + 1].threshold;
            if (x >= a && x <= b) {
                const float span = b - a;
                const float t = span > 1e-6f ? std::clamp((x - a) / span, 0.0f, 1.0f) : 0.0f;
                if (t <= 1e-5f) return {{children[i].clip, 1.0f}};
                if (t >= 1.0f - 1e-5f) return {{children[i + 1].clip, 1.0f}};
                return {{children[i].clip, 1.0f - t}, {children[i + 1].clip, t}};
            }
        }
        return {{children.back().clip, 1.0f}};
    }

    // 2D Freeform Cartesian blend tree: inverse-distance-squared weighting.
    const glm::vec2 pt(parameter(state.blendTree.parameterX), parameter(state.blendTree.parameterY));
    std::vector<float> weights(children.size(), 0.0f);
    float sum = 0.0f;
    for (std::size_t i = 0; i < children.size(); ++i) {
        const glm::vec2 d = pt - children[i].pos;
        const float dist2 = d.x * d.x + d.y * d.y;
        if (dist2 < 1e-8f) return {{children[i].clip, 1.0f}};
        weights[i] = 1.0f / dist2;
        sum += weights[i];
    }
    std::vector<WeightedClip> out;
    out.reserve(children.size());
    for (std::size_t i = 0; i < children.size(); ++i) {
        const float w = sum > 0.0f ? weights[i] / sum : 0.0f;
        if (w > 1e-4f) out.push_back({children[i].clip, w});
    }
    return out;
}

bool AnimatorStateMachine::holds(const Transition& t, float normalizedTime, bool finished) const {
    if (t.from >= 0 && t.from != current_) return false;
    if (t.from < 0 && t.to == current_) return false;  // any-state transitions never re-enter their target
    if (t.exitTime > 0.0f && !finished && normalizedTime < t.exitTime) return false;
    for (const Condition& c : t.conditions) {
        const float v = params_.at(c.parameter).value;
        bool ok = false;
        if (c.op == ">") ok = v > c.value;
        else if (c.op == "<") ok = v < c.value;
        else if (c.op == ">=") ok = v >= c.value;
        else if (c.op == "<=") ok = v <= c.value;
        else if (c.op == "==") ok = std::abs(v - c.value) < 1e-5f;
        else if (c.op == "!=") ok = std::abs(v - c.value) >= 1e-5f;
        else if (c.op == "false") ok = v == 0.0f;
        else ok = v != 0.0f;  // "true", "trigger"
        if (!ok) return false;
    }
    return true;
}

std::optional<AnimatorStateMachine::Change> AnimatorStateMachine::update(float normalizedTime, bool finished) {
    for (const Transition& t : transitions_) {
        if (!holds(t, normalizedTime, finished)) continue;
        for (const Condition& c : t.conditions) {
            auto& p = params_.at(c.parameter);
            if (p.type == ParamType::Trigger) p.value = 0.0f;  // consumed
        }
        current_ = t.to;
        return Change{current(), t.duration};
    }
    return std::nullopt;
}

} // namespace lumora
