#pragma once

#include "assets/Primitives.hpp"
#include "core/Uuid.hpp"

#include <entt/entity/entity.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace lumora {

/// Persistent identity. Every scene entity has exactly one.
struct IdComponent {
    Uuid id;
};

struct NameComponent {
    std::string name;
};

/// Unity-style classification tag ("Untagged", "Player", "Enemy", custom tags, ...).
struct TagComponent {
    std::string tag{"Untagged"};
};

/// Unity-style physics collision layer (0..31) used by Jolt ObjectLayerPairFilter & raycasts.
inline constexpr std::uint32_t kMaxPhysicsLayers = 32;
inline constexpr std::uint32_t kAllPhysicsLayersMask = 0xFFFFFFFFu;

struct LayerComponent {
    std::uint8_t layer = 0;
};

/// Scene-wide Unity-style Physics Layers and symmetric 32x32 Collision Matrix.
struct PhysicsLayerSettings {
    std::array<std::string, kMaxPhysicsLayers> names{};
    std::array<std::uint32_t, kMaxPhysicsLayers> collisionMask{};

    [[nodiscard]] static PhysicsLayerSettings defaults() {
        PhysicsLayerSettings s;
        s.names[0] = "Default";
        s.names[1] = "Player";
        s.names[2] = "Enemy";
        s.names[3] = "Projectile";
        s.names[4] = "Ground";
        s.names[5] = "Wall";
        s.names[6] = "Trigger";
        s.names[7] = "UI";
        s.collisionMask.fill(kAllPhysicsLayersMask);
        return s;
    }

    [[nodiscard]] bool canCollide(std::uint8_t a, std::uint8_t b) const noexcept {
        if (a >= kMaxPhysicsLayers || b >= kMaxPhysicsLayers) return true;
        return (collisionMask[a] & (1u << b)) != 0u;
    }

    void setCollide(std::uint8_t a, std::uint8_t b, bool collide) noexcept {
        if (a >= kMaxPhysicsLayers || b >= kMaxPhysicsLayers) return;
        const std::uint32_t bitB = 1u << b;
        const std::uint32_t bitA = 1u << a;
        if (collide) {
            collisionMask[a] |= bitB;
            collisionMask[b] |= bitA;
        } else {
            collisionMask[a] &= ~bitB;
            collisionMask[b] &= ~bitA;
        }
    }

    bool operator==(const PhysicsLayerSettings&) const = default;
};

/// Local transform relative to the parent. Rotation is stored as Euler angles in degrees
/// (applied yaw(Y) * pitch(X) * roll(Z)), which keeps editing and serialization lossless.
struct TransformComponent {
    glm::vec3 position{0.0f};
    glm::vec3 rotationDeg{0.0f};
    glm::vec3 scale{1.0f};

    [[nodiscard]] glm::mat4 localMatrix() const;
};

/// Cached world matrix, refreshed by Scene::updateWorldTransforms().
struct WorldTransformComponent {
    glm::mat4 matrix{1.0f};
};

struct HierarchyComponent {
    entt::entity parent{entt::null};
    std::vector<entt::entity> children;
};

/// Procedural world-space surface pattern multiplied into the base colour (prototyping material).
enum class SurfacePattern : std::int32_t { None = 0, Grid = 1, Checker = 2 };

struct MeshRendererComponent {
    MeshPrimitive mesh = MeshPrimitive::Cube;
    /// Imported mesh ("Content/Models/X.glb#0"); overrides `mesh` when set.
    std::string meshAsset;
    glm::vec3 baseColor{0.8f};
    float metallic = 0.0f;
    float roughness = 0.5f;
    glm::vec3 emissive{0.0f};
    float emissiveStrength = 0.0f;
    SurfacePattern pattern = SurfacePattern::None;
    // Texture maps (project-relative keys, see AssetLibrary). Empty = none.
    std::string baseColorTexture;
    std::string metallicRoughnessTexture;  // glTF packing: G = roughness, B = metallic
    std::string normalTexture;
    std::string emissiveTexture;
    std::string occlusionTexture;  // ambient occlusion (red channel): darkens light from the sky in creases
    float normalStrength = 1.0f;   // how strongly the normal map bends the surface
    /// Material asset (.lmat, project-relative). When set it replaces the settings above, and
    /// every entity using it changes when the file does.
    std::string material;
    bool visible = true;
    /// Cut-out surfaces (leaves, fences, hair cards): where the base colour map's alpha is below
    /// this, nothing is drawn and no shadow is cast. 0 = opaque; -1 = what the model's material
    /// says (glTF alphaMode), the default.
    float alphaCutoff = -1.0f;
    /// Drawn from behind too (thin things: leaves, cloth, paper). Imported models' two-sided
    /// materials are always drawn so.
    bool doubleSided = false;
    /// Below 1 the surface is see-through (glass, ghosts, liquids): blended over what is
    /// behind it, sorted back to front, casting no shadow. The base colour map's alpha
    /// multiplies it. Imported see-through materials (glTF BLEND) are drawn so at any value.
    float opacity = 1.0f;
    // Surface dirt / grime / blood / mud overlay (blurs & distorts reflections where dirty).
    float dirtAmount = 0.0f;
    float dirtRoughness = 0.85f;
    glm::vec3 dirtColor{0.25f, 0.20f, 0.14f};
    std::string dirtTexture;
    float dirtTiling = 1.0f;
};

