#pragma once

#include "core/Error.hpp"

#include <entt/entity/entity.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <string>

namespace lumora {

class Scene;

/// Callback that loads a nested prefab JSON given its project-relative path (e.g. "Content/Prefabs/Wheel.lprefab").
using PrefabResolver = std::function<Result<nlohmann::json>(const std::string& prefabPath)>;

/// Prefabs: an entity with its children saved as a reusable asset (*.lprefab, JSON):
///
///   {"format": "lumora.prefab", "version": 2,
///    "entities": [root, child, ...]}
///
/// Version 1 and 2 are both supported. In version 2, a child entity carrying a
/// `PrefabInstanceComponent` (with `unpack == false` and non-empty `sourcePath`) is serialized as
/// a nested reference (`"prefabRef": "<path>"`, `"overrides": { ... }`) instead of duplicating
/// its subtree. On instantiation, nested references are resolved recursively with cycle detection.
[[nodiscard]] nlohmann::json prefabToJson(const Scene& scene, entt::entity root, bool flattenNested = false);
[[nodiscard]] Result<> savePrefab(const Scene& scene, entt::entity root, const std::filesystem::path& file,
                                  bool flattenNested = false);
[[nodiscard]] Result<nlohmann::json> loadPrefab(const std::filesystem::path& file);

/// Adds a copy of the prefab under `parent` (entt::null = scene root); returns its root.
/// If `resolver` is provided, nested `"prefabRef"` entries are resolved recursively with cycle detection.
[[nodiscard]] Result<entt::entity> instantiatePrefab(Scene& scene, const nlohmann::json& prefab,
                                                     entt::entity parent = entt::null,
                                                     const PrefabResolver& resolver = {},
                                                     const std::string& sourcePath = {});

/// Convenience helper that loads `prefabFile` and resolves nested prefab references relative to `projectRoot`.
[[nodiscard]] Result<entt::entity> instantiatePrefabFile(Scene& scene, const std::filesystem::path& prefabFile,
                                                         const std::filesystem::path& projectRoot,
                                                         entt::entity parent = entt::null);

/// Unpacks a prefab instance so its subtree is saved inline (clears PrefabInstanceComponent link).
void unpackPrefabInstance(Scene& scene, entt::entity root, bool recursive = false);

[[nodiscard]] bool isPrefabFile(const std::filesystem::path& file);

} // namespace lumora
