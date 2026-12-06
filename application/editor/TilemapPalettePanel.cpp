#include "editor/TilemapPalettePanel.hpp"

#include "common/ProjectUi.hpp"
#include "editor/EditorContext.hpp"
#include "scene/Components.hpp"
#include "scene/Scene.hpp"

#include <QCheckBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace lumora::editor {

/// Interactive visual sprite-sheet grid preview: displays a texture with a Columns x Rows
/// slicing overlay and lets the user click any cell to pick a tile or slice a sprite frame.
class SpriteSheetGridWidget final : public QWidget {
public:
    std::function<void(std::int32_t)> onCellClicked;

    explicit SpriteSheetGridWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumHeight(140);
        setCursor(Qt::PointingHandCursor);
    }

    void setGrid(std::int32_t cols, std::int32_t rows, std::int32_t selected) {
        cols_ = std::max(cols, 1);
        rows_ = std::max(rows, 1);
        selected_ = selected;
        update();
    }

    void setImagePath(const QString& absPath) {
        if (imagePath_ == absPath) return;
        imagePath_ = absPath;
        pixmap_ = absPath.isEmpty() ? QPixmap() : QPixmap(absPath);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, false);
        const QRect area = rect().adjusted(2, 2, -2, -2);
        p.fillRect(area, QColor(0x16, 0x19, 0x20));
        if (!pixmap_.isNull()) {
            p.drawPixmap(area, pixmap_);
        }
        const double cw = static_cast<double>(area.width()) / static_cast<double>(cols_);
        const double ch = static_cast<double>(area.height()) / static_cast<double>(rows_);
        p.setPen(QPen(QColor(120, 210, 200, 140), 1.0));
        for (std::int32_t c = 0; c <= cols_; ++c) {
            const int x = area.left() + static_cast<int>(std::round(static_cast<double>(c) * cw));
            p.drawLine(x, area.top(), x, area.bottom());
        }
        for (std::int32_t r = 0; r <= rows_; ++r) {
            const int y = area.top() + static_cast<int>(std::round(static_cast<double>(r) * ch));
            p.drawLine(area.left(), y, area.right(), y);
        }
        if (selected_ >= 0 && selected_ < cols_ * rows_) {
            const std::int32_t sc = selected_ % cols_;
            const std::int32_t sr = selected_ / cols_;
            const QRect sel(area.left() + static_cast<int>(std::round(sc * cw)),
                            area.top() + static_cast<int>(std::round(sr * ch)),
                            std::max(1, static_cast<int>(std::round(cw))),
                            std::max(1, static_cast<int>(std::round(ch))));
            p.fillRect(sel, QColor(56, 189, 178, 70));
            p.setPen(QPen(QColor(126, 240, 228), 2.0));
            p.drawRect(sel.adjusted(1, 1, -1, -1));
        }
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton) {
            QWidget::mousePressEvent(e);
            return;
        }
        const QRect area = rect().adjusted(2, 2, -2, -2);
        if (!area.contains(e->pos())) return;
        const std::int32_t c = std::clamp(static_cast<std::int32_t>((e->pos().x() - area.left()) * cols_ / std::max(area.width(), 1)),
                                          0, cols_ - 1);
        const std::int32_t r = std::clamp(static_cast<std::int32_t>((e->pos().y() - area.top()) * rows_ / std::max(area.height(), 1)),
                                          0, rows_ - 1);
        selected_ = r * cols_ + c;
        update();
        if (onCellClicked) onCellClicked(selected_);
    }

private:
    std::int32_t cols_ = 4;
    std::int32_t rows_ = 4;
    std::int32_t selected_ = 0;
    QString imagePath_;
    QPixmap pixmap_;
};

