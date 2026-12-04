#pragma once

#include "common/ModuleExport.hpp"

#include <glm/vec2.hpp>
#include <QWidget>

#include <cstdint>
#include <filesystem>

class QCheckBox;
class QLabel;
class QSpinBox;

namespace lumora::editor {

class EditorContext;
class SpriteSheetGridWidget;

/// Tilemap brush, 4-bit Rule Tile auto-tiling & visual Sprite Sheet Slicer panel for 2D scenes.
class LUMORA_EDITOR_API TilemapPalettePanel final : public QWidget {
    Q_OBJECT
public:
    explicit TilemapPalettePanel(EditorContext& ctx, std::filesystem::path projectRoot = {}, QWidget* parent = nullptr);

    [[nodiscard]] bool isPaintActive() const noexcept { return paintActive_; }
    void setPaintActive(bool active);
    [[nodiscard]] std::int32_t activeTile() const noexcept { return activeTile_; }
    void setActiveTile(std::int32_t tileId);
    [[nodiscard]] bool isAutoTile() const noexcept { return autoTile_; }
    void setAutoTile(bool enabled);

    /// Paints or erases the tile cell at world XY position on the selected TilemapComponent.
    /// When Auto-Tile (Rule Tiles) is active, updates the cell and its 4 cardinal neighbours (0..15).
    bool paintAtWorldXY(glm::vec2 worldXY, bool erase = false);

    /// Slices the selected entity's SpriteRendererComponent (and SpriteAnimatorComponent if present)
    /// into a `columns x rows` grid and selects `frameIndex` (undoable).
    bool sliceSelectedSprite(std::int32_t columns, std::int32_t rows, std::int32_t frameIndex);

private:
    void fillFloor();
    void clearAll();
    void applyAutoTileAll();
    void refreshFromSelection();

    EditorContext& ctx_;
    std::filesystem::path projectRoot_;
    bool paintActive_ = false;
    bool autoTile_ = false;
    std::int32_t activeTile_ = 0;
    QCheckBox* paintCheck_ = nullptr;
    QCheckBox* autoTileCheck_ = nullptr;
    QSpinBox* tileSpin_ = nullptr;
    QSpinBox* sliceColsSpin_ = nullptr;
    QSpinBox* sliceRowsSpin_ = nullptr;
    SpriteSheetGridWidget* slicerGrid_ = nullptr;
    QLabel* statusLabel_ = nullptr;
};

} // namespace lumora::editor
