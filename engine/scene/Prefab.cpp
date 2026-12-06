#include "scene/Prefab.hpp"

#include "core/FileSystem.hpp"
#include "scene/Components.hpp"
#include "scene/Scene.hpp"
#include "scene/SceneSerializer.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace lumora {

using json = nlohmann::json;

namespace {

constexpr int kMaxPrefabNestingDepth = 32;

void collect(const Scene& scene, entt::entity e, entt::entity root, bool flattenNested, json& entities) {
    // If a non-root child is itself a linked prefab instance, emit a nested prefabRef with overrides
    // instead of duplicating its entire subtree.
    if (!flattenNested && e != root && scene.registry().all_of<PrefabInstanceComponent>(e)) {
        const auto& inst = scene.registry().get<PrefabInstanceComponent>(e);
        if (!inst.unpack && !inst.sourcePath.empty()) {
            json record = json::object();
            record["uuid"] = scene.uuidOf(e).toString();
            record["name"] = scene.nameOf(e);
            if (const entt::entity p = scene.parentOf(e); p != entt::null) {
                record["parent"] = scene.uuidOf(p).toString();
            }
            record["prefabRef"] = inst.sourcePath;
            // Store per-instance component overrides (Transform and any other components on the ref root).
            json full = SceneSerializer::entityToJson(scene, e);
            if (full.contains("components") && full["components"].is_object()) {
                json overrides = full["components"];
                overrides.erase("PrefabInstance");
                if (!overrides.empty()) record["overrides"] = std::move(overrides);
            }
            entities.push_back(std::move(record));
            return;
        }
    }

    json record = SceneSerializer::entityToJson(scene, e);
    if (e == root && record.contains("components") && record["components"].is_object()) {
        record["components"].erase("PrefabInstance");
    }
    entities.push_back(std::move(record));
    for (entt::entity child : scene.childrenOf(e)) {
        collect(scene, child, root, flattenNested, entities);
    }
}

Result<entt::entity> instantiateImpl(Scene& scene, const json& prefab, entt::entity parent,
                                     const PrefabResolver& resolver, const std::string& sourcePath,
                                     std::unordered_set<std::string>& activeStack, int depth) {
    if (depth > kMaxPrefabNestingDepth) {
        return makeError("nested prefab depth exceeded limit ({})", kMaxPrefabNestingDepth);
    }
    if (!prefab.contains("entities") || !prefab["entities"].is_array() || prefab["entities"].empty()) {
        return makeError("prefab has no entities");
    }

    if (!sourcePath.empty()) {
        if (!activeStack.insert(sourcePath).second) {
            return makeError("circular nested prefab reference detected: '{}'", sourcePath);
        }
    }
    struct StackGuard {
        std::unordered_set<std::string>& stack;
        const std::string& key;
        ~StackGuard() {
            if (!key.empty()) stack.erase(key);
        }
    } guard{activeStack, sourcePath};

    const json& entities = prefab.at("entities");
    std::unordered_map<std::string, entt::entity> created;  // prefab uuid -> new entity
    entt::entity root = entt::null;

    for (const json& record : entities) {
        if (!record.is_object()) return makeError("malformed prefab entity");
        entt::entity attachTo = parent;
        if (const auto p = record.find("parent"); p != record.end() && p->is_string()) {
            const auto found = created.find(p->get<std::string>());
            if (found == created.end()) return makeError("prefab entity refers to a parent defined after it");
            attachTo = found->second;
        } else if (root != entt::null) {
            return makeError("a prefab has exactly one root");
        }

        // Nested prefab reference record.
        if (const auto refIt = record.find("prefabRef"); refIt != record.end() && refIt->is_string()) {
            const std::string refPath = refIt->get<std::string>();
            if (!resolver) {
                return makeError("nested prefab '{}' requires a PrefabResolver", refPath);
            }
            if (activeStack.contains(refPath)) {
                return makeError("circular nested prefab reference detected: '{}'", refPath);
            }
            auto childJson = resolver(refPath);
            if (!childJson) {
                return makeError("failed to resolve nested prefab '{}': {}", refPath, childJson.error().message);
            }
            auto nestedRoot = instantiateImpl(scene, *childJson, attachTo, resolver, refPath, activeStack, depth + 1);
            if (!nestedRoot) return std::unexpected(nestedRoot.error());

            // Apply per-instance overrides (name and components).
            if (const auto n = record.find("name"); n != record.end() && n->is_string()) {
                scene.rename(*nestedRoot, n->get<std::string>());
            }
            if (const auto ov = record.find("overrides"); ov != record.end() && ov->is_object()) {
                SceneSerializer::applyComponents(scene, *nestedRoot, *ov, false);
            }
            scene.registry().emplace_or_replace<PrefabInstanceComponent>(*nestedRoot,
                                                                         PrefabInstanceComponent{refPath, false});
            if (root == entt::null) root = *nestedRoot;
            if (const auto u = record.find("uuid"); u != record.end() && u->is_string()) {
                created[u->get<std::string>()] = *nestedRoot;
            }
            continue;
        }

        const entt::entity e = scene.createEntity(record.value("name", std::string("Entity")), Uuid::generate(), attachTo);
        if (const auto c = record.find("components"); c != record.end()) {
            SceneSerializer::applyComponents(scene, e, *c, false);
        }
        if (root == entt::null) {
            root = e;
            if (!sourcePath.empty()) {
                scene.registry().emplace_or_replace<PrefabInstanceComponent>(e, PrefabInstanceComponent{sourcePath, false});
            }
        }
        if (const auto u = record.find("uuid"); u != record.end() && u->is_string()) {
            created[u->get<std::string>()] = e;
        }
    }
    return root;
}

} // namespace