TilemapPalettePanel::TilemapPalettePanel(EditorContext& ctx, std::filesystem::path projectRoot, QWidget* parent)
    : QWidget(parent), ctx_(ctx), projectRoot_(std::move(projectRoot)) {
    setMinimumWidth(180);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    auto* body = new QWidget;
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    auto* title = new QLabel(tr("Tilemap Brush & Rule Tiles (2D)"));
    title->setStyleSheet(QStringLiteral("font-weight: 600;"));
    title->setWordWrap(true);
    layout->addWidget(title);

    paintCheck_ = new QCheckBox(tr("Enable Tile Brush (2D viewport)"));
    paintCheck_->setToolTip(tr("Enable Tile Brush (click/drag in 2D viewport)"));
    paintCheck_->setObjectName(QStringLiteral("tilemapPaintCheck"));
    layout->addWidget(paintCheck_);

    autoTileCheck_ = new QCheckBox(tr("Auto-Tile (4-bit N/E/S/W)"));
    autoTileCheck_->setToolTip(tr("Auto-Tile (Rule Tiles 4-bit N/E/S/W)"));
    autoTileCheck_->setObjectName(QStringLiteral("tilemapAutoTileCheck"));
    layout->addWidget(autoTileCheck_);

    auto* tileRow = new QHBoxLayout;
    tileRow->addWidget(new QLabel(tr("Tile ID (-1 = Erase):")));
    tileSpin_ = new QSpinBox;
    tileSpin_->setObjectName(QStringLiteral("tilemapTileSpin"));
    tileSpin_->setRange(-1, 255);
    tileSpin_->setValue(0);
    tileRow->addWidget(tileSpin_);
    layout->addLayout(tileRow);

    auto* actions = new QGridLayout;
    actions->setSpacing(4);
    auto* eraseBtn = new QPushButton(tr("Eraser"));
    auto* floorBtn = new QPushButton(tr("Fill Floor"));
    auto* autoBtn = new QPushButton(tr("Auto-Tile All"));
    auto* clearBtn = new QPushButton(tr("Clear"));
    actions->addWidget(eraseBtn, 0, 0);
    actions->addWidget(floorBtn, 0, 1);
    actions->addWidget(autoBtn, 1, 0);
    actions->addWidget(clearBtn, 1, 1);
    layout->addLayout(actions);

    auto* divider = new QFrame;
    divider->setFrameShape(QFrame::HLine);
    layout->addWidget(divider);

    auto* slicerTitle = new QLabel(tr("Sprite Sheet Slicer"));
    slicerTitle->setStyleSheet(QStringLiteral("font-weight: 600;"));
    layout->addWidget(slicerTitle);

    auto* gridRow = new QHBoxLayout;
    gridRow->addWidget(new QLabel(tr("Cols:")));
    sliceColsSpin_ = new QSpinBox;
    sliceColsSpin_->setObjectName(QStringLiteral("slicerColsSpin"));
    sliceColsSpin_->setRange(1, 64);
    sliceColsSpin_->setValue(4);
    gridRow->addWidget(sliceColsSpin_);
    gridRow->addWidget(new QLabel(tr("Rows:")));
    sliceRowsSpin_ = new QSpinBox;
    sliceRowsSpin_->setObjectName(QStringLiteral("slicerRowsSpin"));
    sliceRowsSpin_->setRange(1, 64);
    sliceRowsSpin_->setValue(4);
    gridRow->addWidget(sliceRowsSpin_);
    layout->addLayout(gridRow);

    slicerGrid_ = new SpriteSheetGridWidget;
    slicerGrid_->setObjectName(QStringLiteral("spriteSheetSlicerGrid"));
    slicerGrid_->onCellClicked = [this](std::int32_t cell) {
        Scene* scene = ctx_.scene();
        const entt::entity e = ctx_.selectedEntity();
        if (scene != nullptr && e != entt::null && scene->registry().all_of<SpriteRendererComponent>(e) &&
            !scene->registry().all_of<TilemapComponent>(e)) {
            sliceSelectedSprite(sliceColsSpin_->value(), sliceRowsSpin_->value(), cell);
        } else {
            setActiveTile(cell);
        }
    };
    layout->addWidget(slicerGrid_);

    statusLabel_ = new QLabel(tr("Select a Tilemap (2D) to paint or a Sprite Renderer (2D) to slice."));
    statusLabel_->setProperty("muted", true);
    statusLabel_->setWordWrap(true);
    layout->addWidget(statusLabel_);
    layout->addStretch(1);
    scroll->setWidget(body);
    outer->addWidget(scroll);

    connect(paintCheck_, &QCheckBox::toggled, this, [this](bool on) { paintActive_ = on; });
    connect(autoTileCheck_, &QCheckBox::toggled, this, [this](bool on) { autoTile_ = on; });
    connect(tileSpin_, &QSpinBox::valueChanged, this, [this](int v) {
        activeTile_ = v;
        slicerGrid_->setGrid(sliceColsSpin_->value(), sliceRowsSpin_->value(), activeTile_);
    });
    auto updateGrid = [this] { slicerGrid_->setGrid(sliceColsSpin_->value(), sliceRowsSpin_->value(), activeTile_); };
    connect(sliceColsSpin_, &QSpinBox::valueChanged, this, updateGrid);
    connect(sliceRowsSpin_, &QSpinBox::valueChanged, this, updateGrid);
    connect(eraseBtn, &QPushButton::clicked, this, [this] { setActiveTile(-1); });
    connect(floorBtn, &QPushButton::clicked, this, &TilemapPalettePanel::fillFloor);
    connect(autoBtn, &QPushButton::clicked, this, &TilemapPalettePanel::applyAutoTileAll);
    connect(clearBtn, &QPushButton::clicked, this, &TilemapPalettePanel::clearAll);
    connect(&ctx_, &EditorContext::selectionChanged, this, &TilemapPalettePanel::refreshFromSelection);
    connect(&ctx_, &EditorContext::sceneReplaced, this, &TilemapPalettePanel::refreshFromSelection);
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
    if (slicerGrid_ != nullptr) {
        slicerGrid_->setGrid(sliceColsSpin_->value(), sliceRowsSpin_->value(), activeTile_);
    }
}

