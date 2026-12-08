#pragma once

#include "core/Error.hpp"
#include "runtime/GameUi.hpp"
#include "runtime/UiScreens.hpp"
#include "runtime/InputActions.hpp"
#include "runtime/SaveData.hpp"

#include <lumora/Script.hpp>

#include <entt/entity/entity.hpp>
#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace lumora {

class AnimationSystem;
class PlutoHost;
class PlutoInstance;
namespace visual {
class Graph;
class GraphInstance;
}
namespace net {
class NetSession;
struct NetScriptEvent;
}
class AudioWorld;
class InputState;
struct HudCanvas;
struct DebugDraw;
class PhysicsWorld;
class Scene;
struct ScriptComponent;

/// The behaviour instances of one simulation: one per entity with a ScriptComponent. A
/// behaviour is one of two kinds, chosen by the Behaviour field:
///   - "Scripts/Player.pluto": a Pluto script (runtime/PlutoScript.hpp), reloaded when the file changes;
///   - "Content/Door.lgraph": a visual script (runtime/VisualScript.hpp), reloaded likewise.
/// Instances are created (and start() runs) on the first update.
class ScriptRunner {
public:
    enum class Kind { Pluto, Graph, Unsupported };
    [[nodiscard]] static Kind kindOf(std::string_view behaviour) noexcept;

    ScriptRunner(Scene& scene, const InputState* input);
    ~ScriptRunner();
    ScriptRunner(const ScriptRunner&) = delete;
    ScriptRunner& operator=(const ScriptRunner&) = delete;

    /// Runs every behaviour's update(); then removes entities scripts destroyed and starts
    /// behaviours on entities that appeared (clones).
    void update(float dt, double simulatedSeconds);
    /// Calls onCollision on both entities of each pair that has a behaviour.
    void dispatchCollisions(const std::vector<std::pair<entt::entity, entt::entity>>& pairs);
    /// Network games: an RPC (to the behaviours of its entity, or all of them) or a player event
    /// (to every behaviour).
    void dispatchNetwork(const net::NetScriptEvent& event);
    void setInput(const InputState* input) noexcept { context_.input = input; }
    void setPhysics(PhysicsWorld* physics) noexcept { context_.physics = physics; }
    void setAudio(AudioWorld* audio) noexcept { context_.audio = audio; }
    void setAnimation(AnimationSystem* animation) noexcept { context_.animation = animation; }
    void setHud(HudCanvas* hud) noexcept { context_.hud = hud; }
    void setDebugDraw(DebugDraw* debug) noexcept { context_.debug = debug; }
    /// Project folder that spawn("Content/Prefabs/X.lprefab") resolves against.
    /// Also reads the project's input settings (Config/Input.json).
    void setProjectRoot(std::filesystem::path root);
    void setSaveData(SaveData* save) noexcept { context_.save = save; }
    void setNavigation(class NavigationWorld* navigation) noexcept { context_.navigation = navigation; }
    void setLocalization(class Localization* localization) noexcept { context_.localization = localization; }
    void setTimelines(class TimelineSystem* timelines) noexcept { context_.timelines = timelines; }
    void setNetwork(net::NetSession* network) noexcept { context_.net = network; }
    /// 1 if a behaviour asked for the game menu since the last call, 2 for its settings page, else 0.
    [[nodiscard]] int takeMenuRequest() noexcept { return std::exchange(context_.menuRequested, 0); }
    void setMenuOpen(bool open) noexcept { context_.menuOpen = open; }
    /// Per-frame Pluto VM & scripting telemetry exposed to the editor Profiler.
    struct Stats {
        double updateMs = 0.0;
        double gcMs = 0.0;
        double gcMemoryKiB = 0.0;
        std::size_t instanceCount = 0;
    };

