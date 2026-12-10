#include "editor/InspectorPanel.hpp"

#include "editor/AddComponentMenu.hpp"

#include "common/Theme.hpp"
#include "editor/EditorContext.hpp"
#include "editor/EntityFactory.hpp"
#include "editor/MaterialEditor.hpp"
#include "assets/AssetLibrary.hpp"
#include "common/ProjectUi.hpp"
#include "runtime/PlutoScript.hpp"
#include "scene/ComponentRegistry.hpp"
#include "scene/Prefab.hpp"
#include "scene/Scene.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string_view>

namespace lumora::editor {

namespace {

QFormLayout* makeForm(QWidget* body) {
    auto* form = new QFormLayout(body);
    form->setContentsMargins(8, 8, 4, 4);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(6);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    return form;
}

std::vector<std::pair<std::string, float>> parseScriptParams(std::string_view text) {
    std::vector<std::pair<std::string, float>> result;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == ',' || text[i] == ';')) ++i;
        const std::size_t eq = text.find('=', i);
        if (eq == std::string_view::npos) break;
        std::string_view k = text.substr(i, eq - i);
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.remove_suffix(1);
        std::size_t vStart = eq + 1;
        while (vStart < text.size() && (text[vStart] == ' ' || text[vStart] == '\t')) ++vStart;
        std::size_t vEnd = vStart;
        while (vEnd < text.size() && text[vEnd] != ',' && text[vEnd] != ';') ++vEnd;
        const std::string vStr(text.substr(vStart, vEnd - vStart));
        char* end = nullptr;
        const float val = std::strtof(vStr.c_str(), &end);
        if (!k.empty() && end != vStr.c_str()) {
            result.emplace_back(std::string(k), val);
        }
        i = vEnd + 1;
    }
    return result;
}

std::string upsertScriptParam(std::string_view text, const std::string& key, float value) {
    auto entries = parseScriptParams(text);
    bool updated = false;
    for (auto& [k, v] : entries) {
        if (k == key) {
            v = value;
            updated = true;
            break;
        }
    }
    if (!updated) entries.emplace_back(key, value);
    std::string out;
    char buf[48];
    for (std::size_t idx = 0; idx < entries.size(); ++idx) {
        if (idx > 0) out += ", ";
        std::snprintf(buf, sizeof(buf), "%.6g", static_cast<double>(entries[idx].second));
        out += entries[idx].first;
        out += '=';
        out += buf;
    }
    return out;
}

QIcon componentIcon(const std::string& id) {
    static const std::pair<const char*, const char*> kIcons[] = {
        {"Transform", "entity"}, {"MeshRenderer", "cube"}, {"Light", "light"}, {"Camera", "camera"}, {"Rotator", "rotate"},
        {"RigidBody", "sparkle"}, {"RigidBody2D", "sparkle"}, {"Collider", "grid"}, {"BoxCollider2D", "grid"},
        {"CircleCollider2D", "grid"}, {"ParticleEmitter", "sparkle"}};
    for (const auto& [component, icon] : kIcons) {
        if (id == component) return app::theme::icon(QString::fromLatin1(icon));
    }
    return app::theme::icon(QStringLiteral("settings"));
}

bool usesMaterial(const Scene& scene, entt::entity e) {
    const auto* mesh = scene.registry().try_get<MeshRendererComponent>(e);
    return mesh != nullptr && !mesh->material.empty();
}

/// Mesh Renderer fields a material asset replaces.
bool overriddenByMaterial(const std::string& field) {
    static const char* kFields[] = {"baseColor", "metallic", "roughness", "emissive", "emissiveStrength", "pattern",
                                    "baseColorTexture", "metallicRoughnessTexture", "normalTexture", "emissiveTexture"};
    return std::ranges::any_of(kFields, [&](const char* f) { return field == f; });
}

QLabel* fieldLabel(const QString& text) {
    auto* label = new QLabel(text);
    label->setProperty("muted", true);
    label->setMinimumWidth(62);
    label->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    return label;
}

} // namespace

InspectorPanel::InspectorPanel(EditorContext& ctx, AssetPicker pickAsset, QWidget* parent)
    : QWidget(parent), ctx_(ctx), pickAsset_(std::move(pickAsset)) {
    setMinimumWidth(200);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    scroll_ = new QScrollArea;
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    scroll_->setMinimumWidth(180);
    layout->addWidget(scroll_);

    refreshTimer_ = new QTimer(this);
    refreshTimer_->setInterval(100);  // live values while simulating
    connect(refreshTimer_, &QTimer::timeout, this, [this] {
        if (ctx_.isPlaying() || pendingRebuild_) refreshValues();
    });
    refreshTimer_->start();

    connect(&ctx_, &EditorContext::selectionChanged, this, [this] {
        assetPath_.clear();  // an entity (or nothing) was selected: show that again
        syncStructure();
    });
    connect(&ctx_, &EditorContext::sceneReplaced, this, &InspectorPanel::rebuild);
    connect(&ctx_, &EditorContext::structureChanged, this, [this] {
        // Only rebuild if the inspected entity/mode's actual layout changed (e.g. a component was
        // added/removed on this entity). Remote collab edits to other entities or field values
        // only refresh in place so focus, drags, and scroll position are never interrupted.
        syncStructure();
    });
    valueCoalesceTimer_ = new QTimer(this);
    valueCoalesceTimer_->setSingleShot(true);
    valueCoalesceTimer_->setInterval(16);
    connect(valueCoalesceTimer_, &QTimer::timeout, this, [this] {
        lastValueRefresh_.restart();
        refreshValues();
    });
    connect(&ctx_, &EditorContext::valuesChanged, this, [this](QObject* source) {
        if (source == this) return;
        // Coalesce high-frequency gizmo/drag bursts to ~60 Hz while keeping single edits immediate.
        if (lastValueRefresh_.isValid() && lastValueRefresh_.elapsed() < 16) {
            if (!valueCoalesceTimer_->isActive()) valueCoalesceTimer_->start();
            return;
        }
        lastValueRefresh_.restart();
        refreshValues();
    });
    connect(&ctx_, &EditorContext::mode2DChanged, this, [this](bool) { rebuild(); });
    rebuild();
}

InspectorPanel::LayoutSignature InspectorPanel::computeSignature() const {
    LayoutSignature sig;
    if (!assetPath_.isEmpty()) {
        sig.mode = LayoutSignature::Mode::Asset;
        sig.assetPath = assetPath_;
        return sig;
    }
    Scene* scene = ctx_.scene();
    if (scene == nullptr) {
        sig.mode = LayoutSignature::Mode::Empty;
        return sig;
    }
    const entt::entity e = ctx_.selectedEntity();
    if (e == entt::null) {
        sig.mode = LayoutSignature::Mode::Environment;
        return sig;
    }
    sig.mode = LayoutSignature::Mode::Entity;
    sig.entity = scene->uuidOf(e);
    sig.selectionCount = ctx_.selection().size();
    const ComponentRegistry& registry = ComponentRegistry::builtin();
    for (const ComponentDesc& desc : registry.components()) {
        if (desc.has(scene->registry(), e)) sig.componentIds.push_back(desc.id);
    }
    if (const auto* mesh = scene->registry().try_get<MeshRendererComponent>(e)) {
        sig.meshMaterial = mesh->material;
    }
    if (const auto* script = scene->registry().try_get<ScriptComponent>(e)) {
        sig.scriptBehaviour = script->behaviour;
    }
    return sig;
}

void InspectorPanel::refreshScript(const QString& absolutePath) {
    if (absolutePath.isEmpty()) return;
    const QString target = QFileInfo(absolutePath).absoluteFilePath();
    bool matches = false;
    if (!assetPath_.isEmpty()) {
        matches = assetPath_.endsWith(QLatin1String(".pobj"), Qt::CaseInsensitive);
    } else if (Scene* scene = ctx_.scene(); scene != nullptr && !projectRoot_.isEmpty()) {
        const entt::entity e = ctx_.selectedEntity();
        if (e != entt::null) {
            if (const auto* sc = scene->registry().try_get<ScriptComponent>(e); sc != nullptr && !sc->behaviour.empty()) {
                const QString attached = QFileInfo(QDir(projectRoot_).filePath(QString::fromStdString(sc->behaviour))).absoluteFilePath();
                matches = QString::compare(attached, target, Qt::CaseInsensitive) == 0;
            }
        }
    }
    if (!matches) return;
    if (QApplication::activeModalWidget() != nullptr) {
        pendingRebuild_ = true;
        return;
    }
    rebuild();
}

void InspectorPanel::syncStructure() {
    if (computeSignature() == lastSignature_) {
        refreshValues();
        return;
    }
    if (QApplication::activeModalWidget() != nullptr) {
        pendingRebuild_ = true;
        return;
    }
    connect(&ctx_, &EditorContext::mode2DChanged, this, [this](bool) { rebuild(); });
    rebuild();
}

