#include "editor/LandscapeEditorPanel.hpp"

#include "common/Theme.hpp"
#include "editor/EditorContext.hpp"
#include "scene/Scene.hpp"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace lumora::editor {

namespace {

QToolButton* makeToggleBtn(const QString& text, const QString& tip, bool checked = false) {
    auto* b = new QToolButton;
    b->setText(text);
    b->setToolTip(tip);
    b->setCheckable(true);
    b->setChecked(checked);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    b->setMinimumHeight(28);
    return b;
}

QFrame* makeCard(const QString& title, QLayout* inner) {
    auto* frame = new QFrame;
    frame->setFrameShape(QFrame::StyledPanel);
    frame->setStyleSheet(QStringLiteral(
        "QFrame { background: #1e2128; border: 1px solid #2e333e; border-radius: 6px; }"
        "QLabel { border: none; background: transparent; }"));
    auto* lay = new QVBoxLayout(frame);
    lay->setContentsMargins(8, 6, 8, 8);
    lay->setSpacing(6);
    if (!title.isEmpty()) {
        auto* lbl = new QLabel(title);
        lbl->setStyleSheet(QStringLiteral("font-weight: 600; color: #c7d0e0; font-size: 11px;"));
        lay->addWidget(lbl);
    }
    lay->addLayout(inner);
    return frame;
}

} // namespace

