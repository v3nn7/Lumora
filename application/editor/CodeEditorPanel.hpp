#pragma once

#include "common/ModuleExport.hpp"
#include "runtime/LuaScript.hpp"

#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QWidget>

#include <set>
#include <vector>

class QCompleter;
class QLabel;
class QListWidget;
class QModelIndex;
class QPushButton;
class QStandardItemModel;
class QTabWidget;
class QTreeWidget;

namespace lumora::editor {

/// Lua (and JSON/text) syntax colouring: keywords, Lumora's Lua API, strings, numbers,
/// line comments and block comments across lines.
class LUMORA_EDITOR_API LuaHighlighter final : public QSyntaxHighlighter {
    Q_OBJECT
public:
    explicit LuaHighlighter(QTextDocument* document, bool json = false);

protected:
    void highlightBlock(const QString& text) override;

private:
    struct Rule {
        QRegularExpression pattern;
        QTextCharFormat format;
    };
    std::vector<Rule> rules_;
    QTextCharFormat comment_;
    QString blockOpen_;
    QString blockClose_;
};

/// One open file: line numbers with clickable breakpoint gutter, paused-line highlight,
/// 4-space tabs, Lua auto-indent, Ctrl+S, F9 toggle breakpoint, and completion of Lumora's
/// Lua API (and words of the file) while typing or on Ctrl+Space.
class LUMORA_EDITOR_API CodeEdit final : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit CodeEdit(QString path, QWidget* parent = nullptr);

    [[nodiscard]] const QString& path() const noexcept { return path_; }
    bool load();
    bool save();
    void goToLine(int line, int column = 1);
    [[nodiscard]] int lineNumberAreaWidth() const;
    [[nodiscard]] QCompleter* completer() const noexcept { return completer_; }
    /// Shows completions for the text before the cursor (forced: also for a short or empty word).
    void showCompletions(bool forced);
    void paintLineNumbers(class QPaintEvent* event);

    // Lua Debugger breakpoints & execution line
    void toggleBreakpoint(int line);
    void setBreakpoints(const std::set<int>& lines);
    [[nodiscard]] const std::set<int>& breakpoints() const noexcept { return breakpoints_; }
    void setPausedLine(int line);  // 0 = not paused
    [[nodiscard]] int pausedLine() const noexcept { return pausedLine_; }
    [[nodiscard]] int lineAtY(int y) const;

signals:
    void saved(const QString& path);
    void breakpointsChanged(const QString& path, const std::set<int>& lines);

protected:
    bool event(QEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void highlightCurrentLine();
    void insertCompletion(const QModelIndex& index);
    QString path_;
    QWidget* lineNumbers_ = nullptr;
    QCompleter* completer_ = nullptr;
    QStandardItemModel* completions_ = nullptr;
    int completionStart_ = 0;  // where the word being completed starts (document position)
    std::set<int> breakpoints_;
    int pausedLine_ = 0;
};

/// The editor's code panel: tabs of open files (Scripts/*.lua and project text/JSON files),
/// instant Lua syntax diagnostics, and a built-in Lua debugger (gutter breakpoints, stepping,
/// local/self variable inspector and call stack). Saving a Lua script reloads it automatically.
class LUMORA_EDITOR_API CodeEditorPanel final : public QWidget {
    Q_OBJECT
public:
    explicit CodeEditorPanel(QWidget* parent = nullptr);

    /// Opens a file (or switches to it if it is open already).
    CodeEdit* openFile(const QString& path, int line = 0);
    /// Checks the Lua syntax of `edit` (or the current tab) and updates the diagnostics list.
    bool checkSyntax(CodeEdit* edit = nullptr);
    /// Shows paused debugger state (opens file, highlights paused line, populates locals & stack).
    void setDebugPaused(const lua_debug::PauseState& state);
    void clearDebugPaused();
    [[nodiscard]] bool isDebugPaused() const noexcept { return debugPaused_; }
    [[nodiscard]] bool hasUnsavedChanges() const;
    bool saveAll();
    [[nodiscard]] int openFileCount() const;
    [[nodiscard]] int diagnosticCount() const;

    /// Shows whether the panel sits in the editor's main area (next to the scene) or in a dock.
    void setInMainArea(bool inMainArea);

signals:
    /// The "Main Area" / "Dock" button: move the panel to the other place.
    void placementToggled();
    /// User clicked Continue / Step Over / Step Into / Step Out while paused in Lua.
    void debugActionRequested(lumora::lua_debug::Action action);

private:
    [[nodiscard]] CodeEdit* current() const;
    void updateTabTitle(CodeEdit* edit);
    bool closeTab(int index);
    void updateBottomPaneVisibility();

    QTabWidget* tabs_ = nullptr;
    QTabWidget* bottomTabs_ = nullptr;
    QListWidget* diagnostics_ = nullptr;
    QTreeWidget* variables_ = nullptr;
    QListWidget* callStack_ = nullptr;
    QWidget* debugBar_ = nullptr;
    QLabel* debugLabel_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* placement_ = nullptr;
    bool debugPaused_ = false;
};

} // namespace lumora::editor
