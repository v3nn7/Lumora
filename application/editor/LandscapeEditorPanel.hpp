#pragma once

#include "common/ModuleExport.hpp"
#include "core/Uuid.hpp"
#include "scene/Landscape.hpp"

#include <QWidget>

#include <filesystem>
#include <vector>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QToolButton;

namespace lumora::editor {

class EditorContext;

enum class LandscapeMode { Off, Sculpt, PaintLayers, PaintFoliage };

/// Terrain Sculpting, 4-Layer Splat Painting & Foliage Brush Editor dock panel.
/// Works hand-in-hand with EditorViewportClient to render a live 3D brush cursor over terrain
/// and sculpt heights, paint Grass/Rock/Sand/Snow splatmaps, or scatter/erase instanced foliage.
class LUMORA_EDITOR_API LandscapeEditorPanel final : public QWidget {
    Q_OBJECT
public:
    LandscapeEditorPanel(EditorContext& ctx, std::filesystem::path projectRoot, QWidget* parent = nullptr);
    ~LandscapeEditorPanel() override;

    void setProjectRoot(std::filesystem::path root);

    [[nodiscard]] LandscapeMode mode() const noexcept { return mode_; }
    void setMode(LandscapeMode mode);
    [[nodiscard]] bool isBrushActive() const noexcept { return mode_ != LandscapeMode::Off; }

    [[nodiscard]] TerrainSculptOp sculptOp() const noexcept { return sculptOp_; }
    void setSculptOp(TerrainSculptOp op);

    [[nodiscard]] int paintLayer() const noexcept { return paintLayer_; }
    void setPaintLayer(int layer);

    [[nodiscard]] bool foliageErase() const noexcept { return foliageErase_; }
    void setFoliageErase(bool erase);

    [[nodiscard]] float brushRadius() const noexcept { return radius_; }
    void setBrushRadius(float radius);
    void adjustBrushRadius(float factor);
    [[nodiscard]] float brushStrength() const noexcept { return strength_; }
    void setBrushStrength(float strength);
    [[nodiscard]] float brushHardness() const noexcept { return hardness_; }
    void setBrushHardness(float hardness);

    /// Active target entities (resolved from scene selection or first Terrain/Foliage in scene).
    [[nodiscard]] entt::entity activeTerrain() const;
    [[nodiscard]] entt::entity activeFoliage() const;

    /// Interactive brush stroke entry points (called by EditorViewportClient and tests).
    bool beginStroke(const TerrainRayHit& hit, bool shiftHeld = false);
    bool continueStroke(const TerrainRayHit& hit, float dt, bool shiftHeld = false);
    void endStroke();

    /// Quick utility actions.
    entt::entity createTerrain();
    entt::entity createFoliageLayer();
    bool autoPaintSplat();
    bool clearPaintedFoliage();

    [[nodiscard]] bool canUndoStroke() const noexcept { return !undoStack_.empty(); }
    [[nodiscard]] bool canRedoStroke() const noexcept { return !redoStack_.empty(); }
    bool undoStroke();
    bool redoStroke();

    void refreshTargets();

signals:
    void modeChanged(lumora::editor::LandscapeMode mode);
    /// Emitted when a splatmap PNG on disk changed so the renderer invalidates its GPU texture cache.
    void textureFileChanged(const QString& absolutePath);
    void statusMessage(const QString& text);

private:
    struct StrokeSnapshot {
        enum class Kind { Height, Splat, Foliage } kind = Kind::Height;
        Uuid entity;
        std::filesystem::path file;
        float maxHeight = 25.0f;
        TerrainData heightBefore;
        TerrainData heightAfter;
        TerrainSplatData splatBefore;
        TerrainSplatData splatAfter;
        std::vector<PaintedFoliageInstance> foliageBefore;
        std::vector<PaintedFoliageInstance> foliageAfter;
    };

    std::string ensureTerrainHeightmap(entt::entity e);
    std::string ensureTerrainSplatmap(entt::entity e);
    std::string ensureFoliagePaintedFile(entt::entity e);
    void applySnapshot(const StrokeSnapshot& snap, bool redo);
    void updateUndoButtons();
    void updateFoliageStats();

    EditorContext& ctx_;
    std::filesystem::path projectRoot_;

    LandscapeMode mode_ = LandscapeMode::Off;
    TerrainSculptOp sculptOp_ = TerrainSculptOp::Raise;
    int paintLayer_ = 1;  // Rock by default (since default terrain starts as Grass)
    bool foliageErase_ = false;
    float radius_ = 10.0f;
    float strength_ = 4.0f;
    float hardness_ = 0.35f;
    float targetHeight_ = 5.0f;
    bool sampleFlattenHeight_ = true;
    int foliageDensity_ = 6;
    float foliageMinSpacing_ = 1.5f;
    float foliageMinScale_ = 0.75f;
    float foliageMaxScale_ = 1.35f;
    float foliageMaxSlope_ = 35.0f;
    std::uint32_t strokeCounter_ = 1;

    // Active stroke state.
    bool stroking_ = false;
    entt::entity strokeEntity_ = entt::null;
    std::string strokeRelPath_;
    TerrainData liveHeight_;
    TerrainData startHeight_;
    TerrainSplatData liveSplat_;
    TerrainSplatData startSplat_;
    std::vector<PaintedFoliageInstance> liveFoliage_;
    std::vector<PaintedFoliageInstance> startFoliage_;
    bool strokeDirty_ = false;
    float splatFlushTimer_ = 0.0f;

    std::vector<StrokeSnapshot> undoStack_;
    std::vector<StrokeSnapshot> redoStack_;

    // UI widgets.
    QButtonGroup* modeGroup_ = nullptr;
    QButtonGroup* sculptGroup_ = nullptr;
    QButtonGroup* layerGroup_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QDoubleSpinBox* radiusSpin_ = nullptr;
    QDoubleSpinBox* strengthSpin_ = nullptr;
    QDoubleSpinBox* hardnessSpin_ = nullptr;
    QDoubleSpinBox* targetHeightSpin_ = nullptr;
    QCheckBox* sampleHeightCheck_ = nullptr;
    QComboBox* foliageCombo_ = nullptr;
    QToolButton* foliagePaintBtn_ = nullptr;
    QToolButton* foliageEraseBtn_ = nullptr;
    QSpinBox* foliageDensitySpin_ = nullptr;
    QDoubleSpinBox* foliageSpacingSpin_ = nullptr;
    QDoubleSpinBox* foliageMinScaleSpin_ = nullptr;
    QDoubleSpinBox* foliageMaxScaleSpin_ = nullptr;
    QDoubleSpinBox* foliageSlopeSpin_ = nullptr;
    QLabel* terrainInfoLabel_ = nullptr;
    QLabel* foliageStatsLabel_ = nullptr;
    QPushButton* undoBtn_ = nullptr;
    QPushButton* redoBtn_ = nullptr;
};

} // namespace lumora::editor