LandscapeEditorPanel::LandscapeEditorPanel(EditorContext& ctx, std::filesystem::path projectRoot, QWidget* parent)
    : QWidget(parent), ctx_(ctx), projectRoot_(std::move(projectRoot)) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    scroll->setMinimumWidth(180);
    auto* body = new QWidget;
    body->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    // Mode bar: Off / Sculpt / Paint Layers / Foliage
    auto* modeRow = new QGridLayout;
    modeRow->setSpacing(4);
    modeGroup_ = new QButtonGroup(this);
    modeGroup_->setExclusive(true);
    auto addModeBtn = [&](LandscapeMode m, const QString& label, const QString& tip, int col) {
        auto* btn = makeToggleBtn(label, tip, m == LandscapeMode::Off);
        btn->setStyleSheet(QStringLiteral(
            "QToolButton { background: #262a33; border: 1px solid #353b48; border-radius: 5px; padding: 4px 6px; color: #d8dee9; }"
            "QToolButton:checked { background: #3b6fd8; border-color: #5b8ff8; color: #ffffff; font-weight: 600; }"
            "QToolButton:hover:!checked { background: #2f3542; }"));
        modeGroup_->addButton(btn, static_cast<int>(m));
        modeRow->addWidget(btn, 0, col);
    };
    addModeBtn(LandscapeMode::Off, tr("Select"), tr("Disable terrain brush and use normal gizmo selection"), 0);
    addModeBtn(LandscapeMode::Sculpt, tr("Sculpt"), tr("Raise, lower, smooth, flatten or add noise to terrain heights"), 1);
    addModeBtn(LandscapeMode::PaintLayers, tr("Paint"), tr("Paint 4 terrain texture layers (Grass, Rock, Sand, Snow)"), 2);
    addModeBtn(LandscapeMode::PaintFoliage, tr("Foliage"), tr("Paint or erase instanced foliage meshes onto terrain"), 3);
    connect(modeGroup_, &QButtonGroup::idClicked, this, [this](int id) { setMode(static_cast<LandscapeMode>(id)); });
    layout->addLayout(modeRow);

    // Active terrain info + quick create + undo/redo row
    auto* statusCol = new QVBoxLayout;
    statusCol->setSpacing(4);
    terrainInfoLabel_ = new QLabel(tr("No terrain in scene"));
    terrainInfoLabel_->setProperty("muted", true);
    terrainInfoLabel_->setWordWrap(true);
    statusCol->addWidget(terrainInfoLabel_);

    auto* quickRow = new QHBoxLayout;
    quickRow->setSpacing(4);
    auto* newTerrainBtn = new QPushButton(tr("+ Terrain"));
    newTerrainBtn->setToolTip(tr("Create a new sculpted Terrain entity in the scene"));
    connect(newTerrainBtn, &QPushButton::clicked, this, [this] { createTerrain(); });
    undoBtn_ = new QPushButton(tr("Undo"));
    undoBtn_->setEnabled(false);
    connect(undoBtn_, &QPushButton::clicked, this, [this] { undoStroke(); });
    redoBtn_ = new QPushButton(tr("Redo"));
    redoBtn_->setEnabled(false);
    connect(redoBtn_, &QPushButton::clicked, this, [this] { redoStroke(); });
    quickRow->addWidget(newTerrainBtn);
    quickRow->addWidget(undoBtn_);
    quickRow->addWidget(redoBtn_);
    statusCol->addLayout(quickRow);
    layout->addWidget(makeCard(tr("Landscape"), statusCol));

    // Common brush settings card
    auto* brushForm = new QFormLayout;
    brushForm->setSpacing(5);
    radiusSpin_ = new QDoubleSpinBox;
    radiusSpin_->setRange(0.5, 120.0);
    radiusSpin_->setSingleStep(1.0);
    radiusSpin_->setSuffix(QStringLiteral(" m"));
    radiusSpin_->setValue(radius_);
    connect(radiusSpin_, &QDoubleSpinBox::valueChanged, this, [this](double v) { radius_ = static_cast<float>(v); });

    strengthSpin_ = new QDoubleSpinBox;
    strengthSpin_->setRange(0.05, 40.0);
    strengthSpin_->setSingleStep(0.5);
    strengthSpin_->setValue(strength_);
    connect(strengthSpin_, &QDoubleSpinBox::valueChanged, this, [this](double v) { strength_ = static_cast<float>(v); });

    hardnessSpin_ = new QDoubleSpinBox;
    hardnessSpin_->setRange(0.0, 0.99);
    hardnessSpin_->setSingleStep(0.05);
    hardnessSpin_->setValue(hardness_);
    connect(hardnessSpin_, &QDoubleSpinBox::valueChanged, this, [this](double v) { hardness_ = static_cast<float>(v); });

    brushForm->addRow(tr("Brush Radius"), radiusSpin_);
    brushForm->addRow(tr("Strength"), strengthSpin_);
    brushForm->addRow(tr("Hardness"), hardnessSpin_);
    layout->addWidget(makeCard(tr("Brush"), brushForm));

    // Mode-specific pages
    pages_ = new QStackedWidget;

    // Page 0: Off / idle hint
    {
        auto* p = new QWidget;
        auto* pl = new QVBoxLayout(p);
        pl->setContentsMargins(0, 0, 0, 0);
        auto* hint = new QLabel(
            tr("Choose <b>Sculpt</b>, <b>Paint</b>, or <b>Foliage</b> above to activate the live 3D terrain brush "
               "in the viewport.<br><br>"
               "• <b>Left-drag</b> on terrain: apply brush<br>"
               "• <b>Shift + drag</b>: invert (Raise ↔ Lower, Paint ↔ Erase)<br>"
               "• <b>[ / ]</b>: shrink or grow brush radius"));
        hint->setWordWrap(true);
        hint->setStyleSheet(QStringLiteral("color: #9ba5b8; padding: 6px;"));
        pl->addWidget(hint);
        pl->addStretch(1);
        pages_->addWidget(p);
    }

    // Page 1: Sculpt tools
    {
        auto* p = new QWidget;
        auto* pl = new QVBoxLayout(p);
        pl->setContentsMargins(0, 0, 0, 0);
        pl->setSpacing(6);

        auto* grid = new QGridLayout;
        grid->setSpacing(4);
        sculptGroup_ = new QButtonGroup(this);
        sculptGroup_->setExclusive(true);
        auto addOp = [&](TerrainSculptOp op, const QString& text, const QString& tip, int r, int c) {
            auto* b = makeToggleBtn(text, tip, op == sculptOp_);
            b->setStyleSheet(QStringLiteral(
                "QToolButton { background: #262a33; border: 1px solid #353b48; border-radius: 5px; padding: 4px; color: #d8dee9; }"
                "QToolButton:checked { background: #2d8a64; border-color: #46b888; color: #ffffff; font-weight: 600; }"));
            sculptGroup_->addButton(b, static_cast<int>(op));
            grid->addWidget(b, r, c);
        };
        addOp(TerrainSculptOp::Raise, tr("▲ Raise"), tr("Pull terrain upward (Shift lowers)"), 0, 0);
        addOp(TerrainSculptOp::Lower, tr("▼ Lower"), tr("Push terrain downward (Shift raises)"), 0, 1);
        addOp(TerrainSculptOp::Smooth, tr("≈ Smooth"), tr("Soften sharp peaks and ridges"), 1, 0);
        addOp(TerrainSculptOp::Flatten, tr("▬ Flatten"), tr("Level terrain toward Target Height"), 1, 1);
        addOp(TerrainSculptOp::Noise, tr("∿ Noise"), tr("Add organic fractal bumpiness"), 2, 0);
        addOp(TerrainSculptOp::SetHeight, tr("⇳ Plateau"), tr("Set terrain directly to Target Height"), 2, 1);
        connect(sculptGroup_, &QButtonGroup::idClicked, this, [this](int id) { sculptOp_ = static_cast<TerrainSculptOp>(id); });

        auto* flattenForm = new QFormLayout;
        targetHeightSpin_ = new QDoubleSpinBox;
        targetHeightSpin_->setRange(0.0, 500.0);
        targetHeightSpin_->setSingleStep(0.5);
        targetHeightSpin_->setSuffix(QStringLiteral(" m"));
        targetHeightSpin_->setValue(targetHeight_);
        connect(targetHeightSpin_, &QDoubleSpinBox::valueChanged, this, [this](double v) { targetHeight_ = static_cast<float>(v); });
        sampleHeightCheck_ = new QCheckBox(tr("Sample height on click"));
        sampleHeightCheck_->setChecked(sampleFlattenHeight_);
        connect(sampleHeightCheck_, &QCheckBox::toggled, this, [this](bool on) { sampleFlattenHeight_ = on; });
        flattenForm->addRow(tr("Target Height"), targetHeightSpin_);
        flattenForm->addRow(QString(), sampleHeightCheck_);

        auto* inner = new QVBoxLayout;
        inner->addLayout(grid);
        inner->addLayout(flattenForm);
        pl->addWidget(makeCard(tr("Sculpt Tool"), inner));
        pl->addStretch(1);
        pages_->addWidget(p);
    }

    // Page 2: Splat Layer Painting
    {
        auto* p = new QWidget;
        auto* pl = new QVBoxLayout(p);
        pl->setContentsMargins(0, 0, 0, 0);
        pl->setSpacing(6);

        auto* grid = new QGridLayout;
        grid->setSpacing(4);
        layerGroup_ = new QButtonGroup(this);
        layerGroup_->setExclusive(true);
        struct LayerMeta {
            int idx;
            const char* name;
            const char* swatch;
        };
        const LayerMeta layers[] = {
            {0, "Grass (R)", "#4b7a2c"},
            {1, "Rock (G)", "#6e6a63"},
            {2, "Sand (B)", "#c4ae74"},
            {3, "Snow (A)", "#e6edf7"},
        };
        for (const auto& l : layers) {
            auto* b = makeToggleBtn(tr(l.name), tr("Paint %1 onto the terrain splatmap").arg(tr(l.name)), l.idx == paintLayer_);
            b->setStyleSheet(QStringLiteral(
                "QToolButton { background: #262a33; border: 1px solid #353b48; border-left: 8px solid %1; border-radius: 5px; "
                "padding: 5px 8px; color: #e2e8f0; text-align: left; }"
                "QToolButton:checked { background: #344462; border-color: #6b9eff; border-left: 8px solid %1; font-weight: 600; }")
                                 .arg(QLatin1String(l.swatch)));
            layerGroup_->addButton(b, l.idx);
            grid->addWidget(b, l.idx / 2, l.idx % 2);
        }
        connect(layerGroup_, &QButtonGroup::idClicked, this, [this](int id) { paintLayer_ = id; });

        auto* autoBtn = new QPushButton(tr("Auto-Paint by Slope & Altitude"));
        autoBtn->setToolTip(tr("Fill the splatmap automatically: sand in lowlands, grass on plains, rock on cliffs, snow on peaks"));
        connect(autoBtn, &QPushButton::clicked, this, [this] { autoPaintSplat(); });

        auto* inner = new QVBoxLayout;
        inner->addLayout(grid);
        inner->addWidget(autoBtn);
        pl->addWidget(makeCard(tr("Terrain Layers (Splatmap)"), inner));
        pl->addStretch(1);
        pages_->addWidget(p);
    }

    // Page 3: Foliage Brush
    {
        auto* p = new QWidget;
        auto* pl = new QVBoxLayout(p);
        pl->setContentsMargins(0, 0, 0, 0);
        pl->setSpacing(6);

        auto* folCol = new QVBoxLayout;
        folCol->setSpacing(6);

        auto* targetRow = new QHBoxLayout;
        foliageCombo_ = new QComboBox;
        auto* newFolBtn = new QPushButton(tr("+ Layer"));
        newFolBtn->setToolTip(tr("Create a new painted Foliage entity in the scene"));
        connect(newFolBtn, &QPushButton::clicked, this, [this] { createFoliageLayer(); });
        connect(foliageCombo_, &QComboBox::currentIndexChanged, this, [this] { updateFoliageStats(); });
        targetRow->addWidget(foliageCombo_, 1);
        targetRow->addWidget(newFolBtn);
        folCol->addLayout(targetRow);

        auto* actRow = new QHBoxLayout;
        foliagePaintBtn_ = makeToggleBtn(tr("Paint Foliage"), tr("Scatter foliage under the brush (Shift erases)"), !foliageErase_);
        foliageEraseBtn_ = makeToggleBtn(tr("Erase Foliage"), tr("Remove painted foliage inside the brush"), foliageErase_);
        auto* actGroup = new QButtonGroup(this);
        actGroup->setExclusive(true);
        actGroup->addButton(foliagePaintBtn_, 0);
        actGroup->addButton(foliageEraseBtn_, 1);
        connect(actGroup, &QButtonGroup::idClicked, this, [this](int id) { foliageErase_ = (id == 1); });
        actRow->addWidget(foliagePaintBtn_);
        actRow->addWidget(foliageEraseBtn_);
        folCol->addLayout(actRow);

        auto* form = new QFormLayout;
        form->setSpacing(4);
        foliageDensitySpin_ = new QSpinBox;
        foliageDensitySpin_->setRange(1, 80);
        foliageDensitySpin_->setValue(foliageDensity_);
        connect(foliageDensitySpin_, &QSpinBox::valueChanged, this, [this](int v) { foliageDensity_ = v; });

        foliageSpacingSpin_ = new QDoubleSpinBox;
        foliageSpacingSpin_->setRange(0.1, 30.0);
        foliageSpacingSpin_->setSingleStep(0.25);
        foliageSpacingSpin_->setSuffix(QStringLiteral(" m"));
        foliageSpacingSpin_->setValue(foliageMinSpacing_);
        connect(foliageSpacingSpin_, &QDoubleSpinBox::valueChanged, this, [this](double v) { foliageMinSpacing_ = static_cast<float>(v); });

        foliageMinScaleSpin_ = new QDoubleSpinBox;
        foliageMinScaleSpin_->setRange(0.05, 20.0);
        foliageMinScaleSpin_->setSingleStep(0.1);
        foliageMinScaleSpin_->setValue(foliageMinScale_);
        connect(foliageMinScaleSpin_, &QDoubleSpinBox::valueChanged, this, [this](double v) { foliageMinScale_ = static_cast<float>(v); });

        foliageMaxScaleSpin_ = new QDoubleSpinBox;
        foliageMaxScaleSpin_->setRange(0.05, 20.0);
        foliageMaxScaleSpin_->setSingleStep(0.1);
        foliageMaxScaleSpin_->setValue(foliageMaxScale_);
        connect(foliageMaxScaleSpin_, &QDoubleSpinBox::valueChanged, this, [this](double v) { foliageMaxScale_ = static_cast<float>(v); });

        foliageSlopeSpin_ = new QDoubleSpinBox;
        foliageSlopeSpin_->setRange(0.0, 90.0);
        foliageSlopeSpin_->setSingleStep(2.0);
        foliageSlopeSpin_->setSuffix(QStringLiteral("°"));
        foliageSlopeSpin_->setValue(foliageMaxSlope_);
        connect(foliageSlopeSpin_, &QDoubleSpinBox::valueChanged, this, [this](double v) { foliageMaxSlope_ = static_cast<float>(v); });

        form->addRow(tr("Density / dab"), foliageDensitySpin_);
        form->addRow(tr("Min Spacing"), foliageSpacingSpin_);
        form->addRow(tr("Min Scale"), foliageMinScaleSpin_);
        form->addRow(tr("Max Scale"), foliageMaxScaleSpin_);
        form->addRow(tr("Max Slope"), foliageSlopeSpin_);
        folCol->addLayout(form);

        foliageStatsLabel_ = new QLabel(tr("Painted: 0 instances"));
        foliageStatsLabel_->setProperty("muted", true);
        folCol->addWidget(foliageStatsLabel_);

        auto* clearBtn = new QPushButton(tr("Clear Painted Instances"));
        connect(clearBtn, &QPushButton::clicked, this, [this] { clearPaintedFoliage(); });
        folCol->addWidget(clearBtn);

        pl->addWidget(makeCard(tr("Foliage Brush"), folCol));
        pl->addStretch(1);
        pages_->addWidget(p);
    }

    layout->addWidget(pages_, 1);
    scroll->setWidget(body);
    outer->addWidget(scroll);

    connect(&ctx_, &EditorContext::sceneReplaced, this, &LandscapeEditorPanel::refreshTargets);
    connect(&ctx_, &EditorContext::structureChanged, this, &LandscapeEditorPanel::refreshTargets);
    connect(&ctx_, &EditorContext::selectionChanged, this, [this](Uuid) { refreshTargets(); });
    refreshTargets();
}