void TilemapPalettePanel::setAutoTile(bool enabled) {
    autoTile_ = enabled;
    if (autoTileCheck_ != nullptr && autoTileCheck_->isChecked() != enabled) {
        autoTileCheck_->setChecked(enabled);
    }
}

void TilemapPalettePanel::refreshFromSelection() {
    Scene* scene = ctx_.scene();
    const entt::entity e = ctx_.selectedEntity();
    if (scene == nullptr || e == entt::null) {
        slicerGrid_->setImagePath({});
        return;
    }
    auto resolveAbs = [this](const std::string& rel) -> QString {
        if (rel.empty() || projectRoot_.empty()) return {};
        return app::toQString(projectRoot_ / rel);
    };
    if (const auto* tm = scene->registry().try_get<TilemapComponent>(e)) {
        sliceColsSpin_->setValue(std::max(tm->tileColumns, 1));
        sliceRowsSpin_->setValue(std::max(tm->tileRows, 1));
        if (tm->autoTile != autoTile_) setAutoTile(tm->autoTile);
        slicerGrid_->setImagePath(resolveAbs(tm->tilesetTexture));
        slicerGrid_->setGrid(tm->tileColumns, tm->tileRows, activeTile_);
    } else if (const auto* sp = scene->registry().try_get<SpriteRendererComponent>(e)) {
        std::int32_t cols = sliceColsSpin_->value();
        std::int32_t rows = sliceRowsSpin_->value();
        std::int32_t frame = 0;
        if (const auto* anim = scene->registry().try_get<SpriteAnimatorComponent>(e)) {
            cols = std::max(anim->columns, 1);
            rows = std::max(anim->rows, 1);
            frame = anim->currentFrame;
            sliceColsSpin_->setValue(cols);
            sliceRowsSpin_->setValue(rows);
        }
        slicerGrid_->setImagePath(resolveAbs(sp->texture));
        slicerGrid_->setGrid(cols, rows, frame);
    } else {
        slicerGrid_->setImagePath({});
    }
}

bool TilemapPalettePanel::paintAtWorldXY(glm::vec2 worldXY, bool erase) {
    Scene* scene = ctx_.scene();
    const entt::entity e = ctx_.selectedEntity();
    if (scene == nullptr || e == entt::null || !scene->registry().all_of<TilemapComponent>(e)) return false;

    const auto& tm = scene->registry().get<TilemapComponent>(e);
    const glm::mat4 inv = glm::inverse(scene->worldMatrix(e));
    const glm::vec3 local = glm::vec3(inv * glm::vec4(worldXY.x, worldXY.y, 0.0f, 1.0f));
    const float cell = std::max(tm.cellSize, 0.05f);
    const auto tx = static_cast<std::int32_t>(std::floor(local.x / cell));
    const auto ty = static_cast<std::int32_t>(std::floor(local.y / cell));
    if (tx < 0 || ty < 0 || tx >= tm.width || ty >= tm.height) return false;

    const bool useAuto = autoTile_ || tm.autoTile;
    const std::int32_t targetTile = erase ? -1 : (useAuto ? 0 : activeTile_);
    if (!useAuto && tm.tileAt(tx, ty) == targetTile) return false;
    if (useAuto && erase && tm.tileAt(tx, ty) < 0) return false;

    const Uuid id = scene->uuidOf(e);
    ctx_.edit(erase ? tr("Erase Tile") : tr("Paint Tile"), [id, tx, ty, targetTile, useAuto](Scene& s) {
        const entt::entity target = s.findByUuid(id);
        if (target == entt::null || !s.registry().all_of<TilemapComponent>(target)) return;
        auto& map = s.registry().get<TilemapComponent>(target);
        map.setTile(tx, ty, targetTile);
        if (useAuto) {
            const std::int32_t coords[5][2] = {{tx, ty}, {tx, ty + 1}, {tx + 1, ty}, {tx, ty - 1}, {tx - 1, ty}};
            for (const auto& c : coords) {
                if (c[0] < 0 || c[1] < 0 || c[0] >= map.width || c[1] >= map.height) continue;
                if (map.tileAt(c[0], c[1]) >= 0) {
                    map.setTile(c[0], c[1], map.autoTileMask(c[0], c[1]));
                }
            }
        }
    });
    statusLabel_->setText(tr("Painted cell (%1, %2)").arg(tx).arg(ty));
    return true;
}

