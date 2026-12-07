#include "editor/PlutoAnalyzer.hpp"
#include "runtime/PlutoScript.hpp"

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <unordered_map>

namespace lumora::editor {

namespace {

constexpr std::string_view kPlutoDefs = R"lua(
-- Pluto 0.2.5 (Lua 5.4.8 fork) built-in API definitions
-- Globals: Pluto, Behaviour, vec3, print, require, math, table, string, coroutine, utf8
)lua";

struct ApiEntry {
    std::string_view label;
    std::string_view typeText;
    std::string_view kind;
    bool addParens = false;
    bool cursorInsideParens = false;
};

constexpr ApiEntry kPlutoMembers[] = {
    {"extend", "() -> Behaviour", "function", true, false},
    {"update", "(dt: number) -> ()", "function", true, true},
    {"Signal", "Signal class (new, connect, once, fire)", "module", false, false},
    {"EventBus", "Global pub/sub (subscribe, once, emit, clear)", "module", false, false},
    {"Tween", "Easing tweens (to, update, Ease)", "module", false, false},
    {"Timer", "Delayed & repeating timers (after, every, cancel)", "module", false, false},
    {"Task", "Coroutine scheduler (spawn, wait, update)", "module", false, false},
    {"Spring", "Harmonic spring solver (new, setTarget, impulse, update)", "module", false, false},
    {"Store", "Reactive state store (new, get, set, watch)", "module", false, false},
    {"StateMachine", "Finite state machine (new, transition, update, current)", "module", false, false},
    {"Pool", "Object pool (new, acquire, release, size)", "module", false, false},
    {"BehaviorTree", "AI Behavior Tree builder (selector, sequence, action, condition)", "module", false, false},
    {"Quest", "Quest & objective tracker (new, register, start, advance)", "module", false, false},
    {"Math", "clamp, lerp, inverseLerp, remap, damp, smoothstep, approach, sign", "module", false, false},
    {"version", "string", "field", false, false},
};

constexpr ApiEntry kBehaviourMethods[] = {
    {"position", "() -> Vec3", "method", true, false},
    {"rotation", "() -> Vec3", "method", true, false},
    {"scale", "() -> Vec3", "method", true, false},
    {"setPosition", "(v: Vec3)", "method", true, true},
    {"setRotation", "(v: Vec3)", "method", true, true},
    {"setScale", "(v: Vec3)", "method", true, true},
    {"moveBy", "(v: Vec3)", "method", true, true},
    {"rotateBy", "(v: Vec3)", "method", true, true},
    {"velocity", "() -> Vec3", "method", true, false},
    {"setVelocity", "(v: Vec3)", "method", true, true},
    {"addForce", "(v: Vec3)", "method", true, true},
    {"addImpulse", "(v: Vec3)", "method", true, true},
    {"setVelocity2D", "(vx, vy)", "method", true, true},
    {"raycast", "(origin, dir, maxDist)", "method", true, true},
    {"raycast2D", "(ox, oy, dx, dy, maxDist)", "method", true, true},
    {"shakeCamera2D", "(intensity?, duration?) -> boolean", "method", true, true},
    {"setCamera2DTarget", "(target) -> boolean", "method", true, true},
    {"setLight2D", "(intensity?, radius?, entity?) -> boolean", "method", true, true},
    {"setJointMotor", "(speed, force, entity?) -> boolean", "method", true, true},
    {"attachJoint", "(target, type?, maxDist?, spring?, entity?) -> boolean", "method", true, true},
    {"breakJoint", "(entity?) -> boolean", "method", true, false},
    {"keyDown", "(key) -> boolean", "method", true, true},
    {"keyPressed", "(key) -> boolean", "method", true, true},
    {"find", "(name) -> Entity?", "method", true, true},
    {"spawn", "(prefab, pos?) -> Entity?", "method", true, true},
    {"destroy", "(entity?)", "method", true, false},
    {"loadScene", "(path) -> boolean", "method", true, true},
    {"playSound", "(clip)", "method", true, true},
    {"param", "(name, fallback?) -> number", "method", true, true},
};

constexpr ApiEntry kVec3Members[] = {
    {"zero", "() -> Vec3", "function", true, false},
    {"up", "() -> Vec3", "function", true, false},
    {"forward", "() -> Vec3", "function", true, false},
    {"right", "() -> Vec3", "function", true, false},
};

constexpr ApiEntry kGlobals[] = {
    {"Pluto", "Pluto standard gameplay framework", "module", false, false},
    {"Behaviour", "Base gameplay behaviour class", "class", false, false},
    {"vec3", "(x?, y?, z?) -> Vec3", "function", true, true},
    {"print", "(...) -> ()", "function", true, true},
    {"require", "(module: string) -> any", "function", true, true},
    {"math", "Lua 5.4 math library", "module", false, false},
    {"table", "Lua 5.4 table library", "module", false, false},
    {"string", "Lua 5.4 string library", "module", false, false},
    {"coroutine", "Lua 5.4 coroutine library", "module", false, false},
};

bool isIdentChar(char c) noexcept {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

std::string lineAt(const std::string& source, int targetLine) {
    int line = 1;
    std::size_t start = 0;
    while (line < targetLine && start < source.size()) {
        const std::size_t nl = source.find('\n', start);
        if (nl == std::string::npos) return {};
        start = nl + 1;
        ++line;
    }
    if (line != targetLine) return {};
    const std::size_t end = source.find('\n', start);
    return source.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

bool startsWithCaseInsensitive(std::string_view text, std::string_view prefix) {
    if (prefix.size() > text.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i])) != std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

} // namespace

struct PlutoAnalyzer::Impl {
    std::filesystem::path projectRoot;
};

PlutoAnalyzer::PlutoAnalyzer() : impl_(new Impl()) {}
PlutoAnalyzer::~PlutoAnalyzer() { delete impl_; }

void PlutoAnalyzer::setProjectRoot(std::filesystem::path root) {
    impl_->projectRoot = std::move(root);
}

std::vector<PlutoDiagnostic> PlutoAnalyzer::analyze(const std::string& modulePath,
                                                  const std::string& source) {
    std::vector<PlutoDiagnostic> out;
    lua_State* L = luaL_newstate();
    if (L == nullptr) return out;

    const std::string chunkName = modulePath.empty() ? "=script.pluto" : ("=" + modulePath);
    const std::string preprocessed = preprocessPlutoSource(source);
    const int status = luaL_loadbufferx(L, preprocessed.data(), preprocessed.size(), chunkName.c_str(), "t");
    if (status != LUA_OK) {
        const char* raw = lua_tostring(L, -1);
        std::string msg = raw != nullptr ? raw : "syntax error";
        int errLine = 1;
        // Pluto error format: "syntax error: <chunk>:<line>: <message>"
        for (std::size_t pos = 0; (pos = msg.find(':', pos)) != std::string::npos; ++pos) {
            const std::size_t nextColon = msg.find(':', pos + 1);
            if (nextColon == std::string::npos || nextColon == pos + 1) continue;
            int parsed = 0;
            const auto [ptr, ec] = std::from_chars(msg.data() + pos + 1, msg.data() + nextColon, parsed);
            if (ec == std::errc{} && ptr == msg.data() + nextColon && parsed > 0) {
                errLine = parsed;
                const std::size_t nl = msg.find('\n', nextColon + 1);
                msg = msg.substr(nextColon + 1, nl == std::string::npos ? std::string::npos : nl - (nextColon + 1));
                while (!msg.empty() && msg.front() == ' ') msg.erase(msg.begin());
                break;
            }
        }
        PlutoDiagnostic diag;
        diag.line = errLine;
        diag.column = 1;
        diag.endLine = errLine;
        diag.endColumn = 2;
        diag.isError = true;
        diag.code = "SyntaxError";
        diag.message = std::move(msg);
        out.push_back(std::move(diag));
    }
    lua_close(L);
    return out;
}

std::vector<PlutoCompletion> PlutoAnalyzer::complete(const std::string&,
                                                   const std::string& source,
                                                   int line,
                                                   int column) {
    std::vector<PlutoCompletion> out;
    const std::string text = lineAt(source, line);
    const std::size_t col = std::min(static_cast<std::size_t>(std::max(column - 1, 0)), text.size());

    std::size_t wordStart = col;
    while (wordStart > 0 && isIdentChar(text[wordStart - 1])) --wordStart;
    const std::string_view prefix(text.data() + wordStart, col - wordStart);

    char sep = '\0';
    std::string_view owner;
    if (wordStart > 0 && (text[wordStart - 1] == '.' || text[wordStart - 1] == ':')) {
        sep = text[wordStart - 1];
        std::size_t ownerEnd = wordStart - 1;
        std::size_t ownerStart = ownerEnd;
        while (ownerStart > 0 && isIdentChar(text[ownerStart - 1])) --ownerStart;
        owner = std::string_view(text.data() + ownerStart, ownerEnd - ownerStart);
    }

    auto emit = [&](const ApiEntry* entries, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) {
            if (!startsWithCaseInsensitive(entries[i].label, prefix)) continue;
            PlutoCompletion c;
            c.label = std::string(entries[i].label);
            c.typeText = std::string(entries[i].typeText);
            c.kind = std::string(entries[i].kind);
            c.addParens = entries[i].addParens;
            c.cursorInsideParens = entries[i].cursorInsideParens;
            c.replaceDotWithColon = (sep == '.' && entries[i].kind == "method");
            out.push_back(std::move(c));
        }
    };

