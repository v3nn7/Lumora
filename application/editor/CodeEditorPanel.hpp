#pragma once

#include "common/ModuleExport.hpp"
#include "editor/PlutoAnalyzer.hpp"
#include "runtime/PlutoScript.hpp"

#include <QColor>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QWidget>

#include <functional>
#include <memory>
#include <set>
#include <vector>

class QCompleter;
class QLabel;
class QListWidget;
class QModelIndex;
class QPushButton;
class QStandardItemModel;
class QTabWidget;
class QTimer;
class QTreeWidget;

namespace lumora::editor {

/// Lua (and JSON/text) syntax colouring: keywords, Lumora's Lua API, strings, numbers,
/// line comments and block comments across lines.
class LUMORA_EDITOR_API PlutoHighlighter final : public QSyntaxHighlighter {
    Q_OBJECT
public:
    explicit PlutoHighlighter(QTextDocument* document, bool json = false);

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

/// Remote collaborator's live caret, selection, and mouse pointer inside a shared script.
struct RemoteCodeCursor {
    int id = 0;
    QString name;
    QColor color;
    QString file;  // project-relative path (e.g. "Scripts/Player.pluto")
    int line = 1;
    int col = 1;
    int anchorLine = 1;
    int anchorCol = 1;
    bool hasMouse = false;
    int mouseLine = 1;
    int mouseCol = 1;
    bool typing = false;
};

/// One open file: line numbers with clickable breakpoint gutter, paused-line highlight,
/// 4-space tabs, Lua auto-indent, Ctrl+S, F9 toggle breakpoint, live collab cursors/mouse,
/// and completion of Lumora's Lua API (and words of the file) while typing or on Ctrl+Space.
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
    using StringListProvider = std::function<QStringList()>;
    void setAnalyzer(PlutoAnalyzer* analyzer) noexcept { analyzer_ = analyzer; }
    void setDynamicProviders(StringListProvider tagsProvider, StringListProvider uiWidgetsProvider,
                             StringListProvider layersProvider = {});
    /// Shows a parameter-signature tooltip when the cursor is inside a Pluto API call `func(...)`.
    void showCallTip();
    void setDiagnostics(std::vector<PlutoDiagnostic> diagnostics);
    [[nodiscard]] const std::vector<PlutoDiagnostic>& diagnostics() const noexcept { return diagnostics_; }
    void jumpToNextDiagnostic();

    // Live Collab 2.0: remote cursors, selections, mouse pointers, and non-destructive buffer sync
    void setRemoteCursors(std::vector<RemoteCodeCursor> cursors);
    [[nodiscard]] const std::vector<RemoteCodeCursor>& remoteCursors() const noexcept { return remoteCursors_; }
    void applyRemoteContent(const QString& content, bool saved);
    [[nodiscard]] bool isApplyingRemote() const noexcept { return applyingRemote_; }

    // Lua Debugger breakpoints & execution line
    void toggleBreakpoint(int line);
    void setBreakpoints(const std::set<int>& lines);
    [[nodiscard]] const std::set<int>& breakpoints() const noexcept { return breakpoints_; }
    void setPausedLine(int line);  // 0 = not paused
    [[nodiscard]] int pausedLine() const noexcept { return pausedLine_; }
    [[nodiscard]] int lineAtY(int y) const;
    void adjustFontSize(double deltaPoints);
    void resetFontSize();

signals:
    void saved(const QString& path);
    void breakpointsChanged(const QString& path, const std::set<int>& lines);
    void localPresenceChanged(int line, int col, int anchorLine, int anchorCol, bool hasMouse, int mouseLine,
                              int mouseCol);

protected:
    bool event(QEvent* e) override;
    bool viewportEvent(QEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void highlightCurrentLine();
    void insertCompletion(const QModelIndex& index);
    void emitPresenceNow();
    [[nodiscard]] QTextCursor cursorAtLineCol(int line, int col) const;
    QString path_;
    QWidget* lineNumbers_ = nullptr;
    QCompleter* completer_ = nullptr;
    QStandardItemModel* completions_ = nullptr;
    PlutoAnalyzer* analyzer_ = nullptr;
    StringListProvider tagsProvider_;
    StringListProvider uiWidgetsProvider_;
    StringListProvider layersProvider_;
    std::vector<PlutoDiagnostic> diagnostics_;
    std::vector<RemoteCodeCursor> remoteCursors_;
    bool applyingRemote_ = false;
    bool hasLocalMouse_ = false;
    int localMouseLine_ = 1;
    int localMouseCol_ = 1;
    int completionStart_ = 0;  // where the word being completed starts (document position)
    std::set<int> breakpoints_;
    int pausedLine_ = 0;
    double defaultFontPt_ = 10.0;
};

/// The editor's code panel: tabs of open files (Scripts/*.pluto / *.lua and project text/JSON files),
/// live Pluto syntax/type/lint diagnostics with inline squiggles & hover tooltips, type-aware
/// completion, and a built-in Pluto debugger. Saving a Pluto script reloads it automatically.
class LUMORA_EDITOR_API CodeEditorPanel final : public QWidget {
    Q_OBJECT
public:
    explicit CodeEditorPanel(QWidget* parent = nullptr);