enum class LightType : std::int32_t { Directional = 0, Point = 1, Spot = 2 };

/// Directional and spot lights shine along the entity's local -Z axis; intensity in lux-like units.
struct LightComponent {
    LightType type = LightType::Directional;
    glm::vec3 color{1.0f};
    float intensity = 3.0f;
    float range = 10.0f;
    float spotAngleDeg = 35.0f;  // spot: half-angle of the cone
    float spotSoftness = 0.25f;  // spot: fraction of the cone that fades out at its edge
    /// Spot and point lights: shadows from a tile of the local shadow atlas (16 tiles; a spot
    /// takes one, a point light six; the lights nearest the camera get them first).
    bool castShadows = false;
};

struct CameraComponent {
    float fovDeg = 60.0f;
    float nearPlane = 0.05f;
    bool primary = true;
    bool orthographic = false;
    float orthoSize = 5.0f;   // half-height in world units when orthographic == true
    float farPlane = 1000.0f;
};

/// 2D textured quad sprite rendered in the XY plane (Z controls parallax / depth).
struct SpriteRendererComponent {
    std::string texture;          // project-relative image path; empty = solid colour quad
    std::string normalTexture;    // optional 2D tangent-space normal map for 2D lighting
    float normalStrength = 1.0f;
    bool receiveLight2D = true;   // lit by Light2DComponent when any 2D lights exist in the scene
    glm::vec3 color{1.0f};
    float opacity = 1.0f;
    bool flipX = false;
    bool flipY = false;
    std::int32_t sortingLayer = 0;
    std::int32_t orderInLayer = 0;
    float pixelsPerUnit = 100.0f;
    glm::vec2 size{1.0f, 1.0f};   // world-unit quad size (before Transform.scale)
    glm::vec4 uvRect{0.0f, 0.0f, 1.0f, 1.0f};  // (u0, v0, u1, v1) sub-rect for sprite sheets
    bool visible = true;
};

/// Frame-based 2D sprite-sheet animation driving SpriteRendererComponent::uvRect.
struct SpriteAnimatorComponent {
    std::int32_t columns = 1;
    std::int32_t rows = 1;
    std::int32_t startFrame = 0;
    std::int32_t frameCount = 1;
    float fps = 12.0f;
    bool loop = true;
    bool playing = true;
    std::int32_t currentFrame = 0;
    float elapsed = 0.0f;

    /// Computes the normalized UV rectangle (u0, v0, u1, v1) for `frameIndex`.
    [[nodiscard]] glm::vec4 frameUvRect(std::int32_t frameIndex) const noexcept;
};

/// 2D grid tilemap rendered as batched quads in the XY plane.
/// Tile indices are stored in `tilesCsv` (-1 = empty, 0..N-1 = tile index in tileset grid).
struct TilemapComponent {
    std::string tilesetTexture;
    std::int32_t tileColumns = 4;
    std::int32_t tileRows = 4;
    float cellSize = 1.0f;
    std::int32_t width = 16;
    std::int32_t height = 10;
    std::int32_t sortingLayer = -1;
    std::int32_t orderInLayer = 0;
    glm::vec3 tint{1.0f};
    std::string tilesCsv;
    bool generateColliders = true;
    bool autoTile = false;        // Rule Tiles: 4-bit bitmask (N=1, E=2, S=4, W=8 -> tile 0..15)
    bool castShadows2D = true;    // solid tile outer edges occlude 2D lights

