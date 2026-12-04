#pragma once

#include <glm/vec2.hpp>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace lumora {

// ---- 1. Animation State Machine & Blend Trees -------------------------------------------------

struct AnimState {
    std::string name;
    std::string clip;
    bool loop = true;
    float speed = 1.0f;
};

struct AnimTransition {
    std::string from;
    std::string to;
    std::string param;
    float threshold = 0.0f;
    bool greater = true;  // true: param > threshold, false: param < threshold
    float blendDuration = 0.2f;
};

struct BlendPoint2D {
    std::string clip;
    glm::vec2 position{0.0f};
};

/// Parameter-driven Animation State Machine with smooth crossfade blending and 2D blendspace weights.
class AnimationStateMachine {
public:
    void addState(AnimState state);
    void addTransition(AnimTransition transition);
    void setInitialState(std::string_view name);
    void setFloat(std::string_view param, float value);
    void setBool(std::string_view param, bool value);
    void update(float dt);

    [[nodiscard]] const std::string& currentState() const noexcept { return current_; }
    [[nodiscard]] const std::string& previousState() const noexcept { return previous_; }
    [[nodiscard]] float blendAlpha() const noexcept { return blendAlpha_; }
    [[nodiscard]] bool isBlending() const noexcept { return !previous_.empty() && blendAlpha_ < 1.0f; }

    /// Computes normalized inverse-distance weights for a 2D blend tree (e.g. Strafe X / Forward Y).
    [[nodiscard]] static std::vector<float> evaluateBlendSpace2D(const std::vector<BlendPoint2D>& points,
                                                                 const glm::vec2& sample);

private:
    std::unordered_map<std::string, AnimState> states_;
    std::vector<AnimTransition> transitions_;
    std::unordered_map<std::string, float> params_;
    std::string current_;
    std::string previous_;
    float blendElapsed_ = 0.0f;
    float blendDuration_ = 0.0f;
    float blendAlpha_ = 1.0f;
};

// ---- 2. AI Behavior Tree Runtime --------------------------------------------------------------

enum class BtStatus : std::uint8_t { Success, Failure, Running };

struct BtBlackboard {
    std::unordered_map<std::string, std::variant<bool, float, std::string>> values;

    void setBool(const std::string& key, bool v) { values[key] = v; }
    void setFloat(const std::string& key, float v) { values[key] = v; }
    void setString(const std::string& key, std::string v) { values[key] = std::move(v); }

    [[nodiscard]] bool getBool(const std::string& key, bool fallback = false) const;
    [[nodiscard]] float getFloat(const std::string& key, float fallback = 0.0f) const;
    [[nodiscard]] std::string getString(const std::string& key, std::string fallback = {}) const;
};

class BtNode {
public:
    virtual ~BtNode() = default;
    virtual BtStatus tick(BtBlackboard& bb, float dt) = 0;
};

class BtSequence final : public BtNode {
public:
    explicit BtSequence(std::vector<std::unique_ptr<BtNode>> children) : children_(std::move(children)) {}
    BtStatus tick(BtBlackboard& bb, float dt) override;
private:
    std::vector<std::unique_ptr<BtNode>> children_;
};

class BtSelector final : public BtNode {
public:
    explicit BtSelector(std::vector<std::unique_ptr<BtNode>> children) : children_(std::move(children)) {}
    BtStatus tick(BtBlackboard& bb, float dt) override;
private:
    std::vector<std::unique_ptr<BtNode>> children_;
};

class BtInverter final : public BtNode {
public:
    explicit BtInverter(std::unique_ptr<BtNode> child) : child_(std::move(child)) {}
    BtStatus tick(BtBlackboard& bb, float dt) override;
private:
    std::unique_ptr<BtNode> child_;
};

class BtAction final : public BtNode {
public:
    explicit BtAction(std::function<BtStatus(BtBlackboard&, float)> fn) : fn_(std::move(fn)) {}
    BtStatus tick(BtBlackboard& bb, float dt) override { return fn_ ? fn_(bb, dt) : BtStatus::Failure; }
private:
    std::function<BtStatus(BtBlackboard&, float)> fn_;
};

// ---- 3. Save/Load Slot System -----------------------------------------------------------------

/// JSON slot-based Save/Load system for gameplay state and progression.
class SaveSystem {
public:
    explicit SaveSystem(std::filesystem::path saveDir);

    bool saveSlot(std::string_view slotName, const nlohmann::json& data) const;
    [[nodiscard]] std::optional<nlohmann::json> loadSlot(std::string_view slotName) const;
    bool deleteSlot(std::string_view slotName) const;
    [[nodiscard]] std::vector<std::string> listSlots() const;

private:
    [[nodiscard]] std::filesystem::path slotPath(std::string_view slotName) const;
    std::filesystem::path saveDir_;
};

// ---- 4. Input Action Map & Rebinding ----------------------------------------------------------

struct InputBinding {
    std::string device;  // "keyboard", "mouse", "gamepad"
    std::string code;    // e.g. "Space", "KeyW", "GamepadSouth"
};

/// Named gameplay actions with runtime keyboard/gamepad rebinding and JSON serialization.
class InputActionMap {
public:
    void bind(const std::string& action, InputBinding binding);
    void rebind(const std::string& action, InputBinding newBinding);
    void clear(const std::string& action);
    [[nodiscard]] std::vector<InputBinding> bindingsFor(const std::string& action) const;
    [[nodiscard]] bool matches(const std::string& action, std::string_view device, std::string_view code) const;

    [[nodiscard]] nlohmann::json toJson() const;
    void fromJson(const nlohmann::json& j);

private:
    std::unordered_map<std::string, std::vector<InputBinding>> actions_;
};

// ---- 5. Dialogue & Quest System ---------------------------------------------------------------

struct DialogueChoice {
    std::string text;
    std::string nextNodeId;
    std::string requiredFlag;
    std::string setFlag;
};

struct DialogueNode {
    std::string id;
    std::string speaker;
    std::string text;
    std::vector<DialogueChoice> choices;
};

class DialogueGraph {
public:
    void addNode(DialogueNode node);
    bool start(std::string_view nodeId);
    [[nodiscard]] const DialogueNode* current() const;
    [[nodiscard]] std::vector<DialogueChoice> availableChoices() const;
    bool choose(std::size_t availableIndex);
    void setFlag(const std::string& flag, bool value = true) { flags_[flag] = value; }
    [[nodiscard]] bool hasFlag(const std::string& flag) const;

private:
    std::unordered_map<std::string, DialogueNode> nodes_;
    std::unordered_map<std::string, bool> flags_;
    std::string currentId_;
};

struct QuestObjective {
    std::string id;
    std::string description;
    int required = 1;
    int progress = 0;
    [[nodiscard]] bool completed() const noexcept { return progress >= required; }
};

struct Quest {
    std::string id;
    std::string title;
    bool active = false;
    bool completed = false;
    std::vector<QuestObjective> objectives;
};

class QuestTracker {
public:
    void registerQuest(Quest quest);
    bool startQuest(const std::string& questId);
    bool advanceObjective(const std::string& questId, const std::string& objectiveId, int delta = 1);
    [[nodiscard]] const Quest* find(const std::string& questId) const;
    [[nodiscard]] bool isCompleted(const std::string& questId) const;

private:
    std::unordered_map<std::string, Quest> quests_;
};

} // namespace lumora