    /// Sets the project root so Pluto `require(...)` resolves Scripts/*.pluto and *.lua.
    void setProjectRoot(const QString& root);
    /// Provides dynamic scene tags, UI widget names, and physics layers for string-literal autocomplete.
    void setDynamicProviders(CodeEdit::StringListProvider tagsProvider, CodeEdit::StringListProvider uiWidgetsProvider,
                             CodeEdit::StringListProvider layersProvider = {});
    /// Opens a file (or switches to it if it is open already).
    CodeEdit* openFile(const QString& path, int line = 0);
    /// Reloads an already-open tab from disk if it has no unsaved local edits.
    bool reloadFileIfClean(const QString& path);
    /// Runs Pluto syntax + type + lint analysis on `edit` (or the current tab); true if no errors.
    bool checkSyntax(CodeEdit* edit = nullptr);
    /// Toggles the `--!strict` header on the active Pluto script.
    void toggleStrictMode();
    /// Shows paused debugger state (opens file, highlights paused line, populates locals & stack).
    void setDebugPaused(const pluto_debug::PauseState& state);
    void clearDebugPaused();
    [[nodiscard]] bool isDebugPaused() const noexcept { return debugPaused_; }
    [[nodiscard]] bool hasUnsavedChanges() const;
    bool saveAll();
    [[nodiscard]] int openFileCount() const;
    [[nodiscard]] int diagnosticCount() const;
    [[nodiscard]] int errorCount() const noexcept { return errorCount_; }
    [[nodiscard]] int warningCount() const noexcept { return warningCount_; }
    [[nodiscard]] PlutoAnalyzer& analyzer() noexcept { return *analyzer_; }

    /// Shows whether the panel sits in the editor's main area (next to the scene) or in a dock.
    void setInMainArea(bool inMainArea);

    // Live Collab 2.0: shared code buffers + remote carets/selections/mouse
    void setRemoteCodePresence(const std::vector<RemoteCodeCursor>& cursors);
    void applyRemoteCodeEdit(const QString& relativePath, const QString& content, bool saved);
    [[nodiscard]] QString activeRelativeFile() const;

signals:
    /// The "Main Area" / "Dock" button: move the panel to the other place.
    void placementToggled();
    /// Emitted immediately whenever a file tab is saved (used for instant Pluto hot-reload in Play mode).
    void fileSaved(const QString& path);
    /// User clicked Continue / Step Over / Step Into / Step Out while paused in Lua.
    void debugActionRequested(lumora::pluto_debug::Action action);
    /// Local user moved caret, selection, or mouse inside a project script (debounced).
    void localCodePresenceChanged(const QString& relativePath, int line, int col, int anchorLine, int anchorCol,
                                  bool hasMouse, int mouseLine, int mouseCol, bool typing);
    /// Local user edited or saved a project script (debounced while typing, immediate on save).
    void localCodeEdited(const QString& relativePath, const QString& content, bool saved);

private:
    [[nodiscard]] CodeEdit* current() const;
    [[nodiscard]] QString relativePathOf(const QString& absolutePath) const;
    void updateTabTitle(CodeEdit* edit);
    bool closeTab(int index);
    void updateBottomPaneVisibility();
    void updateStrictButton();
    void applyRemoteCursorsToTabs();
    void schedulePresenceBroadcast(bool typing);

    std::unique_ptr<PlutoAnalyzer> analyzer_;
    CodeEdit::StringListProvider tagsProvider_;
    CodeEdit::StringListProvider uiWidgetsProvider_;
    CodeEdit::StringListProvider layersProvider_;
    QString projectRoot_;
    QTimer* liveCheckTimer_ = nullptr;
    QTimer* collabEditTimer_ = nullptr;
    QTimer* collabPresenceTimer_ = nullptr;
    QTimer* typingDecayTimer_ = nullptr;
    bool localTyping_ = false;
    std::vector<RemoteCodeCursor> remoteCursors_;
    QTabWidget* tabs_ = nullptr;
    QTabWidget* bottomTabs_ = nullptr;
    QListWidget* diagnostics_ = nullptr;
    QTreeWidget* variables_ = nullptr;
    QListWidget* callStack_ = nullptr;
    QWidget* debugBar_ = nullptr;
    QLabel* debugLabel_ = nullptr;
    QLabel* diagBadge_ = nullptr;
    QLabel* collabBadge_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* strictButton_ = nullptr;
    QPushButton* placement_ = nullptr;
    int errorCount_ = 0;
    int warningCount_ = 0;
    bool debugPaused_ = false;
};

} // namespace lumora::editor

