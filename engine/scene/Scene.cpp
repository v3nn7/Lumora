#include "scene/Scene.hpp"

#include "core/Assert.hpp"
#include "core/JobSystem.hpp"
#include "core/Log.hpp"

#include <algorithm>

namespace lumora {

namespace {
const std::vector<entt::entity> kNoChildren;
const std::string kNoName;
const std::string kDefaultTag{"Untagged"};
} // namespace

const std::vector<std::string>& Scene::defaultTags() {
    static const std::vector<std::string> kDefaults{
        "Untagged", "Player", "Enemy", "MainCamera", "Ground", "Wall", "Collectible", "Trigger", "UI"};
    return kDefaults;
}

Scene::Scene(std::string name) : name_(std::move(name)) {}

entt::entity Scene::createEntity(std::string_view name, Uuid id, entt::entity parent) {
    if (!id.isValid() || uuidMap_.contains(id)) {
        if (id.isValid()) {
            log::warn("Scene", "duplicate UUID {} - generating a new one", id.toString());
        }
        id = Uuid::generate();
    }
    const entt::entity e = registry_.create();
    registry_.emplace<IdComponent>(e, id);
    registry_.emplace<NameComponent>(e, std::string(name));
    registry_.emplace<TagComponent>(e);
    registry_.emplace<LayerComponent>(e);
    registry_.emplace<TransformComponent>(e);
    registry_.emplace<WorldTransformComponent>(e);
    registry_.emplace<HierarchyComponent>(e);
    uuidMap_.emplace(id, e);
    roots_.push_back(e);
    if (parent != entt::null) {
        setParent(e, parent);
    }
    return e;
}

void Scene::destroyEntity(entt::entity entity) {
    if (!registry_.valid(entity)) {
        return;
    }
    // Copy: children vector is mutated by recursive detach.
    const std::vector<entt::entity> children = childrenOf(entity);
    for (entt::entity child : children) {
        destroyEntity(child);
    }
    detach(entity);
    std::erase(roots_, entity);
    uuidMap_.erase(registry_.get<IdComponent>(entity).id);
    registry_.destroy(entity);
}

void Scene::clear() {
    registry_.clear();
    uuidMap_.clear();
    roots_.clear();
    tags_ = defaultTags();
    physicsLayers_ = PhysicsLayerSettings::defaults();
    environment_ = EnvironmentSettings{};
}

void Scene::detach(entt::entity entity) {
    auto& h = registry_.get<HierarchyComponent>(entity);
    if (h.parent != entt::null && registry_.valid(h.parent)) {
        std::erase(registry_.get<HierarchyComponent>(h.parent).children, entity);
    } else {
        std::erase(roots_, entity);
    }
    h.parent = entt::null;
}

bool Scene::setParent(entt::entity child, entt::entity parent, std::size_t index) {
    if (!registry_.valid(child) || child == parent) {
        return false;
    }
    if (parent != entt::null && (!registry_.valid(parent) || isAncestor(child, parent))) {
        return false;
    }
    detach(child);
    std::vector<entt::entity>& list =
        parent == entt::null ? roots_ : registry_.get<HierarchyComponent>(parent).children;
    index = std::min(index, list.size());
    list.insert(list.begin() + static_cast<std::ptrdiff_t>(index), child);
    registry_.get<HierarchyComponent>(child).parent = parent;
    return true;
}

entt::entity Scene::parentOf(entt::entity entity) const {
    if (!registry_.valid(entity)) return entt::null;
    return registry_.get<HierarchyComponent>(entity).parent;
}

const std::vector<entt::entity>& Scene::childrenOf(entt::entity entity) const {
    if (!registry_.valid(entity)) return kNoChildren;
    return registry_.get<HierarchyComponent>(entity).children;
}

bool Scene::isAncestor(entt::entity ancestor, entt::entity entity) const {
    for (entt::entity p = parentOf(entity); p != entt::null; p = parentOf(p)) {
        if (p == ancestor) return true;
    }
    return false;
}

entt::entity Scene::findByUuid(Uuid id) const {
    const auto it = uuidMap_.find(id);
    return it == uuidMap_.end() ? entt::null : it->second;
}

Uuid Scene::uuidOf(entt::entity entity) const {
    if (!registry_.valid(entity)) return Uuid{};
    return registry_.get<IdComponent>(entity).id;
}

const std::string& Scene::nameOf(entt::entity entity) const {
    if (!registry_.valid(entity)) return kNoName;
    return registry_.get<NameComponent>(entity).name;
}

void Scene::rename(entt::entity entity, std::string name) {
    if (registry_.valid(entity)) {
        registry_.get<NameComponent>(entity).name = std::move(name);
    }
}

const std::string& Scene::tagOf(entt::entity entity) const {
    if (!registry_.valid(entity)) return kDefaultTag;
    if (const auto* t = registry_.try_get<TagComponent>(entity); t != nullptr && !t->tag.empty()) return t->tag;
    return kDefaultTag;
}

void Scene::setTag(entt::entity entity, std::string tag) {
    if (!registry_.valid(entity)) return;
    if (tag.empty()) tag = kDefaultTag;
    addTag(tag);
    registry_.emplace_or_replace<TagComponent>(entity, std::move(tag));
}

bool Scene::hasTag(entt::entity entity, std::string_view tag) const {
    return registry_.valid(entity) && tagOf(entity) == tag;
}

entt::entity Scene::findByTag(std::string_view tag) const {
    entt::entity found = entt::null;
    forEachDepthFirst([&](entt::entity e, int) {
        if (found == entt::null && tagOf(e) == tag) found = e;
    });
    return found;
}

std::vector<entt::entity> Scene::findAllByTag(std::string_view tag) const {
    std::vector<entt::entity> result;
    forEachDepthFirst([&](entt::entity e, int) {
        if (tagOf(e) == tag) result.push_back(e);
    });
    return result;
}

bool Scene::addTag(std::string tag) {
    if (tag.empty()) return false;
    if (std::ranges::find(tags_, tag) != tags_.end()) return false;
    tags_.push_back(std::move(tag));
    return true;
}

std::uint8_t Scene::layerOf(entt::entity entity) const {
    if (!registry_.valid(entity)) return 0;
    if (const auto* l = registry_.try_get<LayerComponent>(entity)) {
        return static_cast<std::uint8_t>(l->layer % kMaxPhysicsLayers);
    }
    return 0;
}

void Scene::setLayer(entt::entity entity, std::uint8_t layer) {
    if (!registry_.valid(entity)) return;
    registry_.emplace_or_replace<LayerComponent>(entity, static_cast<std::uint8_t>(layer % kMaxPhysicsLayers));
}

bool Scene::setLayerByName(entt::entity entity, std::string_view name) {
    const auto idx = findLayer(name);
    if (!idx) return false;
    setLayer(entity, *idx);
    return true;
}

std::string_view Scene::layerName(std::uint8_t layer) const {
    if (layer >= kMaxPhysicsLayers) return {};
    return physicsLayers_.names[layer];
}

std::optional<std::uint8_t> Scene::findLayer(std::string_view name) const {
    if (name.empty()) return std::nullopt;
    for (std::uint32_t i = 0; i < kMaxPhysicsLayers; ++i) {
        if (physicsLayers_.names[i] == name) return static_cast<std::uint8_t>(i);
    }
    return std::nullopt;
}

bool Scene::setLayerName(std::uint8_t layer, std::string name) {
    if (layer >= kMaxPhysicsLayers) return false;
    if (layer == 0 && name.empty()) return false;  // layer 0 must remain named ("Default")
    physicsLayers_.names[layer] = std::move(name);
    return true;
}

bool Scene::canLayersCollide(std::uint8_t a, std::uint8_t b) const noexcept {
    return physicsLayers_.canCollide(a, b);
}

void Scene::setLayersCollide(std::uint8_t a, std::uint8_t b, bool collide) noexcept {
    physicsLayers_.setCollide(a, b, collide);
}

std::uint32_t Scene::layerMaskOf(std::string_view name) const {
    const auto idx = findLayer(name);
    return idx ? (1u << *idx) : 0u;
}

void Scene::updateWorldTransforms() {
    auto updateRoot = [this](entt::entity root) {
        const glm::mat4 world = registry_.get<TransformComponent>(root).localMatrix();
        registry_.get<WorldTransformComponent>(root).matrix = world;
        for (entt::entity child : registry_.get<HierarchyComponent>(root).children) {
            updateWorldRecursive(child, world);
        }
    };
    const std::size_t n = roots_.size();
    if (n >= 128) {
        JobSystem::global().parallelFor(n, 32, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                updateRoot(roots_[i]);
            }
        });
    } else {
        for (entt::entity root : roots_) {
            updateRoot(root);
        }
    }
}