    [[nodiscard]] std::vector<std::int32_t> decodeTiles() const;
    void encodeTiles(const std::vector<std::int32_t>& tiles);
    [[nodiscard]] std::int32_t tileAt(std::int32_t x, std::int32_t y) const;
    void setTile(std::int32_t x, std::int32_t y, std::int32_t tileId);
    /// Computes the 4-bit cardinal neighbour bitmask (N=1, E=2, S=4, W=8) for Rule Tile auto-tiling.
    [[nodiscard]] std::int32_t autoTileMask(std::int32_t x, std::int32_t y) const;
    /// Recomputes every non-empty tile index in the grid using 4-bit Rule Tile auto-tiling (0..15).
    void applyAutoTiling();
};

enum class Light2DType : std::int32_t { Point = 0, Spot = 1, Ambient = 2 };

/// 2D light source illuminating SpriteRendererComponent & TilemapComponent in the XY plane,
/// with optional soft 2D shadows cast by ShadowCaster2DComponent and solid Tilemap tiles.
struct Light2DComponent {
    Light2DType type = Light2DType::Point;
    glm::vec3 color{1.0f, 0.95f, 0.85f};
    float intensity = 1.5f;
    float radius = 6.0f;
    float falloff = 1.5f;
    float innerAngleDeg = 25.0f;
    float outerAngleDeg = 45.0f;
    bool castShadows = true;
    float shadowSoftness = 0.15f;
    float lightZ = 1.5f;          // virtual Z height above XY plane for 2D normal-map shading
};

/// Rectangular 2D shadow occluder in the XY plane casting soft shadows from Light2DComponent.
struct ShadowCaster2DComponent {
    glm::vec2 size{1.0f, 1.0f};
    glm::vec2 offset{0.0f, 0.0f};
    bool selfShadow = false;
};

/// Smooth 2D camera controller: follows a target entity with deadzone, world-bounds confiner,
/// and Luau-triggerable screen shake.
struct Camera2DFollowComponent {
    std::string targetName;
    float smoothSpeed = 8.0f;
    glm::vec2 offset{0.0f, 0.0f};
    glm::vec2 deadzone{0.5f, 0.35f};
    bool useConfiner = false;
    glm::vec2 boundsMin{-20.0f, -10.0f};
    glm::vec2 boundsMax{20.0f, 10.0f};
    float shakeIntensity = 0.0f;
    float shakeDuration = 0.0f;
    float shakeFrequency = 25.0f;
    float shakeElapsed = 0.0f;         // runtime state
    glm::vec2 lastShakeOffset{0.0f};   // runtime state (subtracted before next step so shake never drifts)
};

/// 2D parallax background layer attached alongside SpriteRendererComponent.
/// Moves at a fraction of camera XY motion and optionally tiles infinitely around the camera.
struct Parallax2DComponent {
    glm::vec2 factor{0.5f, 0.2f};       // 0 = locked to camera, 1 = world-static
    glm::vec2 scrollSpeed{0.0f, 0.0f};  // constant drift (units/sec), e.g. drifting clouds
    bool repeatX = false;
    bool repeatY = false;
    float tileWidth = 10.0f;
    float tileHeight = 10.0f;
};

/// A walking character (Jolt CharacterVirtual): an upright capsule standing on the entity's
/// origin that slides along walls, climbs steps and slopes, falls with gravity and pushes
/// dynamic bodies. Scripts steer it with move() and jump(); the physics writes its position.
struct CharacterControllerComponent {
    float height = 1.8f;        // total height (m)
    float radius = 0.3f;
    float maxSlopeDeg = 50.0f;  // steeper ground is a wall
    float stepHeight = 0.35f;   // steps up to this height are climbed
    float gravityFactor = 1.0f;
};

enum class ParticleShape : std::int32_t { Point = 0, Sphere = 1, Box = 2 };
enum class ParticleBlend : std::int32_t { Alpha = 0, Additive = 1 };

