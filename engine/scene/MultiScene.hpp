#pragma once

#include "core/Error.hpp"

#include <entt/entity/entity.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace lumora {

class Scene;

using SubSceneId = std::uint32_t;
inline constexpr SubSceneId kPrimarySceneId = 0;

/// Internal runtime/editor tag identifying which additive sub-scene owns an entity.
/// Entities without this component (or with id == 0) belong to the primary scene.
struct SubSceneTagComponent {
    SubSceneId subSceneId = kPrimarySceneId;
};

struct SubSceneInfo {
    SubSceneId id = kPrimarySceneId;
    std::string name;
    std::filesystem::path file;
    bool visible = true;
};

/// Manages additive sub-scenes loaded into a shared `Scene` registry.
/// Supports loading multiple `.lscene` files additively (with automatic UUID collision remapping),
/// unloading individual sub-scenes cleanly, toggling visibility, and saving a sub-scene back to disk
/// without mixing in entities from the primary scene or other sub-scenes.
class MultiSceneManager {
public:
    /// Loads `file` additively into `target`, tagging every loaded entity with a fresh `SubSceneId`.
    [[nodiscard]] Result<SubSceneId> loadAdditive(Scene& target, const std::filesystem::path& file,
                                                  std::string nameOverride = {});

    /// Unloads the sub-scene with `id`, destroying all entities belonging to it.
    [[nodiscard]] Result<> unloadSubScene(Scene& target, SubSceneId id);

    /// Saves only the entities belonging to `id` back to `file` (or the sub-scene's original file if empty).
    [[nodiscard]] Result<> saveSubScene(const Scene& source, SubSceneId id,
                                        const std::filesystem::path& file = {});

    /// Removes all additive sub-scenes from `target`.
    void unloadAll(Scene& target);

    [[nodiscard]] const std::vector<SubSceneInfo>& subScenes() const noexcept { return subScenes_; }
    [[nodiscard]] std::optional<SubSceneInfo> find(SubSceneId id) const;
    [[nodiscard]] std::size_t entityCount(const Scene& scene, SubSceneId id) const;
    [[nodiscard]] static SubSceneId subSceneOf(const Scene& scene, entt::entity entity);

private:
    SubSceneId nextId_ = 1;
    std::vector<SubSceneInfo> subScenes_;
};

} // namespace lumora
