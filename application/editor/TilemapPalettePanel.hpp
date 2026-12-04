#pragma once

#include "common/ModuleExport.hpp"

#include <glm/vec2.hpp>
#include <QWidget>

#include <cstdint>

class QCheckBox;
class QLabel;
class QSpinBox;

namespace lumora::editor {

class EditorContext;

/// Tilemap brush & palette panel for 2D scenes: pick a tile index (or -1 to erase), toggle paint
/// mode, and paint directly onto the selected entity's TilemapComponent in the 2D viewport.
class LUMORA_EDITOR_API TilemapPalettePanel final : public QWidget {
    Q_OBJECT
public:
    explicit TilemapPalettePanel(EditorContext& ctx, QWidget* parent = nullptr);

    [[nodiscard]] bool isPaintActive() const noexcept { return paintActive_; }
    void setPaintActive(bool active);
    [[nodiscard]] std::int32_t activeTile() const noexcept { return activeTile_; }
    void setActiveTile(std::int32_t tileId);

    /// Paints or erases the tile cell at world XY position on the selected TilemapComponent.
    /// Returns true if a tile was modified.
    bool paintAtWorldXY(glm::vec2 worldXY, bool erase = false);

private:
    void fillFloor();
    void clearAll();

    EditorContext& ctx_;
    bool paintActive_ = false;
    std::int32_t activeTile_ = 0;
    QCheckBox* paintCheck_ = nullptr;
    QSpinBox* tileSpin_ = nullptr;
    QLabel* statusLabel_ = nullptr;
};

} // namespace lumora::editor