LandscapeEditorPanel::~LandscapeEditorPanel() = default;

void LandscapeEditorPanel::setProjectRoot(std::filesystem::path root) {
    projectRoot_ = std::move(root);
    refreshTargets();
}

void LandscapeEditorPanel::setMode(LandscapeMode mode) {
    if (mode_ == mode) return;
    if (stroking_) endStroke();
    mode_ = mode;
    if (auto* b = modeGroup_->button(static_cast<int>(mode))) b->setChecked(true);
    pages_->setCurrentIndex(static_cast<int>(mode));
    if (mode == LandscapeMode::PaintLayers && strength_ > 1.0f) {
        setBrushStrength(0.65f);
    } else if (mode == LandscapeMode::Sculpt && strength_ <= 1.0f) {
        setBrushStrength(4.0f);
    }
    refreshTargets();
    emit modeChanged(mode_);
}

void LandscapeEditorPanel::setSculptOp(TerrainSculptOp op) {
    sculptOp_ = op;
    if (auto* b = sculptGroup_->button(static_cast<int>(op))) b->setChecked(true);
}

void LandscapeEditorPanel::setPaintLayer(int layer) {
    paintLayer_ = std::clamp(layer, 0, 3);
    if (auto* b = layerGroup_->button(paintLayer_)) b->setChecked(true);
}