/// Emits camera-facing particles (smoke, sparks, fire, dust). They leave along the entity's
/// local +Y axis within a cone, fall with gravity, slow with drag, and fade from the start to
/// the end size and colour over their life. Simulated in play mode and previewed in the editor.
struct ParticleEmitterComponent {
    bool playing = true;          // emitting continuously at `rate`
    float rate = 20.0f;           // particles per second
    std::int32_t burst = 0;       // particles emitted at once when it starts
    std::int32_t maxParticles = 500;
    float lifetime = 2.0f;        // seconds
    float lifetimeVariation = 0.3f;  // +- fraction
    float speed = 2.0f;           // m/s at emission
    float speedVariation = 0.3f;
    float spreadDeg = 25.0f;      // half-angle of the emission cone around +Y
    ParticleShape shape = ParticleShape::Point;
    float shapeSize = 0.2f;       // sphere radius / box half-size
    float gravity = 0.0f;         // multiples of 9.81 m/s^2 downwards (negative: rise)
    float drag = 0.0f;            // per second
    float startSize = 0.25f;      // metres
    float endSize = 0.6f;
    glm::vec3 startColor{1.0f};
    glm::vec3 endColor{1.0f};
    float startAlpha = 1.0f;
    float endAlpha = 0.0f;
    float intensity = 1.0f;       // brightness (> 1 glows with bloom)
    ParticleBlend blend = ParticleBlend::Alpha;
    bool worldSpace = true;       // false: particles move with the entity
    bool gpuSimulation = false;   // true: compute shader simulation, depth collision & GPU sort
    bool depthCollision = true;   // GPU particles bounce off scene depth buffer geometry
    float bounce = 0.45f;         // restitution on depth collision (0 = stick, 1 = elastic)
    bool sortBackToFront = true;  // GPU bitonic depth sort for alpha-blended particles
};

/// Projects a PBR decal (albedo, normal map, roughness, metallic) down the entity's local -Y axis
/// onto scene geometry inside its box (the entity's unit cube, sized by its scale), with smooth
/// 3D edge fade, receiver normal-angle fade, and sort ordering: bullet holes, cracks, oil, graffiti.
struct DecalComponent {
    std::string texture;          // project-relative albedo image; empty = tinted procedural mask
    std::string normalTexture;    // optional project-relative normal map for 3D relief
    glm::vec3 color{0.25f};
    float opacity = 1.0f;
    float roughness = 0.45f;
    float metallic = 0.0f;
    float normalStrength = 1.0f;
    float edgeFade = 0.15f;       // smooth fade near box edges [0..0.5]
    float angleFade = 0.30f;      // fade threshold on surfaces perpendicular to projection axis
    std::int32_t sortOrder = 0;   // lower renders first, higher renders on top
};

/// Ground from a heightmap (a grayscale image, white = `height`) or generated hills, centred on
/// the entity. Solid in play mode and walkable for navigation. Grass on flat ground blends into
/// rock on slopes.
struct TerrainComponent {
    float size = 200.0f;          // metres per side
    float height = 25.0f;         // metres from black to white
    int resolution = 129;         // vertices per side
    std::string heightmap;        // project-relative image; empty = generated hills
    int seed = 1;
    float hillSize = 60.0f;       // metres across a typical hill (generated)
    glm::vec3 grassColor{0.28f, 0.42f, 0.16f};
    glm::vec3 rockColor{0.40f, 0.38f, 0.35f};
    glm::vec3 sandColor{0.76f, 0.68f, 0.46f};
    glm::vec3 snowColor{0.92f, 0.94f, 0.97f};
    std::string splatmap;         // project-relative RGBA PNG (R=grass, G=rock, B=sand, A=snow)
    std::string texture;          // tiling ground texture, multiplied (optional)
    float textureTiling = 4.0f;   // metres per repeat
};

/// A water surface at the entity's height: waves, a colour that deepens with depth, reflections
/// of the sky and the sun. Dynamic bodies in it float (Buoyancy > 0).
struct WaterComponent {
    float width = 100.0f;   // X, metres
    float length = 100.0f;  // Z, metres
    glm::vec3 shallowColor{0.10f, 0.42f, 0.45f};
    glm::vec3 deepColor{0.01f, 0.08f, 0.14f};
    float clarity = 3.0f;      // metres one sees down
    float waveHeight = 0.2f;
    float waveLength = 8.0f;
    float waveSpeed = 1.0f;
    float buoyancy = 1.2f;     // 1 = floats level with the surface when as dense as water
};

/// Reflections of the surroundings captured at the entity's position, for glossy surfaces inside
/// its box (rooms, corridors, caves) instead of the sky. Baked in the editor (Lighting > Bake
/// Reflection Probes): six views of the scene, prefiltered like the sky texture.
struct ReflectionProbeComponent {
    glm::vec3 size{10.0f, 4.0f, 10.0f};  // box of influence, metres, centred on the entity (not rotated)
    float blendDistance = 1.0f;          // fades out over this distance beyond the box
    /// Reflections are corrected for the box (parallax): right for room-shaped boxes that
    /// match the walls; off for open areas.
    bool boxProjection = true;
    float intensity = 1.0f;
    int resolution = 128;                // pixels per cube face when baked
    std::string baked;                   // the baked environment (.hdr, project-relative); set by baking
};