    [[nodiscard]] std::size_t instanceCount() const noexcept { return instances_.size(); }
    [[nodiscard]] Stats stats() const noexcept { return stats_; }
    /// The scene a behaviour asked for with loadScene() (project-relative), once; empty if none.
    [[nodiscard]] std::string takeSceneRequest() { return std::exchange(context_.pendingScene, {}); }
    /// Immediately reloads an open .lui UI document if it is currently displayed.
    bool reloadUi(const std::filesystem::path& file) { return context_.screens.reload(file); }
    /// Opens or updates an in-memory UI document so Play mode can display live UI Editor documents.
    bool openUiDocument(const std::string& key, UiDocument document) {
        return context_.screens.openDocument(key, std::move(document));
    }
    /// Immediately hot-reloads a Pluto (.pluto) script or shared module in a running simulation
    /// without stopping Play mode. Returns true if at least one behaviour was reloaded.
    bool reloadScript(const std::filesystem::path& file);
    /// Executes a Pluto snippet inside this runner's PlutoHost (creating it if needed).
    bool runPluto(const std::string& code, std::string& error);
    /// Destroys every behaviour instance; new ones are created on the next update (after the
    /// scene was replaced).
    void restart();

    // EngineApi::context: what the C callbacks reach (public for the callback functions).
    struct Context {
        Scene* scene = nullptr;
        const InputState* input = nullptr;
        PhysicsWorld* physics = nullptr;
        AudioWorld* audio = nullptr;
        AnimationSystem* animation = nullptr;
        HudCanvas* hud = nullptr;
        DebugDraw* debug = nullptr;
        std::filesystem::path projectRoot;
        std::unordered_map<std::string, std::shared_ptr<const nlohmann::json>> prefabs;  // loaded once
        std::vector<entt::entity> pendingDestroy;
        std::vector<entt::entity> oneShotAudio;
        std::string pendingScene;  // loadScene() request, handled by the Simulation
        GameUi ui;
        UiScreens screens;  // UI documents (.lui) opened by behaviours
        InputActions actions = InputActions::defaults();
        SaveData* save = nullptr;
        class NavigationWorld* navigation = nullptr;
        class Localization* localization = nullptr;
        class TimelineSystem* timelines = nullptr;
        net::NetSession* net = nullptr;
        int menuRequested = 0;  // 1 openGameMenu(), 2 openGameSettings(); handled by the host
        bool menuOpen = false;       // set by the host
        double time = 0.0;
        std::string nameScratch;
    };

private:
    struct Instance {
        Instance(std::uint64_t e, std::string b, Kind k);
        Instance(Instance&&) noexcept;
        Instance& operator=(Instance&&) noexcept;
        ~Instance();
        std::uint64_t entity;
        std::string behaviour;
        Kind kind;
        std::unique_ptr<PlutoInstance> pluto;
        std::unique_ptr<visual::GraphInstance> graph;
    };
    // Lua and visual script behaviours behind one interface; false = failed (then disabled).
    bool callStart(Instance& instance);
    bool callUpdate(Instance& instance, float dt);
    bool callCollision(Instance& instance, std::uint64_t other);
    bool callNetwork(Instance& instance, const net::NetScriptEvent& event);
    void release(Instance& instance);  // destroys the behaviour object
    [[nodiscard]] std::string errorOf(const Instance& instance) const;
    void startFrom(std::size_t first);   // start() on instances_[first..], dropping failures
    void checkScriptFiles(double now);   // hot reload of .lua / .lgraph files
    void restartBehaviour(const std::string& behaviour);
    std::shared_ptr<const visual::Graph> graph(const std::string& file, std::string& error);

    void createInstances();
    void syncSceneUiScreens();
    void startNewInstances();  // behaviours on entities without one yet (e.g. clones)
    bool createInstance(entt::entity entity, const ScriptComponent& script);
    void finishStep();
    void destroyInstances();
    void reportFailure(const Instance& instance, const char* phase);

    Scene& scene_;
    Context context_;
    script::EngineApi api_{};
    std::unique_ptr<PlutoHost> pluto_;  // created with the first Pluto behaviour
    struct GraphEntry {
        std::shared_ptr<const visual::Graph> graph;  // null: failed to load
        std::filesystem::file_time_type modified;
    };
    std::unordered_map<std::string, GraphEntry> graphs_;
    double nextFileCheck_ = 0.0;
    std::vector<Instance> instances_;
    std::unordered_set<std::uint64_t> scripted_;  // entities that got an instance (or were skipped)
    std::unordered_map<std::uint64_t, std::string> sceneUiScreens_;  // entity -> opened .lui key
    bool created_ = false;
    Stats stats_{};
};

} // namespace lumora