void Scene::updateWorldRecursive(entt::entity entity, const glm::mat4& parentWorld) {
    const glm::mat4 world = parentWorld * registry_.get<TransformComponent>(entity).localMatrix();
    registry_.get<WorldTransformComponent>(entity).matrix = world;
    for (entt::entity child : registry_.get<HierarchyComponent>(entity).children) {
        updateWorldRecursive(child, world);
    }
}

glm::mat4 Scene::worldMatrix(entt::entity entity) const {
    glm::mat4 m(1.0f);
    for (entt::entity e = entity; e != entt::null && registry_.valid(e); e = parentOf(e)) {
        m = registry_.get<TransformComponent>(e).localMatrix() * m;
    }
    return m;
}

glm::mat4 Scene::worldMatrixCached(entt::entity entity) const {
    if (!registry_.valid(entity)) return glm::mat4(1.0f);
    if (const auto* wt = registry_.try_get<WorldTransformComponent>(entity)) return wt->matrix;
    return worldMatrix(entity);
}

entt::entity Scene::primaryCamera() const {
    entt::entity fallback = entt::null;
    entt::entity found = entt::null;
    forEachDepthFirst([&](entt::entity e, int) {
        if (found != entt::null) return;
        if (const auto* cam = registry_.try_get<CameraComponent>(e)) {
            if (cam->primary) {
                found = e;
            } else if (fallback == entt::null) {
                fallback = e;
            }
        }
    });
    return found != entt::null ? found : fallback;
}

