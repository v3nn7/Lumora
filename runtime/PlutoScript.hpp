// Pluto behaviours: high-performance typed Lua gameplay scripts (Pluto VM + Native CodeGen JIT).
//
//     -- Scripts/Spinner.pluto (or .pluto)
//     local Spinner = Behaviour:extend()
//
//     function Spinner:start()
//         self.speed = self:param("speed", 90)
//     end
//
//     function Spinner:update(dt: number)
//         self:rotateBy(vec3(0, self.speed * dt, 0))
//         if self:keyPressed("Space") then self:jump(6) end
//     end
//
//     return Spinner
//
// Put "Scripts/Spinner.pluto" (or ".pluto") into a Script component's Behaviour field. Pluto scripts
// are not compiled to native DLLs: saving the file reloads it, also during play. The full API is
// in runtime/LuaPrelude.pluto (embedded) and docs/SCRIPTING.md.
//
// Scripts run in a Pluto sandbox: no io, os.execute, dofile, loadfile or C modules. require("name")
// loads Scripts/name.pluto (or .pluto). load() accepts source text only (precompiled bytecode is
// rejected) and string.dump does not exist. A call that runs longer than five seconds is aborted
// by the interrupt watchdog (endless loop), and the state may hold at most 512 MB.
#pragma once

#include <lumora/Script.hpp>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

struct lua_State;
namespace lumora::net {
struct NetScriptEvent;
}

namespace lumora {

/// One Inspector-exposed script parameter parsed from `--@export`, `--@param`, or `self:param(...)`.
struct PlutoParamDecl {
    enum class Kind { Number, Bool, String, Vec3, Color, Entity, Prefab, Object };
    std::string name;
    Kind kind = Kind::Number;
    float defaultValue = 0.0f;
    std::string defaultString;
    float defaultVec3[3]{0.0f, 0.0f, 0.0f};
    bool hasRange = false;
    float minValue = 0.0f;
    float maxValue = 100.0f;
};

/// Parses `--@export <name> [type] [= default] [min..max]`, `--@param ...`, and `self:param(...)`.
[[nodiscard]] std::vector<PlutoParamDecl> parsePlutoParams(std::string_view source);

/// Expands Pluto compound assignments (`+=`, `-=`, `*=`, `/=`, `%=`, `^=`, `..=`) to standard Lua 5.4
/// while preserving exact line numbers for diagnostics and debugger breakpoints.
[[nodiscard]] std::string preprocessPlutoSource(std::string_view source);

namespace pluto_debug {

enum class Action { Continue, StepOver, StepInto, StepOut, Stop };

struct LocalVar {
    std::string name;
    std::string type;
    std::string value;
};

struct StackFrame {
    std::string file;      // normalized absolute path (or chunk label)
    std::string function;  // function name or "<main>"
    int line = 0;          // 1-based line number
};

struct PauseState {
    std::string file;
    int line = 0;
    std::vector<StackFrame> stack;
    std::vector<LocalVar> locals;
    std::vector<LocalVar> selfFields;
};

using PauseHandler = std::function<Action(const PauseState&)>;

/// Normalized lookup key for a Lua file path.
[[nodiscard]] std::string keyOf(const std::filesystem::path& file);
/// Replaces the set of 1-based breakpoint lines for a Lua file.
void setBreakpoints(const std::string& fileKey, const std::set<int>& lines);
[[nodiscard]] std::set<int> breakpoints(const std::string& fileKey);
void clearBreakpoints();
[[nodiscard]] bool hasAnyBreakpoints();
/// Installs the editor/test callback invoked when a breakpoint or step hits.
void setHandler(PauseHandler handler);
/// Resets active stepping state (called when play starts/stops).
void reset();

} // namespace pluto_debug

class PlutoHost;

/// One Lua behaviour object (a table whose metatable is the script's class).
class PlutoInstance {
public:
    ~PlutoInstance();
    PlutoInstance(const PlutoInstance&) = delete;
    PlutoInstance& operator=(const PlutoInstance&) = delete;

    bool start();
    bool update(float dt);
    bool onReload();
    bool collision(script::Entity other);
    bool network(const net::NetScriptEvent& event);  // onRpc, onPlayerJoined, ...
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    [[nodiscard]] const std::string& file() const noexcept { return file_; }

private:
    friend class PlutoHost;
    PlutoInstance(PlutoHost& host, int ref, std::string file) : host_(host), ref_(ref), file_(std::move(file)) {}
    bool call(const char* method, int kind, double number);

    PlutoHost& host_;
    int ref_;
    std::string file_;
    std::string error_;
};

/// One Lua state for a simulation: loads behaviour classes (once per file) and creates
/// instances of them. Instances must be destroyed before their host.
class PlutoHost {
public:
    PlutoHost(const script::EngineApi* api, std::filesystem::path projectRoot);
    ~PlutoHost();
    PlutoHost(const PlutoHost&) = delete;
    PlutoHost& operator=(const PlutoHost&) = delete;