json prefabToJson(const Scene& scene, entt::entity root, bool flattenNested) {
    json entities = json::array();
    collect(scene, root, root, flattenNested, entities);
    if (!entities.empty()) entities[0].erase("parent");  // the root attaches wherever it is instantiated
    bool hasNested = false;
    for (const auto& rec : entities) {
        if (rec.contains("prefabRef")) {
            hasNested = true;
            break;
        }
    }
    return {{"format", "lumora.prefab"}, {"version", hasNested ? 2 : 1}, {"entities", std::move(entities)}};
}

Result<> savePrefab(const Scene& scene, entt::entity root, const std::filesystem::path& file, bool flattenNested) {
    if (!scene.registry().valid(root)) return makeError("no entity to save as a prefab");
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    return fs::writeTextFileAtomic(file, prefabToJson(scene, root, flattenNested).dump(2) + "\n");
}

Result<json> loadPrefab(const std::filesystem::path& file) {
    auto text = fs::readTextFile(file);
    if (!text) return std::unexpected(text.error());
    json prefab = json::parse(*text, nullptr, false);
    if (prefab.is_discarded() || prefab.value("format", "") != "lumora.prefab" || !prefab.contains("entities") ||
        !prefab["entities"].is_array() || prefab["entities"].empty()) {
        return makeError("{} is not a Lumora prefab", file.filename().string());
    }
    return prefab;
}

Result<entt::entity> instantiatePrefab(Scene& scene, const json& prefab, entt::entity parent,
                                       const PrefabResolver& resolver, const std::string& sourcePath) {
    std::unordered_set<std::string> activeStack;
    auto root = instantiateImpl(scene, prefab, parent, resolver, sourcePath, activeStack, 0);
    if (!root) return std::unexpected(root.error());
    scene.updateWorldTransforms();
    return *root;
}

Result<entt::entity> instantiatePrefabFile(Scene& scene, const std::filesystem::path& prefabFile,
                                           const std::filesystem::path& projectRoot, entt::entity parent) {
    auto loaded = loadPrefab(prefabFile);
    if (!loaded) return std::unexpected(loaded.error());

    std::error_code ec;
    std::string relKey = prefabFile.generic_string();
    if (!projectRoot.empty()) {
        const auto rel = std::filesystem::relative(prefabFile, projectRoot, ec);
        if (!ec && !rel.empty()) relKey = rel.generic_string();
    }

    PrefabResolver resolver = [projectRoot](const std::string& path) -> Result<json> {
        std::filesystem::path p(path);
        if (p.is_relative() && !projectRoot.empty()) p = projectRoot / p;
        return loadPrefab(p);
    };
    return instantiatePrefab(scene, *loaded, parent, resolver, relKey);
}

void unpackPrefabInstance(Scene& scene, entt::entity root, bool recursive) {
    if (!scene.registry().valid(root)) return;
    scene.registry().remove<PrefabInstanceComponent>(root);
    if (recursive) {
        for (entt::entity child : scene.childrenOf(root)) {
            unpackPrefabInstance(scene, child, true);
        }
    }
}

bool isPrefabFile(const std::filesystem::path& file) {
    std::string ext = file.extension().string();
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".lprefab";
}

