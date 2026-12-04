#include "editor/LuauAnalyzer.hpp"

#include <Luau/Ast.h>
#include <Luau/AstQuery.h>
#include <Luau/Autocomplete.h>
#include <Luau/BuiltinDefinitions.h>
#include <Luau/ConfigResolver.h>
#include <Luau/Error.h>
#include <Luau/FileResolver.h>
#include <Luau/Frontend.h>
#include <Luau/Linter.h>
#include <Luau/ToString.h>
#include <Luau/Type.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace lumora::editor {

namespace {

// Lumora global & behaviour type declarations loaded into Luau.Analysis so scripts written
// with `--!strict` or `--!nonstrict` type-check cleanly and get real typed completions/hovers.
// Kept strictly in sync with runtime/LuaPrelude.lua.
constexpr const char kLumoraDefs[] = R"luau(
declare extern type Vec3 with
    x: number
    y: number
    z: number
    function length(self): number
    function normalized(self): Vec3
    function dot(self, b: Vec3): number
    function cross(self, b: Vec3): Vec3
    function distance(self, b: Vec3): number
    function lerp(self, b: Vec3, t: number): Vec3
    function unpack(self): (number, number, number)
    function __add(self, b: Vec3): Vec3
    function __sub(self, b: Vec3): Vec3
    function __unm(self): Vec3
    function __mul(self, b: Vec3): Vec3
    function __mul(self, b: number): Vec3
    function __div(self, b: Vec3): Vec3
    function __div(self, b: number): Vec3
    function __eq(self, b: Vec3): boolean
    function __tostring(self): string
end

export type Vec3Init = { x: number?, y: number?, z: number? } | { number }

export type RaycastHit = {
    entity: number,
    point: Vec3,
    normal: Vec3,
    distance: number,
}

export type BehaviourBase = {
    entity: number,
    extend: (self: any) -> any,

    -- Entities and the scene
    name: (self: any, e: number?) -> string?,
    find: (self: any, name: string) -> number?,
    findAll: (self: any, name: string) -> { number },
    clone: (self: any, e: number?) -> number?,
    spawn: (self: any, prefab: string, position: Vec3?) -> number?,
    destroy: (self: any, e: number?) -> (),
    loadScene: (self: any, path: string) -> boolean,
    param: (self: any, name: string, fallback: number?) -> number,
    exists: (self: any, e: number?) -> boolean,

    -- Transform
    position: (self: any) -> Vec3,
    rotation: (self: any) -> Vec3,
    scale: (self: any) -> Vec3,
    positionOf: (self: any, e: number) -> Vec3,
    rotationOf: (self: any, e: number) -> Vec3,
    setPosition: (self: any, v: Vec3) -> (),
    setRotation: (self: any, v: Vec3) -> (),
    setScale: (self: any, v: Vec3) -> (),
    setPositionOf: (self: any, e: number, v: Vec3) -> (),
    setRotationOf: (self: any, e: number, v: Vec3) -> (),
    moveBy: (self: any, v: Vec3) -> (),
    rotateBy: (self: any, v: Vec3) -> (),

    -- Physics
    velocity: (self: any, e: number?) -> Vec3,
    setVelocity: (self: any, v: Vec3, e: number?) -> (),
    addForce: (self: any, v: Vec3, e: number?) -> (),
    addImpulse: (self: any, v: Vec3, e: number?) -> (),
    raycast: (self: any, origin: Vec3, direction: Vec3, maxDistance: number?) -> RaycastHit?,
    setVelocity2D: (self: any, vx: number, vy: number, e: number?) -> (),
    addForce2D: (self: any, fx: number, fy: number, e: number?) -> (),
    addImpulse2D: (self: any, ix: number, iy: number, e: number?) -> (),
    raycast2D: (self: any, ox: number, oy: number, dx: number, dy: number, maxDistance: number?) -> RaycastHit?,
    setSpriteFrame: (self: any, frame: number, e: number?) -> boolean,
    spriteFrame: (self: any, e: number?) -> number,
    setSpriteFlip: (self: any, flipX: boolean, flipY: boolean, e: number?) -> boolean,
    playSpriteAnim: (self: any, startFrame: number, frameCount: number, fps: number?, loop: boolean?, e: number?) -> boolean,
    stopSpriteAnim: (self: any, e: number?) -> boolean,
    shakeCamera2D: (self: any, intensity: number?, duration: number?) -> boolean,
    setCamera2DTarget: (self: any, target: any) -> boolean,
    setLight2D: (self: any, intensity: number?, radius: number?, e: number?) -> boolean,

    -- Character controller
    move: (self: any, velocity: Vec3) -> (),
    jump: (self: any, speed: number?) -> boolean,
    grounded: (self: any) -> boolean,

    -- Vehicles and ragdolls
    drive: (self: any, throttle: number, steering: number, brake: number?, handbrake: number?) -> (),
    vehicleSpeed: (self: any) -> number,
    setRagdoll: (self: any, active: boolean) -> (),
    isRagdoll: (self: any) -> boolean,

    -- Input
    keyDown: (self: any, key: string) -> boolean,
    keyPressed: (self: any, key: string) -> boolean,
    mouseDown: (self: any, button: string?) -> boolean,
    mousePressed: (self: any, button: string?) -> boolean,
    mouseReleased: (self: any, button: string?) -> boolean,
    mouseDelta: (self: any) -> Vec3,
    mousePosition: (self: any) -> Vec3,
    action: (self: any, name: string) -> boolean,
    actionPressed: (self: any, name: string) -> boolean,
    axis: (self: any, name: string) -> number,
    gamepadConnected: (self: any) -> boolean,
    gamepadButton: (self: any, button: string) -> boolean,
    gamepadPressed: (self: any, button: string) -> boolean,
    gamepadAxis: (self: any, axis: string) -> number,

    -- Time and logging
    time: (self: any) -> number,
    log: (self: any, ...any) -> (),
    warn: (self: any, ...any) -> (),

    -- Timers
    after: (self: any, seconds: number, fn: (self: any) -> ()) -> number,
    every: (self: any, seconds: number, fn: (self: any) -> ()) -> number,
    cancelTimer: (self: any, id: number) -> (),

    -- Audio, animation, particles, rendering
    playSound: (self: any, e: number?) -> (),
    stopSound: (self: any, e: number?) -> (),
    soundPlaying: (self: any, e: number?) -> boolean,
    playAnimation: (self: any, clip: string?) -> boolean,
    stopAnimation: (self: any) -> (),
    animationPlaying: (self: any) -> boolean,
    crossfadeAnimation: (self: any, clip: string, seconds: number?) -> boolean,
    setAnimFloat: (self: any, name: string, value: number) -> (),
    setAnimBool: (self: any, name: string, value: boolean) -> (),
    setAnimTrigger: (self: any, name: string) -> (),
    animState: (self: any) -> string,
    emitParticles: (self: any, count: number?, e: number?) -> (),
    setParticlesPlaying: (self: any, playing: boolean, e: number?) -> (),
    particleCount: (self: any, e: number?) -> number,
    setColor: (self: any, rgb: Vec3, e: number?) -> (),
    setMaterial: (self: any, path: string?, e: number?) -> boolean,

    -- HUD
    screenSize: (self: any) -> (number, number),
    drawRect: (self: any, x: number, y: number, w: number, h: number, color: Vec3?, alpha: number?) -> (),
    drawText: (self: any, text: any, x: number, y: number, size: number?, color: Vec3?, alpha: number?) -> (),
    drawTextCentered: (self: any, text: any, x: number, y: number, size: number?, color: Vec3?, alpha: number?) -> (),
    drawTextRight: (self: any, text: any, x: number, y: number, size: number?, color: Vec3?, alpha: number?) -> (),
    drawImage: (self: any, texture: string, x: number, y: number, w: number, h: number, color: Vec3?, alpha: number?) -> (),
    drawTextFont: (self: any, text: any, font: string, x: number, y: number, size: number?, color: Vec3?, alpha: number?) -> (),

    -- Audio mixer buses
    setBusVolume: (self: any, bus: string, volume: number) -> (),
    busVolume: (self: any, bus: string) -> number,
    setBusMuted: (self: any, bus: string, muted: boolean) -> (),
    busMuted: (self: any, bus: string) -> boolean,

    -- UI documents (.lui)
    openUi: (self: any, path: string) -> boolean,
    closeUi: (self: any, path: string?) -> (),
    uiOpen: (self: any, path: string) -> boolean,
    uiClicked: (self: any, name: string) -> boolean,
    uiChanged: (self: any, name: string) -> boolean,
    uiValue: (self: any, name: string) -> number,
    setUiValue: (self: any, name: string, value: number) -> (),
    setUiText: (self: any, name: string, text: any) -> (),
    setUiVisible: (self: any, name: string, visible: boolean) -> (),
    uiText: (self: any, name: string) -> string,

    -- Network games
    hostGame: (self: any, port: number?, password: string?) -> boolean,
    joinGame: (self: any, address: string, password: string?) -> boolean,
    leaveGame: (self: any) -> (),
    networkState: (self: any) -> string,
    isServer: (self: any) -> boolean,
    isClient: (self: any) -> boolean,
    playerId: (self: any) -> number,
    players: (self: any) -> { number },
    ping: (self: any) -> number,
    networkError: (self: any) -> string,
    rpc: (self: any, name: string, data: any?, target: string?) -> boolean,
    rpcOn: (self: any, entity: number, name: string, data: any?, target: string?) -> boolean,
    rpcGame: (self: any, name: string, data: any?, target: string?) -> boolean,
    owner: (self: any, e: number?) -> number,
    setOwner: (self: any, e: number, player: number) -> boolean,
    hasAuthority: (self: any, e: number?) -> boolean,
    isNetworked: (self: any, e: number?) -> boolean,
    setNetNumber: (self: any, key: string, value: number, e: number?) -> boolean,
    netNumber: (self: any, key: string, fallback: number?, e: number?) -> number,
    setNetText: (self: any, key: string, text: any, e: number?) -> boolean,
    netText: (self: any, key: string, fallback: string?, e: number?) -> string,
    setGameNumber: (self: any, key: string, value: number) -> boolean,
    gameNumber: (self: any, key: string, fallback: number?) -> number,
    setGameText: (self: any, key: string, text: any) -> boolean,
    gameText: (self: any, key: string, fallback: string?) -> string,

    -- Immediate-mode UI widgets
    button: (self: any, text: string, x: number, y: number, w: number?, h: number?) -> boolean,
    checkbox: (self: any, text: string, value: boolean, x: number, y: number, w: number?, h: number?) -> (boolean, boolean),
    slider: (self: any, text: string, value: number, min: number, max: number, x: number, y: number, w: number?, h: number?) -> (number, boolean),
    panel: (self: any, x: number, y: number, w: number, h: number) -> (),
    uiStyle: (self: any, accent: Vec3, fontSize: number?) -> (),

    -- Debug drawing
    debugLine: (self: any, a: Vec3, b: Vec3, color: Vec3?) -> (),
    debugBox: (self: any, center: Vec3, halfSize: Vec3, color: Vec3?) -> (),
    debugSphere: (self: any, center: Vec3, radius: number, color: Vec3?) -> (),

    -- Navigation
    findPath: (self: any, from: Vec3, to: Vec3) -> { Vec3 },
    moveTo: (self: any, target: Vec3) -> boolean,
    stopMoving: (self: any) -> (),
    isMoving: (self: any) -> boolean,

    -- Saved game data
    saveNumber: (self: any, key: string, value: number) -> (),
    loadNumber: (self: any, key: string, fallback: number?) -> number,
    saveText: (self: any, key: string, value: any) -> (),
    loadText: (self: any, key: string, fallback: string?) -> string,
    hasSave: (self: any, key: string) -> boolean,
    deleteSave: (self: any, key: string) -> (),
    deleteAllSaves: (self: any) -> (),

    -- Localization, game menu, timelines
    tr: (self: any, key: string) -> string,
    setLanguage: (self: any, code: string) -> boolean,
    language: (self: any) -> string,
    openGameMenu: (self: any) -> (),
    openGameSettings: (self: any) -> (),
    gameMenuOpen: (self: any) -> boolean,
    playTimeline: (self: any, e: number?) -> boolean,
    stopTimeline: (self: any, e: number?) -> (),
    timelinePlaying: (self: any, e: number?) -> boolean,
    timelineTime: (self: any, e: number?) -> number,
    timelineEvent: (self: any, name: string) -> boolean,
}

declare Behaviour: BehaviourBase
declare vec3: (() -> Vec3)
    & ((n: number) -> Vec3)
    & ((x: number, y: number, z: number) -> Vec3)
    & ((t: Vec3Init) -> Vec3)
    & {
        zero: () -> Vec3,
        up: () -> Vec3,
        forward: () -> Vec3,
        right: () -> Vec3,
    }
)luau";