/// Indirect light for everything inside its box: light bounced off walls and floors and the sky
/// seen through openings, from a grid of probes baked in the editor (Lighting > Bake Light
/// Probes). Replaces the sky's ambient light there; objects moving through it are lit by it too.
struct LightProbeVolumeComponent {
    glm::vec3 size{20.0f, 8.0f, 20.0f};  // box, metres, centred on the entity (not rotated)
    float spacing = 2.0f;                // metres between probes (fewer when there would be too many)
    float blendDistance = 1.0f;          // fades out over this distance beyond the box
    float intensity = 1.0f;
    int bounces = 2;                     // 1 = light bounced once; each more bakes the volume again
    std::string baked;                   // the baked probes (.lpv, project-relative); set by baking
};

/// Scatters copies of a mesh around the entity (grass, bushes, rocks, trees), on the terrain
/// below when there is one. Drawn with GPU instancing: thousands of copies stay cheap.
struct FoliageComponent {
    MeshPrimitive mesh = MeshPrimitive::Cube;
    std::string meshAsset;  // overrides `mesh`
    std::string material;   // .lmat; empty = Color
    glm::vec3 color{0.25f, 0.45f, 0.18f};
    int count = 500;
    float radius = 20.0f;   // scattered within this distance (a square) of the entity
    int seed = 1;
    float minScale = 0.7f;
    float maxScale = 1.3f;
    bool randomRotation = true;
    bool onTerrain = true;  // snap to a Terrain below
    float maxSlope = 35.0f; // degrees; steeper ground stays bare (on a terrain)
    std::string paintedFile; // project-relative .lfoliage JSON file with brush-painted copies
};

/// Plays a timeline (.ltimeline: a cutscene or scripted sequence) moving and showing entities,
/// starting animations and sounds and sending events to scripts.
struct TimelineComponent {
    std::string timeline;  // project-relative .ltimeline
    bool playOnStart = true;
    bool loop = false;
    float speed = 1.0f;
};

/// Places a saved UI document (.lui) directly in the scene so it displays automatically in Play mode.
struct UiScreenComponent {
    std::string document;     // project-relative .lui path, e.g. Content/UI/Hud.lui
    bool showOnStart = true;  // open automatically when Play starts
};

/// Run-time state of an emitter (not saved): the live particles.
struct ParticleStateComponent {
    struct Particle {
        glm::vec3 position;  // world (or emitter-local when not worldSpace)
        glm::vec3 velocity;
        float age;
        float life;
    };
    std::vector<Particle> particles;
    float pending = 0.0f;     // fractional particles owed by the rate
    std::uint32_t rng = 0x9e3779b9u;
    bool started = false;     // burst done
    std::int32_t requested = 0;  // extra particles asked for (scripts)
};

enum class JointType : std::int32_t { Fixed = 0, Hinge = 1, Ball = 2, Slider = 3, Distance = 4 };

/// Ties this entity's rigid body to another entity's (by name) or to the world: doors (hinge),
/// chains and pendulums (ball), drawers and pistons (slider), ropes and springs (distance),
/// welded parts (fixed). Needs a Collider and a Rigid Body on this entity.
struct JointComponent {
    JointType type = JointType::Hinge;
    std::string connectedTo;          // entity name; empty = fixed to the world
    glm::vec3 anchor{0.0f};           // pivot in this entity's local space
    glm::vec3 axis{0.0f, 1.0f, 0.0f}; // hinge / slider axis in local space
    bool limits = false;
    float minLimit = -45.0f;          // hinge: degrees, slider: metres
    float maxLimit = 45.0f;
    float minDistance = 0.0f;         // distance joint
    float maxDistance = 1.0f;
    float spring = 0.0f;              // distance limits: frequency in Hz (0 = rigid)
    float motorSpeed = 0.0f;          // hinge: degrees/s, slider: m/s
    float motorForce = 0.0f;          // torque (N m) / force (N); 0 = no motor
};

/// Turns an imported, skinned model into a ragdoll: every bone of its skeleton becomes a body
/// (a capsule to its child bones) linked to its parent by a swing-twist joint. Off until
/// activated (here or by a script: setRagdoll(true)); the animation stops when it activates.
struct RagdollComponent {
    bool active = false;
    float mass = 70.0f;  // kg, shared by the bones
};