void LandscapeEditorPanel::setFoliageErase(bool erase) {
    foliageErase_ = erase;
    if (foliageErase_) foliageEraseBtn_->setChecked(true);
    else foliagePaintBtn_->setChecked(true);
}

void LandscapeEditorPanel::setBrushRadius(float radius) {
    radius_ = std::clamp(radius, 0.5f, 120.0f);
    if (radiusSpin_ != nullptr) {
        const QSignalBlocker block(radiusSpin_);
        radiusSpin_->setValue(radius_);
    }
}

void LandscapeEditorPanel::adjustBrushRadius(float factor) {
    setBrushRadius(radius_ * factor);
}

void LandscapeEditorPanel::setBrushStrength(float strength) {
    strength_ = std::clamp(strength, 0.05f, 40.0f);
    if (strengthSpin_ != nullptr) {
        const QSignalBlocker block(strengthSpin_);
        strengthSpin_->setValue(strength_);
    }
}

void LandscapeEditorPanel::setBrushHardness(float hardness) {
    hardness_ = std::clamp(hardness, 0.0f, 0.99f);
    if (hardnessSpin_ != nullptr) {
        const QSignalBlocker block(hardnessSpin_);
        hardnessSpin_->setValue(hardness_);
    }
}

entt::entity LandscapeEditorPanel::activeTerrain() const {
    Scene* scene = ctx_.scene();
    if (scene == nullptr) return entt::null;
    const entt::entity sel = ctx_.selectedEntity();
    if (sel != entt::null && scene->registry().all_of<TerrainComponent>(sel)) return sel;
    for (auto [e, t] : scene->registry().view<TerrainComponent>().each()) return e;
    return entt::null;
}

