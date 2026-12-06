#pragma once

#include "common/ModuleExport.hpp"

#include "editor/PropertyWidgets.hpp"
#include "runtime/UiDocument.hpp"

#include <nlohmann/json.hpp>

#include <QColor>
#include <QImage>
#include <QWidget>

#include <map>
#include <optional>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QToolButton;
class QTreeWidget;
class QVBoxLayout;

namespace lumora::editor {

class UiCanvas;

struct RemoteUiCursor {
    int id = 0;
    QString name;
    QColor color;
    QPointF pos;
};

/// Edits a game UI document (.lui):
///   - Left: draggable widget palette + searchable hierarchy tree with visibility toggles.
///   - Center: zoomable/pannable interactive canvas with 8 resize handles, snap-to-grid,
///     smart alignment guides, visual anchor pins, double-click inline text edit, and
///     live Interactive Preview mode.
///   - Right: collapsible property cards with a visual anchor preset grid, Pos/Size and
///     margin editors, and container layout controls.
class LUMORA_EDITOR_API UiEditorPanel final : public QWidget {
    Q_OBJECT
public:
    enum class AlignOp { Left, CenterH, Right, Top, CenterV, Bottom, StretchFill };
    enum class Template { Blank, MainMenu, HudBar, SettingsDialog };

    explicit UiEditorPanel(QString projectRoot, AssetPicker pickAsset = {}, QWidget* parent = nullptr);
    ~UiEditorPanel() override;

    bool open(const QString& file);
    bool save();
    [[nodiscard]] const QString& file() const noexcept { return file_; }
    [[nodiscard]] bool isDirty() const noexcept { return dirty_; }
    [[nodiscard]] const UiDocument& document() const noexcept { return document_; }

    // Editing API (the UI and tests). Paths as in UiPlaced ("" = root, "0/2" = child 2 of child 0).
    /// Adds a widget into the panel at `parent` (or the selected widget's panel); its path.
    /// If `screenPos` is given and the target panel uses Layout::None, places the widget there.
    QString addWidget(UiWidget::Type type, const QString& parent = QString(),
                      std::optional<glm::vec2> screenPos = std::nullopt);
    bool removeWidget(const QString& path);
    /// Duplicates a widget into its parent with a unique name; returns the copy's path.
    QString duplicateWidget(const QString& path);
    /// Wraps a widget inside a new Panel in its parent; returns the new Panel's path.
    QString wrapInPanel(const QString& path);
    /// Moves a widget into another Panel (or at a child index); returns its new path.
    QString reparentWidget(const QString& path, const QString& newParentPath, int insertIndex = -1);
    /// Moves a child one place up (-1) or down (+1) among its siblings; its new path.
    QString moveInParent(const QString& path, int delta);
    /// Copy/paste widget JSON clipboard inside the UI editor.
    void copyWidget(const QString& path);
    QString pasteWidget(const QString& parent = QString());
    /// Aligns an anchored widget relative to its parent's content area.
    void alignWidget(const QString& path, AlignOp op);
    /// Replaces the document's contents with a starter layout template (one undo step).
    void applyTemplate(Template templ);
    void select(const QString& path);
    [[nodiscard]] const QString& selected() const noexcept { return selected_; }
    /// Drags a widget by screen pixels (its offsets; in stacks only the size can change).
    void moveWidget(const QString& path, glm::vec2 delta);
    void resizeWidget(const QString& path, glm::vec2 delta);
    /// Resizes any combination of edges (left/top/right/bottom deltas in document pixels).
    void resizeWidgetEdges(const QString& path, glm::vec4 edgeDelta, bool commit = true);
    /// Anchors the widget (min, max of the parent's content area) without moving it.
    void setAnchors(const QString& path, glm::vec2 anchorMin, glm::vec2 anchorMax);
    /// Changes the selected widget through `edit` (one undo step).
    void editSelected(const std::function<void(UiWidget&)>& edit);
    void undo();
    void redo();
    void setResolution(glm::vec2 size);
    [[nodiscard]] glm::vec2 resolution() const noexcept { return resolution_; }