/// A car on its rigid body: four wheels at the corners of its box collider with suspension, an
/// engine, gears and steering. Scripts drive it with drive(throttle, steering, brake). Child
/// entities named "Wheel FL", "Wheel FR", "Wheel RL", "Wheel RR" follow the wheels.
struct VehicleComponent {
    float wheelRadius = 0.35f;
    float wheelWidth = 0.25f;
    float suspensionLength = 0.3f;
    float engineTorque = 500.0f;  // N m
    float maxSteerDeg = 30.0f;
};

/// An agent that walks on the scene's navigation mesh (built from the static colliders): scripts
/// send it somewhere with moveTo() and it finds the way around obstacles and other agents. With
/// a Character Controller it walks through the physics; without, it is moved directly.
struct NavAgentComponent {
    float speed = 3.5f;          // m/s
    float acceleration = 10.0f;  // m/s^2
    float radius = 0.4f;         // keeps this far from walls and other agents
    float height = 1.8f;
};

/// Moves the entity back and forth: position = start + offset * sin(2 pi t / period), while the
/// simulation runs. With a kinematic Rigid Body and a Collider it is a moving platform that
/// carries characters standing on it.
struct OscillatorComponent {
    glm::vec3 offset{0.0f, 2.0f, 0.0f};  // furthest displacement from the start (m)
    float period = 4.0f;                 // seconds per full cycle
    float phase = 0.0f;                  // 0..1, where in the cycle it starts
};

/// Runs a Luau script (Scripts/Player.luau / .lua) or Visual Script (Content/Logic.lgraph) while the simulation runs.
struct ScriptComponent {
    std::string behaviour;     // project-relative path to a .pluto, .lua, or .lgraph file
    std::string parameters;    // "speed=4, jump=6": numbers the behaviour reads with param()
    std::string exportedJson;  // JSON object of typed --@export field overrides
    bool enabled = true;
};

/// Shares the entity between the players of a network game (runtime/net/NetSession.hpp): its
/// transform goes from whoever has authority over it (the host, or the client that owns it) to
/// everyone else, smoothed on arrival; behaviours call RPCs on it and share values through it.
/// Children may carry their own.
struct NetworkIdentityComponent {
    bool syncTransform = true;
    bool interpolate = true;  // smooth (a little behind) or jump to every update
};

/// Plays a sound file (project-relative WAV, FLAC or MP3) while the simulation runs, in 3D at the
/// entity (spatial) or flat. Scripts start and stop it with playSound() / stopSound().
/// Mixer groups every sound plays through (all of them below Master).
enum class AudioBus : int { Music = 0, Sfx, Ui, Voice, Ambience };

struct AudioSourceComponent {
    std::string clip;
    float volume = 1.0f;
    float pitch = 1.0f;
    bool loop = false;
    bool playOnStart = true;
    bool spatial = true;
    float minDistance = 1.0f;   // full volume up to here (metres)
    float maxDistance = 50.0f;  // no further attenuation beyond
    AudioBus bus = AudioBus::Sfx;  // mixer group; scripts set each bus's volume
    bool stream = false;           // true: stream directly from disk (music tracks)
};

/// Plays a glTF model's animation clip on the entities instantiated from that model (the
/// entity carrying this is the model's root; its descendants carry ModelNodeComponent).
struct AnimatorComponent {
    std::string model;         // project-relative .glb/.gltf the clips come from
    std::string clip;          // clip name; empty = the model's first clip
    float speed = 1.0f;
    bool loop = true;
    bool playOnStart = true;
    std::string controller;    // optional project-relative .lanim state machine that picks the clip
};

/// The mesh on this entity is deformed by a skin of its model: the joints are the entities
/// mirroring the skin's joint nodes (ModelNodeComponent) under the same model root.
struct SkinComponent {
    int skin = -1;  // index into the model's skins (the model is the one of MeshRenderer::meshAsset)
};

/// Blend shape weights of the entity's mesh (glTF morph targets), one per target; the animator
/// writes them, scripts may too. Set by instantiateModel for meshes that have targets.
struct MorphWeightsComponent {
    std::vector<float> weights;
};

/// Which node of the source model an entity mirrors (set by instantiateModel; used by animation).
struct ModelNodeComponent {
    int node = -1;
};

/// Built-in gameplay behaviour: spins the entity while the simulation runs.
struct RotatorComponent {
    glm::vec3 axis{0.0f, 1.0f, 0.0f};
    float speedDeg = 45.0f;
};