entt::entity LandscapeEditorPanel::activeFoliage() const {
    Scene* scene = ctx_.scene();
    if (scene == nullptr) return entt::null;
    if (foliageCombo_ != nullptr && foliageCombo_->currentIndex() >= 0) {
        const QString idStr = foliageCombo_->currentData().toString();
        if (!idStr.isEmpty()) {
            if (auto uuid = Uuid::parse(idStr.toStdString())) {
                const entt::entity e = scene->findByUuid(*uuid);
                if (e != entt::null && scene->registry().all_of<FoliageComponent>(e)) return e;
            }
        }
    }
    const entt::entity sel = ctx_.selectedEntity();
    if (sel != entt::null && scene->registry().all_of<FoliageComponent>(sel)) return sel;
    for (auto [e, f] : scene->registry().view<FoliageComponent>().each()) return e;
    return entt::null;
}

std::string LandscapeEditorPanel::ensureTerrainHeightmap(entt::entity e) {
    Scene* scene = ctx_.scene();
    if (scene == nullptr || e == entt::null) return {};
    auto& terrain = scene->registry().get<TerrainComponent>(e);
    if (!terrain.heightmap.empty()) return terrain.heightmap;
    const std::string rel = "Content/Terrain/Height_" + scene->uuidOf(e).toString().substr(0, 8) + ".png";
    const auto td = terrainData(terrain, projectRoot_);
    if (auto res = saveTerrainHeightmap(*td, terrain.height, projectRoot_ / rel); !res) {
        emit statusMessage(tr("Could not save heightmap: %1").arg(QString::fromStdString(res.error().message)));
        return {};
    }
    terrain.heightmap = rel;
    ctx_.setDirty(true);
    ctx_.notifyValuesChanged(this);
    return rel;
}

std::string LandscapeEditorPanel::ensureTerrainSplatmap(entt::entity e) {
    Scene* scene = ctx_.scene();
    if (scene == nullptr || e == entt::null) return {};
    auto& terrain = scene->registry().get<TerrainComponent>(e);
    if (!terrain.splatmap.empty()) return terrain.splatmap;
    const std::string rel = "Content/Terrain/Splat_" + scene->uuidOf(e).toString().substr(0, 8) + ".png";
    const auto td = terrainData(terrain, projectRoot_);
    const TerrainSplatData initial = generateAutoTerrainSplat(*td, terrain.height, 256);
    if (auto res = saveTerrainSplat(initial, projectRoot_ / rel); !res) {
        emit statusMessage(tr("Could not save splatmap: %1").arg(QString::fromStdString(res.error().message)));
        return {};
    }
    terrain.splatmap = rel;
    ctx_.setDirty(true);
    ctx_.notifyValuesChanged(this);
    emit textureFileChanged(QString::fromStdString((projectRoot_ / rel).generic_string()));
    return rel;
}

std::string LandscapeEditorPanel::ensureFoliagePaintedFile(entt::entity e) {
    Scene* scene = ctx_.scene();
    if (scene == nullptr || e == entt::null) return {};
    auto& fol = scene->registry().get<FoliageComponent>(e);
    if (!fol.paintedFile.empty()) return fol.paintedFile;
    const std::string rel = "Content/Terrain/Foliage_" + scene->uuidOf(e).toString().substr(0, 8) + ".lfoliage";
    if (auto res = savePaintedFoliage(projectRoot_ / rel, {}); !res) {
        emit statusMessage(tr("Could not create foliage file: %1").arg(QString::fromStdString(res.error().message)));
        return {};
    }
    fol.paintedFile = rel;
    ctx_.setDirty(true);
    ctx_.notifyValuesChanged(this);
    return rel;
}

entt::entity LandscapeEditorPanel::createTerrain() {
    Scene* scene = ctx_.scene();
    if (scene == nullptr || ctx_.isPlaying()) return entt::null;
    const entt::entity e = ctx_.createEntity(tr("Terrain"), [](Scene& s, entt::entity ent) {
        auto& t = s.registry().emplace<TerrainComponent>(ent);
        t.size = 160.0f;
        t.height = 24.0f;
        t.resolution = 129;
        t.hillSize = 55.0f;
    });
    if (e != entt::null) {
        ctx_.select(scene->uuidOf(e));
        refreshTargets();
        emit statusMessage(tr("Created Terrain — choose Sculpt or Paint to shape it"));
    }
    return e;
}

entt::entity LandscapeEditorPanel::createFoliageLayer() {
    Scene* scene = ctx_.scene();
    if (scene == nullptr || ctx_.isPlaying()) return entt::null;
    const entt::entity e = ctx_.createEntity(tr("Painted Foliage"), [](Scene& s, entt::entity ent) {
        auto& f = s.registry().emplace<FoliageComponent>(ent);
        f.count = 0;  // painted instances only by default
        f.mesh = MeshPrimitive::Cylinder;
        f.color = {0.22f, 0.46f, 0.17f};
        f.onTerrain = true;
    });
    if (e != entt::null) {
        ensureFoliagePaintedFile(e);
        refreshTargets();
        if (foliageCombo_ != nullptr) {
            const QString idStr = QString::fromStdString(scene->uuidOf(e).toString());
            const int idx = foliageCombo_->findData(idStr);
            if (idx >= 0) foliageCombo_->setCurrentIndex(idx);
        }
        emit statusMessage(tr("Created Foliage layer — drag over terrain to paint instances"));
    }
    return e;
}

