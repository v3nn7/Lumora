#include "scene/MultiScene.hpp"

#include "core/FileSystem.hpp"
#include "scene/Scene.hpp"
#include "scene/SceneSerializer.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <unordered_map>

namespace lumora {

using json = nlohmann::json;

Result<SubSceneId> MultiSceneManager::loadAdditive(Scene& target, const std::filesystem::path& file,
                                                   std::string nameOverride) {
    auto text = fs::readTextFile(file);
    if (!text) return std::unexpected(text.error());

    const json doc = json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object() || !doc.contains("entities") || !doc["entities"].is_array()) {
        return makeError("'{}' is not a valid Lumora scene file", file.filename().string());
    }

    const SubSceneId id = nextId_++;
    const json& entities = doc["entities"];

    // Pass 1: create all entities, remapping UUIDs if they collide with existing ones in `target`.
    std::unordered_map<std::string, entt::entity> createdByOldUuid;
    std::vector<std::pair<entt::entity, std::string>> pendingParents;
    createdByOldUuid.reserve(entities.size());

    for (const json& record : entities) {
        if (!record.is_object()) continue;
        const std::string name = record.value("name", std::string("Entity"));
        const std::string rawUuid = record.value("uuid", std::string());
        Uuid uuid = Uuid::generate();
        if (!rawUuid.empty()) {
            if (auto parsed = Uuid::parse(rawUuid); parsed && target.findByUuid(*parsed) == entt::null) {
                uuid = *parsed;
            }
        }
        const entt::entity e = target.createEntity(name, uuid, entt::null);
        target.registry().emplace<SubSceneTagComponent>(e, SubSceneTagComponent{id});
        if (const auto c = record.find("components"); c != record.end() && c->is_object()) {
            SceneSerializer::applyComponents(target, e, *c, false);
        }
        if (!rawUuid.empty()) createdByOldUuid[rawUuid] = e;
        if (const auto p = record.find("parent"); p != record.end() && p->is_string()) {
            pendingParents.emplace_back(e, p->get<std::string>());
        }
    }

    // Pass 2: wire internal parent/child links.
    for (const auto& [child, parentUuid] : pendingParents) {
        if (const auto it = createdByOldUuid.find(parentUuid); it != createdByOldUuid.end()) {
            target.setParent(child, it->second);
        }
    }

    target.updateWorldTransforms();

    SubSceneInfo info;
    info.id = id;
    info.name = !nameOverride.empty() ? std::move(nameOverride)
                                      : doc.value("name", file.stem().string());
    info.file = file;
    info.visible = true;
    subScenes_.push_back(std::move(info));
    return id;
}

Result<> MultiSceneManager::unloadSubScene(Scene& target, SubSceneId id) {
    const auto it = std::ranges::find_if(subScenes_, [id](const SubSceneInfo& s) { return s.id == id; });
    if (it == subScenes_.end()) {
        return makeError("sub-scene {} is not loaded", id);
    }

    // Collect top-level entities belonging to this sub-scene (destroyEntity destroys descendants).
    std::vector<entt::entity> rootsToDestroy;
    auto view = target.registry().view<SubSceneTagComponent>();
    for (auto [e, tag] : view.each()) {
        if (tag.subSceneId != id) continue;
        const entt::entity parent = target.parentOf(e);
        if (parent == entt::null || subSceneOf(target, parent) != id) {
            rootsToDestroy.push_back(e);
        }
    }
    for (entt::entity e : rootsToDestroy) {
        if (target.isValid(e)) target.destroyEntity(e);
    }

    // Clean up any remaining entities tagged with `id` (e.g. reparented under a primary entity).
    std::vector<entt::entity> leftovers;
    for (auto [e, tag] : target.registry().view<SubSceneTagComponent>().each()) {
        if (tag.subSceneId == id) leftovers.push_back(e);
    }
    for (entt::entity e : leftovers) {
        if (target.isValid(e)) target.destroyEntity(e);
    }

    subScenes_.erase(it);
    target.updateWorldTransforms();
    return {};
}

Result<> MultiSceneManager::saveSubScene(const Scene& source, SubSceneId id, const std::filesystem::path& file) {
    const auto it = std::ranges::find_if(subScenes_, [id](const SubSceneInfo& s) { return s.id == id; });
    if (it == subScenes_.end()) {
        return makeError("sub-scene {} is not loaded", id);
    }
    const std::filesystem::path outPath = file.empty() ? it->file : file;
    if (outPath.empty()) return makeError("no output path specified for sub-scene '{}'", it->name);

    json entities = json::array();
    source.forEachDepthFirst([&](entt::entity e, int) {
        if (subSceneOf(source, e) != id) return;
        json rec = SceneSerializer::entityToJson(source, e);
        // If parent belongs to a different scene, make this a root in the saved sub-scene.
        const entt::entity p = source.parentOf(e);
        if (p != entt::null && subSceneOf(source, p) != id) {
            rec.erase("parent");
        }
        entities.push_back(std::move(rec));
    });

    json doc = {
        {"format", "lumora.scene"},
        {"version", SceneSerializer::kFormatVersion},
        {"name", it->name},
        {"environment", SceneSerializer::environmentToJson(source.environment())},
        {"entities", std::move(entities)},
    };
    std::error_code ec;
    std::filesystem::create_directories(outPath.parent_path(), ec);
    return fs::writeTextFileAtomic(outPath, doc.dump(2) + "\n");
}

void MultiSceneManager::unloadAll(Scene& target) {
    while (!subScenes_.empty()) {
        const SubSceneId id = subScenes_.back().id;
        (void)unloadSubScene(target, id);
    }
}

std::optional<SubSceneInfo> MultiSceneManager::find(SubSceneId id) const {
    const auto it = std::ranges::find_if(subScenes_, [id](const SubSceneInfo& s) { return s.id == id; });
    if (it == subScenes_.end()) return std::nullopt;
    return *it;
}

std::size_t MultiSceneManager::entityCount(const Scene& scene, SubSceneId id) const {
    std::size_t count = 0;
    for (auto [e, tag] : scene.registry().view<SubSceneTagComponent>().each()) {
        if (tag.subSceneId == id) ++count;
    }
    return count;
}

SubSceneId MultiSceneManager::subSceneOf(const Scene& scene, entt::entity entity) {
    if (!scene.isValid(entity)) return kPrimarySceneId;
    if (const auto* tag = scene.registry().try_get<SubSceneTagComponent>(entity)) {
        return tag->subSceneId;
    }
    return kPrimarySceneId;
}

} // namespace lumora