    /// An instance of the behaviour in `file` (project-relative, e.g. "Scripts/Player.pluto")
    /// attached to `entity`; nullptr with `error` set if the script does not load.
    [[nodiscard]] std::unique_ptr<PlutoInstance> create(const std::string& file, script::Entity entity, std::string& error);

    /// Injects `--@export` defaults, `parameters`, and `exportedJson` fields onto `instance` (`self.<name>`).
    void applyExports(PlutoInstance& instance, std::string_view parameters, std::string_view exportedJson,
                      const std::function<script::Entity(std::string_view)>& resolveEntity = {});

    /// Rebinds an existing live instance to the freshly compiled class of its script file,
    /// preserving every field on `self` (state-preserving hot-reload in Play mode).
    bool rebindInstance(PlutoInstance& instance, std::string& error);

    /// Files whose modification time changed since they were loaded. Their classes are
    /// forgotten, so the next create() loads the new code.
    [[nodiscard]] std::vector<std::string> changedFiles();

    /// Immediately forgets the cached class for `file` (and clears `require()` module cache)
    /// so the next create() compiles and loads the updated source right away without waiting
    /// for filesystem timestamp polling. Returns true if `file` was cached.
    bool invalidateFile(const std::string& file);

    /// Immediately forgets every cached class and `require()` module (e.g. when a shared
    /// helper module is saved during Play mode). Returns the list of invalidated class files.
    [[nodiscard]] std::vector<std::string> invalidateAll();

    /// Runs a chunk of Lua in the sandbox (tests, console). Returns false with `error` set.
    bool run(const std::string& code, std::string& error);

    /// Checks Lua source syntax without executing it; returns false with `error` set on syntax error.
    [[nodiscard]] static bool checkSyntax(std::string_view code, std::string_view chunkName, std::string& error);

    /// Compiles Pluto source into Lua 5.4 binary bytecode (`lua_dump`). When `stripDebugInfo` is true,
    /// all source strings, comments, local variable names, and line tables are stripped for exported builds.
    [[nodiscard]] static bool compileBytecode(std::string_view code, std::string_view chunkName,
                                              std::vector<std::uint8_t>& outBytecode, std::string& error,
                                              bool stripDebugInfo = true);

    /// Longest time a single call may take before it is aborted.
    void setTimeLimit(std::chrono::milliseconds limit) noexcept { timeLimit_ = limit; }
    /// Most memory the Pluto state may hold; allocations beyond it fail inside the script.
    void setMemoryLimit(std::size_t bytes) noexcept { memory_.limit = bytes; }
    [[nodiscard]] std::size_t memoryUsed() const noexcept { return memory_.used; }
    /// Current Lua 5.4 GC heap size in KiB (reported directly by `lua_gc(LUA_GCCOUNT/B)`).
    [[nodiscard]] double gcMemoryKiB() const noexcept;
    /// Drives a bounded generational GC step from C++ (e.g. end of frame) to keep frame times smooth.
    void stepGarbageCollector(int kbBudget = 32) noexcept;
    /// Runs a full GC collection cycle (used on scene restart / stop).
    void collectGarbage() noexcept;
    /// True when Pluto Native CodeGen JIT is active on this CPU architecture.
    [[nodiscard]] bool nativeCodeGenActive() const noexcept { return codeGenReady_; }

    /// Byte count kept by the state's allocator.
    struct Memory {
        std::size_t used = 0;
        std::size_t limit = std::size_t{512} << 20;
    };

    // Used by the C callbacks.
    [[nodiscard]] const script::EngineApi* api() const noexcept { return api_; }
    [[nodiscard]] const std::filesystem::path& projectRoot() const noexcept { return root_; }
    [[nodiscard]] bool overDeadline() const noexcept { return std::chrono::steady_clock::now() > deadline_; }
    void extendDeadline(std::chrono::steady_clock::duration pauseDuration) noexcept { deadline_ += pauseDuration; }
    int loadClassForObject(const std::string& file, std::string& error) { return loadClass(file, error); }

private:
    friend class PlutoInstance;
    bool protectedCall(int args, int results, std::string& error);  // with traceback and deadline
    int loadClass(const std::string& file, std::string& error);     // registry ref, or LUA_NOREF

    struct ClassEntry {
        int ref;
        std::filesystem::file_time_type modified;
    };
    Memory memory_;  // before L_: the state's allocator uses it until lua_close
    lua_State* L_ = nullptr;
    bool ready_ = false;        // the prelude loaded
    bool codeGenReady_ = false; // Pluto Native CodeGen JIT initialized
    const script::EngineApi* api_;
    std::filesystem::path root_;
    std::unordered_map<std::string, ClassEntry> classes_;
    std::chrono::steady_clock::time_point deadline_;
    std::chrono::milliseconds timeLimit_{5000};
};

} // namespace lumora

