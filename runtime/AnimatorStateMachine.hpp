// Animator controllers (.lanim): a state machine that picks the Animator's clip (or 1D/2D blend
// tree) from parameters that scripts set (speed, moveX, moveY, grounded, a jump trigger...),
// crossfades between states, and supports optional layered animations with bone masks.
#pragma once

#include "core/Error.hpp"

#include <glm/vec2.hpp>
#include <nlohmann/json_fwd.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lumora {

class AnimatorStateMachine {
public:
    enum class ParamType { Float, Bool, Trigger };

    struct BlendChild {
        std::string clip;
        float threshold = 0.0f;  // 1D blend tree
        glm::vec2 pos{0.0f};     // 2D blend tree
    };

    struct BlendTree {
        enum class Type { None, OneD, TwoD };
        Type type = Type::None;
        std::string parameterX;  // "parameter" for 1D, "parameterX" for 2D
        std::string parameterY;  // 2D only
        std::vector<BlendChild> children;
    };

    struct WeightedClip {
        std::string clip;
        float weight = 1.0f;
    };

    struct LayerDef {
        std::string name;
        std::string clip;
        float weight = 1.0f;
        bool loop = true;
        float speed = 1.0f;
        bool additive = false;
        std::vector<std::string> boneMask;  // empty = full skeleton; bone names include their subtrees
    };

    struct State {
        std::string name;
        std::string clip;
        bool loop = true;
        float speed = 1.0f;
        BlendTree blendTree;
    };
    struct Condition {
        std::string parameter;
        std::string op;
        float value = 0.0f;
    };
    struct Transition {
        int from = -1;  // -1: any state
        int to = 0;
        float duration = 0.2f;
        float exitTime = 0.0f;  // 0: no exit time
        std::vector<Condition> conditions;
    };
    /// What the animator should switch to.
    struct Change {
        const State* state;
        float fadeSeconds;
    };

    [[nodiscard]] static Result<AnimatorStateMachine> parse(const nlohmann::json& document);
    [[nodiscard]] static Result<AnimatorStateMachine> load(const std::filesystem::path& file);

    /// The entry state (start of play).
    [[nodiscard]] const State* entry() const noexcept;
    [[nodiscard]] const State* current() const noexcept;

    /// kind 0 float, 1 bool, 2 trigger. False if there is no such parameter.
    bool setParameter(std::string_view name, int kind, float value);
    [[nodiscard]] float parameter(std::string_view name) const;

    /// Evaluates the current state's clip or 1D/2D blend tree weights (weights sum to 1).
    [[nodiscard]] std::vector<WeightedClip> evaluateBlendTree(const State& state) const;
    [[nodiscard]] std::vector<WeightedClip> currentBlend() const { return evaluateBlendTree(*current()); }

    /// normalizedTime: how far the current clip is (0..1, may exceed 1 for loops); finished:
    /// a non-looping clip reached its end. Returns the state to switch to, if any.
    [[nodiscard]] std::optional<Change> update(float normalizedTime, bool finished);

    [[nodiscard]] const std::vector<State>& states() const noexcept { return states_; }
    [[nodiscard]] const std::vector<LayerDef>& layers() const noexcept { return layers_; }

private:
    [[nodiscard]] bool holds(const Transition& t, float normalizedTime, bool finished) const;

    struct Param {
        ParamType type = ParamType::Float;
        float value = 0.0f;
    };
    std::unordered_map<std::string, Param> params_;
    std::vector<State> states_;
    std::vector<Transition> transitions_;
    std::vector<LayerDef> layers_;
    int entry_ = 0;
    int current_ = 0;
};

} // namespace lumora
