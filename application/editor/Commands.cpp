#include "editor/Commands.hpp"

#include "assets/AssetLibrary.hpp"
#include "common/ProjectUi.hpp"
#include "editor/EditorContext.hpp"
#include "editor/MaterialEditor.hpp"
#include "scene/Scene.hpp"
#include "scene/ScenePatch.hpp"

namespace lumora::editor {

namespace {
constexpr qint64 kMergeWindowMs = 1000;
}

SceneSnapshotCommand::SceneSnapshotCommand(EditorContext& ctx, const QString& text, nlohmann::json before,
                                           nlohmann::json after)
    : QUndoCommand(text), ctx_(ctx), before_(std::move(before)), after_(std::move(after)) {}

void SceneSnapshotCommand::undo() {
    ctx_.applyPatch(ScenePatch::between(SceneIndex::fromDocument(after_), SceneIndex::fromDocument(before_)));
    applied_ = false;
}

void SceneSnapshotCommand::redo() {
    if (applied_) return;  // first redo() comes from QUndoStack::push right after the edit
    ctx_.applyPatch(ScenePatch::between(SceneIndex::fromDocument(before_), SceneIndex::fromDocument(after_)));
    applied_ = true;
}

FieldCommand::FieldCommand(EditorContext& ctx, Uuid entity, const ComponentDesc& component, const FieldDesc& field,
                           FieldValue before, FieldValue after)
    : FieldCommand(ctx, std::vector<Uuid>{entity}, component, field, std::vector<FieldValue>{std::move(before)},
                   std::move(after)) {}

FieldCommand::FieldCommand(EditorContext& ctx, std::vector<Uuid> entities, const ComponentDesc& component,
                           const FieldDesc& field, std::vector<FieldValue> before, FieldValue after)
    : QUndoCommand(QObject::tr("Edit %1 %2")
                       .arg(QString::fromStdString(component.label), QString::fromStdString(field.label))),
      ctx_(ctx), entities_(std::move(entities)), component_(component), field_(field), before_(std::move(before)),
      after_(std::move(after)) {
    age_.start();
}

void FieldCommand::apply(Uuid entity, const FieldValue& value) {
    Scene* scene = ctx_.scene();
    const entt::entity e = scene ? scene->findByUuid(entity) : entt::entity{entt::null};
    if (e == entt::null || !component_.has(scene->registry(), e)) return;
    field_.set(scene->registry(), e, value);
}

void FieldCommand::undo() {
    for (std::size_t i = 0; i < entities_.size(); ++i) apply(entities_[i], before_[i]);
    ctx_.notifyValuesChanged(nullptr);
}

void FieldCommand::redo() {
    for (const Uuid id : entities_) apply(id, after_);
    ctx_.notifyValuesChanged(nullptr);
}

bool FieldCommand::mergeWith(const QUndoCommand* other) {
    const auto* o = static_cast<const FieldCommand*>(other);
    if (o->entities_ != entities_ || &o->field_ != &field_ || age_.elapsed() > kMergeWindowMs) return false;
    after_ = o->after_;
    age_.restart();
    return true;
}

EnvironmentCommand::EnvironmentCommand(EditorContext& ctx, const QString& setting, EnvironmentSettings before,
                                       EnvironmentSettings after)
    : QUndoCommand(QObject::tr("Edit %1").arg(setting)), ctx_(ctx), setting_(setting), before_(before), after_(after) {
    age_.start();
}

void EnvironmentCommand::apply(const EnvironmentSettings& value) {
    if (Scene* scene = ctx_.scene()) {
        scene->environment() = value;
        ctx_.notifyValuesChanged(nullptr);
    }
}

void EnvironmentCommand::undo() { apply(before_); }
void EnvironmentCommand::redo() { apply(after_); }

bool EnvironmentCommand::mergeWith(const QUndoCommand* other) {
    const auto* o = static_cast<const EnvironmentCommand*>(other);
    if (o->setting_ != setting_ || age_.elapsed() > kMergeWindowMs) return false;
    after_ = o->after_;
    age_.restart();
    return true;
}

TransformCommand::TransformCommand(EditorContext& ctx, const QString& text, Uuid entity, TransformComponent before,
                                   TransformComponent after)
    : QUndoCommand(text), ctx_(ctx), entity_(entity), before_(before), after_(after) {}

void TransformCommand::apply(const TransformComponent& value) {
    Scene* scene = ctx_.scene();
    const entt::entity e = scene ? scene->findByUuid(entity_) : entt::entity{entt::null};
    if (e == entt::null) return;
    scene->registry().get<TransformComponent>(e) = value;
    ctx_.notifyValuesChanged(nullptr);
}

void TransformCommand::undo() {
    apply(before_);
    applied_ = false;
}

void TransformCommand::redo() {
    if (applied_) return;
    apply(after_);
    applied_ = true;
}

MaterialCommand::MaterialCommand(QString file, std::string key, AssetLibrary* assets, QString fieldId,
                                 QString fieldLabel, MaterialAsset before, MaterialAsset after, MaterialEditor* editor)
    : QUndoCommand(QObject::tr("Edit Material %1").arg(fieldLabel)), file_(std::move(file)), key_(std::move(key)),
      assets_(assets), fieldId_(std::move(fieldId)), before_(std::move(before)), after_(std::move(after)),
      editor_(editor) {
    age_.start();
}

void MaterialCommand::apply(const MaterialAsset& value) {
    (void)saveMaterial(value, app::toPath(file_));
    if (assets_ != nullptr && !key_.empty()) assets_->reloadMaterial(key_);
    if (editor_ != nullptr) editor_->applyExternal(value);
}

void MaterialCommand::undo() { apply(before_); }

void MaterialCommand::redo() { apply(after_); }

bool MaterialCommand::mergeWith(const QUndoCommand* other) {
    if (other->id() != id()) return false;
    const auto* next = static_cast<const MaterialCommand*>(other);
    if (next->file_ != file_ || next->fieldId_ != fieldId_ || age_.elapsed() > kMergeWindowMs) return false;
    after_ = next->after_;
    if (next->editor_ != nullptr) editor_ = next->editor_;
    age_.restart();
    return true;
}

} // namespace lumora::editor