    if (owner == "Pluto") {
        emit(kPlutoMembers, std::size(kPlutoMembers));
    } else if (owner == "self" || owner == "Behaviour") {
        emit(kBehaviourMethods, std::size(kBehaviourMethods));
    } else if (owner == "vec3") {
        emit(kVec3Members, std::size(kVec3Members));
    } else if (owner.empty()) {
        emit(kGlobals, std::size(kGlobals));
    }
    return out;
}

std::optional<std::string> PlutoAnalyzer::hoverType(const std::string&,
                                                   const std::string& source,
                                                   int line,
                                                   int column) {
    const std::string text = lineAt(source, line);
    if (text.empty()) return std::nullopt;
    const std::size_t col = std::min(static_cast<std::size_t>(std::max(column - 1, 0)), text.size() - 1);
    if (!isIdentChar(text[col])) return std::nullopt;

    std::size_t start = col;
    while (start > 0 && isIdentChar(text[start - 1])) --start;
    std::size_t end = col + 1;
    while (end < text.size() && isIdentChar(text[end])) ++end;
    const std::string_view word(text.data() + start, end - start);

    auto search = [&](const ApiEntry* entries, std::size_t count) -> std::optional<std::string> {
        for (std::size_t i = 0; i < count; ++i) {
            if (entries[i].label == word) {
                return std::string(entries[i].label) + ": " + std::string(entries[i].typeText);
            }
        }
        return std::nullopt;
    };

    if (auto r = search(kGlobals, std::size(kGlobals))) return r;
    if (auto r = search(kPlutoMembers, std::size(kPlutoMembers))) return r;
    if (auto r = search(kBehaviourMethods, std::size(kBehaviourMethods))) return r;
    if (auto r = search(kVec3Members, std::size(kVec3Members))) return r;
    return std::nullopt;
}

bool PlutoAnalyzer::definitionsLoaded() const noexcept { return true; }

std::string_view PlutoAnalyzer::definitionsSource() noexcept { return kPlutoDefs; }

} // namespace lumora::editor

