#pragma once

#include "common/ModuleExport.hpp"

#include "core/Uuid.hpp"

#include <QColor>
#include <QTreeWidget>
#include <QWidget>

#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class QLineEdit;

namespace lumora::editor {

class EditorContext;

/// Tree widget that turns drag & drop into scene re-parenting requests instead of moving
/// items itself; the panel rebuilds from the scene afterwards (scene is the source of truth).
class LUMORA_EDITOR_API HierarchyTree final : public QTreeWidget {
    Q_OBJECT
public:
    using QTreeWidget::QTreeWidget;

signals:
    void reparentRequested(lumora::Uuid child, lumora::Uuid parent, int index);
    /// Files dragged in from elsewhere (the Content Browser) and dropped on an entity (or on
    /// empty space: a null Uuid).
    void filesDropped(lumora::Uuid target, const QStringList& files);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
};

class LUMORA_EDITOR_API SceneHierarchyPanel final : public QWidget {
    Q_OBJECT
public:
    explicit SceneHierarchyPanel(EditorContext& ctx, QWidget* parent = nullptr);
    [[nodiscard]] HierarchyTree* tree() const noexcept { return tree_; }
    /// Shows colored collaborator presence dots next to entities selected by teammates.
    void setRemoteSelections(const std::unordered_map<Uuid, std::vector<std::pair<QString, QColor>>>& remote);

signals:
    void filesDropped(lumora::Uuid target, const QStringList& files);

private:
    void rebuild();
    void syncSelection();
    void applyRemoteBadges();
    void applyFilter();
    void showContextMenu(const QPoint& pos);

    EditorContext& ctx_;
    HierarchyTree* tree_ = nullptr;
    QLineEdit* filter_ = nullptr;
    std::unordered_set<Uuid> collapsed_;
    std::unordered_map<Uuid, std::vector<std::pair<QString, QColor>>> remoteSelections_;
    bool rebuilding_ = false;
};

} // namespace lumora::editor
