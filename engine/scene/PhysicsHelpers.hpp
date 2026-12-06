#pragma once

#include "assets/MeshData.hpp"
#include "scene/Components.hpp"

namespace lumora {

/// Chooses a collider matching a mesh: sphere for spheres, box around everything else
/// (local-space bounds, so the entity's scale still applies). `assetBounds` is used for
/// imported meshes; pass nullptr for built-in primitives.
void fitColliderToMesh(ColliderComponent& collider, const MeshRendererComponent& mesh, const Aabb* assetBounds);

/// Fits a 2D box collider to match a sprite's world-unit quad dimensions (before Transform.scale).
void fitBoxCollider2DToSprite(BoxCollider2DComponent& collider, const SpriteRendererComponent& sprite);

/// Fits a 2D circle collider to match a sprite's world-unit quad dimensions (before Transform.scale).
void fitCircleCollider2DToSprite(CircleCollider2DComponent& collider, const SpriteRendererComponent& sprite);

} // namespace lumora