bool LandscapeEditorPanel::autoPaintSplat() {
    Scene* scene = ctx_.scene();
    const entt::entity e = activeTerrain();
    if (scene == nullptr || e == entt::null || projectRoot_.empty()) return false;
    auto& terrain = scene->registry().get<TerrainComponent>(e);
    const std::string rel = terrain.splatmap.empty()
                                ? ("Content/Terrain/Splat_" + scene->uuidOf(e).toString().substr(0, 8) + ".png")
                                : terrain.splatmap;
    const auto absPath = projectRoot_ / rel;
    const TerrainSplatData before = loadTerrainSplat(absPath, 256);
    const auto td = terrainData(terrain, projectRoot_);
    const TerrainSplatData after = generateAutoTerrainSplat(*td, terrain.height, 256);
    if (auto res = saveTerrainSplat(after, absPath); !res) {
        emit statusMessage(tr("Auto-paint failed: %1").arg(QString::fromStdString(res.error().message)));
        return false;
    }
    if (terrain.splatmap.empty()) {
        terrain.splatmap = rel;
        ctx_.notifyValuesChanged(this);
    }
    StrokeSnapshot snap;
    snap.kind = StrokeSnapshot::Kind::Splat;
    snap.entity = scene->uuidOf(e);
    snap.file = absPath;
    snap.splatBefore = before;
    snap.splatAfter = after;
    undoStack_.push_back(std::move(snap));
    redoStack_.clear();
    updateUndoButtons();
    ctx_.setDirty(true);
    emit textureFileChanged(QString::fromStdString(absPath.generic_string()));
    emit statusMessage(tr("Auto-painted 4-layer splatmap (%1)").arg(QString::fromStdString(rel)));
    return true;
}

bool LandscapeEditorPanel::clearPaintedFoliage() {
    Scene* scene = ctx_.scene();
    const entt::entity e = activeFoliage();
    if (scene == nullptr || e == entt::null || projectRoot_.empty()) return false;
    const auto& fol = scene->registry().get<FoliageComponent>(e);
    if (fol.paintedFile.empty()) return false;
    const auto absPath = projectRoot_ / fol.paintedFile;
    const auto before = loadPaintedFoliage(absPath);
    if (before.empty()) return false;
    if (auto res = savePaintedFoliage(absPath, {}); !res) return false;
    StrokeSnapshot snap;
    snap.kind = StrokeSnapshot::Kind::Foliage;
    snap.entity = scene->uuidOf(e);
    snap.file = absPath;
    snap.foliageBefore = before;
    snap.foliageAfter = {};
    undoStack_.push_back(std::move(snap));
    redoStack_.clear();
    updateUndoButtons();
    updateFoliageStats();
    ctx_.setDirty(true);
    emit statusMessage(tr("Cleared %1 painted foliage instances").arg(before.size()));
    return true;
}

bool LandscapeEditorPanel::beginStroke(const TerrainRayHit& hit, bool shiftHeld) {
    Scene* scene = ctx_.scene();
    if (scene == nullptr || ctx_.isPlaying() || mode_ == LandscapeMode::Off || projectRoot_.empty()) return false;
    if (hit.entity == entt::null || !scene->registry().all_of<TerrainComponent>(hit.entity)) return false;

    stroking_ = false;
    strokeDirty_ = false;
    splatFlushTimer_ = 0.0f;

    if (mode_ == LandscapeMode::Sculpt) {
        const std::string rel = ensureTerrainHeightmap(hit.entity);
        if (rel.empty()) return false;
        const auto& terrain = scene->registry().get<TerrainComponent>(hit.entity);
        liveHeight_ = *terrainData(terrain, projectRoot_);
        startHeight_ = liveHeight_;
        if ((sculptOp_ == TerrainSculptOp::Flatten || sculptOp_ == TerrainSculptOp::SetHeight) && sampleFlattenHeight_) {
            targetHeight_ = hit.localPoint.y;
            if (targetHeightSpin_ != nullptr) {
                const QSignalBlocker block(targetHeightSpin_);
                targetHeightSpin_->setValue(targetHeight_);
            }
        }
        strokeEntity_ = hit.entity;
        strokeRelPath_ = rel;
        stroking_ = true;
        return continueStroke(hit, 1.0f / 60.0f, shiftHeld);
    }

    if (mode_ == LandscapeMode::PaintLayers) {
        const std::string rel = ensureTerrainSplatmap(hit.entity);
        if (rel.empty()) return false;
        liveSplat_ = loadTerrainSplat(projectRoot_ / rel, 256);
        startSplat_ = liveSplat_;
        strokeEntity_ = hit.entity;
        strokeRelPath_ = rel;
        stroking_ = true;
        return continueStroke(hit, 1.0f / 60.0f, shiftHeld);
    }

    if (mode_ == LandscapeMode::PaintFoliage) {
        entt::entity folEnt = activeFoliage();
        if (folEnt == entt::null) folEnt = createFoliageLayer();
        if (folEnt == entt::null) return false;
        const std::string rel = ensureFoliagePaintedFile(folEnt);
        if (rel.empty()) return false;
        liveFoliage_ = loadPaintedFoliage(projectRoot_ / rel);
        startFoliage_ = liveFoliage_;
        strokeEntity_ = folEnt;
        strokeRelPath_ = rel;
        stroking_ = true;
        return continueStroke(hit, 1.0f / 60.0f, shiftHeld);
    }

    return false;
}