namespace {

std::filesystem::path resolvePrefabPath(const std::string& relOrAbs, const std::filesystem::path& projectRoot) {
    std::filesystem::path p(relOrAbs);
    if (p.is_relative() && !projectRoot.empty()) p = projectRoot / p;
    return p;
}

std::string normalizePrefabKey(std::string s) {
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

Result<> replaceInstanceSubtree(Scene& scene, entt::entity instanceRoot, const json& prefabJson,
                                const std::string& sourcePath, const std::filesystem::path& projectRoot) {
    const entt::entity parent = scene.parentOf(instanceRoot);
    std::size_t siblingIdx = SIZE_MAX;
    const auto& siblings = parent == entt::null ? scene.roots() : scene.childrenOf(parent);
    if (const auto it = std::ranges::find(siblings, instanceRoot); it != siblings.end()) {
        siblingIdx = static_cast<std::size_t>(it - siblings.begin());
    }
    const Uuid keepUuid = scene.uuidOf(instanceRoot);
    const TransformComponent keepTransform = scene.registry().get<TransformComponent>(instanceRoot);
    const std::string keepTag = scene.tagOf(instanceRoot);
    const std::uint8_t keepLayer = scene.layerOf(instanceRoot);

    PrefabResolver resolver = [projectRoot](const std::string& path) -> Result<json> {
        return loadPrefab(resolvePrefabPath(path, projectRoot));
    };
    auto fresh = instantiatePrefab(scene, prefabJson, parent, resolver, sourcePath);
    if (!fresh) return std::unexpected(fresh.error());

    // Preserve instance placement, sibling order, tag, layer, and UUID.
    auto& freshT = scene.registry().get<TransformComponent>(*fresh);
    freshT.position = keepTransform.position;
    freshT.rotationDeg = keepTransform.rotationDeg;
    scene.setTag(*fresh, keepTag);
    scene.setLayer(*fresh, keepLayer);
    if (siblingIdx != SIZE_MAX) scene.setParent(*fresh, parent, siblingIdx);
    scene.destroyEntity(instanceRoot);
    scene.changeUuid(*fresh, keepUuid);
    scene.updateWorldTransforms();
    return {};
}

} // namespace

std::vector<PrefabOverride> computePrefabOverrides(const Scene& scene, entt::entity instanceRoot,
                                                   const std::filesystem::path& projectRoot) {
    std::vector<PrefabOverride> overrides;
    if (!scene.registry().valid(instanceRoot)) return overrides;
    const auto* inst = scene.registry().try_get<PrefabInstanceComponent>(instanceRoot);
    if (inst == nullptr || inst->sourcePath.empty()) return overrides;

    auto loaded = loadPrefab(resolvePrefabPath(inst->sourcePath, projectRoot));
    if (!loaded || !loaded->contains("entities") || (*loaded)["entities"].empty()) return overrides;

    const json& assetRoot = (*loaded)["entities"][0];
    const json instJson = SceneSerializer::entityToJson(scene, instanceRoot);
    const json assetComps = assetRoot.value("components", json::object());
    const json instComps = instJson.value("components", json::object());

    for (const auto& [compId, fields] : instComps.items()) {
        if (compId == "PrefabInstance" || !fields.is_object()) continue;
        const json assetFields = assetComps.contains(compId) && assetComps[compId].is_object() ? assetComps[compId] : json::object();
        for (const auto& [fieldId, val] : fields.items()) {
            if (compId == "Transform" && (fieldId == "position" || fieldId == "rotationDeg")) continue;
            if (!assetFields.contains(fieldId) || assetFields[fieldId] != val) {
                overrides.push_back({compId, fieldId});
            }
        }
    }
    return overrides;
}

Result<> revertPrefabInstance(Scene& scene, entt::entity instanceRoot, const std::filesystem::path& projectRoot) {
    if (!scene.registry().valid(instanceRoot)) return makeError("invalid prefab instance");
    const auto* inst = scene.registry().try_get<PrefabInstanceComponent>(instanceRoot);
    if (inst == nullptr || inst->sourcePath.empty()) return makeError("entity is not a linked prefab instance");
    auto loaded = loadPrefab(resolvePrefabPath(inst->sourcePath, projectRoot));
    if (!loaded) return std::unexpected(loaded.error());
    return replaceInstanceSubtree(scene, instanceRoot, *loaded, inst->sourcePath, projectRoot);
}

Result<std::size_t> syncAllPrefabInstances(Scene& scene, const std::string& prefabRelPath,
                                           const std::filesystem::path& projectRoot, entt::entity skipEntity) {
    const std::string targetKey = normalizePrefabKey(prefabRelPath);
    if (targetKey.empty()) return 0;
    auto loaded = loadPrefab(resolvePrefabPath(targetKey, projectRoot));
    if (!loaded) return std::unexpected(loaded.error());

    std::vector<Uuid> targets;
    for (auto e : scene.registry().view<PrefabInstanceComponent>()) {
        if (e == skipEntity) continue;
        const auto& pi = scene.registry().get<PrefabInstanceComponent>(e);
        if (!pi.unpack && normalizePrefabKey(pi.sourcePath) == targetKey) {
            targets.push_back(scene.uuidOf(e));
        }
    }
    std::size_t updated = 0;
    for (const Uuid id : targets) {
        const entt::entity e = scene.findByUuid(id);
        if (e == entt::null) continue;
        auto res = replaceInstanceSubtree(scene, e, *loaded, prefabRelPath, projectRoot);
        if (!res) return std::unexpected(res.error());
        ++updated;
    }
    return updated;
}

Result<std::size_t> applyPrefabInstanceToAsset(Scene& scene, entt::entity instanceRoot,
                                               const std::filesystem::path& projectRoot) {
    if (!scene.registry().valid(instanceRoot)) return makeError("invalid prefab instance");
    const auto* inst = scene.registry().try_get<PrefabInstanceComponent>(instanceRoot);
    if (inst == nullptr || inst->sourcePath.empty()) return makeError("entity is not a linked prefab instance");
    const std::string sourcePath = inst->sourcePath;
    auto saved = savePrefab(scene, instanceRoot, resolvePrefabPath(sourcePath, projectRoot), false);
    if (!saved) return std::unexpected(saved.error());
    return syncAllPrefabInstances(scene, sourcePath, projectRoot, instanceRoot);
}

} // namespace lumora