bool Scene::changeUuid(entt::entity entity, Uuid id) {
    if (!registry_.valid(entity) || !id.isValid()) return false;
    auto& current = registry_.get<IdComponent>(entity).id;
    if (current == id) return true;
    if (uuidMap_.contains(id)) return false;
    uuidMap_.erase(current);
    current = id;
    uuidMap_.emplace(id, entity);
    return true;
}

entt::entity Scene::duplicateEntity(entt::entity entity) {
    if (!registry_.valid(entity)) return entt::null;
    const entt::entity parent = parentOf(entity);
    const entt::entity copy = cloneRecursive(entity, parent);
    // Place the copy directly after the original among its siblings.
    const auto& siblings = parent == entt::null ? roots_ : childrenOf(parent);
    const auto it = std::find(siblings.begin(), siblings.end(), entity);
    setParent(copy, parent, static_cast<std::size_t>(it - siblings.begin()) + 1);
    return copy;
}

entt::entity Scene::cloneRecursive(entt::entity source, entt::entity newParent) {
    const entt::entity copy = createEntity(nameOf(source), Uuid::generate(), newParent);
    setTag(copy, tagOf(source));
    setLayer(copy, layerOf(source));
    registry_.get<TransformComponent>(copy) = registry_.get<TransformComponent>(source);
    // Copy every other storage that holds a component for 'source', except identity/graph data.
    for (auto [id, storage] : registry_.storage()) {
        if (id == entt::type_id<IdComponent>().hash() || id == entt::type_id<HierarchyComponent>().hash() ||
            id == entt::type_id<NameComponent>().hash() || id == entt::type_id<TagComponent>().hash() ||
            id == entt::type_id<LayerComponent>().hash() ||
            id == entt::type_id<TransformComponent>().hash() ||
            id == entt::type_id<WorldTransformComponent>().hash()) {
            continue;
        }
        if (storage.contains(source) && !storage.contains(copy)) {
            storage.push(copy, storage.value(source));
        }
    }
    const std::vector<entt::entity> children = childrenOf(source);
    for (entt::entity child : children) {
        cloneRecursive(child, copy);
    }
    return copy;
}

void Scene::setProceduralMesh(const std::string& key, MeshData data) {
    auto shared = std::make_shared<const MeshData>(std::move(data));
    auto it = proceduralMeshes_.find(key);
    if (it == proceduralMeshes_.end()) {
        proceduralMeshes_.emplace(key, ProceduralMeshEntry{std::move(shared), 1});
    } else {
        it->second.data = std::move(shared);
        ++it->second.version;
    }
}

const Scene::ProceduralMeshEntry* Scene::proceduralMesh(const std::string& key) const {
    const auto it = proceduralMeshes_.find(key);
    return it != proceduralMeshes_.end() ? &it->second : nullptr;
}

void Scene::setProceduralInstances(entt::entity entity, std::vector<ProceduralInstance> instances) {
    if (instances.empty()) {
        proceduralInstances_.erase(entity);
    } else {
        proceduralInstances_[entity] = std::move(instances);
    }
}

const std::vector<Scene::ProceduralInstance>* Scene::proceduralInstances(entt::entity entity) const {
    const auto it = proceduralInstances_.find(entity);
    return it != proceduralInstances_.end() ? &it->second : nullptr;
}

void Scene::clearProceduralInstances(entt::entity entity) { proceduralInstances_.erase(entity); }

void Scene::setProceduralTexture(const std::string& key, std::uint32_t width, std::uint32_t height,
                                 std::vector<std::uint8_t> rgba) {
    auto shared = std::make_shared<const std::vector<std::uint8_t>>(std::move(rgba));
    auto it = proceduralTextures_.find(key);
    if (it == proceduralTextures_.end()) {
        proceduralTextures_.emplace(key, ProceduralTextureEntry{width, height, std::move(shared), 1});
    } else {
        it->second.width = width;
        it->second.height = height;
        it->second.rgba = std::move(shared);
        ++it->second.version;
    }
}

const Scene::ProceduralTextureEntry* Scene::proceduralTexture(const std::string& key) const {
    const auto it = proceduralTextures_.find(key);
    return it != proceduralTextures_.end() ? &it->second : nullptr;
}

} // namespace lumora
