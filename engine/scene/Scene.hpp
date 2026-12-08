#pragma once

#include "assets/MeshData.hpp"
#include "core/Uuid.hpp"
#include "scene/Components.hpp"

#include <entt/entity/registry.hpp>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace lumora {

/// Owns an EnTT registry plus the scene graph and UUID index.
/// Root and child order is explicit so hierarchy display and serialization are stable.
class Scene {
public:
    explicit Scene(std::string name = "Untitled");
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    [[nodiscard]] entt::entity createEntity(std::string_view name, Uuid id = Uuid::generate(),
                                            entt::entity parent = entt::null);
    /// Destroys the entity and all of its descendants.
    void destroyEntity(entt::entity entity);
    /// Removes every entity and resets the environment (the Scene object itself stays valid).
    void clear();
    /// Deep-copies an entity subtree (new UUIDs) and inserts it next to the original.
    entt::entity duplicateEntity(entt::entity entity);

    /// Re-parents keeping the local transform. Returns false if it would create a cycle.
    bool setParent(entt::entity child, entt::entity parent, std::size_t index = SIZE_MAX);
    [[nodiscard]] entt::entity parentOf(entt::entity entity) const;
    [[nodiscard]] const std::vector<entt::entity>& childrenOf(entt::entity entity) const;
    [[nodiscard]] const std::vector<entt::entity>& roots() const noexcept { return roots_; }
    [[nodiscard]] bool isAncestor(entt::entity ancestor, entt::entity entity) const;

    [[nodiscard]] bool isValid(entt::entity entity) const { return registry_.valid(entity); }
    [[nodiscard]] entt::entity findByUuid(Uuid id) const;
    [[nodiscard]] Uuid uuidOf(entt::entity entity) const;
    /// Gives an entity another UUID (network games: a client's copy takes the host's). False if
    /// the UUID is invalid or another entity has it.
    bool changeUuid(entt::entity entity, Uuid id);
    [[nodiscard]] const std::string& nameOf(entt::entity entity) const;
    void rename(entt::entity entity, std::string name);
    [[nodiscard]] const std::string& tagOf(entt::entity entity) const;
    void setTag(entt::entity entity, std::string tag);
    [[nodiscard]] bool hasTag(entt::entity entity, std::string_view tag) const;
    [[nodiscard]] entt::entity findByTag(std::string_view tag) const;
    [[nodiscard]] std::vector<entt::entity> findAllByTag(std::string_view tag) const;
    [[nodiscard]] const std::vector<std::string>& tags() const noexcept { return tags_; }
    bool addTag(std::string tag);
    [[nodiscard]] static const std::vector<std::string>& defaultTags();

    // Unity-style Physics Layers & Collision Matrix (0..31)
    [[nodiscard]] std::uint8_t layerOf(entt::entity entity) const;
    void setLayer(entt::entity entity, std::uint8_t layer);
    bool setLayerByName(entt::entity entity, std::string_view layerName);
    [[nodiscard]] std::string_view layerName(std::uint8_t layer) const;
    [[nodiscard]] std::optional<std::uint8_t> findLayer(std::string_view name) const;
    bool setLayerName(std::uint8_t layer, std::string name);
    [[nodiscard]] bool canLayersCollide(std::uint8_t a, std::uint8_t b) const noexcept;
    void setLayersCollide(std::uint8_t a, std::uint8_t b, bool collide) noexcept;
    [[nodiscard]] std::uint32_t layerMaskOf(std::string_view name) const;
    [[nodiscard]] PhysicsLayerSettings& physicsLayers() noexcept { return physicsLayers_; }
    [[nodiscard]] const PhysicsLayerSettings& physicsLayers() const noexcept { return physicsLayers_; }
    [[nodiscard]] std::size_t entityCount() const noexcept { return uuidMap_.size(); }

    void updateWorldTransforms();
    [[nodiscard]] glm::mat4 worldMatrix(entt::entity entity) const;
    /// Fast O(1) lookup of the cached WorldTransformComponent matrix (requires updateWorldTransforms()).
    [[nodiscard]] glm::mat4 worldMatrixCached(entt::entity entity) const;

    /// First entity with a primary CameraComponent (or any camera), entt::null otherwise.
    [[nodiscard]] entt::entity primaryCamera() const;

    [[nodiscard]] entt::registry& registry() noexcept { return registry_; }
    [[nodiscard]] const entt::registry& registry() const noexcept { return registry_; }

    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    void setName(std::string name) { name_ = std::move(name); }
    [[nodiscard]] EnvironmentSettings& environment() noexcept { return environment_; }
    [[nodiscard]] const EnvironmentSettings& environment() const noexcept { return environment_; }