void InspectorPanel::setRemoteCollaborators(const QStringList& names) {
    if (remoteCollaborators_ == names) return;
    remoteCollaborators_ = names;
    updateCollabBanner();
}

void InspectorPanel::updateCollabBanner() {
    if (collabBanner_ == nullptr) return;
    if (remoteCollaborators_.isEmpty()) {
        collabBanner_->hide();
        return;
    }
    collabBanner_->setText(tr("Also selected by %1").arg(remoteCollaborators_.join(QStringLiteral(", "))));
    collabBanner_->show();
}

void InspectorPanel::registerSection(const QString& key, Section* section) {
    if (section == nullptr) return;
    if (sectionExpanded_.contains(key)) section->setExpanded(sectionExpanded_.value(key));
    sections_.emplace_back(key, section);
}

void InspectorPanel::clearContent() {
    for (const auto& [key, section] : sections_) {
        if (section != nullptr) sectionExpanded_[key] = section->isExpanded();
    }
    sections_.clear();
    refreshers_.clear();
    nameEdit_ = nullptr;
    collabBanner_ = nullptr;
    content_ = new QWidget;
    content_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    contentLayout_ = new QVBoxLayout(content_);
    contentLayout_->setContentsMargins(8, 8, 8, 8);
    contentLayout_->setSpacing(6);
    // The old content goes later: a rebuild often starts from one of its own buttons or menus,
    // which are still handling the click.
    if (QWidget* old = scroll_->takeWidget()) old->deleteLater();
    scroll_->setWidget(content_);
}

void InspectorPanel::setProject(AssetLibrary* assets, QString projectRoot) {
    assets_ = assets;
    projectRoot_ = std::move(projectRoot);
}

void InspectorPanel::showAsset(const QString& absolutePath) {
    const bool material = absolutePath.endsWith(QString::fromLatin1(kMaterialExtension));
    const bool luaObj = absolutePath.endsWith(QLatin1String(".pobj"), Qt::CaseInsensitive);
    if (!material && !luaObj && assetPath_.isEmpty()) return;  // nothing to show for this file
    assetPath_ = (material || luaObj) ? absolutePath : QString();
    connect(&ctx_, &EditorContext::mode2DChanged, this, [this](bool) { rebuild(); });
    rebuild();
}

QWidget* InspectorPanel::materialSection(const std::string& key) {
    const QString file = QDir(projectRoot_).absoluteFilePath(QString::fromStdString(key));
    auto* section = new Section(tr("Material  ·  %1").arg(QFileInfo(file).completeBaseName()),
                                app::theme::icon(QStringLiteral("sphere")), false);
    auto* layout = new QVBoxLayout(section->body());
    layout->setContentsMargins(0, 0, 0, 0);
    auto* hint = new QLabel(tr("Shared: changes apply to every object using %1.").arg(QString::fromStdString(key)));
    hint->setProperty("muted", true);
    hint->setWordWrap(true);
    hint->setContentsMargins(8, 6, 8, 0);
    layout->addWidget(hint);
    if (file.endsWith(QLatin1String(".lmgraph"))) {
        // A material graph is edited as a graph, never through the fields (they would overwrite it).
        auto* open = new QPushButton(tr("Edit Material Graph"));
        open->setObjectName(QStringLiteral("editMaterialGraph"));
        connect(open, &QPushButton::clicked, this, [this, file] { emit openMaterialGraphRequested(file); });
        auto* row = new QHBoxLayout;
        row->setContentsMargins(8, 4, 8, 4);
        row->addWidget(open);
        row->addStretch(1);
        layout->addLayout(row);
        return section;
    }
    auto* editor = new MaterialEditor(file, key, assets_, pickAsset_, materialPreview_, &ctx_.undoStack());
    const QString relKey = QString::fromStdString(key);
    connect(editor, &MaterialEditor::changed, this, [this, relKey] { emit materialEdited(relKey); });
    layout->addWidget(editor);
    return section;
}

void InspectorPanel::buildMaterialAsset() {
    const QString relative = QDir(projectRoot_).relativeFilePath(assetPath_);
    auto* title = new QLabel(QFileInfo(assetPath_).completeBaseName());
    title->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 11pt; padding: 2px 2px 2px 2px;"));
    contentLayout_->addWidget(title);
    auto* path = new QLabel(relative);
    path->setProperty("muted", true);
    path->setStyleSheet(QStringLiteral("font-family: monospace; font-size: 8pt; padding-left: 2px;"));
    contentLayout_->addWidget(path);
    contentLayout_->addWidget(materialSection(relative.toStdString()));
    auto* hint = new QLabel(tr("Drag the material from the Content Browser onto an object in the viewport or the "
                               "Hierarchy, or choose it in a Mesh Renderer's Material field."));
    hint->setProperty("muted", true);
    hint->setWordWrap(true);
    contentLayout_->addWidget(hint);
}