std::optional<std::string> readTextFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string normalizeModuleKey(const std::string& path) {
    std::string key = path;
    std::replace(key.begin(), key.end(), '\\', '/');
    return key;
}

std::string entryKindLabel(Luau::AutocompleteEntryKind kind) {
    using K = Luau::AutocompleteEntryKind;
    switch (kind) {
        case K::Property: return "property";
        case K::Binding: return "local";
        case K::Keyword: return "keyword";
        case K::String: return "string";
        case K::Type: return "type";
        case K::Module: return "module";
        case K::GeneratedFunction: return "function";
        case K::RequirePath: return "require";
        case K::HotComment: return "directive";
    }
    return {};
}

class LumoraFileResolver final : public Luau::FileResolver {
public:
    std::filesystem::path projectRoot;
    std::unordered_map<std::string, std::string> overlays;

    std::optional<Luau::SourceCode> readSource(const Luau::ModuleName& name) override {
        if (const auto it = overlays.find(name); it != overlays.end()) {
            return Luau::SourceCode{it->second, Luau::SourceCode::Module};
        }
        std::filesystem::path diskPath(name);
        if (!diskPath.is_absolute() && !projectRoot.empty()) {
            diskPath = projectRoot / diskPath;
        }
        if (auto text = readTextFile(diskPath)) {
            return Luau::SourceCode{std::move(*text), Luau::SourceCode::Module};
        }
        return std::nullopt;
    }

