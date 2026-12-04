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

} // namespace lumora