namespace {

void buildPlutoExportsForm(QWidget* owner, QFormLayout* form, const std::vector<PlutoParamDecl>& decls,
                         const nlohmann::json& valuesObj, const std::vector<std::pair<std::string, float>>& legacyParams,
                         const Scene* scene, const QString& projectRoot,
                         std::function<void(const std::string&, const nlohmann::json&)> onWrite) {
    auto readNumber = [&](const PlutoParamDecl& d) -> float {
        if (valuesObj.is_object() && valuesObj.contains(d.name) && valuesObj[d.name].is_number()) {
            return valuesObj[d.name].get<float>();
        }
        if (valuesObj.is_object() && valuesObj.contains(d.name) && valuesObj[d.name].is_boolean()) {
            return valuesObj[d.name].get<bool>() ? 1.0f : 0.0f;
        }
        for (const auto& [k, v] : legacyParams) {
            if (k == d.name) return v;
        }
        return d.defaultValue;
    };
    auto readString = [&](const PlutoParamDecl& d) -> std::string {
        if (valuesObj.is_object() && valuesObj.contains(d.name) && valuesObj[d.name].is_string()) {
            return valuesObj[d.name].get<std::string>();
        }
        return d.defaultString;
    };
    auto readVec3 = [&](const PlutoParamDecl& d) -> glm::vec3 {
        if (valuesObj.is_object() && valuesObj.contains(d.name) && valuesObj[d.name].is_array() &&
            valuesObj[d.name].size() == 3) {
            const auto& a = valuesObj[d.name];
            if (a[0].is_number() && a[1].is_number() && a[2].is_number()) {
                return {a[0].get<float>(), a[1].get<float>(), a[2].get<float>()};
            }
        }
        return {d.defaultVec3[0], d.defaultVec3[1], d.defaultVec3[2]};
    };

    for (const PlutoParamDecl& decl : decls) {
        const std::string key = decl.name;
        const QString label = QString::fromStdString(decl.name);
        switch (decl.kind) {
            case PlutoParamDecl::Kind::Bool: {
                auto* cb = new QCheckBox;
                cb->setObjectName(QStringLiteral("plutoParam_%1").arg(label));
                cb->setChecked(readNumber(decl) != 0.0f);
                QObject::connect(cb, &QCheckBox::toggled, owner, [onWrite, key](bool checked) {
                    onWrite(key, nlohmann::json(checked));
                });
                form->addRow(label, cb);
                break;
            }
            case PlutoParamDecl::Kind::Number: {
                const float initial = readNumber(decl);
                auto* spin = new QDoubleSpinBox;
                spin->setObjectName(QStringLiteral("plutoParam_%1").arg(label));
                spin->setDecimals(3);
                spin->setRange(decl.hasRange ? decl.minValue : -1e6, decl.hasRange ? decl.maxValue : 1e6);
                spin->setSingleStep(decl.hasRange ? (decl.maxValue - decl.minValue) * 0.02 : 0.25);
                spin->setValue(initial);
                if (decl.hasRange) {
                    auto* row = new QHBoxLayout;
                    row->setContentsMargins(0, 0, 0, 0);
                    row->setSpacing(6);
                    auto* slider = new QSlider(Qt::Horizontal);
                    slider->setRange(0, 1000);
                    const double t = std::clamp((static_cast<double>(initial) - decl.minValue) /
                                                    std::max(1e-6, static_cast<double>(decl.maxValue - decl.minValue)),
                                                0.0, 1.0);
                    slider->setValue(static_cast<int>(std::lround(t * 1000.0)));
                    const float lo = decl.minValue;
                    const float hi = decl.maxValue;
                    QObject::connect(slider, &QSlider::valueChanged, spin,
                                     [safeSpin = QPointer<QDoubleSpinBox>(spin), lo, hi, onWrite, key](int v) {
                                         if (!safeSpin) return;
                                         const double mapped = lo + (static_cast<double>(v) / 1000.0) * (hi - lo);
                                         if (std::abs(safeSpin->value() - mapped) > 1e-4) {
                                             QSignalBlocker guard(safeSpin.data());
                                             safeSpin->setValue(mapped);
                                         }
                                         onWrite(key, nlohmann::json(mapped));
                                     });
                    QObject::connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), slider,
                                     [safeSlider = QPointer<QSlider>(slider), lo, hi, onWrite, key](double v) {
                                         if (!safeSlider) return;
                                         const double frac = std::clamp((v - lo) / std::max(1e-6, static_cast<double>(hi - lo)), 0.0, 1.0);
                                         QSignalBlocker guard(safeSlider.data());
                                         safeSlider->setValue(static_cast<int>(std::lround(frac * 1000.0)));
                                         onWrite(key, nlohmann::json(v));
                                     });
                    row->addWidget(slider, 1);
                    row->addWidget(spin);
                    form->addRow(label, row);
                } else {
                    QObject::connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), owner,
                                     [onWrite, key](double v) { onWrite(key, nlohmann::json(v)); });
                    form->addRow(label, spin);
                }
                break;
            }
            case PlutoParamDecl::Kind::String: {
                auto* edit = new QLineEdit(QString::fromStdString(readString(decl)));
                edit->setObjectName(QStringLiteral("plutoParam_%1").arg(label));
                QObject::connect(edit, &QLineEdit::editingFinished, owner, [edit, onWrite, key] {
                    onWrite(key, nlohmann::json(edit->text().toStdString()));
                });
                form->addRow(label, edit);
                break;
            }
            case PlutoParamDecl::Kind::Vec3: {
                const glm::vec3 v = readVec3(decl);
                auto* row = new QHBoxLayout;
                row->setContentsMargins(0, 0, 0, 0);
                row->setSpacing(4);
                std::array<QDoubleSpinBox*, 3> spins{};
                for (int axis = 0; axis < 3; ++axis) {
                    auto* sp = new QDoubleSpinBox;
                    sp->setRange(-1e6, 1e6);
                    sp->setDecimals(3);
                    sp->setSingleStep(0.1);
                    sp->setValue(v[axis]);
                    spins[static_cast<std::size_t>(axis)] = sp;
                    row->addWidget(sp, 1);
                }
                auto commitVec = [spins, onWrite, key]() {
                    onWrite(key, nlohmann::json::array({spins[0]->value(), spins[1]->value(), spins[2]->value()}));
                };
                for (auto* sp : spins) {
                    QObject::connect(sp, qOverload<double>(&QDoubleSpinBox::valueChanged), owner, [commitVec](double) { commitVec(); });
                }
                form->addRow(label, row);
                break;
            }
            case PlutoParamDecl::Kind::Color: {
                glm::vec3 c = glm::clamp(readVec3(decl), glm::vec3(0.0f), glm::vec3(1.0f));
                auto* btn = new QPushButton;
                btn->setObjectName(QStringLiteral("plutoParam_%1").arg(label));
                auto updateBtn = [btn](const glm::vec3& col) {
                    const QColor qc = QColor::fromRgbF(col.x, col.y, col.z);
                    btn->setText(qc.name(QColor::HexRgb));
                    btn->setStyleSheet(QStringLiteral("background:%1; color:%2; border-radius:4px; padding:3px 8px;")
                                           .arg(qc.name(), qc.lightnessF() > 0.55 ? QStringLiteral("#111") : QStringLiteral("#fff")));
                };
                updateBtn(c);
                QObject::connect(btn, &QPushButton::clicked, owner, [owner, btn, updateBtn, onWrite, key, c]() mutable {
                    const QColor initial = QColor::fromRgbF(c.x, c.y, c.z);
                    const QColor picked = QColorDialog::getColor(initial, owner, QObject::tr("Pick Color"));
                    if (!picked.isValid()) return;
                    c = {static_cast<float>(picked.redF()), static_cast<float>(picked.greenF()), static_cast<float>(picked.blueF())};
                    updateBtn(c);
                    onWrite(key, nlohmann::json::array({c.x, c.y, c.z}));
                });
                form->addRow(label, btn);
                break;
            }
            case PlutoParamDecl::Kind::Entity: {
                auto* combo = new QComboBox;
                combo->setObjectName(QStringLiteral("plutoParam_%1").arg(label));
                combo->addItem(QObject::tr("(None)"), QString());
                const std::string curRef = readString(decl);
                if (scene != nullptr) {
                    scene->forEachDepthFirst([&](entt::entity ent, int) {
                        const QString u = QString::fromStdString(scene->uuidOf(ent).toString());
                        const QString n = QString::fromStdString(scene->nameOf(ent));
                        combo->addItem(n, u);
                        if (curRef == u.toStdString() || curRef == n.toStdString()) {
                            combo->setCurrentIndex(combo->count() - 1);
                        }
                    });
                }
                QObject::connect(combo, qOverload<int>(&QComboBox::activated), owner, [combo, onWrite, key](int idx) {
                    onWrite(key, nlohmann::json(combo->itemData(idx).toString().toStdString()));
                });
                form->addRow(label, combo);
                break;
            }
            case PlutoParamDecl::Kind::Prefab:
            case PlutoParamDecl::Kind::Object: {
                const bool isObj = decl.kind == PlutoParamDecl::Kind::Object;
                auto* row = new QHBoxLayout;
                row->setContentsMargins(0, 0, 0, 0);
                row->setSpacing(4);
                auto* edit = new QLineEdit(QString::fromStdString(readString(decl)));
                edit->setObjectName(QStringLiteral("plutoParam_%1").arg(label));
                auto* browse = new QPushButton(QObject::tr("…"));
                browse->setFixedWidth(28);
                QObject::connect(edit, &QLineEdit::editingFinished, owner, [edit, onWrite, key] {
                    onWrite(key, nlohmann::json(edit->text().toStdString()));
                });
                QObject::connect(browse, &QPushButton::clicked, owner, [owner, edit, projectRoot, isObj, onWrite, key] {
                    const QString start = projectRoot.isEmpty() ? QDir::currentPath() : projectRoot;
                    const QString filter = isObj ? QObject::tr("Pluto Objects (*.pobj)") : QObject::tr("Prefabs (*.lprefab)");
                    const QString picked = QFileDialog::getOpenFileName(owner, QObject::tr("Choose Asset"), start, filter);
                    if (picked.isEmpty()) return;
                    QString rel = projectRoot.isEmpty() ? picked : QDir(projectRoot).relativeFilePath(picked);
                    rel.replace(QLatin1Char('\\'), QLatin1Char('/'));
                    edit->setText(rel);
                    onWrite(key, nlohmann::json(rel.toStdString()));
                });
                row->addWidget(edit, 1);
                row->addWidget(browse);
                form->addRow(label, row);
                break;
            }
        }
    }
}

} // namespace

