#pragma once

#include "common/ModuleExport.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lumora::editor {

/// One syntax error, type error, or lint warning produced by Luau's static analyzer.
struct LuauDiagnostic {
    int line = 1;       // 1-based start line
    int column = 1;     // 1-based start column
    int endLine = 1;    // 1-based end line
    int endColumn = 1;  // 1-based end column (exclusive)
    bool isError = true;
    std::string code;
    std::string message;
};

/// One type-aware completion suggestion returned by Luau's analyzer.
struct LuauCompletion {
    std::string label;
    std::string typeText;
    std::string kind;
    bool addParens = false;
    bool cursorInsideParens = false;
    bool replaceDotWithColon = false;
};

/// Embedded Luau IDE analyzer powered by Luau.Analysis (Frontend + TypeChecker + Linter +
/// Autocomplete + Hover Type Query) preloaded with Lumora's Behaviour/vec3 API definitions.
class LUMORA_EDITOR_API LuauAnalyzer final {
public:
    LuauAnalyzer();
    ~LuauAnalyzer();
    LuauAnalyzer(const LuauAnalyzer&) = delete;
    LuauAnalyzer& operator=(const LuauAnalyzer&) = delete;

    /// Sets the active project root so `require("mod.sub")` resolves Scripts/mod/sub.luau (.lua).
    void setProjectRoot(std::filesystem::path root);

    /// Runs Luau syntax + type checking + lint analysis on an in-memory buffer.
    [[nodiscard]] std::vector<LuauDiagnostic> analyze(const std::string& modulePath,
                                                      const std::string& source);

    /// Runs Luau type-aware autocomplete at a 1-based (line, column) cursor position.
    [[nodiscard]] std::vector<LuauCompletion> complete(const std::string& modulePath,
                                                       const std::string& source,
                                                       int line,
                                                       int column);

    /// Queries the inferred Luau type at a 1-based (line, column) position for hover tooltips.
    [[nodiscard]] std::optional<std::string> hoverType(const std::string& modulePath,
                                                       const std::string& source,
                                                       int line,
                                                       int column);

    /// Returns true if Lumora's embedded Luau API definitions parsed and loaded cleanly.
    [[nodiscard]] bool definitionsLoaded() const noexcept;

    /// Returns the embedded Lumora `.d.luau` API definition source (kept in sync with LuaPrelude.lua).
    [[nodiscard]] static std::string_view definitionsSource() noexcept;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace lumora::editor
