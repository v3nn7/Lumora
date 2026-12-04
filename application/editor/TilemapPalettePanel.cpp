#include "editor/TilemapPalettePanel.hpp"

#include "editor/EditorContext.hpp"
#include "scene/Components.hpp"
#include "scene/Scene.hpp"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>

namespace lumora::editor {

TilemapPalettePanel::TilemapPalettePanel(EditorContext& ctx, QWidget* parent)
    : QWidget(parent), ctx_(ctx) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    auto* title = new QLabel(tr("Tilemap Brush (2D)"));
    title->setStyleSheet(QStringLiteral("font-weight: 600;"));
    layout->addWidget(title);

    paintCheck_ = new QCheckBox(tr("Enable Tile Brush (click/drag in 2D viewport)"));
    paintCheck_->setObjectName(QStringLiteral("tilemapPaintCheck"));
    layout->addWidget(paintCheck_);

    auto* tileRow = new QHBoxLayout;
    tileRow->addWidget(new QLabel(tr("Tile ID (-1 = Erase):")));
    tileSpin_ = new QSpinBox;
    tileSpin_->setObjectName(QStringLiteral("tilemapTileSpin"));
    tileSpin_->setRange(-1, 255);
    tileSpin_->setValue(0);
    tileRow->addWidget(tileSpin_);
    layout->addLayout(tileRow);

    auto* actions = new QHBoxLayout;
    auto* eraseBtn = new QPushButton(tr("Eraser"));
    auto* floorBtn = new QPushButton(tr("Fill Floor"));
    auto* clearBtn = new QPushButton(tr("Clear All"));
    actions->addWidget(eraseBtn);
    actions->addWidget(floorBtn);
    actions->addWidget(clearBtn);
    layout->addLayout(actions);

    statusLabel_ = new QLabel(tr("Select an entity with Tilemap (2D) to paint tiles."));
    statusLabel_->setProperty("muted", true);
    statusLabel_->setWordWrap(true);
    layout->addWidget(statusLabel_);
    layout->addStretch(1);

    connect(paintCheck_, &QCheckBox::toggled, this, [this](bool on) { paintActive_ = on; });
    connect(tileSpin_, &QSpinBox::valueChanged, this, [this](int v) { activeTile_ = v; });
    connect(eraseBtn, &QPushButton::clicked, this, [this] { setActiveTile(-1); });
    connect(floorBtn, &QPushButton::clicked, this, &TilemapPalettePanel::fillFloor);
    connect(clearBtn, &QPushButton::clicked, this, &TilemapPalettePanel::clearAll);
}

void TilemapPalettePanel::setPaintActive(bool active) {
    paintActive_ = active;
    if (paintCheck_ != nullptr && paintCheck_->isChecked() != active) {
        paintCheck_->setChecked(active);
    }
}

void TilemapPalettePanel::setActiveTile(std::int32_t tileId) {
    activeTile_ = tileId;
    if (tileSpin_ != nullptr && tileSpin_->value() != tileId) {
        tileSpin_->setValue(tileId);
    }
}

bool TilemapPalettePanel::paintAtWorldXY(glm::vec2 worldXY, bool erase) {
    Scene* scene = ctx_.scene();
    const entt::entity e = ctx_.selectedEntity();
    if (scene == nullptr || e == entt::null || !scene->registry().all_of<TilemapComponent>(e)) return false;

    auto& tm = scene->registry().get<TilemapComponent>(e);
    const glm::mat4 inv = glm::inverse(scene->worldMatrix(e));
    const glm::vec3 local = glm::vec3(inv * glm::vec4(worldXY.x, worldXY.y, 0.0f, 1.0f));
    const float cell = std::max(tm.cellSize, 0.05f);
    const auto tx = static_cast<std::int32_t>(std::floor(local.x / cell));
    const auto ty = static_cast<std::int32_t>(std::floor(local.y / cell));
    if (tx < 0 || ty < 0 || tx >= tm.width || ty >= tm.height) return false;

    const std::int32_t targetTile = erase ? -1 : activeTile_;
    if (tm.tileAt(tx, ty) == targetTile) return false;
    const Uuid id = scene->uuidOf(e);
    ctx_.edit(erase ? tr("Erase Tile") : tr("Paint Tile"), [id, tx, ty, targetTile](Scene& s) {
        const entt::entity target = s.findByUuid(id);
        if (target == entt::null || !s.registry().all_of<TilemapComponent>(target)) return;
        s.registry().get<TilemapComponent>(target).setTile(tx, ty, targetTile);
    });
    statusLabel_->setText(tr("Painted cell (%1, %2) = %3").arg(tx).arg(ty).arg(targetTile));
    return true;
}

void TilemapPalettePanel::fillFloor() {
    Scene* scene = ctx_.scene();
    const entt::entity e = ctx_.selectedEntity();
    if (scene == nullptr || e == entt::null || !scene->registry().all_of<TilemapComponent>(e)) return;
    const Uuid targetId = scene->uuidOf(e);
    const std::int32_t id = activeTile_ < 0 ? 0 : activeTile_;
    ctx_.edit(tr("Fill Tilemap Floor"), [targetId, id](Scene& s) {
        const entt::entity target = s.findByUuid(targetId);
        if (target == entt::null || !s.registry().all_of<TilemapComponent>(target)) return;
        auto& tm = s.registry().get<TilemapComponent>(target);
        for (std::int32_t x = 0; x < tm.width; ++x) tm.setTile(x, 0, id);
    });
    statusLabel_->setText(tr("Filled bottom row with tile %1").arg(id));
}

void TilemapPalettePanel::clearAll() {
    Scene* scene = ctx_.scene();
    const entt::entity e = ctx_.selectedEntity();
    if (scene == nullptr || e == entt::null || !scene->registry().all_of<TilemapComponent>(e)) return;
    const Uuid targetId = scene->uuidOf(e);
    ctx_.edit(tr("Clear Tilemap"), [targetId](Scene& s) {
        const entt::entity target = s.findByUuid(targetId);
        if (target == entt::null || !s.registry().all_of<TilemapComponent>(target)) return;
        s.registry().get<TilemapComponent>(target).tilesCsv.clear();
    });
    statusLabel_->setText(tr("Cleared tilemap"));
}

} // namespace lumora::editor
