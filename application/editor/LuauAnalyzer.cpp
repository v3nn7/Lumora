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
constexpr const char kLumoraDefs[] = R"luau(
export type Vec3 = {
    x: number,
    y: number,
    z: number,
    length: (self: Vec3) -> number,
    normalized: (self: Vec3) -> Vec3,
    dot: (self: Vec3, b: Vec3) -> number,
    cross: (self: Vec3, b: Vec3) -> Vec3,
    distance: (self: Vec3, b: Vec3) -> number,
    lerp: (self: Vec3, b: Vec3, t: number) -> Vec3,
    unpack: (self: Vec3) -> (number, number, number),
}

export type RaycastHit = {
    entity: number,
    point: Vec3,
    normal: Vec3,
    distance: number,
}

export type BehaviourBase = {
    entity: number,
    extend: (self: any) -> any,
    log: (self: any, ...any) -> (),
    warn: (self: any, ...any) -> (),
    error: (self: any, ...any) -> (),
    find: (self: any, name: string) -> number?,
    findAll: (self: any, name: string) -> { number },
    name: (self: any, entity: number?) -> string?,
    position: (self: any) -> Vec3,
    setPosition: (self: any, pos: Vec3) -> boolean,
    moveBy: (self: any, delta: Vec3) -> boolean,
    rotation: (self: any) -> Vec3,
    setRotation: (self: any, rot: Vec3) -> boolean,
    rotateBy: (self: any, delta: Vec3) -> boolean,
    scale: (self: any) -> Vec3,
    setScale: (self: any, s: Vec3) -> boolean,
    positionOf: (self: any, entity: number) -> Vec3,
    setPositionOf: (self: any, entity: number, pos: Vec3) -> boolean,
    velocity: (self: any) -> Vec3,
    setVelocity: (self: any, v: Vec3) -> boolean,
    addForce: (self: any, force: Vec3) -> boolean,
    raycast: (self: any, origin: Vec3, dir: Vec3, maxDist: number?) -> RaycastHit?,
    move: (self: any, velocity: Vec3) -> boolean,
    jump: (self: any, speed: number) -> boolean,
    grounded: (self: any) -> boolean,
    clone: (self: any, entity: number?) -> number?,
    destroy: (self: any, entity: number?) -> boolean,
    spawn: (self: any, prefab: string, pos: Vec3?) -> number?,
    param: (self: any, name: string, fallback: number?) -> number,
    keyDown: (self: any, key: string) -> boolean,
    keyPressed: (self: any, key: string) -> boolean,
    mouseDown: (self: any, button: string) -> boolean,
    mousePressed: (self: any, button: string) -> boolean,
    mouseReleased: (self: any, button: string) -> boolean,
    mouseDelta: (self: any) -> (number, number),
    mousePosition: (self: any) -> (number, number),
    axis: (self: any, name: string) -> number,
    actionDown: (self: any, name: string) -> boolean,
    actionPressed: (self: any, name: string) -> boolean,
    time: (self: any) -> number,
    playSound: (self: any, clip: string?, volume: number?) -> boolean,
    stopSound: (self: any) -> boolean,
    playAnimation: (self: any, clip: string, loop: boolean?, speed: number?) -> boolean,
    stopAnimation: (self: any) -> boolean,
    setAnimFloat: (self: any, name: string, value: number) -> boolean,
    setAnimBool: (self: any, name: string, value: boolean) -> boolean,
    setAnimTrigger: (self: any, name: string) -> boolean,
    animState: (self: any) -> string,
    drawRect: (self: any, x: number, y: number, w: number, h: number, color: Vec3?, alpha: number?) -> (),
    drawText: (self: any, text: string, x: number, y: number, size: number?, color: Vec3?, alpha: number?) -> (),
    drawTextCentered: (self: any, text: string, x: number, y: number, size: number?, color: Vec3?, alpha: number?) -> (),
    drawImage: (self: any, asset: string, x: number, y: number, w: number, h: number, alpha: number?) -> (),
    screenSize: (self: any) -> (number, number),
    openUi: (self: any, doc: string) -> boolean,
    closeUi: (self: any, doc: string) -> boolean,
    isUiOpen: (self: any, doc: string) -> boolean,
    uiClicked: (self: any, doc: string, widget: string) -> boolean,
    uiValue: (self: any, doc: string, widget: string) -> number,
    uiText: (self: any, doc: string, widget: string) -> string,
    setUiText: (self: any, doc: string, widget: string, text: string) -> boolean,
    setUiVisible: (self: any, doc: string, widget: string, visible: boolean) -> boolean,
    setUiValue: (self: any, doc: string, widget: string, value: number) -> boolean,
    setColor: (self: any, color: Vec3, entity: number?) -> boolean,
    setMaterial: (self: any, path: string, entity: number?) -> boolean,
    loadScene: (self: any, path: string) -> boolean,
    saveNumber: (self: any, key: string, value: number) -> boolean,
    loadNumber: (self: any, key: string, fallback: number?) -> number,
    saveText: (self: any, key: string, value: string) -> boolean,
    loadText: (self: any, key: string, fallback: string?) -> string,
    hostGame: (self: any, port: number?, password: string?) -> boolean,
    joinGame: (self: any, address: string, password: string?) -> boolean,
    leaveGame: (self: any) -> boolean,
    isServer: (self: any) -> boolean,
    isClient: (self: any) -> boolean,
    playerId: (self: any) -> number,
    players: (self: any) -> { number },
    ping: (self: any) -> number,
    rpc: (self: any, name: string, data: string?, target: string?) -> boolean,
    rpcOn: (self: any, entity: number, name: string, data: string?, target: string?) -> boolean,
    rpcGame: (self: any, name: string, data: string?, target: string?) -> boolean,
    owner: (self: any, entity: number?) -> number,
    setOwner: (self: any, entity: number, player: number) -> boolean,
    hasAuthority: (self: any, entity: number?) -> boolean,
    isNetworked: (self: any, entity: number?) -> boolean,
    setNetNumber: (self: any, key: string, value: number, entity: number?) -> boolean,
    netNumber: (self: any, key: string, fallback: number?, entity: number?) -> number,
    setNetText: (self: any, key: string, value: string, entity: number?) -> boolean,
    netText: (self: any, key: string, fallback: string?, entity: number?) -> string,
    setGameNumber: (self: any, key: string, value: number) -> boolean,
    gameNumber: (self: any, key: string, fallback: number?) -> number,
    setGameText: (self: any, key: string, value: string) -> boolean,
    gameText: (self: any, key: string, fallback: string?) -> string,
    [string]: any,
}

declare Behaviour: BehaviourBase
declare vec3: ((x: number?, y: number?, z: number?) -> Vec3) & {
    zero: () -> Vec3,
    up: () -> Vec3,
    forward: () -> Vec3,
    right: () -> Vec3,
}
declare engine: { [string]: any }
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

    Impl()
        : frontend(Luau::SolverMode::Old, &fileResolver, &configResolver, makeOptions()) {
        Luau::registerBuiltinGlobals(frontend, frontend.globals, false);
        Luau::registerBuiltinGlobals(frontend, frontend.globalsForAutocomplete, true);

        frontend.loadDefinitionFile(frontend.globals, frontend.globals.globalScope,
                                    kLumoraDefs, "@lumora", false, false);
        frontend.loadDefinitionFile(frontend.globalsForAutocomplete, frontend.globalsForAutocomplete.globalScope,
                                    kLumoraDefs, "@lumora", false, true);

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

} // namespace lumora::editor