/// Marks an entity as an instance of a `.lprefab` asset, enabling nested prefabs and overrides.
struct PrefabInstanceComponent {
    std::string sourcePath;  // project-relative path to the source .lprefab
    bool unpack = false;     // if true, save inline instead of as a nested prefabRef
};

enum class BodyMotion : std::int32_t { Static = 0, Kinematic = 1, Dynamic = 2 };

/// Simulated body. Without a RigidBody, an entity with a Collider is a static obstacle.
/// Kinematic bodies follow the entity transform (e.g. animated by a Rotator) and push dynamic ones.
struct RigidBodyComponent {
    BodyMotion motion = BodyMotion::Dynamic;
    float mass = 1.0f;  // kg; inertia is derived from the collider shape
    float friction = 0.5f;
    float restitution = 0.1f;
    float linearDamping = 0.05f;
    float angularDamping = 0.05f;
    float gravityFactor = 1.0f;
};

enum class ColliderShape : std::int32_t { Box = 0, Sphere = 1, Capsule = 2 };

/// Collision shape in the entity's local space; the entity's world scale is applied.
struct ColliderComponent {
    ColliderShape shape = ColliderShape::Box;
    glm::vec3 size{1.0f};    // box full extents
    float radius = 0.5f;     // sphere / capsule
    float height = 1.0f;     // capsule cylinder part (total = height + 2 * radius)
    glm::vec3 offset{0.0f};  // local-space centre offset
    /// A trigger does not block anything; touching it is reported to scripts (onCollision).
    bool isTrigger = false;
    bool enabled = true;
};

/// 2D rigid body simulated in the XY plane (Z position and X/Y rotations locked).
struct RigidBody2DComponent {
    BodyMotion motion = BodyMotion::Dynamic;
    float mass = 1.0f;
    float friction = 0.4f;
    float restitution = 0.0f;
    float linearDamping = 0.05f;
    float angularDamping = 0.1f;
    float gravityScale = 1.0f;   // 0 for top-down 2D games, 1 for platformers
    bool fixedRotation = true;   // locks Z rotation (typical for 2D characters)
};

/// 2D axis-aligned box collider in the entity's local XY plane.
struct BoxCollider2DComponent {
    glm::vec2 size{1.0f, 1.0f};
    glm::vec2 offset{0.0f, 0.0f};
    bool isTrigger = false;
    bool enabled = true;
};

/// 2D circle collider in the entity's local XY plane.
struct CircleCollider2DComponent {
    float radius = 0.5f;
    glm::vec2 offset{0.0f, 0.0f};
    bool isTrigger = false;
    bool enabled = true;
};

