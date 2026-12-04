#include "scene/GameplaySystems.hpp"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>

namespace lumora {

// ---- 1. Animation State Machine & Blend Trees -------------------------------------------------

void AnimationStateMachine::addState(AnimState state) {
    if (current_.empty()) current_ = state.name;
    states_[state.name] = std::move(state);
}

void AnimationStateMachine::addTransition(AnimTransition transition) {
    transitions_.push_back(std::move(transition));
}

void AnimationStateMachine::setInitialState(std::string_view name) {
    current_ = std::string(name);
    previous_.clear();
    blendAlpha_ = 1.0f;
    blendElapsed_ = 0.0f;
    blendDuration_ = 0.0f;
}

void AnimationStateMachine::setFloat(std::string_view param, float value) {
    params_[std::string(param)] = value;
}

void AnimationStateMachine::setBool(std::string_view param, bool value) {
    params_[std::string(param)] = value ? 1.0f : 0.0f;
}

void AnimationStateMachine::update(float dt) {
    if (dt > 0.0f && isBlending()) {
        blendElapsed_ += dt;
        blendAlpha_ = blendDuration_ > 1e-5f ? std::clamp(blendElapsed_ / blendDuration_, 0.0f, 1.0f) : 1.0f;
        if (blendAlpha_ >= 1.0f) {
            previous_.clear();
        }
    }

    for (const AnimTransition& tr : transitions_) {
        if (tr.from != current_ && tr.from != "*") continue;
        if (tr.to == current_ || !states_.contains(tr.to)) continue;
        const auto it = params_.find(tr.param);
        const float val = it != params_.end() ? it->second : 0.0f;
        const bool triggered = tr.greater ? (val > tr.threshold) : (val < tr.threshold);
        if (triggered) {
            previous_ = current_;
            current_ = tr.to;
            blendDuration_ = std::max(tr.blendDuration, 0.0f);
            blendElapsed_ = 0.0f;
            blendAlpha_ = blendDuration_ > 1e-5f ? 0.0f : 1.0f;
            if (blendAlpha_ >= 1.0f) previous_.clear();
            break;
        }
    }
}

std::vector<float> AnimationStateMachine::evaluateBlendSpace2D(const std::vector<BlendPoint2D>& points,
                                                               const glm::vec2& sample) {
    std::vector<float> weights(points.size(), 0.0f);
    if (points.empty()) return weights;

    float sum = 0.0f;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const float d = glm::distance(sample, points[i].position);
        if (d < 1e-5f) {
            std::fill(weights.begin(), weights.end(), 0.0f);
            weights[i] = 1.0f;
            return weights;
        }
        const float w = 1.0f / (d * d);
        weights[i] = w;
        sum += w;
    }
    if (sum > 0.0f) {
        for (float& w : weights) w /= sum;
    }
    return weights;
}

// ---- 2. AI Behavior Tree Runtime --------------------------------------------------------------

bool BtBlackboard::getBool(const std::string& key, bool fallback) const {
    const auto it = values.find(key);
    if (it == values.end()) return fallback;
    if (const auto* b = std::get_if<bool>(&it->second)) return *b;
    return fallback;
}

float BtBlackboard::getFloat(const std::string& key, float fallback) const {
    const auto it = values.find(key);
    if (it == values.end()) return fallback;
    if (const auto* f = std::get_if<float>(&it->second)) return *f;
    return fallback;
}

std::string BtBlackboard::getString(const std::string& key, std::string fallback) const {
    const auto it = values.find(key);
    if (it == values.end()) return fallback;
    if (const auto* s = std::get_if<std::string>(&it->second)) return *s;
    return fallback;
}

BtStatus BtSequence::tick(BtBlackboard& bb, float dt) {
    for (const auto& child : children_) {
        const BtStatus s = child->tick(bb, dt);
        if (s != BtStatus::Success) return s;
    }
    return BtStatus::Success;
}

BtStatus BtSelector::tick(BtBlackboard& bb, float dt) {
    for (const auto& child : children_) {
        const BtStatus s = child->tick(bb, dt);
        if (s != BtStatus::Failure) return s;
    }
    return BtStatus::Failure;
}

BtStatus BtInverter::tick(BtBlackboard& bb, float dt) {
    if (!child_) return BtStatus::Failure;
    const BtStatus s = child_->tick(bb, dt);
    if (s == BtStatus::Success) return BtStatus::Failure;
    if (s == BtStatus::Failure) return BtStatus::Success;
    return BtStatus::Running;
}

// ---- 3. Save/Load Slot System -----------------------------------------------------------------

SaveSystem::SaveSystem(std::filesystem::path saveDir) : saveDir_(std::move(saveDir)) {}

std::filesystem::path SaveSystem::slotPath(std::string_view slotName) const {
    std::string clean;
    clean.reserve(slotName.size());
    for (char c : slotName) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            clean.push_back(c);
        }
    }
    if (clean.empty()) clean = "slot0";
    return saveDir_ / (clean + ".lsave.json");
}