void InspectorPanel::rebuild() {
    const int savedScroll = scroll_ && scroll_->verticalScrollBar() ? scroll_->verticalScrollBar()->value() : 0;
    const LayoutSignature nextSig = computeSignature();
    const bool sameContext = nextSig.mode == lastSignature_.mode && nextSig.entity == lastSignature_.entity &&
                             nextSig.assetPath == lastSignature_.assetPath;
    lastSignature_ = nextSig;
    pendingRebuild_ = false;
    ++rebuildCount_;
    clearContent();
    if (!assetPath_.isEmpty()) {
        if (assetPath_.endsWith(QLatin1String(".pobj"), Qt::CaseInsensitive)) {
            const QString relative = QDir(projectRoot_).relativeFilePath(assetPath_);
            auto* title = new QLabel(QFileInfo(assetPath_).completeBaseName() + QStringLiteral("  (PlutoObject)"));
            title->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 11pt; padding: 2px;"));
            contentLayout_->addWidget(title);
            auto* pathLbl = new QLabel(relative);
            pathLbl->setProperty("muted", true);
            pathLbl->setStyleSheet(QStringLiteral("font-family: monospace; font-size: 8pt; padding-left: 2px;"));
            contentLayout_->addWidget(pathLbl);

            nlohmann::json doc = nlohmann::json::object();
            {
                QFile f(assetPath_);
                if (f.open(QIODevice::ReadOnly)) {
                    const auto parsed = nlohmann::json::parse(f.readAll().toStdString(), nullptr, false);
                    if (parsed.is_object()) doc = parsed;
                }
            }
            const std::string scriptRel = doc.value("script", std::string{});
            auto* section = new Section(tr("Pluto Object Data"), app::theme::icon(QStringLiteral("code")), false);
            auto* form = makeForm(section->body());

            auto* scriptRow = new QHBoxLayout;
            scriptRow->setContentsMargins(0, 0, 0, 0);
            scriptRow->setSpacing(4);
            auto* scriptEdit = new QLineEdit(QString::fromStdString(scriptRel));
            scriptEdit->setObjectName(QStringLiteral("pobjScriptEdit"));
            auto* browseScript = new QPushButton(tr("…"));
            browseScript->setFixedWidth(28);
            auto saveDoc = [assetPath = assetPath_](const nlohmann::json& updated) {
                QSaveFile out(assetPath);
                if (out.open(QIODevice::WriteOnly)) {
                    const std::string dumped = updated.dump(2) + "\n";
                    out.write(dumped.data(), static_cast<qint64>(dumped.size()));
                    out.commit();
                }
            };
            connect(scriptEdit, &QLineEdit::editingFinished, this, [this, doc, scriptEdit, saveDoc]() mutable {
                doc["format"] = "lumora.object";
                doc["version"] = 1;
                doc["script"] = scriptEdit->text().trimmed().toStdString();
                if (!doc.contains("values") || !doc["values"].is_object()) doc["values"] = nlohmann::json::object();
                saveDoc(doc);
                QTimer::singleShot(0, this, &InspectorPanel::rebuild);
            });
            connect(browseScript, &QPushButton::clicked, this, [this, doc, scriptEdit, saveDoc]() mutable {
                const QString start = projectRoot_.isEmpty() ? QDir::currentPath() : projectRoot_;
                const QString picked =
                    QFileDialog::getOpenFileName(this, tr("Choose Pluto Script"), start, tr("Scripts (*.pluto *.lua)"));
                if (picked.isEmpty()) return;
                QString rel = projectRoot_.isEmpty() ? picked : QDir(projectRoot_).relativeFilePath(picked);
                rel.replace(QLatin1Char('\\'), QLatin1Char('/'));
                scriptEdit->setText(rel);
                doc["format"] = "lumora.object";
                doc["version"] = 1;
                doc["script"] = rel.toStdString();
                if (!doc.contains("values") || !doc["values"].is_object()) doc["values"] = nlohmann::json::object();
                saveDoc(doc);
                QTimer::singleShot(0, this, &InspectorPanel::rebuild);
            });
            scriptRow->addWidget(scriptEdit, 1);
            scriptRow->addWidget(browseScript);
            form->addRow(tr("Script"), scriptRow);

            if (!scriptRel.empty() && !projectRoot_.isEmpty()) {
                QFile sf(QDir(projectRoot_).filePath(QString::fromStdString(scriptRel)));
                if (sf.open(QIODevice::ReadOnly | QIODevice::Text)) {
                    const QByteArray bytes = sf.readAll();
                    const auto decls =
                        parsePlutoParams(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
                    const nlohmann::json vals =
                        (doc.contains("values") && doc["values"].is_object()) ? doc["values"] : nlohmann::json::object();
                    buildPlutoExportsForm(this, form, decls, vals, {}, ctx_.scene(), projectRoot_,
                                        [assetPath = assetPath_](const std::string& key, const nlohmann::json& val) {
                                            nlohmann::json cur = nlohmann::json::object();
                                            {
                                                QFile rf(assetPath);
                                                if (rf.open(QIODevice::ReadOnly)) {
                                                    const auto parsed = nlohmann::json::parse(rf.readAll().toStdString(), nullptr, false);
                                                    if (parsed.is_object()) cur = parsed;
                                                }
                                            }
                                            cur["format"] = "lumora.object";
                                            cur["version"] = 1;
                                            if (!cur.contains("values") || !cur["values"].is_object()) {
                                                cur["values"] = nlohmann::json::object();
                                            }
                                            cur["values"][key] = val;
                                            QSaveFile wf(assetPath);
                                            if (wf.open(QIODevice::WriteOnly)) {
                                                const std::string dumped = cur.dump(2) + "\n";
                                                wf.write(dumped.data(), static_cast<qint64>(dumped.size()));
                                                wf.commit();
                                            }
                                        });
                }
            }
            contentLayout_->addWidget(section);
        } else {
            buildMaterialAsset();
        }
    } else if (ctx_.scene() == nullptr) {
        auto* label = new QLabel(tr("No scene loaded"));
        label->setProperty("muted", true);
        contentLayout_->addWidget(label);
    } else if (ctx_.selectedEntity() == entt::null) {
        buildEnvironment();
    } else {
        buildEntity();
    }
    contentLayout_->addStretch();
    if (sameContext && savedScroll > 0 && scroll_ && scroll_->verticalScrollBar()) {
        QPointer<QScrollBar> bar(scroll_->verticalScrollBar());
        QTimer::singleShot(0, this, [bar, savedScroll] {
            if (bar) bar->setValue(savedScroll);
        });
    }
}

void InspectorPanel::buildEntity() {
    Scene& scene = *ctx_.scene();
    const entt::entity e = ctx_.selectedEntity();
    const Uuid id = scene.uuidOf(e);

    // Header: icon, editable name, UUID.
    auto* header = new QWidget;
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(2, 2, 2, 6);
    auto* icon = new QLabel;
    icon->setPixmap(entityIcon(scene, e).pixmap(22, 22));
    nameEdit_ = new QLineEdit(QString::fromStdString(scene.nameOf(e)));
    nameEdit_->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 11pt;"));
    headerLayout->addWidget(icon);
    headerLayout->addWidget(nameEdit_, 1);
    contentLayout_->addWidget(header);

    // Unity-style Tag + Layer row: pick built-in or custom tags & physics layers inline.
    auto* tagRow = new QWidget;
    auto* tagLayout = new QHBoxLayout(tagRow);
    tagLayout->setContentsMargins(4, 0, 4, 4);
    tagLayout->setSpacing(6);
    auto* tagLabel = new QLabel(tr("Tag"));
    tagLabel->setProperty("muted", true);
    auto* tagCombo = new QComboBox;
    tagCombo->setObjectName(QStringLiteral("inspectorTagCombo"));
    const QString currentTag = QString::fromStdString(scene.tagOf(e));
    for (const std::string& t : scene.tags()) {
        tagCombo->addItem(QString::fromStdString(t));
    }
    if (tagCombo->findText(currentTag) < 0) tagCombo->addItem(currentTag);
    tagCombo->insertSeparator(tagCombo->count());
    const int addTagIndex = tagCombo->count();
    tagCombo->addItem(tr("+ Add Tag…"));
    tagCombo->setCurrentText(currentTag);
    connect(tagCombo, qOverload<int>(&QComboBox::activated), this,
            [this, id, addTagIndex, combo = QPointer<QComboBox>(tagCombo)](int idx) {
                if (!combo || idx < 0) return;
                if (idx == addTagIndex) {
                    bool ok = false;
                    const QString name =
                        QInputDialog::getText(this, tr("Add Tag"), tr("New tag name:"), QLineEdit::Normal, {}, &ok)
                            .trimmed();
                    if (ok && !name.isEmpty()) {
                        ctx_.addSceneTag(name);
                        ctx_.setEntityTag(id, name);
                    } else if (ctx_.scene()) {
                        const entt::entity cur = ctx_.scene()->findByUuid(id);
                        if (cur != entt::null) combo->setCurrentText(QString::fromStdString(ctx_.scene()->tagOf(cur)));
                    }
                    return;
                }
                ctx_.setEntityTag(id, combo->itemText(idx));
            });

    auto* layerLabel = new QLabel(tr("Layer"));
    layerLabel->setProperty("muted", true);
    auto* layerCombo = new QComboBox;
    layerCombo->setObjectName(QStringLiteral("inspectorLayerCombo"));
    const std::uint8_t currentLayer = scene.layerOf(e);
    int currentLayerComboIdx = 0;
    for (std::uint32_t i = 0; i < kMaxPhysicsLayers; ++i) {
        const std::string_view n = scene.layerName(static_cast<std::uint8_t>(i));
        if (n.empty() && i != currentLayer) continue;
        const QString display = n.empty()
                                    ? QStringLiteral("%1: Layer %1").arg(i)
                                    : QStringLiteral("%1: %2").arg(i).arg(QString::fromUtf8(n.data(), static_cast<int>(n.size())));
        if (i == currentLayer) currentLayerComboIdx = layerCombo->count();
        layerCombo->addItem(display, static_cast<int>(i));
    }
    layerCombo->insertSeparator(layerCombo->count());
    const int editLayersIdx = layerCombo->count();
    layerCombo->addItem(tr("Edit Layers & Collision Matrix…"), -1);
    layerCombo->setCurrentIndex(currentLayerComboIdx);
    connect(layerCombo, qOverload<int>(&QComboBox::activated), this,
            [this, id, editLayersIdx, combo = QPointer<QComboBox>(layerCombo)](int idx) {
                if (!combo || idx < 0) return;
                if (idx == editLayersIdx) {
                    openPhysicsLayersDialog(ctx_, this);
                    rebuild();
                    return;
                }
                const int layerIdx = combo->itemData(idx).toInt();
                if (layerIdx >= 0 && layerIdx < static_cast<int>(kMaxPhysicsLayers)) {
                    ctx_.setEntityLayer(id, static_cast<std::uint8_t>(layerIdx));
                }
            });

    tagLayout->addWidget(tagLabel);
    tagLayout->addWidget(tagCombo, 1);
    tagLayout->addWidget(layerLabel);
    tagLayout->addWidget(layerCombo, 1);
    contentLayout_->addWidget(tagRow);

    auto* uuid = new QLabel(QStringLiteral("UUID  %1").arg(QString::fromStdString(id.toString())));
    uuid->setProperty("muted", true);
    uuid->setTextInteractionFlags(Qt::TextSelectableByMouse);
    uuid->setStyleSheet(QStringLiteral("font-family: monospace; font-size: 8pt; padding-left: 4px;"));
    contentLayout_->addWidget(uuid);
    collabBanner_ = new QLabel;
    collabBanner_->setObjectName(QStringLiteral("inspectorCollabBanner"));
    collabBanner_->setWordWrap(true);
    collabBanner_->setStyleSheet(QStringLiteral(
        "background: #1d2c44; color: #9bc1ff; border: 1px solid #2d4c7a; border-radius: 5px; padding: 4px 8px;"));
    contentLayout_->addWidget(collabBanner_);
    updateCollabBanner();

    std::vector<PrefabOverride> prefabOverrides;
    if (const auto* pi = scene.registry().try_get<PrefabInstanceComponent>(e);
        pi != nullptr && !pi->sourcePath.empty() && !pi->unpack) {
        prefabOverrides = computePrefabOverrides(scene, e, projectRoot_.toStdString());
        auto* pfBox = new QWidget;
        pfBox->setObjectName(QStringLiteral("inspectorPrefabBar"));
        pfBox->setStyleSheet(QStringLiteral(
            "background: #1d2738; border: 1px solid #2d466b; border-radius: 5px; padding: 4px 6px;"));
        auto* pfLayout = new QVBoxLayout(pfBox);
        pfLayout->setContentsMargins(6, 4, 6, 4);
        pfLayout->setSpacing(4);
        const QString statusText = prefabOverrides.empty()
                                       ? tr("Prefab: %1 (In sync)").arg(QString::fromStdString(pi->sourcePath))
                                       : tr("Prefab: %1 (%n override(s))", nullptr, static_cast<int>(prefabOverrides.size()))
                                             .arg(QString::fromStdString(pi->sourcePath));
        auto* pfLabel = new QLabel(statusText);
        pfLabel->setStyleSheet(QStringLiteral("font-weight: 600; color: #9bc1ff; border: none; background: transparent;"));
        pfLabel->setWordWrap(true);
        pfLayout->addWidget(pfLabel);
        auto* btnRow = new QHBoxLayout;
        btnRow->setContentsMargins(0, 0, 0, 0);
        btnRow->setSpacing(4);
        auto* applyBtn = new QPushButton(tr("Apply to Prefab"));
        applyBtn->setObjectName(QStringLiteral("prefabApplyBtn"));
        auto* revertBtn = new QPushButton(tr("Revert"));
        revertBtn->setObjectName(QStringLiteral("prefabRevertBtn"));
        revertBtn->setEnabled(!prefabOverrides.empty());
        auto* unpackBtn = new QPushButton(tr("Unpack"));
        unpackBtn->setObjectName(QStringLiteral("prefabUnpackBtn"));
        connect(applyBtn, &QPushButton::clicked, this, [this, id] {
            if (ctx_.scene() == nullptr || projectRoot_.isEmpty()) return;
            ctx_.edit(tr("Apply Prefab Overrides"), [id, root = projectRoot_.toStdString()](Scene& s) {
                const entt::entity ent = s.findByUuid(id);
                if (ent != entt::null) (void)applyPrefabInstanceToAsset(s, ent, root);
            });
            QTimer::singleShot(0, this, &InspectorPanel::rebuild);
        });
        connect(revertBtn, &QPushButton::clicked, this, [this, id] {
            if (ctx_.scene() == nullptr || projectRoot_.isEmpty()) return;
            ctx_.edit(tr("Revert Prefab Instance"), [id, root = projectRoot_.toStdString()](Scene& s) {
                const entt::entity ent = s.findByUuid(id);
                if (ent != entt::null) (void)revertPrefabInstance(s, ent, root);
            });
            QTimer::singleShot(0, this, &InspectorPanel::rebuild);
        });
        connect(unpackBtn, &QPushButton::clicked, this, [this, id] {
            if (ctx_.scene() == nullptr) return;
            ctx_.edit(tr("Unpack Prefab"), [id](Scene& s) {
                const entt::entity ent = s.findByUuid(id);
                if (ent != entt::null) unpackPrefabInstance(s, ent, true);
            });
            QTimer::singleShot(0, this, &InspectorPanel::rebuild);
        });
        btnRow->addWidget(applyBtn);
        btnRow->addWidget(revertBtn);
        btnRow->addWidget(unpackBtn);
        pfLayout->addLayout(btnRow);
        contentLayout_->addWidget(pfBox);
    }
    if (ctx_.selection().size() > 1) {
        auto* multi = new QLabel(tr("%n entities selected: changes apply to all of them that have the component.",
                                    nullptr, static_cast<int>(ctx_.selection().size())));
        multi->setWordWrap(true);
        multi->setStyleSheet(QStringLiteral("color: #e8b84a; padding: 4px 4px 2px 4px;"));
        contentLayout_->addWidget(multi);
    }
    connect(nameEdit_, &QLineEdit::editingFinished, this, [this, id, edit = QPointer<QLineEdit>(nameEdit_)] {
        if (edit && edit == nameEdit_) ctx_.renameEntity(id, edit->text());
    });

    const ComponentRegistry& registry = ComponentRegistry::builtin();
    for (const ComponentDesc& desc : registry.components()) {
        if (!desc.has(scene.registry(), e)) continue;
        auto* section = new Section(QString::fromStdString(desc.label), componentIcon(desc.id), desc.removable);
        registerSection(QStringLiteral("comp:%1").arg(QString::fromStdString(desc.id)), section);
        auto* form = makeForm(section->body());
        for (const FieldDesc& field : desc.fields) {
            if (desc.id == "Script" && field.id == "exportedJson") continue;
            // Getter/setter resolve the entity by UUID each time: the panel may outlive the handle.
            FieldGetter get = [this, id, &desc, &field] {
                Scene* s = ctx_.scene();
                const entt::entity ent = s ? s->findByUuid(id) : entt::entity{entt::null};
                if (ent == entt::null || !desc.has(s->registry(), ent)) {
                    switch (field.kind) {
                        case FieldKind::Bool: return FieldValue(false);
                        case FieldKind::Int:
                        case FieldKind::Enum: return FieldValue(0);
                        case FieldKind::Float: return FieldValue(0.0f);
                        case FieldKind::Vec3:
                        case FieldKind::Color: return FieldValue(glm::vec3(0.0f));
                        case FieldKind::String:
                        case FieldKind::Asset: return FieldValue(std::string{});
                    }
                }
                return field.get(s->registry(), ent);
            };
            FieldSetter set = [this, id, &desc, &field](const FieldValue& v) {
                // With several entities selected, a value goes to all that have the component.
                if (ctx_.selection().size() > 1) {
                    ctx_.setFieldOnSelection(desc, field, v);
                } else {
                    ctx_.setField(id, desc, field, v);
                }
                // Choosing or clearing a material changes which fields apply.
                if (field.id == "material") QTimer::singleShot(0, this, &InspectorPanel::rebuild);
            };
            QWidget* editor = createFieldEditor(field, std::move(get), std::move(set), refreshers_, pickAsset_);
            QWidget* lbl = fieldLabel(QString::fromStdString(field.label));
            for (const PrefabOverride& ov : prefabOverrides) {
                if (ov.componentId == desc.id && ov.fieldId == field.id) {
                    lbl->setStyleSheet(QStringLiteral("font-weight: 700; color: #7db4ff;"));
                    lbl->setToolTip(tr("Overridden from prefab asset"));
                    break;
                }
            }
            form->addRow(lbl, editor);
            if (desc.id == "MeshRenderer" && usesMaterial(scene, e) && overriddenByMaterial(field.id)) {
                editor->setEnabled(false);
                editor->setToolTip(tr("Set by the material"));
            }
        }
        if (desc.id == "Script") {
            auto* actions = new QHBoxLayout;
            actions->setContentsMargins(0, 2, 0, 0);
            actions->setSpacing(6);
            auto* choose = new QPushButton(app::theme::icon(QStringLiteral("open")), tr("Choose Script…"));
            choose->setToolTip(tr("Choose a Pluto (.pluto/.lua) or Visual Script (.lgraph) file"));
            auto* open = new QPushButton(app::theme::icon(QStringLiteral("code")), tr("Edit Script"));
            open->setObjectName(QStringLiteral("editScript"));
            auto updateOpen = [this, id, open] {
                Scene* s = ctx_.scene();
                const entt::entity ent = s ? s->findByUuid(id) : entt::entity{entt::null};
                const auto* sc = ent != entt::null ? s->registry().try_get<ScriptComponent>(ent) : nullptr;
                const bool valid = sc != nullptr &&
                                   (sc->behaviour.ends_with(".pluto") || sc->behaviour.ends_with(".lua") || sc->behaviour.ends_with(".lgraph"));
                open->setEnabled(valid && !projectRoot_.isEmpty());
            };
            updateOpen();
            refreshers_.push_back(updateOpen);
            connect(choose, &QPushButton::clicked, this, [this, id, &desc] {
                if (!pickAsset_) return;
                FieldDesc fake;
                fake.id = "behaviour";
                fake.label = "Script";
                fake.kind = FieldKind::Asset;
                if (auto chosen = pickAsset_(this, fake)) {
                    for (const FieldDesc& f : desc.fields) {
                        if (f.id == "behaviour") {
                            ctx_.setField(id, desc, f, FieldValue(*chosen));
                            break;
                        }
                    }
                }
            });
            connect(open, &QPushButton::clicked, this, [this, id] {
                Scene* s = ctx_.scene();
                const entt::entity ent = s ? s->findByUuid(id) : entt::entity{entt::null};
                const auto* sc = ent != entt::null ? s->registry().try_get<ScriptComponent>(ent) : nullptr;
                if (sc == nullptr || sc->behaviour.empty() || projectRoot_.isEmpty()) return;
                emit openScriptRequested(QDir(projectRoot_).filePath(QString::fromStdString(sc->behaviour)));
            });
            actions->addWidget(choose);
            actions->addWidget(open);
            form->addRow(QString(), actions);

            // Auto-generated Inspector controls for Pluto `--@export` / `--@param` / `self:param(...)` declarations.
            if (const auto* sc = scene.registry().try_get<ScriptComponent>(e);
                sc != nullptr && !sc->behaviour.empty() && !projectRoot_.isEmpty() &&
                (sc->behaviour.ends_with(".pluto") || sc->behaviour.ends_with(".lua"))) {
                QFile scriptFile(QDir(projectRoot_).filePath(QString::fromStdString(sc->behaviour)));
                if (scriptFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
                    const QByteArray bytes = scriptFile.readAll();
                    const auto decls = parsePlutoParams(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
                    const FieldDesc* paramsField = desc.findField("parameters");
                    const FieldDesc* exportsField = desc.findField("exportedJson");
                    if (!decls.empty() && (paramsField != nullptr || exportsField != nullptr)) {
                        const auto existing = parseScriptParams(sc->parameters);
                        nlohmann::json existingJson = nlohmann::json::object();
                        if (!sc->exportedJson.empty()) {
                            const auto parsed = nlohmann::json::parse(sc->exportedJson, nullptr, false);
                            if (parsed.is_object()) existingJson = parsed;
                        }
                        auto* header = new QLabel(tr("Pluto Fields (@export / @param)"));
                        header->setProperty("muted", true);
                        form->addRow(header);
                        buildPlutoExportsForm(
                            this, form, decls, existingJson, existing, &scene, projectRoot_,
                            [this, id, &desc, paramsField, exportsField, decls](const std::string& key, const nlohmann::json& val) {
                                Scene* s = ctx_.scene();
                                const entt::entity ent = s ? s->findByUuid(id) : entt::entity{entt::null};
                                const auto* cur = ent != entt::null ? s->registry().try_get<ScriptComponent>(ent) : nullptr;
                                if (cur == nullptr) return;
                                bool isNumericOrBool = false;
                                for (const PlutoParamDecl& d : decls) {
                                    if (d.name == key &&
                                        (d.kind == PlutoParamDecl::Kind::Number || d.kind == PlutoParamDecl::Kind::Bool)) {
                                        isNumericOrBool = true;
                                        break;
                                    }
                                }
                                if (isNumericOrBool && paramsField != nullptr) {
                                    const float num = val.is_boolean() ? (val.get<bool>() ? 1.0f : 0.0f)
                                                                       : (val.is_number() ? val.get<float>() : 0.0f);
                                    ctx_.setField(id, desc, *paramsField, FieldValue(upsertScriptParam(cur->parameters, key, num)));
                                }
                                if (exportsField != nullptr) {
                                    nlohmann::json obj = nlohmann::json::object();
                                    if (!cur->exportedJson.empty()) {
                                        const auto parsed = nlohmann::json::parse(cur->exportedJson, nullptr, false);
                                        if (parsed.is_object()) obj = parsed;
                                    }
                                    obj[key] = val;
                                    ctx_.setField(id, desc, *exportsField, FieldValue(obj.dump()));
                                }
                            });
                    }
                }
            }
        }
        connect(section, &Section::removeRequested, this, [this, id, &desc] { ctx_.removeComponent(id, desc); });
        contentLayout_->addWidget(section);
        if (desc.id == "MeshRenderer" && usesMaterial(scene, e) && assets_ != nullptr) {
            contentLayout_->addWidget(materialSection(scene.registry().get<MeshRendererComponent>(e).material));
        }
    }

    // Add Component (strictly filtered by active 2D vs 3D workspace mode)
    auto is2DOnlyComponent = [](std::string_view cid) {
        return cid == "SpriteRenderer" || cid == "SpriteAnimator" || cid == "Tilemap" ||
               cid == "Light2D" || cid == "ShadowCaster2D" || cid == "Camera2DFollow" ||
               cid == "Parallax2D" || cid == "RigidBody2D" || cid == "BoxCollider2D" ||
               cid == "CircleCollider2D";
    };
    auto is3DOnlyComponent = [](std::string_view cid) {
        return cid == "MeshRenderer" || cid == "Light" || cid == "RigidBody" || cid == "Collider" ||
               cid == "Animator" || cid == "Skin" || cid == "MorphWeights" || cid == "ModelNode" ||
               cid == "CharacterController" || cid == "Joint" || cid == "Ragdoll" || cid == "Vehicle" ||
               cid == "NavAgent" || cid == "NavObstacle" || cid == "Decal" || cid == "Terrain" ||
               cid == "Water" || cid == "ReflectionProbe" || cid == "LightProbeVolume" ||
               cid == "Foliage" || cid == "PostProcessVolume" || cid == "Fracture" ||
               cid == "Cloth" || cid == "ReverbZone";
    };
    const bool mode2D = ctx_.isMode2D();
    auto* add = new QPushButton(app::theme::icon(QStringLiteral("plus")), tr("Add Component"));
    std::vector<AddComponentMenu::Entry> entries;
    for (const ComponentDesc& desc : registry.components()) {
        if (!desc.userAddable || desc.has(scene.registry(), e)) continue;
        if (mode2D && is3DOnlyComponent(desc.id)) continue;
        if (!mode2D && is2DOnlyComponent(desc.id)) continue;
        if (desc.id == "Collider") {
            // Expose explicit 3D collider shapes alongside generic Collider search so "Box Collider (3D)" is one click away.
            const QString cat = QString::fromStdString(desc.category);
            entries.push_back({QStringLiteral("Collider:Box"), tr("Box Collider (3D)"), cat});
            entries.push_back({QStringLiteral("Collider:Sphere"), tr("Sphere Collider (3D)"), cat});
            entries.push_back({QStringLiteral("Collider:Capsule"), tr("Capsule Collider (3D)"), cat});
            continue;
        }
        entries.push_back({QString::fromStdString(desc.id), QString::fromStdString(desc.label), QString::fromStdString(desc.category)});
    }
    const bool any = !entries.empty();
    auto* menu = new AddComponentMenu(std::move(entries), add);
    connect(menu, &AddComponentMenu::chosen, this, [this, id, &registry](const QString& component) {
        if (component.startsWith(QStringLiteral("Collider:"))) {
            const ComponentDesc* desc = registry.find("Collider");
            if (desc == nullptr) return;
            ctx_.addComponent(id, *desc);
            ColliderShape shape = ColliderShape::Box;
            if (component == QStringLiteral("Collider:Sphere")) shape = ColliderShape::Sphere;
            else if (component == QStringLiteral("Collider:Capsule")) shape = ColliderShape::Capsule;
            if (const FieldDesc* shapeField = desc->findField("shape")) {
                ctx_.setField(id, *desc, *shapeField, static_cast<std::int32_t>(shape));
            }
            return;
        }
        if (const ComponentDesc* desc = registry.find(component.toStdString())) ctx_.addComponent(id, *desc);
    });
    add->setMenu(menu);
    add->setEnabled(any);
    contentLayout_->addSpacing(6);
    contentLayout_->addWidget(add);
}

void InspectorPanel::buildEnvironment() {
    auto* title = new QLabel(tr("Scene Environment"));
    title->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 11pt; padding: 2px 2px 6px 2px;"));
    contentLayout_->addWidget(title);
    auto* hint = new QLabel(tr("Nothing selected. These settings apply to the whole scene."));
    hint->setProperty("muted", true);
    hint->setWordWrap(true);
    contentLayout_->addWidget(hint);

    struct EnvField {
        const char* label;
        FieldKind kind;
        float min, max, step;
        std::function<FieldValue(const EnvironmentSettings&)> get;
        std::function<void(EnvironmentSettings&, const FieldValue&)> set;
        const char* id = "";  // asset pickers choose by id
    };
    auto addSection = [this](const QString& sectionTitle, const QString& iconName, std::span<const EnvField> fields) {
        auto* section = new Section(sectionTitle, app::theme::icon(iconName), false);
        registerSection(QStringLiteral("env:%1").arg(sectionTitle), section);
        auto* form = makeForm(section->body());
        for (const EnvField& f : fields) {
            FieldDesc desc;
            desc.id = f.id;
            desc.kind = f.kind;
            desc.min = f.min;
            desc.max = f.max;
            desc.step = f.step;
            FieldGetter get = [this, getter = f.get] {
                return ctx_.scene() ? getter(ctx_.scene()->environment()) : FieldValue(0.0f);
            };
            FieldSetter set = [this, setter = f.set, label = f.label](const FieldValue& v) {
                ctx_.setEnvironment(tr(label), [&setter, &v](EnvironmentSettings& env) { setter(env, v); });
            };
            form->addRow(fieldLabel(tr(f.label)), createFieldEditor(desc, std::move(get), std::move(set), refreshers_));
        }
        contentLayout_->addWidget(section);
    };

    const EnvField sky[] = {
        {"Zenith", FieldKind::Color, 0, 1, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.skyZenithColor); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.skyZenithColor = std::get<glm::vec3>(v); }},
        {"Horizon", FieldKind::Color, 0, 1, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.skyHorizonColor); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.skyHorizonColor = std::get<glm::vec3>(v); }},
        {"Ground", FieldKind::Color, 0, 1, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.groundColor); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.groundColor = std::get<glm::vec3>(v); }},
        {"Ambient", FieldKind::Float, 0, 10, 0.05f, [](const EnvironmentSettings& e) { return FieldValue(e.ambientIntensity); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.ambientIntensity = std::get<float>(v); }},
    };
    const EnvField atmosphere[] = {
        {"Fog Density", FieldKind::Float, 0, 0.2f, 0.001f, [](const EnvironmentSettings& e) { return FieldValue(e.fogDensity); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.fogDensity = std::get<float>(v); }},
        {"Fog Falloff", FieldKind::Float, 0.001f, 2, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.fogHeightFalloff); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.fogHeightFalloff = std::get<float>(v); }},
        {"Volumetric Fog", FieldKind::Bool, 0, 1, 1, [](const EnvironmentSettings& e) { return FieldValue(e.volumetricFog); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.volumetricFog = std::get<bool>(v); }},
        {"Fog Color", FieldKind::Color, 0, 1, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.fogColor); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.fogColor = std::get<glm::vec3>(v); }},
        {"Fog Anisotropy", FieldKind::Float, 0, 0.95f, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.fogAnisotropy); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.fogAnisotropy = std::get<float>(v); }},
        {"Volumetric Distance", FieldKind::Float, 5, 500, 1, [](const EnvironmentSettings& e) { return FieldValue(e.volumetricFogDistance); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.volumetricFogDistance = std::get<float>(v); }},
        {"Cloud Coverage", FieldKind::Float, 0, 1, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.cloudCoverage); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.cloudCoverage = std::get<float>(v); }},
        {"Cloud Height", FieldKind::Float, 100, 10000, 10, [](const EnvironmentSettings& e) { return FieldValue(e.cloudHeight); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.cloudHeight = std::get<float>(v); }},
        {"Cloud Thickness", FieldKind::Float, 50, 5000, 10, [](const EnvironmentSettings& e) { return FieldValue(e.cloudThickness); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.cloudThickness = std::get<float>(v); }},
        {"Cloud Density", FieldKind::Float, 0, 4, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.cloudDensity); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.cloudDensity = std::get<float>(v); }},
        {"Cloud Wind", FieldKind::Float, 0, 100, 0.5f, [](const EnvironmentSettings& e) { return FieldValue(e.cloudWindSpeed); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.cloudWindSpeed = std::get<float>(v); }},
        {"Sun Shafts", FieldKind::Float, 0, 4, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.sunShafts); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.sunShafts = std::get<float>(v); }},
        {"Rain / Wetness", FieldKind::Float, 0, 1, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.rainWetness); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.rainWetness = std::get<float>(v); }},
        {"Dynamic Day/Night", FieldKind::Bool, 0, 1, 1, [](const EnvironmentSettings& e) { return FieldValue(e.dynamicTimeOfDay); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.dynamicTimeOfDay = std::get<bool>(v); }},
        {"Time of Day (h)", FieldKind::Float, 0, 24, 0.1f, [](const EnvironmentSettings& e) { return FieldValue(e.timeOfDayHours); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.timeOfDayHours = std::get<float>(v); }},
        {"Day Speed (h/min)", FieldKind::Float, 0, 60, 0.25f, [](const EnvironmentSettings& e) { return FieldValue(e.daySpeedHoursPerMin); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.daySpeedHoursPerMin = std::get<float>(v); }},
        {"Virtual Shadow Maps", FieldKind::Bool, 0, 1, 1, [](const EnvironmentSettings& e) { return FieldValue(e.virtualShadowMaps); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.virtualShadowMaps = std::get<bool>(v); }},
    };
    const EnvField post[] = {
        {"Exposure", FieldKind::Float, 0.01f, 16, 0.05f, [](const EnvironmentSettings& e) { return FieldValue(e.exposure); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.exposure = std::get<float>(v); }},
        {"Auto Exposure", FieldKind::Bool, 0, 1, 1, [](const EnvironmentSettings& e) { return FieldValue(e.autoExposure); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.autoExposure = std::get<bool>(v); }},
        {"Auto Exposure Min", FieldKind::Float, 0.001f, 100, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.autoExposureMin); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.autoExposureMin = std::get<float>(v); }},
        {"Auto Exposure Max", FieldKind::Float, 0.01f, 1000, 0.1f, [](const EnvironmentSettings& e) { return FieldValue(e.autoExposureMax); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.autoExposureMax = std::get<float>(v); }},
        {"Adaptation Speed", FieldKind::Float, 0.05f, 20, 0.05f, [](const EnvironmentSettings& e) { return FieldValue(e.adaptationSpeed); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.adaptationSpeed = std::get<float>(v); }},
        {"Bloom", FieldKind::Float, 0, 1, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.bloomIntensity); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.bloomIntensity = std::get<float>(v); }},
        {"Vignette", FieldKind::Float, 0, 1, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.vignette); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.vignette = std::get<float>(v); }},
        {"Motion Blur", FieldKind::Float, 0, 1, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.motionBlur); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.motionBlur = std::get<float>(v); }},
        {"Motion Blur Max", FieldKind::Float, 1, 128, 1, [](const EnvironmentSettings& e) { return FieldValue(e.motionBlurMax); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.motionBlurMax = std::get<float>(v); }},
        {"Contrast", FieldKind::Float, 0.2f, 3, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.contrast); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.contrast = std::get<float>(v); }},
        {"Saturation", FieldKind::Float, 0, 3, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.saturation); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.saturation = std::get<float>(v); }},
        {"Temperature", FieldKind::Float, -1, 1, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.temperature); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.temperature = std::get<float>(v); }},
        {"Tint", FieldKind::Float, -1, 1, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.tint); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.tint = std::get<float>(v); }},
        {"Depth of Field", FieldKind::Float, 0, 32, 0.5f, [](const EnvironmentSettings& e) { return FieldValue(e.dofBlur); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.dofBlur = std::get<float>(v); }},
        {"Focus Distance", FieldKind::Float, 0.1f, 1000, 0.1f, [](const EnvironmentSettings& e) { return FieldValue(e.focusDistance); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.focusDistance = std::get<float>(v); }},
        {"Focus Range", FieldKind::Float, 0.01f, 1000, 0.1f, [](const EnvironmentSettings& e) { return FieldValue(e.focusRange); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.focusRange = std::get<float>(v); }},
        {"Chromatic Aberration", FieldKind::Float, 0, 0.05f, 0.0005f, [](const EnvironmentSettings& e) { return FieldValue(e.chromaticAberration); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.chromaticAberration = std::get<float>(v); }},
        {"Lens Flare", FieldKind::Float, 0, 2, 0.01f, [](const EnvironmentSettings& e) { return FieldValue(e.lensFlare); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.lensFlare = std::get<float>(v); }},
        {"Film Grain", FieldKind::Float, 0, 0.2f, 0.005f, [](const EnvironmentSettings& e) { return FieldValue(e.filmGrain); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.filmGrain = std::get<float>(v); }},
    };
    const EnvField environmentMap[] = {
        {"HDR Sky", FieldKind::Asset, 0, 0, 0, [](const EnvironmentSettings& e) { return FieldValue(e.skyTexture); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.skyTexture = std::get<std::string>(v); }, "skyHdr"},
        {"Intensity", FieldKind::Float, 0, 20, 0.05f, [](const EnvironmentSettings& e) { return FieldValue(e.skyIntensity); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.skyIntensity = std::get<float>(v); }},
        {"Rotation", FieldKind::Float, -180, 180, 1, [](const EnvironmentSettings& e) { return FieldValue(e.skyRotationDeg); },
         [](EnvironmentSettings& e, const FieldValue& v) { e.skyRotationDeg = std::get<float>(v); }},
    };
    addSection(tr("Sky and Ambient"), QStringLiteral("sun"), sky);
    addSection(tr("Environment Map"), QStringLiteral("sphere"), environmentMap);
    addSection(tr("Atmosphere"), QStringLiteral("sparkle"), atmosphere);
    addSection(tr("Post Processing"), QStringLiteral("chart"), post);
}