    std::optional<Luau::ModuleInfo> resolveModule(const Luau::ModuleInfo* /*context*/,
                                                  Luau::AstExpr* expr,
                                                  const Luau::TypeCheckLimits& /*limits*/) override {
        auto* str = expr ? expr->as<Luau::AstExprConstantString>() : nullptr;
        if (str == nullptr || projectRoot.empty()) return std::nullopt;
        std::string req(str->value.data, str->value.size);
        std::replace(req.begin(), req.end(), '.', '/');
        if (req.find("..") != std::string::npos) return std::nullopt;
        std::error_code ec;
        for (const char* ext : {".luau", ".lua"}) {
            const std::filesystem::path candidate = projectRoot / "Scripts" / (req + ext);
            const std::string key = normalizeModuleKey(candidate.string());
            if (overlays.contains(key) || std::filesystem::is_regular_file(candidate, ec)) {
                return Luau::ModuleInfo{key, false};
            }
        }
        return std::nullopt;
    }

    std::string getHumanReadableModuleName(const Luau::ModuleName& name) const override {
        const std::filesystem::path p(name);
        return p.filename().empty() ? name : p.filename().string();
    }
};

class LumoraConfigResolver final : public Luau::ConfigResolver {
public:
    Luau::Config config;

    LumoraConfigResolver() {
        config.mode = Luau::Mode::Nonstrict;
        config.enabledLint.setDefaults();
        config.enabledLint.enableWarning(Luau::LintWarning::Code_UnknownGlobal);
        config.enabledLint.enableWarning(Luau::LintWarning::Code_LocalUnused);
        config.enabledLint.enableWarning(Luau::LintWarning::Code_LocalShadow);
        config.enabledLint.enableWarning(Luau::LintWarning::Code_ImplicitReturn);
        config.enabledLint.disableWarning(Luau::LintWarning::Code_SameLineStatement);
        config.enabledLint.disableWarning(Luau::LintWarning::Code_ImportUnused);
    }