    /// Runtime procedural meshes created/updated by scripts ("runtime://..."), keyed by meshAsset.
    struct ProceduralMeshEntry {
        std::shared_ptr<const MeshData> data;
        std::uint64_t version = 1;
    };
    void setProceduralMesh(const std::string& key, MeshData data);
    [[nodiscard]] const ProceduralMeshEntry* proceduralMesh(const std::string& key) const;
    void clearProceduralMeshes() noexcept { proceduralMeshes_.clear(); }

    /// Runtime GPU-instanced transforms/colors attached to an entity ("setInstances").
    struct ProceduralInstance {
        glm::mat4 world{1.0f};
        glm::vec3 color{1.0f};
        bool hasColor = false;
    };
    void setProceduralInstances(entt::entity entity, std::vector<ProceduralInstance> instances);
    [[nodiscard]] const std::vector<ProceduralInstance>* proceduralInstances(entt::entity entity) const;
    void clearProceduralInstances(entt::entity entity);

    /// Runtime procedural textures created/updated by scripts ("runtime://tex/...").
    struct ProceduralTextureEntry {
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::shared_ptr<const std::vector<std::uint8_t>> rgba;
        std::uint64_t version = 1;
    };
    void setProceduralTexture(const std::string& key, std::uint32_t width, std::uint32_t height,
                              std::vector<std::uint8_t> rgba);
    [[nodiscard]] const ProceduralTextureEntry* proceduralTexture(const std::string& key) const;

    /// Runtime cursor lock & visibility state driven by gameplay scripts.
    [[nodiscard]] bool cursorLocked() const noexcept { return cursorLocked_; }
    void setCursorLocked(bool locked) noexcept { cursorLocked_ = locked; }
    [[nodiscard]] bool cursorVisible() const noexcept { return cursorVisible_; }
    void setCursorVisible(bool visible) noexcept { cursorVisible_ = visible; }

    /// Replaces `out` with a copy of this scene that has only the components listed (plus the
    /// identifiers, UUID index, roots, name and environment): the same entity values, and each
    /// component storage in the same order, so views over the copy visit entities in the order
    /// they would here. Used for render snapshots (see render::RenderSnapshot).
    template <class... Components>
    void copyInto(Scene& out) const {
        out.registry_.clear();
        for (const auto& [id, e] : uuidMap_) {
            [[maybe_unused]] const entt::entity copy = out.registry_.create(e);
            ENTT_ASSERT(copy == e, "a released identifier is created again as it was");
        }
        (copyStorage<Components>(out.registry_), ...);
        out.uuidMap_ = uuidMap_;
        out.roots_ = roots_;
        out.name_ = name_;
        out.tags_ = tags_;
        out.physicsLayers_ = physicsLayers_;
        out.environment_ = environment_;
        out.proceduralMeshes_ = proceduralMeshes_;
        out.proceduralTextures_ = proceduralTextures_;
        out.proceduralInstances_ = proceduralInstances_;
        out.cursorLocked_ = cursorLocked_;
        out.cursorVisible_ = cursorVisible_;
    }

    /// Depth-first traversal in hierarchy order.
    template <class Fn>
    void forEachDepthFirst(Fn&& fn) const {
        for (entt::entity root : roots_) {
            visit(root, 0, fn);
        }
    }

private:
    template <class Fn>
    void visit(entt::entity e, int depth, Fn& fn) const {
        fn(e, depth);
        for (entt::entity child : childrenOf(e)) {
            visit(child, depth + 1, fn);
        }
    }

    template <class C>
    void copyStorage(entt::registry& to) const {
        const auto* source = registry_.storage<C>();
        if (source == nullptr || source->empty()) return;
        auto& target = to.storage<C>();
        target.reserve(source->size());
        // Packed order, front to back (EnTT iterates storages back to front, so this keeps it).
        const entt::entity* entities = source->data();
        for (std::size_t i = 0, n = source->size(); i < n; ++i) {
            if constexpr (std::is_empty_v<C>) {
                target.emplace(entities[i]);
            } else {
                target.emplace(entities[i], source->get(entities[i]));
            }
        }
    }

    void detach(entt::entity entity);
    void updateWorldRecursive(entt::entity entity, const glm::mat4& parentWorld);
    entt::entity cloneRecursive(entt::entity source, entt::entity newParent);

    std::string name_;
    std::vector<std::string> tags_ = defaultTags();
    PhysicsLayerSettings physicsLayers_ = PhysicsLayerSettings::defaults();
    entt::registry registry_;
    std::unordered_map<Uuid, entt::entity> uuidMap_;
    std::vector<entt::entity> roots_;
    EnvironmentSettings environment_;
    std::unordered_map<std::string, ProceduralMeshEntry> proceduralMeshes_;
    std::unordered_map<std::string, ProceduralTextureEntry> proceduralTextures_;
    std::unordered_map<entt::entity, std::vector<ProceduralInstance>> proceduralInstances_;
    bool cursorLocked_ = false;
    bool cursorVisible_ = true;
};

} // namespace lumora