/// Scene-wide settings stored alongside entities.
struct EnvironmentSettings {
    glm::vec3 skyZenithColor{0.07f, 0.20f, 0.56f};
    glm::vec3 skyHorizonColor{0.56f, 0.67f, 0.82f};
    glm::vec3 groundColor{0.16f, 0.14f, 0.12f};
    float ambientIntensity = 0.5f;
    float exposure = 0.9f;
    /// Automatic exposure: the camera adapts to how bright the view is (like an eye), and
    /// `exposure` becomes a compensation on top (1 = middle grey).
    bool autoExposure = false;
    float autoExposureMin = 0.05f;   // the darkest it may go (exposure multiplier)
    float autoExposureMax = 20.0f;   // the brightest
    float adaptationSpeed = 1.5f;    // per second
    float fogDensity = 0.008f;        // extinction per metre at height 0
    float fogHeightFalloff = 0.12f;   // fog thins out with altitude
    /// Volumetric fog: lit by the sun (with its shadows, so light shafts appear by themselves)
    /// and by point and spot lights, out to volumetricFogDistance; the simple fog beyond.
    bool volumetricFog = false;
    glm::vec3 fogColor{1.0f};         // how much light the fog scatters (its albedo)
    float fogAnisotropy = 0.6f;       // 0 = scatters evenly, towards 1 = bright looking towards the light
    float volumetricFogDistance = 80.0f;
    /// Clouds: a layer ray-marched in the sky (0 coverage = none).
    float cloudCoverage = 0.0f;       // 0..1
    float cloudHeight = 1500.0f;      // metres, bottom of the layer
    float cloudThickness = 800.0f;
    float cloudDensity = 1.0f;
    float cloudWindSpeed = 10.0f;     // metres per second, along +X
    float bloomIntensity = 0.05f;     // fraction of the blurred image mixed back in
    float vignette = 0.35f;
    // Image-based lighting: an equirectangular .hdr replaces the procedural sky and lights the
    // scene (reflections and ambient). Empty = procedural sky.
    std::string skyTexture;
    float skyIntensity = 1.0f;
    float skyRotationDeg = 0.0f;  // turns the environment around the vertical axis
    // Colour grading, after tone mapping.
    float contrast = 1.0f;
    float saturation = 1.0f;
    float temperature = 0.0f;  // -1 cool .. 1 warm
    float tint = 0.0f;         // -1 green .. 1 magenta
    // Depth of field: sharp around the focus distance, blurred beyond the focus range.
    float dofBlur = 0.0f;           // largest blur radius in pixels (0 = off)
    float focusDistance = 10.0f;    // metres from the camera
    float focusRange = 6.0f;        // metres around it that stay sharp
    /// Motion blur: the share of a frame the shutter stays open (0 = off, 0.5 = a film camera's
    /// 180 degrees). Blurs along each pixel's motion, at most motionBlurMax pixels.
    float motionBlur = 0.0f;
    float motionBlurMax = 32.0f;
    /// Light shafts from the sun through gaps in the scene (0 = off).
    float sunShafts = 0.0f;
    /// Sun shadows from a virtual shadow map: sharp up close, cached between frames. Off = the
    /// classic four cascades.
    bool virtualShadowMaps = true;
    // Cinematic lens optics & dynamic weather (0.2.5).
    float chromaticAberration = 0.0f;  // 0..0.02 radial RGB edge split
    float lensFlare = 0.0f;            // 0..2 anamorphic horizontal glare + ghosting
    float filmGrain = 0.0f;            // 0..0.2 temporal organic film grain
    float rainWetness = 0.0f;          // 0..1 dynamic wet surfaces & puddle ripples
    bool dynamicTimeOfDay = false;     // drives sun arc, twilight/night sky & ambient automatically
    float timeOfDayHours = 12.0f;      // 0..24 hours (6 = sunrise, 12 = noon, 18 = sunset, 0 = midnight)
    float daySpeedHoursPerMin = 1.0f;  // simulated hours per real-time minute in Play Mode
};

/// Local or global post-processing override volume: blends smoothly into EnvironmentSettings
/// when the camera enters its box + blendDistance.
struct PostProcessVolumeComponent {
    glm::vec3 halfExtents{5.0f};
    float blendDistance = 2.0f;
    std::int32_t priority = 0;
    bool isGlobal = false;
    float exposure = 0.9f;
    float bloomIntensity = 0.05f;
    float vignette = 0.35f;
    float contrast = 1.0f;
    float saturation = 1.0f;
    float temperature = 0.0f;
    float tint = 0.0f;
    float chromaticAberration = 0.0f;
    float lensFlare = 0.0f;
    float filmGrain = 0.0f;
    float fogDensity = 0.008f;
    glm::vec3 fogColor{1.0f};
    float rainWetness = 0.0f;
};

/// Destructible mesh that shatters into physics-enabled shards when fractured or hit above threshold.
struct FractureComponent {
    bool fractured = false;
    std::int32_t pieceCount = 8;
    float impulseThreshold = 6.0f;
    float scatterImpulse = 3.5f;
    float pieceLifetime = 10.0f;
};

/// Real-time Verlet cloth simulation grid (flags, capes, curtains).
struct ClothComponent {
    std::int32_t width = 8;
    std::int32_t height = 8;
    float spacing = 0.25f;
    float stiffness = 0.85f;
    float damping = 0.98f;
    glm::vec3 wind{1.5f, 0.0f, 0.5f};
    bool pinTopRow = true;
};

/// Acoustic reverb preset for 3D audio zones.
enum class ReverbPreset : std::int32_t { Room = 0, Hall = 1, Cave = 2, Outdoor = 3 };

/// Spatial 3D audio reverb & occlusion zone.
struct ReverbZoneComponent {
    glm::vec3 halfExtents{8.0f};
    ReverbPreset preset = ReverbPreset::Room;
    float decaySeconds = 1.4f;
    float wetMix = 0.35f;
    float occlusionStrength = 0.5f;
};

/// Dynamic navigation obstacle that carves walkable space and optionally blocks AI line-of-sight.
struct NavObstacleComponent {
    glm::vec3 halfExtents{1.0f};
    bool carve = true;
    bool blocksSight = true;
};

} // namespace lumora