    // Canvas view & editing helpers
    void setShowGrid(bool show);
    [[nodiscard]] bool showGrid() const noexcept { return showGrid_; }
    void setSnapToGrid(bool snap);
    [[nodiscard]] bool snapToGrid() const noexcept { return snapToGrid_; }
    void setGridSize(float px);
    [[nodiscard]] float gridSize() const noexcept { return gridSize_; }
    void setZoom(float zoom);  // 0 = auto-fit
    [[nodiscard]] float zoom() const noexcept;
    void fitView();
    void setPreviewMode(bool preview);
    [[nodiscard]] bool previewMode() const noexcept { return previewMode_; }

    /// Where each widget is, at the current resolution.
    [[nodiscard]] std::vector<UiPlaced> layout() const;
    /// The canvas as drawn (tests, previews).
    [[nodiscard]] QImage canvasImage() const;
    /// Updates live collaborator cursors drawn on the UI canvas.
    void setRemoteCursors(std::vector<RemoteUiCursor> cursors);
    [[nodiscard]] const std::vector<RemoteUiCursor>& remoteCursors() const noexcept { return remoteCursors_; }

signals:
    void dirtyChanged(bool dirty);
    /// Local mouse cursor moved in UI document coordinates (project-relative file path).
    void localCursorMoved(const QString& relativePath, int x, int y);
    /// A document was written (a running game may reopen it).
    void saved(const QString& file);
    /// User clicked "Add to Scene" to attach this .lui document as a visible UI Screen in Play mode.
    void addToSceneRequested(const QString& file);

private:
    friend class UiCanvas;
    // commit = false: a drag in progress (one undo step when it ends).
    void moveWidget(const QString& path, glm::vec2 delta, bool commit);
    void resizeWidget(const QString& path, glm::vec2 delta, bool commit);
    [[nodiscard]] UiWidget* widgetAt(const QString& path);
    [[nodiscard]] const UiWidget* widgetAt(const QString& path) const;
    [[nodiscard]] glm::vec4 parentContentRect(const QString& path) const;
    [[nodiscard]] glm::vec4 widgetRect(const QString& path) const;
    void changed();  // the document changed: undo step, dirty, views
    void setDirty(bool dirty);
    void rebuildTree();
    void rebuildProperties();
    void refreshViews();
    void updateToolbarState();
    void createNewDocumentDialog();
    void showTreeContextMenu(const QPoint& pos);
    [[nodiscard]] std::string uniqueName(const std::string& base) const;
    void makeNamesUnique(UiWidget& w) const;
    [[nodiscard]] QString panelFor(const QString& path) const;  // the panel a new widget goes into
    [[nodiscard]] QImage image(const std::string& key);           // project textures, cached

    QString root_;
    QString file_;
    UiDocument document_;
    QString selected_;
    glm::vec2 resolution_{1280.0f, 720.0f};
    bool dirty_ = false;
    bool showGrid_ = true;
    bool snapToGrid_ = true;
    float gridSize_ = 8.0f;
    bool previewMode_ = false;
    std::vector<nlohmann::json> undo_, redo_;
    nlohmann::json committed_;
    nlohmann::json clipboard_;
    AssetPicker pickAsset_;
    QLineEdit* treeFilter_ = nullptr;
    QTreeWidget* tree_ = nullptr;
    UiCanvas* canvas_ = nullptr;
    QWidget* properties_ = nullptr;
    QVBoxLayout* propLayout_ = nullptr;
    QLabel* title_ = nullptr;
    QComboBox* resolutionBox_ = nullptr;
    QComboBox* gridSizeBox_ = nullptr;
    QToolButton* gridButton_ = nullptr;
    QToolButton* snapButton_ = nullptr;
    QToolButton* previewButton_ = nullptr;
    QToolButton* zoomLabel_ = nullptr;
    std::vector<QToolButton*> alignButtons_;
    std::vector<Refresher> refreshers_;
    std::vector<std::unique_ptr<FieldDesc>> fieldDescs_;  // the property editors keep references
    std::map<std::string, QImage> images_;
    std::vector<RemoteUiCursor> remoteCursors_;
    bool rebuilding_ = false;
};

} // namespace lumora::editor