bool SaveSystem::saveSlot(std::string_view slotName, const nlohmann::json& data) const {
    std::error_code ec;
    std::filesystem::create_directories(saveDir_, ec);
    if (ec) return false;
    std::ofstream out(slotPath(slotName), std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << data.dump(2);
    return out.good();
}

std::optional<nlohmann::json> SaveSystem::loadSlot(std::string_view slotName) const {
    std::ifstream in(slotPath(slotName), std::ios::binary);
    if (!in) return std::nullopt;
    try {
        nlohmann::json j;
        in >> j;
        return j;
    } catch (...) {
        return std::nullopt;
    }
}

bool SaveSystem::deleteSlot(std::string_view slotName) const {
    std::error_code ec;
    return std::filesystem::remove(slotPath(slotName), ec);
}

std::vector<std::string> SaveSystem::listSlots() const {
    std::vector<std::string> slots;
    std::error_code ec;
    if (!std::filesystem::exists(saveDir_, ec)) return slots;
    constexpr std::string_view kSuffix = ".lsave.json";
    for (const auto& entry : std::filesystem::directory_iterator(saveDir_, ec)) {
        if (!entry.is_regular_file()) continue;
        const std::string name = entry.path().filename().string();
        if (name.size() > kSuffix.size() && name.ends_with(kSuffix)) {
            slots.push_back(name.substr(0, name.size() - kSuffix.size()));
        }
    }
    std::sort(slots.begin(), slots.end());
    return slots;
}

// ---- 4. Input Action Map & Rebinding ----------------------------------------------------------

void InputActionMap::bind(const std::string& action, InputBinding binding) {
    actions_[action].push_back(std::move(binding));
}

void InputActionMap::rebind(const std::string& action, InputBinding newBinding) {
    auto& list = actions_[action];
    list.clear();
    list.push_back(std::move(newBinding));
}

void InputActionMap::clear(const std::string& action) {
    actions_.erase(action);
}

std::vector<InputBinding> InputActionMap::bindingsFor(const std::string& action) const {
    const auto it = actions_.find(action);
    return it != actions_.end() ? it->second : std::vector<InputBinding>{};
}

bool InputActionMap::matches(const std::string& action, std::string_view device, std::string_view code) const {
    const auto it = actions_.find(action);
    if (it == actions_.end()) return false;
    for (const InputBinding& b : it->second) {
        if (b.device == device && b.code == code) return true;
    }
    return false;
}

nlohmann::json InputActionMap::toJson() const {
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [action, list] : actions_) {
        nlohmann::json arr = nlohmann::json::array();
        for (const InputBinding& b : list) {
            arr.push_back({{"device", b.device}, {"code", b.code}});
        }
        j[action] = std::move(arr);
    }
    return j;
}

void InputActionMap::fromJson(const nlohmann::json& j) {
    actions_.clear();
    if (!j.is_object()) return;
    for (const auto& [action, arr] : j.items()) {
        if (!arr.is_array()) continue;
        for (const auto& item : arr) {
            if (item.is_object() && item.contains("device") && item.contains("code")) {
                actions_[action].push_back({item["device"].get<std::string>(), item["code"].get<std::string>()});
            }
        }
    }
}

// ---- 5. Dialogue & Quest System ---------------------------------------------------------------

void DialogueGraph::addNode(DialogueNode node) {
    nodes_[node.id] = std::move(node);
}

bool DialogueGraph::start(std::string_view nodeId) {
    const std::string key(nodeId);
    if (!nodes_.contains(key)) return false;
    currentId_ = key;
    return true;
}

const DialogueNode* DialogueGraph::current() const {
    const auto it = nodes_.find(currentId_);
    return it != nodes_.end() ? &it->second : nullptr;
}

bool DialogueGraph::hasFlag(const std::string& flag) const {
    if (flag.empty()) return true;
    const auto it = flags_.find(flag);
    return it != flags_.end() && it->second;
}

std::vector<DialogueChoice> DialogueGraph::availableChoices() const {
    std::vector<DialogueChoice> out;
    const DialogueNode* n = current();
    if (n == nullptr) return out;
    for (const DialogueChoice& c : n->choices) {
        if (hasFlag(c.requiredFlag)) out.push_back(c);
    }
    return out;
}

bool DialogueGraph::choose(std::size_t availableIndex) {
    const auto choices = availableChoices();
    if (availableIndex >= choices.size()) return false;
    const DialogueChoice& picked = choices[availableIndex];
    if (!picked.setFlag.empty()) setFlag(picked.setFlag, true);
    if (picked.nextNodeId.empty() || !nodes_.contains(picked.nextNodeId)) {
        currentId_.clear();
        return true;
    }
    currentId_ = picked.nextNodeId;
    return true;
}

void QuestTracker::registerQuest(Quest quest) {
    quests_[quest.id] = std::move(quest);
}

bool QuestTracker::startQuest(const std::string& questId) {
    const auto it = quests_.find(questId);
    if (it == quests_.end()) return false;
    it->second.active = true;
    return true;
}

bool QuestTracker::advanceObjective(const std::string& questId, const std::string& objectiveId, int delta) {
    const auto it = quests_.find(questId);
    if (it == quests_.end() || !it->second.active || it->second.completed) return false;
    bool updated = false;
    bool allDone = true;
    for (QuestObjective& obj : it->second.objectives) {
        if (obj.id == objectiveId) {
            obj.progress = std::clamp(obj.progress + delta, 0, obj.required);
            updated = true;
        }
        if (!obj.completed()) allDone = false;
    }
    if (updated && allDone && !it->second.objectives.empty()) {
        it->second.completed = true;
        it->second.active = false;
    }
    return updated;
}

const Quest* QuestTracker::find(const std::string& questId) const {
    const auto it = quests_.find(questId);
    return it != quests_.end() ? &it->second : nullptr;
}

bool QuestTracker::isCompleted(const std::string& questId) const {
    const Quest* q = find(questId);
    return q != nullptr && q->completed;
}

} // namespace lumora