    const Luau::Config& getConfig(const Luau::ModuleName& /*name*/,
                                  const Luau::TypeCheckLimits& /*limits*/) const override {
        return config;
    }
};

} // namespace

struct LuauAnalyzer::Impl {
    LumoraFileResolver fileResolver;
    LumoraConfigResolver configResolver;
    Luau::Frontend frontend;
    bool defsLoaded = false;

    Impl()
        : frontend(Luau::SolverMode::Old, &fileResolver, &configResolver, makeOptions()) {
        Luau::registerBuiltinGlobals(frontend, frontend.globals, false);
        Luau::registerBuiltinGlobals(frontend, frontend.globalsForAutocomplete, true);

        const auto resMain = frontend.loadDefinitionFile(frontend.globals, frontend.globals.globalScope,
                                                         kLumoraDefs, "@lumora", false, false);
        const auto resAc = frontend.loadDefinitionFile(frontend.globalsForAutocomplete, frontend.globalsForAutocomplete.globalScope,
                                                       kLumoraDefs, "@lumora", false, true);
        defsLoaded = resMain.success && resAc.success;

        Luau::freeze(frontend.globals.globalTypes);
        Luau::freeze(frontend.globalsForAutocomplete.globalTypes);
    }

    static Luau::FrontendOptions makeOptions() {
        Luau::FrontendOptions opts;
        opts.retainFullTypeGraphs = true;
        opts.runLintChecks = true;
        opts.moduleTimeLimitSec = 0.25;
        return opts;
    }
};