bool LandscapeEditorPanel::continueStroke(const TerrainRayHit& hit, float dt, bool shiftHeld) {
    Scene* scene = ctx_.scene();
    if (!stroking_ || scene == nullptr || strokeEntity_ == entt::null) return false;

    if (mode_ == LandscapeMode::Sculpt) {
        if (!scene->registry().valid(strokeEntity_) || !scene->registry().all_of<TerrainComponent>(strokeEntity_)) return false;
        const auto& terrain = scene->registry().get<TerrainComponent>(strokeEntity_);
        TerrainBrush b;
        b.op = sculptOp_;
        if (shiftHeld) {
            if (b.op == TerrainSculptOp::Raise) b.op = TerrainSculptOp::Lower;
            else if (b.op == TerrainSculptOp::Lower) b.op = TerrainSculptOp::Raise;
        }
        b.radius = radius_;
        b.strength = strength_;
        b.hardness = hardness_;
        b.targetHeight = targetHeight_;
        b.maxHeight = terrain.height;
        b.seed = static_cast<std::uint32_t>(terrain.seed) + strokeCounter_;
        if (applyTerrainSculpt(liveHeight_, hit.localPoint.x, hit.localPoint.z, b, std::clamp(dt, 0.005f, 0.1f))) {
            strokeDirty_ = true;
            setLiveTerrainData(projectRoot_, strokeRelPath_, liveHeight_);
            return true;
        }
        return false;
    }

    if (mode_ == LandscapeMode::PaintLayers) {
        if (!scene->registry().valid(strokeEntity_) || !scene->registry().all_of<TerrainComponent>(strokeEntity_)) return false;
        const auto& terrain = scene->registry().get<TerrainComponent>(strokeEntity_);
        const auto td = terrainData(terrain, projectRoot_);
        const glm::vec2 uv = td->uvAt(hit.localPoint.x, hit.localPoint.z);
        const float radiusNorm = radius_ / std::max(terrain.size, 1e-4f);
        const int targetLayer = shiftHeld ? 0 : paintLayer_;
        if (applyTerrainSplat(liveSplat_, uv.x, uv.y, targetLayer, radiusNorm, std::clamp(strength_, 0.05f, 1.0f), hardness_)) {
            strokeDirty_ = true;
            splatFlushTimer_ += dt;
            if (splatFlushTimer_ >= 0.08f) {
                splatFlushTimer_ = 0.0f;
                const auto absPath = projectRoot_ / strokeRelPath_;
                if (saveTerrainSplat(liveSplat_, absPath)) {
                    emit textureFileChanged(QString::fromStdString(absPath.generic_string()));
                }
            }
            return true;
        }
        return false;
    }

    if (mode_ == LandscapeMode::PaintFoliage) {
        const bool erase = foliageErase_ != shiftHeld;
        int delta = 0;
        if (erase) {
            delta = eraseFoliageBrush(liveFoliage_, hit.worldPoint, radius_);
        } else {
            FoliageBrush fb;
            fb.radius = radius_;
            fb.density = foliageDensity_;
            fb.minSpacing = foliageMinSpacing_;
            fb.minScale = foliageMinScale_;
            fb.maxScale = foliageMaxScale_;
            fb.maxSlopeDeg = foliageMaxSlope_;
            fb.randomRotation = true;
            fb.snapToTerrain = true;
            fb.seed = ++strokeCounter_;
            delta = paintFoliageBrush(liveFoliage_, *scene, hit.worldPoint, fb, projectRoot_);
        }
        if (delta > 0) {
            strokeDirty_ = true;
            (void)savePaintedFoliage(projectRoot_ / strokeRelPath_, liveFoliage_);
            updateFoliageStats();
            return true;
        }
        return false;
    }

    return false;
}