void InspectorPanel::refreshValues() {
    if (pendingRebuild_ && QApplication::activeModalWidget() == nullptr) {
        rebuild();
        return;
    }
    if (!isVisible()) return;
    if (nameEdit_ != nullptr && !nameEdit_->hasFocus() && ctx_.scene() != nullptr) {
        const entt::entity e = ctx_.selectedEntity();
        if (e != entt::null) {
            const QString name = QString::fromStdString(ctx_.scene()->nameOf(e));
            if (nameEdit_->text() != name) nameEdit_->setText(name);
        }
    }
    for (const Refresher& r : refreshers_) r();
}

void openPhysicsLayersDialog(EditorContext& ctx, QWidget* parent) {
    Scene* scene = ctx.scene();
    if (scene == nullptr) return;

    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("physicsLayersDialog"));
    dialog.setWindowTitle(QObject::tr("Physics Layers & Collision Matrix"));
    dialog.resize(680, 520);

    auto* root = new QVBoxLayout(&dialog);
    auto* tabs = new QTabWidget(&dialog);
    root->addWidget(tabs, 1);

    // Tab 1: Unity-style Collision Matrix (triangular checkbox grid for all named layers)
    auto* matrixScroll = new QScrollArea;
    matrixScroll->setWidgetResizable(true);
    matrixScroll->setFrameShape(QFrame::NoFrame);
    auto* matrixHost = new QWidget;
    matrixScroll->setWidget(matrixHost);

    auto rebuildMatrix = [&ctx, matrixHost]() {
        Scene* s = ctx.scene();
        if (s == nullptr) return;
        if (QLayout* old = matrixHost->layout()) {
            QLayoutItem* item = nullptr;
            while ((item = old->takeAt(0)) != nullptr) {
                if (QWidget* w = item->widget()) w->deleteLater();
                delete item;
            }
            delete old;
        }
        auto* grid = new QGridLayout(matrixHost);
        grid->setSpacing(4);
        grid->setContentsMargins(10, 10, 10, 10);

        std::vector<std::uint8_t> active;
        for (std::uint32_t i = 0; i < kMaxPhysicsLayers; ++i) {
            if (!s->layerName(static_cast<std::uint8_t>(i)).empty()) {
                active.push_back(static_cast<std::uint8_t>(i));
            }
        }
        const int n = static_cast<int>(active.size());
        auto layerLabelOf = [s](std::uint8_t idx) {
            const std::string_view sv = s->layerName(idx);
            return QString::fromUtf8(sv.data(), static_cast<int>(sv.size()));
        };

        auto* corner = new QLabel(QObject::tr("Layer \\ Layer"));
        corner->setProperty("muted", true);
        grid->addWidget(corner, 0, 0);

        for (int col = 0; col < n; ++col) {
            const std::uint8_t layerB = active[static_cast<std::size_t>(col)];
            auto* hdr = new QLabel(layerLabelOf(layerB));
            hdr->setAlignment(Qt::AlignCenter);
            hdr->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 8.5pt; padding: 2px 4px;"));
            grid->addWidget(hdr, 0, col + 1);
        }

        for (int row = 0; row < n; ++row) {
            const std::uint8_t layerA = active[static_cast<std::size_t>(row)];
            const QString nameA = layerLabelOf(layerA);
            auto* rowHdr = new QLabel(QStringLiteral("%1: %2").arg(layerA).arg(nameA));
            rowHdr->setStyleSheet(QStringLiteral("font-weight: 600; padding-right: 8px;"));
            grid->addWidget(rowHdr, row + 1, 0);

            for (int col = 0; col <= row; ++col) {
                const std::uint8_t layerB = active[static_cast<std::size_t>(col)];
                const QString nameB = layerLabelOf(layerB);
                auto* cb = new QCheckBox;
                cb->setObjectName(QStringLiteral("collisionCell_%1_%2").arg(layerA).arg(layerB));
                cb->setChecked(s->canLayersCollide(layerA, layerB));
                cb->setToolTip(QStringLiteral("%1 ↔ %2").arg(nameA, nameB));
                QObject::connect(cb, &QCheckBox::toggled, &ctx, [&ctx, layerA, layerB](bool checked) {
                    ctx.setPhysicsLayersCollide(layerA, layerB, checked);
                });
                grid->addWidget(cb, row + 1, col + 1, Qt::AlignCenter);
            }
        }
        grid->setRowStretch(n + 1, 1);
        grid->setColumnStretch(n + 1, 1);
    };

    // Tab 2: 32 Physics Layer Name slots
    auto* namesScroll = new QScrollArea;
    namesScroll->setWidgetResizable(true);
    namesScroll->setFrameShape(QFrame::NoFrame);
    auto* namesHost = new QWidget;
    auto* namesForm = new QFormLayout(namesHost);
    namesForm->setContentsMargins(10, 10, 10, 10);
    namesForm->setSpacing(6);
    for (std::uint32_t i = 0; i < kMaxPhysicsLayers; ++i) {
        const auto layerIdx = static_cast<std::uint8_t>(i);
        const std::string_view n = scene->layerName(layerIdx);
        auto* edit = new QLineEdit(QString::fromUtf8(n.data(), static_cast<int>(n.size())));
        edit->setObjectName(QStringLiteral("physicsLayerName_%1").arg(i));
        edit->setPlaceholderText(i < 8 ? QObject::tr("Built-in layer") : QObject::tr("Custom layer name…"));
        if (i == 0) {
            edit->setReadOnly(true);
            edit->setToolTip(QObject::tr("Layer 0 is always Default"));
        } else {
            QObject::connect(edit, &QLineEdit::editingFinished, &ctx, [&ctx, layerIdx, edit, rebuildMatrix]() {
                ctx.setPhysicsLayerName(layerIdx, edit->text());
                rebuildMatrix();
            });
        }
        namesForm->addRow(QStringLiteral("Layer %1").arg(i), edit);
    }
    namesScroll->setWidget(namesHost);

    rebuildMatrix();
    tabs->addTab(matrixScroll, QObject::tr("Collision Matrix"));
    tabs->addTab(namesScroll, QObject::tr("Layers (0–31)"));

    auto* buttons = new QHBoxLayout;
    auto* resetBtn = new QPushButton(QObject::tr("Reset All Collisions"));
    QObject::connect(resetBtn, &QPushButton::clicked, &dialog, [&ctx, rebuildMatrix]() {
        ctx.resetPhysicsCollisionMatrix();
        rebuildMatrix();
    });
    auto* closeBtn = new QPushButton(QObject::tr("Close"));
    closeBtn->setDefault(true);
    QObject::connect(closeBtn, &QPushButton::clicked, &dialog, &QDialog::accept);
    buttons->addWidget(resetBtn);
    buttons->addStretch(1);
    buttons->addWidget(closeBtn);
    root->addLayout(buttons);

    dialog.exec();
}

} // namespace lumora::editor