bool TilemapPalettePanel::sliceSelectedSprite(std::int32_t columns, std::int32_t rows, std::int32_t frameIndex) {
    Scene* scene = ctx_.scene();
    const entt::entity e = ctx_.selectedEntity();
    if (scene == nullptr || e == entt::null || !scene->registry().all_of<SpriteRendererComponent>(e)) return false;

    const std::int32_t cols = std::max(columns, 1);
    const std::int32_t rws = std::max(rows, 1);
    const std::int32_t clamped = std::clamp(frameIndex, 0, cols * rws - 1);
    SpriteAnimatorComponent helper;
    helper.columns = cols;
    helper.rows = rws;
    const glm::vec4 uv = helper.frameUvRect(clamped);

    const Uuid id = scene->uuidOf(e);
    ctx_.edit(tr("Slice Sprite Frame"), [id, cols, rws, clamped, uv](Scene& s) {
        const entt::entity target = s.findByUuid(id);
        if (target == entt::null || !s.registry().all_of<SpriteRendererComponent>(target)) return;
        s.registry().get<SpriteRendererComponent>(target).uvRect = uv;
        if (auto* anim = s.registry().try_get<SpriteAnimatorComponent>(target)) {
            anim->columns = cols;
            anim->rows = rws;
            anim->currentFrame = clamped;
        }
    });
    if (slicerGrid_ != nullptr) slicerGrid_->setGrid(cols, rws, clamped);
    statusLabel_->setText(tr("Sliced sprite %1x%2 -> frame %3").arg(cols).arg(rws).arg(clamped));
    return true;
}

void TilemapPalettePanel::fillFloor() {
    Scene* scene = ctx_.scene();
    const entt::entity e = ctx_.selectedEntity();
    if (scene == nullptr || e == entt::null || !scene->registry().all_of<TilemapComponent>(e)) return;
    const Uuid targetId = scene->uuidOf(e);
    const std::int32_t id = activeTile_ < 0 ? 0 : activeTile_;
    const bool useAuto = autoTile_ || scene->registry().get<TilemapComponent>(e).autoTile;
    ctx_.edit(tr("Fill Tilemap Floor"), [targetId, id, useAuto](Scene& s) {
        const entt::entity target = s.findByUuid(targetId);
        if (target == entt::null || !s.registry().all_of<TilemapComponent>(target)) return;
        auto& tm = s.registry().get<TilemapComponent>(target);
        for (std::int32_t x = 0; x < tm.width; ++x) tm.setTile(x, 0, id);
        if (useAuto) tm.applyAutoTiling();
    });
    statusLabel_->setText(tr("Filled bottom row with tile %1").arg(id));
}

void TilemapPalettePanel::applyAutoTileAll() {
    Scene* scene = ctx_.scene();
    const entt::entity e = ctx_.selectedEntity();
    if (scene == nullptr || e == entt::null || !scene->registry().all_of<TilemapComponent>(e)) return;
    const Uuid targetId = scene->uuidOf(e);
    ctx_.edit(tr("Apply Auto-Tiling"), [targetId](Scene& s) {
        const entt::entity target = s.findByUuid(targetId);
        if (target == entt::null || !s.registry().all_of<TilemapComponent>(target)) return;
        s.registry().get<TilemapComponent>(target).applyAutoTiling();
    });
    statusLabel_->setText(tr("Applied 4-bit Rule Tile auto-tiling"));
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