LuauAnalyzer::LuauAnalyzer() : impl_(new Impl()) {}
LuauAnalyzer::~LuauAnalyzer() { delete impl_; }

void LuauAnalyzer::setProjectRoot(std::filesystem::path root) {
    impl_->fileResolver.projectRoot = std::move(root);
}

std::vector<LuauDiagnostic> LuauAnalyzer::analyze(const std::string& modulePath,
                                                  const std::string& source) {
    std::vector<LuauDiagnostic> out;
    const std::string key = normalizeModuleKey(modulePath);
    impl_->fileResolver.overlays[key] = source;
    impl_->frontend.markDirty(key);

    try {
        Luau::FrontendOptions opts = Impl::makeOptions();
        opts.forAutocomplete = false;
        const Luau::CheckResult result = impl_->frontend.check(key, opts);

        for (const Luau::TypeError& err : result.errors) {
            if (err.moduleName != key) continue;
            LuauDiagnostic d;
            d.line = static_cast<int>(err.location.begin.line) + 1;
            d.column = static_cast<int>(err.location.begin.column) + 1;
            d.endLine = static_cast<int>(err.location.end.line) + 1;
            d.endColumn = std::max(d.column + 1, static_cast<int>(err.location.end.column) + 1);
            d.isError = true;
            if (const auto* syn = Luau::get_if<Luau::SyntaxError>(&err.data)) {
                d.code = "SyntaxError";
                d.message = syn->message;
            } else {
                d.code = "TypeError";
                d.message = Luau::toString(err, Luau::TypeErrorToStringOptions{&impl_->fileResolver});
            }
            out.push_back(std::move(d));
        }

        auto pushLint = [&](const Luau::LintWarning& w, bool isError) {
            LuauDiagnostic d;
            d.line = static_cast<int>(w.location.begin.line) + 1;
            d.column = static_cast<int>(w.location.begin.column) + 1;
            d.endLine = static_cast<int>(w.location.end.line) + 1;
            d.endColumn = std::max(d.column + 1, static_cast<int>(w.location.end.column) + 1);
            d.isError = isError;
            d.code = Luau::LintWarning::getName(w.code);
            d.message = w.text;
            out.push_back(std::move(d));
        };
        for (const Luau::LintWarning& w : result.lintResult.errors) pushLint(w, true);
        for (const Luau::LintWarning& w : result.lintResult.warnings) pushLint(w, false);
    } catch (const Luau::InternalCompilerError& ice) {
        LuauDiagnostic d;
        if (ice.location) {
            d.line = static_cast<int>(ice.location->begin.line) + 1;
            d.column = static_cast<int>(ice.location->begin.column) + 1;
            d.endLine = static_cast<int>(ice.location->end.line) + 1;
            d.endColumn = d.column + 1;
        }
        d.isError = true;
        d.code = "InternalError";
        d.message = ice.message;
        out.push_back(std::move(d));
    } catch (const std::exception& e) {
        LuauDiagnostic d;
        d.isError = true;
        d.code = "AnalyzerError";
        d.message = e.what();
        out.push_back(std::move(d));
    }

    std::stable_sort(out.begin(), out.end(), [](const LuauDiagnostic& a, const LuauDiagnostic& b) {
        if (a.isError != b.isError) return a.isError > b.isError;
        if (a.line != b.line) return a.line < b.line;
        return a.column < b.column;
    });
    return out;
}

