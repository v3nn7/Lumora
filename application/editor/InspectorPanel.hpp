#pragma once

#include "common/ModuleExport.hpp"

#include "core/Uuid.hpp"
#include "editor/PropertyWidgets.hpp"

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QStringList>
#include <QWidget>

#include <functional>
#include <string>
#include <vector>

class QLabel;
class QLineEdit;
class QScrollArea;
class QTimer;
class QVBoxLayout;

namespace lumora {
class AssetLibrary;
}

namespace lumora::editor {

class EditorContext;

/// Opens the Unity-style Physics Layers & Collision Matrix dialog for the active scene.
LUMORA_EDITOR_API void openPhysicsLayersDialog(EditorContext& ctx, QWidget* parent = nullptr);

/// Reflection-driven property editor. Shows the selected entity's components, or the scene
/// environment when nothing is selected, or an asset chosen in the Content Browser (materials).
/// Values refresh live (e.g. while the simulation runs).
class LUMORA_EDITOR_API InspectorPanel final : public QWidget {
    Q_OBJECT
public:
    explicit InspectorPanel(EditorContext& ctx, AssetPicker pickAsset = {}, QWidget* parent = nullptr);

    /// Where material references resolve (and whose asset library re-reads edited materials).
    void setProject(AssetLibrary* assets, QString projectRoot);
    /// Renders material previews (a sphere above the material's fields).
    void setMaterialPreview(std::function<QImage(const QString&, int)> preview) { materialPreview_ = std::move(preview); }
    /// Shows an asset file instead of the selection (a .lmat is edited here); selecting an
    /// entity goes back to it. Other files clear the asset view.
    void showAsset(const QString& absolutePath);
    [[nodiscard]] const QString& shownAsset() const noexcept { return assetPath_; }
    /// Updates the subtle live-collab banner ("Also selected by ...") in place without rebuilding.
    void setRemoteCollaborators(const QStringList& names);
    /// Number of full widget rebuilds performed (for tests verifying collab stability).
    [[nodiscard]] int rebuildCount() const noexcept { return rebuildCount_; }
    /// Rebuilds the Inspector if the currently inspected entity/asset references `absolutePath`.
    void refreshScript(const QString& absolutePath);

signals:
    /// "Edit Material Graph" on an object using a material graph.
    void openMaterialGraphRequested(const QString& file);
    /// "Edit Script" on an object using a Lua (.lua) or Visual Script (.lgraph).
    void openScriptRequested(const QString& file);
    /// A .lmat material file was edited and saved to disk (project-relative key).
    void materialEdited(const QString& relativeKey);

private:
    struct LayoutSignature {
        enum class Mode { Empty, Asset, Environment, Entity };
        Mode mode = Mode::Empty;
        QString assetPath;
        Uuid entity;
        std::size_t selectionCount = 0;
        std::vector<std::string> componentIds;
        std::string meshMaterial;
        std::string scriptBehaviour;
        bool operator==(const LayoutSignature&) const = default;
    };

    [[nodiscard]] LayoutSignature computeSignature() const;
    void syncStructure();
    void rebuild();
    void buildMaterialAsset();
    [[nodiscard]] QWidget* materialSection(const std::string& key);
    void buildEntity();
    void buildEnvironment();
    void refreshValues();
    void updateCollabBanner();
    void registerSection(const QString& key, Section* section);
    void clearContent();

    EditorContext& ctx_;
    QScrollArea* scroll_ = nullptr;
    QWidget* content_ = nullptr;
    QVBoxLayout* contentLayout_ = nullptr;
    QLineEdit* nameEdit_ = nullptr;
    QLabel* collabBanner_ = nullptr;
    QTimer* refreshTimer_ = nullptr;
    QTimer* valueCoalesceTimer_ = nullptr;
    QElapsedTimer lastValueRefresh_;
    std::vector<Refresher> refreshers_;
    std::vector<std::pair<QString, Section*>> sections_;
    QHash<QString, bool> sectionExpanded_;
    LayoutSignature lastSignature_;
    QStringList remoteCollaborators_;
    bool pendingRebuild_ = false;
    int rebuildCount_ = 0;
    AssetPicker pickAsset_;
    AssetLibrary* assets_ = nullptr;
    QString projectRoot_;
    QString assetPath_;
    std::function<QImage(const QString&, int)> materialPreview_;
};

} // namespace lumora::editor