void LandscapeEditorPanel::endStroke() {
    if (!stroking_) return;
    stroking_ = false;
    Scene* scene = ctx_.scene();
    if (!strokeDirty_ || scene == nullptr || strokeEntity_ == entt::null || !scene->registry().valid(strokeEntity_)) {
        if (mode_ == LandscapeMode::Sculpt && !strokeRelPath_.empty()) clearLiveTerrainData(projectRoot_, strokeRelPath_);
        return;
    }

    const auto absPath = projectRoot_ / strokeRelPath_;
    StrokeSnapshot snap;
    snap.entity = scene->uuidOf(strokeEntity_);
    snap.file = absPath;

    if (mode_ == LandscapeMode::Sculpt) {
        const auto& terrain = scene->registry().get<TerrainComponent>(strokeEntity_);
        clearLiveTerrainData(projectRoot_, strokeRelPath_);
        if (auto res = saveTerrainHeightmap(liveHeight_, terrain.height, absPath); !res) {
            emit statusMessage(tr("Could not save sculpted heightmap: %1").arg(QString::fromStdString(res.error().message)));
            return;
        }
        snap.kind = StrokeSnapshot::Kind::Height;
        snap.maxHeight = terrain.height;
        snap.heightBefore = std::move(startHeight_);
        snap.heightAfter = std::move(liveHeight_);
    } else if (mode_ == LandscapeMode::PaintLayers) {
        if (auto res = saveTerrainSplat(liveSplat_, absPath); !res) {
            emit statusMessage(tr("Could not save splatmap: %1").arg(QString::fromStdString(res.error().message)));
            return;
        }
        emit textureFileChanged(QString::fromStdString(absPath.generic_string()));
        snap.kind = StrokeSnapshot::Kind::Splat;
        snap.splatBefore = std::move(startSplat_);
        snap.splatAfter = std::move(liveSplat_);
    } else if (mode_ == LandscapeMode::PaintFoliage) {
        (void)savePaintedFoliage(absPath, liveFoliage_);
        snap.kind = StrokeSnapshot::Kind::Foliage;
        snap.foliageBefore = std::move(startFoliage_);
        snap.foliageAfter = std::move(liveFoliage_);
        updateFoliageStats();
    }

    undoStack_.push_back(std::move(snap));
    if (undoStack_.size() > 40) undoStack_.erase(undoStack_.begin());
    redoStack_.clear();
    updateUndoButtons();
    ctx_.setDirty(true);
    ++strokeCounter_;
}

void LandscapeEditorPanel::applySnapshot(const StrokeSnapshot& snap, bool redo) {
    if (snap.kind == StrokeSnapshot::Kind::Height) {
        const TerrainData& target = redo ? snap.heightAfter : snap.heightBefore;
        (void)saveTerrainHeightmap(target, snap.maxHeight, snap.file);
    } else if (snap.kind == StrokeSnapshot::Kind::Splat) {
        const TerrainSplatData& target = redo ? snap.splatAfter : snap.splatBefore;
        if (saveTerrainSplat(target, snap.file)) {
            emit textureFileChanged(QString::fromStdString(snap.file.generic_string()));
        }
    } else if (snap.kind == StrokeSnapshot::Kind::Foliage) {
        const auto& target = redo ? snap.foliageAfter : snap.foliageBefore;
        (void)savePaintedFoliage(snap.file, target);
        updateFoliageStats();
    }
    ctx_.setDirty(true);
}

bool LandscapeEditorPanel::undoStroke() {
    if (undoStack_.empty()) return false;
    StrokeSnapshot snap = std::move(undoStack_.back());
    undoStack_.pop_back();
    applySnapshot(snap, false);
    redoStack_.push_back(std::move(snap));
    updateUndoButtons();
    return true;
}

bool LandscapeEditorPanel::redoStroke() {
    if (redoStack_.empty()) return false;
    StrokeSnapshot snap = std::move(redoStack_.back());
    redoStack_.pop_back();
    applySnapshot(snap, true);
    undoStack_.push_back(std::move(snap));
    updateUndoButtons();
    return true;
}

void LandscapeEditorPanel::updateUndoButtons() {
    if (undoBtn_ != nullptr) undoBtn_->setEnabled(!undoStack_.empty());
    if (redoBtn_ != nullptr) redoBtn_->setEnabled(!redoStack_.empty());
}

void LandscapeEditorPanel::updateFoliageStats() {
    if (foliageStatsLabel_ == nullptr) return;
    Scene* scene = ctx_.scene();
    const entt::entity e = activeFoliage();
    if (scene == nullptr || e == entt::null) {
        foliageStatsLabel_->setText(tr("No Foliage entity (click + Layer)"));
        return;
    }
    const auto& fol = scene->registry().get<FoliageComponent>(e);
    std::size_t painted = 0;
    if (!fol.paintedFile.empty() && !projectRoot_.empty()) {
        painted = loadPaintedFoliage(projectRoot_ / fol.paintedFile).size();
    }
    foliageStatsLabel_->setText(tr("Painted: %1  ·  Procedural scatter: %2").arg(painted).arg(fol.count));
}

void LandscapeEditorPanel::refreshTargets() {
    Scene* scene = ctx_.scene();
    if (terrainInfoLabel_ != nullptr) {
        const entt::entity tEnt = activeTerrain();
        if (scene != nullptr && tEnt != entt::null) {
            const auto& t = scene->registry().get<TerrainComponent>(tEnt);
            terrainInfoLabel_->setText(tr("Terrain: %1 (%2×%2, %3 m)")
                                           .arg(QString::fromStdString(scene->nameOf(tEnt)))
                                           .arg(t.resolution)
                                           .arg(static_cast<int>(t.size)));
        } else {
            terrainInfoLabel_->setText(tr("No Terrain in scene — click '+ Terrain' to add one"));
        }
    }
    if (foliageCombo_ != nullptr) {
        const QString prev = foliageCombo_->currentData().toString();
        const QSignalBlocker block(foliageCombo_);
        foliageCombo_->clear();
        if (scene != nullptr) {
            for (auto [e, f] : scene->registry().view<FoliageComponent>().each()) {
                foliageCombo_->addItem(QString::fromStdString(scene->nameOf(e)),
                                       QString::fromStdString(scene->uuidOf(e).toString()));
            }
        }
        const int idx = foliageCombo_->findData(prev);
        if (idx >= 0) foliageCombo_->setCurrentIndex(idx);
    }
    updateFoliageStats();
}

} // namespace lumora::editor