std::vector<LuauCompletion> LuauAnalyzer::complete(const std::string& modulePath,
                                                   const std::string& source,
                                                   int line,
                                                   int column) {
    std::vector<LuauCompletion> out;
    if (line < 1 || column < 1) return out;
    const std::string key = normalizeModuleKey(modulePath);
    impl_->fileResolver.overlays[key] = source;
    impl_->frontend.markDirty(key);

    try {
        Luau::FrontendOptions opts = Impl::makeOptions();
        opts.forAutocomplete = true;
        opts.runLintChecks = false;
        impl_->frontend.check(key, opts);

        const Luau::Position pos{static_cast<unsigned int>(line - 1),
                                 static_cast<unsigned int>(column - 1)};
        const Luau::AutocompleteResult ac = Luau::autocomplete(impl_->frontend, key, pos, {});

        Luau::ToStringOptions strOpts;
        strOpts.maxTypeLength = 96;
        strOpts.maxTableLength = 96;
        strOpts.hideFunctionSelfArgument = true;

        out.reserve(ac.entryMap.size());
        for (const auto& [name, entry] : ac.entryMap) {
            if (name.empty() || name.starts_with("__")) continue;
            LuauCompletion c;
            c.label = name;
            c.kind = entryKindLabel(entry.kind);
            if (entry.type) {
                c.typeText = Luau::toString(*entry.type, strOpts);
            }
            c.addParens = entry.parens != Luau::ParenthesesRecommendation::None;
            c.cursorInsideParens = entry.parens == Luau::ParenthesesRecommendation::CursorInside;
            c.replaceDotWithColon = entry.replaceDotWithColon;
            out.push_back(std::move(c));
        }

        std::sort(out.begin(), out.end(), [](const LuauCompletion& a, const LuauCompletion& b) {
            return a.label < b.label;
        });
    } catch (...) {
        // Incomplete code while typing should never interrupt the editor.
    }
    return out;
}

std::optional<std::string> LuauAnalyzer::hoverType(const std::string& modulePath,
                                                   const std::string& source,
                                                   int line,
                                                   int column) {
    if (line < 1 || column < 1) return std::nullopt;
    const std::string key = normalizeModuleKey(modulePath);
    const auto prev = impl_->fileResolver.overlays.find(key);
    if (prev == impl_->fileResolver.overlays.end() || prev->second != source) {
        impl_->fileResolver.overlays[key] = source;
        impl_->frontend.markDirty(key);
    }
    if (impl_->frontend.isDirty(key, true)) {
        try {
            Luau::FrontendOptions opts = Impl::makeOptions();
            opts.forAutocomplete = true;
            opts.runLintChecks = false;
            impl_->frontend.check(key, opts);
        } catch (...) {
            return std::nullopt;
        }
    }
    const Luau::SourceModule* sm = impl_->frontend.getSourceModule(key);
    const Luau::ModulePtr mod = impl_->frontend.moduleResolverForAutocomplete.getModule(key);
    if (sm == nullptr || !mod) return std::nullopt;

    const Luau::Position pos{static_cast<unsigned int>(line - 1),
                             static_cast<unsigned int>(column - 1)};
    try {
        if (auto ty = Luau::findTypeAtPosition(*mod, *sm, pos)) {
            Luau::ToStringOptions strOpts;
            strOpts.maxTypeLength = 160;
            strOpts.maxTableLength = 160;
            strOpts.hideFunctionSelfArgument = true;
            std::string rendered = Luau::toString(*ty, strOpts);
            if (!rendered.empty() && rendered != "*error-type*" && rendered != "unknown") {
                return rendered;
            }
        }
    } catch (...) {
    }
    return std::nullopt;
}

bool LuauAnalyzer::definitionsLoaded() const noexcept { return impl_->defsLoaded; }

std::string_view LuauAnalyzer::definitionsSource() noexcept { return kLumoraDefs; }

} // namespace lumora::editor
