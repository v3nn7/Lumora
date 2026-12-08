// Lumora gameplay scripting API.
//
// Write behaviours in your project's Scripts/ folder:
//
//     #include <lumora/Script.hpp>
//     using namespace lumora::script;
//
//     class Bobber : public Behaviour {
//     public:
//         void start() override { base_ = position(); }
//         void update(float dt) override {
//             elapsed_ += dt;
//             setPosition(base_ + Vec3{0.0f, std::sin(elapsed_ * 2.0f) * 0.5f, 0.0f});
//         }
//     private:
//         Vec3 base_;
//         float elapsed_ = 0.0f;
//     };
//     LUMORA_BEHAVIOUR(Bobber);
//
// Behaviours can also drive physics (addForce, addImpulse, setVelocity, raycast), react to
// collisions (onCollision), clone and destroy entities, read the keyboard and mouse, and read
// numbers from the Script component's Parameters field (param("speed", 4.0f)).
//
// then add a Script component with Behaviour "Bobber" to an entity and press Play. The editor
// compiles Scripts/*.cpp into a shared library and reloads it whenever a file changes, also
// during play (behaviours are then created again and start() runs again).
//
// The engine and the game library talk through a C function table (EngineApi) and a few
// exported C functions, so the library may be built by another compiler than the editor.
// Exceptions thrown by a behaviour are caught and reported; the behaviour is then disabled.
#pragma once

#include <algorithm>
#include <functional>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#define LUMORA_SCRIPT_ABI 6u

namespace lumora::script {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    friend Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    friend Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    friend Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
    friend Vec3 operator*(float s, Vec3 a) { return a * s; }
    Vec3& operator+=(Vec3 b) { return *this = *this + b; }
    [[nodiscard]] float length() const { return std::sqrt(x * x + y * y + z * z); }
};

/// Keys the simulation sees (the same set the editor viewport tracks).
enum class Key : int {
    W, A, S, D, Q, E, F,
    Up, Down, Left, Right,
    Space, LeftShift, LeftCtrl, LeftAlt, Escape,
    Enter, Tab, Backspace,
    B, C, G, H, I, J, K, L, M, N, O, P, R, T, U, V, X, Y, Z,
    Num0, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9,
};

using Entity = std::uint64_t;
inline constexpr Entity kNoEntity = ~Entity{0};

enum class MouseButton : int { Left, Right, Middle };

/// Xbox layout (other controllers report the same positions).
enum class GamepadButton : int {
    A, B, X, Y, LeftBumper, RightBumper, Back, Start, Guide, LeftStick, RightStick,
    DPadUp, DPadDown, DPadLeft, DPadRight,
};
/// Sticks -1..1 (x right, y down), triggers 0..1.
enum class GamepadAxis : int { LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger };

/// Network games (Behaviour::hostGame / joinGame).
enum class NetworkState : int { Offline, Joining, Host, Client };
/// Who runs an RPC.
enum class RpcTarget : int {
    Host,    // the host
    All,     // every player, the caller too
    Others,  // every player but the caller
    Owner,   // whoever owns the entity (the host when nobody does)
};

/// Result of Behaviour::raycast.
struct RayHit {
    Entity entity = ~Entity{0};
    Vec3 point;
    Vec3 normal;
    float distance = 0.0f;
};

/// Services of the engine, as plain C function pointers (stable for one LUMORA_SCRIPT_ABI).
struct EngineApi {
    std::uint32_t abi;
    void* context;
    void (*log)(void* context, int level, const char* message);  // level 0 info, 1 warning, 2 error
    Entity (*find)(void* context, const char* name);              // kNoEntity if none
    const char* (*name)(void* context, Entity entity);            // valid until the next call
    // which: 0 position (m), 1 rotation (Euler degrees), 2 scale. Return 0 if the entity is gone.
    int (*getTransform)(void* context, Entity entity, int which, float* xyz);
    int (*setTransform)(void* context, Entity entity, int which, const float* xyz);
    int (*keyDown)(void* context, int key);
    double (*time)(void* context);  // simulated seconds since Play
    // ABI 2: physics, entities, mouse, parameters.
    int (*getVelocity)(void* context, Entity entity, float* xyz);        // 0 if no dynamic body
    int (*setVelocity)(void* context, Entity entity, const float* xyz);
    int (*addForce)(void* context, Entity entity, const float* xyz, int impulse);
    int (*raycast)(void* context, const float* origin, const float* direction, float maxDistance, RayHit* hit);
    Entity (*clone)(void* context, Entity source);  // copy with children and components
    void (*destroy)(void* context, Entity entity);  // removed at the end of the step
    int (*mouseDown)(void* context, int button);
    void (*mouseDelta)(void* context, float* xy);  // pixels moved this frame
    double (*parameter)(void* context, Entity entity, const char* name, double fallback);
    int (*sound)(void* context, Entity entity, int command);  // 0 stop, 1 play, 2 is playing
    Entity (*spawn)(void* context, const char* prefab, const float* position);  // kNoEntity on failure
    int (*animation)(void* context, Entity entity, const char* clip, int command);  // 0 stop, 1 play, 2 playing
    int (*character)(void* context, Entity entity, int command, const float* xyz);  // 0 move, 1 jump, 2 grounded
    void (*drawRect)(void* context, const float* xywh, const float* rgba);
    void (*drawText)(void* context, const char* utf8, const float* xySize, const float* rgba);
    void (*screenSize)(void* context, float* wh);
    int (*findAll)(void* context, const char* name, Entity* out, int capacity);  // returns the total
    // ABI 3
    int (*loadScene)(void* context, const char* path);  // queued for the end of the step; 0 if invalid
    int (*setMaterial)(void* context, Entity entity, const char* path);  // "" = own settings; 0 if no mesh
    int (*setColor)(void* context, Entity entity, const float* rgb);       // Mesh Renderer base colour
    void (*mousePosition)(void* context, float* xy);                        // HUD pixels
    int (*inputEdge)(void* context, int kind, int code);  // this step: 0 mouse pressed, 1 released, 2 key pressed
    // kind 0 button, 1 checkbox, 2 slider (value in/out, range = min, max), 3 panel, 4 label (value = align)
    int (*ui)(void* context, int kind, const char* label, const float* rect, float* value, const float* range);
    void (*uiStyle)(void* context, const float* accentRgb, float fontSize);
    void (*drawTextAligned)(void* context, const char* utf8, const float* xyWidthSize, int align, const float* rgba);
    int (*particles)(void* context, Entity entity, int command, int count);  // 0 stop, 1 play, 2 burst, 3 alive
    void (*debugDraw)(void* context, int kind, const float* a, const float* b, const float* rgba);  // 0 line, 1 box, 2 sphere
    int (*animationBlend)(void* context, Entity entity, const char* clip, float seconds);
    // command: 0 find path (a -> b, points into out, returns the count), 1 move to a, 2 stop, 3 moving?
    int (*navigation)(void* context, Entity entity, int command, const float* a, const float* b, float* out, int capacity);
    // kind: 0 action down, 1 action pressed, 2 axis, 3 gamepad connected, 4 pad button down,
    // 5 pad button pressed, 6 pad axis (code = button or axis, name = action or axis)
    float (*input)(void* context, int kind, int code, const char* name);
    // command: 0 set number, 1 get number, 2 set text, 3 get text (returns length, -1 if none),
    // 4 has, 5 delete, 6 delete all
    int (*save)(void* context, int command, const char* key, const char* text, double number, char* out, int capacity,
                double* outNumber);
    // command: 0 drive (input = throttle, steering, brake, handbrake), 1 speed (out[0], m/s)
    int (*vehicle)(void* context, Entity entity, int command, const float* input, float* out);
    // command: 0 off, 1 on, 2 query (the entity's Ragdoll component)
    int (*ragdoll)(void* context, Entity entity, int command);
    // command: 0 text of `key`, 1 set language (key = code; 1 if it exists), 2 current language,
    // 3 languages (comma-separated). Text goes into out; returns its length (-1: none).
    int (*localize)(void* context, int command, const char* key, char* out, int capacity);
    // command: 0 open the built-in game menu (pause, settings), 1 is it open, 2 open on settings
    int (*gameMenu)(void* context, int command);
    // command: 0 play the entity's Timeline from the start, 1 stop, 2 playing?, 3 time (out[0]),
    // 4 did any timeline pass the event `name` in the latest step
    int (*timeline)(void* context, Entity entity, int command, const char* name, float* out);
    // ABI 4
    // Animator controller (.lanim) parameter: kind 0 float, 1 bool, 2 trigger. 0 if none.
    int (*animatorParameter)(void* context, Entity entity, int kind, const char* name, float value);
    // Name of the controller's current state into out; returns its length (-1: no controller).
    int (*animatorState)(void* context, Entity entity, char* out, int capacity);
    // Mixer bus ("Master", "Music", "SFX", "UI", "Voice"): command 0 set volume (returns it),
    // 1 get volume, 2 mute (value != 0), 3 muted? (1/0)
    float (*audioBus)(void* context, const char* bus, int command, float value);
    // ABI 5
    // A picture on the HUD: a project texture key; rect x, y, w, h; uv u0, v0, u1, v1 (null = all).
    void (*drawImage)(void* context, const char* texture, const float* rect, const float* uv, const float* rgba);
    // Text in a project font (.ttf / .otf key; "" = built-in): box x, y, width, size; align 0-2.
    void (*drawTextFont)(void* context, const char* utf8, const float* xyWidthSize, int align, const float* rgba,
                         const char* font);
    // UI documents (.lui): 0 open path (1 if it could), 1 close path ("" = all), 2 is path open,
    // 3 was widget `name` clicked this step, 4 did it change; on the widget `name`: 5 value into
    // value[0], 6 set value, 7 set text, 8 set visible (value[0] != 0), 9 text into out (returns
    // its length). 0 when there is no such widget.
    int (*uiDocument)(void* context, int command, const char* path, const char* name, float* value, const char* text,
                      char* out, int capacity);
    // ABI 6
    // Network games. command: 0 host (number = port, 0 = 7778; text2 = password), 1 join (text =
    // address, text2 = password), 2 leave, 3 state (NetworkState), 4 this player's id, 5 how
    // many others play, 6 the id of other player `number`, 7 round trip (ms), 8 why the last
    // game ended or did not start (into out; returns its length).
    int (*network)(void* context, int command, const char* text, const char* text2, int number, char* out, int capacity);
    // Calls `name` with `size` bytes of data on the entity's behaviours (kNoEntity: on every
    // behaviour) where `target` (RpcTarget) says; 1 if it goes out.
    int (*rpc)(void* context, Entity entity, const char* name, const char* data, int size, int target);
    // command: 0 owner (-1: not shared), 1 give it to player `value` (hosts), 2 has authority
    // here (1/0), 3 shared over the network (1/0)
    int (*netEntity)(void* context, Entity entity, int command, int value);
    // Values shared with every player (entity kNoEntity: the game's, set by the host): 0 set
    // number, 1 get number (1 if it exists), 2 set text, 3 get text (its length, -1 if none),
    // 4 exists. Setting needs authority over the entity.
    int (*netValue)(void* context, Entity entity, int command, const char* key, const char* text, double number,
                    char* out, int capacity, double* outNumber);
    // ABI 7: 2D sprites & sprite-sheet animation.
    // command: 0 setFrame (a=frame), 1 getFrame, 2 setFlip (a=flipX, b=flipY),
    //          3 playAnim (a=startFrame, b=frameCount, f=fps, flag=loop), 4 stopAnim
    int (*sprite2d)(void* context, Entity entity, int command, int a, int b, float f, int flag);
    // ABI 8: Unity-style Entity Tags ("Untagged", "Player", "Enemy", custom scene tags).
    const char* (*getTag)(void* context, Entity entity);
    int (*setTag)(void* context, Entity entity, const char* tag);
    int (*findByTag)(void* context, const char* tag, Entity* out, int capacity);  // returns total matching count
    // ABI 9: Unity-style Physics Layers (0..31), Collision Matrix, and masked raycasts.
    int (*getLayer)(void* context, Entity entity);
    int (*setLayer)(void* context, Entity entity, int layer);
    int (*findLayer)(void* context, const char* name);
    const char* (*getLayerName)(void* context, int layer);
    int (*getLayersCollide)(void* context, int a, int b);
    void (*setLayersCollide)(void* context, int a, int b, int collide);
    int (*raycastMasked)(void* context, const float origin[3], const float direction[3], float maxDistance,
                         std::uint32_t layerMask, RayHit* out);
    // ABI 10: Dynamic runtime entity creation (`instance.new("Cube" | "Sphere" | "Light" | "Camera" | "Sprite" | "Empty", parent?)`).
    Entity (*createEntity)(void* context, const char* kind, Entity parent);
    // ABI 11: Dynamic runtime vertex/index buffer mesh creation & update.
    int (*setMesh)(void* context, Entity entity, const float* positions, int vertexCount, const float* normals,
                   const float* uvs, const std::uint32_t* indices, int indexCount);
    // ABI 12: GPU instancing, cursor lock/visibility, and entity visibility/enabled state.
    int (*setInstances)(void* context, Entity entity, const float* matrices16, int count, const float* colors3);
    int (*setVisible)(void* context, Entity entity, int visible);  // visible < 0 queries current state
    int (*setEnabled)(void* context, Entity entity, int enabled);  // enabled < 0 queries current state
    int (*cursor)(void* context, int command, int value);          // 0 setLocked, 1 getLocked, 2 setVisible, 3 getVisible
    // ABI 13: Hierarchy, world position, light/camera control, angular physics, overlapSphere, 3D one-shot audio, procedural textures.
    int (*setParent)(void* context, Entity child, Entity parent);  // parent == kNoEntity detaches to root
    Entity (*parentOf)(void* context, Entity entity);
    int (*childrenOf)(void* context, Entity entity, Entity* out, int capacity);  // returns total child count
    int (*worldPosition)(void* context, Entity entity, float* xyz);
    int (*lightControl)(void* context, Entity entity, int command, const float* values);  // 0 color, 1 intensity, 2 range
    int (*cameraControl)(void* context, Entity entity, int command, float value);  // 0 setFov, 1 getFov, 2 setPrimary
    int (*angularMotion)(void* context, Entity entity, int command, float* xyz);  // 0 getAngVel, 1 setAngVel, 2 addTorque, 3 addAngImpulse
    int (*overlapSphere)(void* context, const float origin[3], float radius, std::uint32_t layerMask, Entity* out, int capacity);
    int (*soundControl)(void* context, Entity entity, int command, const char* clip, const float* pos, float value);  // 0 playAt, 1 setVol, 2 setPitch
    int (*setTexture)(void* context, Entity entity, int width, int height, const std::uint8_t* rgba);
};

class Behaviour;

namespace detail {
struct Registration {
    const char* name;
    Behaviour* (*create)();
};
// Defined once per game library (lumora/ScriptModuleMain.hpp), not inline: an inline function's
// static would be a process-wide GNU_UNIQUE symbol shared by every library generation and
// would keep old libraries from unloading.
std::vector<Registration>& registry();
struct Registrar {
    Registrar(const char* name, Behaviour* (*create)()) { registry().push_back({name, create}); }
};
struct Access;
} // namespace detail

/// Base class of gameplay behaviours: one instance per entity with a Script component naming
/// it. start() runs once when play begins (or after a reload), update() every fixed step.
class Behaviour {
public:
    virtual ~Behaviour() = default;
    virtual void start() {}
    virtual void update(float dt) { (void)dt; }
    /// This entity's body started touching another one (needs Collider components).
    virtual void onCollision(Entity other) { (void)other; }
    /// Network games: an RPC called on this entity (or on the whole game) arrived; `sender` is
    /// the player who called it (the host is 0).
    virtual void onRpc(std::string_view name, std::string_view data, int sender) {
        (void)name;
        (void)data;
        (void)sender;
    }
    /// Another player joined or left the game (told on every machine).
    virtual void onPlayerJoined(int player) { (void)player; }
    virtual void onPlayerLeft(int player) { (void)player; }
    /// Clients: the connection to the host is up, or it ended (`reason`).
    virtual void onConnected() {}
    virtual void onDisconnected(std::string_view reason) { (void)reason; }

protected:
    [[nodiscard]] Entity entity() const { return entity_; }
    [[nodiscard]] std::string name() const { return name(entity_); }
    [[nodiscard]] std::string name(Entity e) const {
        const char* n = api_->name(api_->context, e);
        return n != nullptr ? n : std::string();
    }
    [[nodiscard]] Entity find(std::string_view entityName) const {
        return api_->find(api_->context, std::string(entityName).c_str());
    }

    /// Every entity with this name.
    [[nodiscard]] std::vector<Entity> findAll(std::string_view entityName) const {
        const std::string key(entityName);
        std::vector<Entity> out(16);
        int total = api_->findAll(api_->context, key.c_str(), out.data(), static_cast<int>(out.size()));
        if (total > static_cast<int>(out.size())) {
            out.resize(static_cast<std::size_t>(total));
            total = api_->findAll(api_->context, key.c_str(), out.data(), total);
        }
        out.resize(static_cast<std::size_t>(std::min<int>(total, static_cast<int>(out.size()))));
        return out;
    }

    [[nodiscard]] Vec3 position() const { return get(entity_, 0); }
    [[nodiscard]] Vec3 rotation() const { return get(entity_, 1); }
    [[nodiscard]] Vec3 scale() const { return get(entity_, 2); }
    void setPosition(Vec3 v) const { set(entity_, 0, v); }
    void setRotation(Vec3 degrees) const { set(entity_, 1, degrees); }
    void setScale(Vec3 v) const { set(entity_, 2, v); }
    /// Adds to the position / the rotation in degrees (as Lua's moveBy and rotateBy).
    void moveBy(Vec3 v) const { setPosition(position() + v); }
    void rotateBy(Vec3 degrees) const { setRotation(rotation() + degrees); }
    [[nodiscard]] Vec3 positionOf(Entity e) const { return get(e, 0); }
    void setPositionOf(Entity e, Vec3 v) const { set(e, 0, v); }

    // Physics (dynamic Rigid Body + Collider). Forces in newtons, impulses in newton-seconds.
    [[nodiscard]] Vec3 velocity() const {
        float v[3] = {0.0f, 0.0f, 0.0f};
        api_->getVelocity(api_->context, entity_, v);
        return {v[0], v[1], v[2]};
    }
    void setVelocity(Vec3 v) const {
        const float xyz[3] = {v.x, v.y, v.z};
        api_->setVelocity(api_->context, entity_, xyz);
    }
    void addForce(Vec3 f) const { push(f, 0); }
    void addImpulse(Vec3 i) const { push(i, 1); }
    /// Closest collider along a ray; false if nothing within maxDistance.
    bool raycast(Vec3 origin, Vec3 direction, float maxDistance, RayHit& hit) const {
        const float o[3] = {origin.x, origin.y, origin.z};
        const float d[3] = {direction.x, direction.y, direction.z};
        return api_->raycast(api_->context, o, d, maxDistance, &hit) != 0;
    }

    // Character Controller component: walking, jumping, standing on things.
    /// Walking velocity (m/s, world space; only x and z count - gravity and jumps own y).
    void move(Vec3 velocity) const {
        const float xyz[3] = {velocity.x, velocity.y, velocity.z};
        api_->character(api_->context, entity_, 0, xyz);
    }
    /// Jumps with this upward speed (m/s); false if not standing on the ground.
    bool jump(float speed) const {
        const float xyz[3] = {speed, 0.0f, 0.0f};
        return api_->character(api_->context, entity_, 1, xyz) != 0;
    }
    [[nodiscard]] bool grounded() const { return api_->character(api_->context, entity_, 2, nullptr) != 0; }

    // HUD: 2D drawing on top of the game, in pixels from the top-left corner. Draw it again
    // in every update(); it is cleared before each step. Colours are sRGB, alpha 0..1.
    void drawRect(float x, float y, float w, float h, Vec3 color, float alpha = 1.0f) const {
        const float r[4] = {x, y, w, h};
        const float c[4] = {color.x, color.y, color.z, alpha};
        api_->drawRect(api_->context, r, c);
    }
    void drawText(std::string_view text, float x, float y, float size = 24.0f, Vec3 color = Vec3{1, 1, 1},
                  float alpha = 1.0f) const {
        const float p[3] = {x, y, size};
        const float c[4] = {color.x, color.y, color.z, alpha};
        api_->drawText(api_->context, std::string(text).c_str(), p, c);
    }
    /// A picture (a texture of the project, e.g. "Content/UI/Heart.png") tinted by colour.
    void drawImage(std::string_view texture, float x, float y, float w, float h, Vec3 color = Vec3{1, 1, 1},
                   float alpha = 1.0f) const {
        const float r[4] = {x, y, w, h};
        const float c[4] = {color.x, color.y, color.z, alpha};
        api_->drawImage(api_->context, std::string(texture).c_str(), r, nullptr, c);
    }
    /// Text in a font of the project ("Content/Fonts/Title.ttf"); glyphs it lacks come from the
    /// built-in font.
    void drawTextFont(std::string_view text, std::string_view font, float x, float y, float size = 24.0f,
                      Vec3 color = Vec3{1, 1, 1}, float alpha = 1.0f) const {
        const float box[4] = {x, y, 0.0f, size};
        const float c[4] = {color.x, color.y, color.z, alpha};
        api_->drawTextFont(api_->context, std::string(text).c_str(), box, 0, c, std::string(font).c_str());
    }
    // UI documents (.lui, made in the editor's UI Editor): open one, then ask for its widgets
    // by name. Values and texts stay until changed.
    bool openUi(std::string_view path) const { return ui(0, path, {}) != 0; }
    void closeUi(std::string_view path = {}) const { ui(1, path, {}); }
    [[nodiscard]] bool uiOpen(std::string_view path) const { return ui(2, path, {}) != 0; }
    /// The button (or checkbox) was clicked this step.
    [[nodiscard]] bool uiClicked(std::string_view name) const { return ui(3, {}, name) != 0; }
    /// The checkbox or slider changed this step.
    [[nodiscard]] bool uiChanged(std::string_view name) const { return ui(4, {}, name) != 0; }
    [[nodiscard]] float uiValue(std::string_view name) const {
        float v = 0.0f;
        ui(5, {}, name, &v);
        return v;
    }
    void setUiValue(std::string_view name, float value) const { ui(6, {}, name, &value); }
    void setUiText(std::string_view name, std::string_view text) const { ui(7, {}, name, nullptr, text); }
    void setUiVisible(std::string_view name, bool visible) const {
        float v = visible ? 1.0f : 0.0f;
        ui(8, {}, name, &v);
    }
    [[nodiscard]] std::string uiText(std::string_view name) const {
        const std::string n(name);
        const int length = api_->uiDocument(api_->context, 9, "", n.c_str(), nullptr, nullptr, nullptr, 0);
        if (length <= 0) return {};
        std::string out(static_cast<std::size_t>(length) + 1, '\0');
        api_->uiDocument(api_->context, 9, "", n.c_str(), nullptr, nullptr, out.data(), length + 1);
        out.resize(static_cast<std::size_t>(length));
        return out;
    }
    /// Text aligned in a box: centred (align 1) or right-aligned (align 2) within [x, x + width].
    void drawTextCentered(std::string_view text, float centerX, float y, float size = 24.0f, Vec3 color = Vec3{1, 1, 1},
                          float alpha = 1.0f) const {
        drawAligned(text, centerX, y, 0.0f, size, 1, color, alpha);
    }
    void drawTextRight(std::string_view text, float rightX, float y, float size = 24.0f, Vec3 color = Vec3{1, 1, 1},
                       float alpha = 1.0f) const {
        drawAligned(text, rightX, y, 0.0f, size, 2, color, alpha);
    }

    // Game UI: menus and settings. Call the widgets every update() you want them shown; each
    // draws itself and says whether it was used. Pixels from the top-left, like the HUD.
    /// True when clicked.
    bool button(std::string_view text, float x, float y, float w, float h) const {
        const float r[4] = {x, y, w, h};
        return api_->ui(api_->context, 0, std::string(text).c_str(), r, nullptr, nullptr) != 0;
    }
    /// Flips `value` when clicked; true then.
    bool checkbox(std::string_view text, bool& value, float x, float y, float w = 260.0f, float h = 40.0f) const {
        const float r[4] = {x, y, w, h};
        float v = value ? 1.0f : 0.0f;
        const bool clicked = api_->ui(api_->context, 1, std::string(text).c_str(), r, &v, nullptr) != 0;
        if (clicked) value = !value;
        return clicked;
    }
    /// Drag to change `value` within [min, max]; true while it changes.
    bool slider(std::string_view text, float& value, float min, float max, float x, float y, float w = 320.0f,
                float h = 40.0f) const {
        const float r[4] = {x, y, w, h};
        const float range[2] = {min, max};
        return api_->ui(api_->context, 2, std::string(text).c_str(), r, &value, range) != 0;
    }
    /// A dark background behind a menu.
    void panel(float x, float y, float w, float h) const {
        const float r[4] = {x, y, w, h};
        api_->ui(api_->context, 3, "", r, nullptr, nullptr);
    }
    /// Accent colour of buttons, checkboxes and sliders, and their text size.
    void uiStyle(Vec3 accent, float fontSize = 22.0f) const {
        const float c[3] = {accent.x, accent.y, accent.z};
        api_->uiStyle(api_->context, c, fontSize);
    }
    /// Mouse position in HUD pixels (x, y).
    [[nodiscard]] Vec3 mousePosition() const {
        float xy[2] = {0.0f, 0.0f};
        api_->mousePosition(api_->context, xy);
        return {xy[0], xy[1], 0.0f};
    }
    /// Went down / came up since the previous step (once per click).
    [[nodiscard]] bool mousePressed(MouseButton button) const {
        return api_->inputEdge(api_->context, 0, static_cast<int>(button)) != 0;
    }
    [[nodiscard]] bool mouseReleased(MouseButton button) const {
        return api_->inputEdge(api_->context, 1, static_cast<int>(button)) != 0;
    }
    /// Pressed since the previous step (once per press, unlike keyDown).
    [[nodiscard]] bool keyPressed(Key key) const { return api_->inputEdge(api_->context, 2, static_cast<int>(key)) != 0; }

    /// Size of the game's view in pixels (x = width, y = height).
    [[nodiscard]] Vec3 screenSize() const {
        float wh[2] = {0.0f, 0.0f};
        api_->screenSize(api_->context, wh);
        return {wh[0], wh[1], 0.0f};
    }

    // Entities
    /// Copies an entity (with its children and components, including scripts) into the scene.
    [[nodiscard]] Entity clone(Entity source) const { return api_->clone(api_->context, source); }
    /// Adds a copy of a prefab (project-relative .lprefab) at a position; its scripts start at
    /// the end of this step. kNoEntity if the prefab cannot be loaded.
    Entity spawn(std::string_view prefab, Vec3 position) const {
        const float xyz[3] = {position.x, position.y, position.z};
        return api_->spawn(api_->context, std::string(prefab).c_str(), xyz);
    }
    /// Removes an entity (and its children) at the end of this step.
    void destroy(Entity e) const { api_->destroy(api_->context, e); }

    /// Switches to another scene (project-relative, e.g. "Content/Scenes/Level2.lscene") at the
    /// end of this step: every behaviour of this scene stops, the new scene's start. time()
    /// starts again from 0. False if the path is not a scene inside the project.
    bool loadScene(std::string_view path) const {
        return api_->loadScene(api_->context, std::string(path).c_str()) != 0;
    }

    // Animation (the entity's Animator component: clips of the glTF model it was made from).
    /// Starts a clip by name (empty = the current one) from the beginning.
    bool playAnimation(std::string_view clip = {}) const {
        return api_->animation(api_->context, entity_, std::string(clip).c_str(), 1) != 0;
    }
    void stopAnimation() const { api_->animation(api_->context, entity_, nullptr, 0); }
    /// Blends from the current clip into `clip` over `seconds` (walk to run without a pop).
    bool crossfadeAnimation(std::string_view clip, float seconds = 0.25f) const {
        return api_->animationBlend(api_->context, entity_, std::string(clip).c_str(), seconds) != 0;
    }
    [[nodiscard]] bool animationPlaying() const { return api_->animation(api_->context, entity_, nullptr, 2) != 0; }
    /// Animator controller (.lanim) parameters, which drive its state machine.
    bool setAnimFloat(std::string_view name, float value) const {
        return api_->animatorParameter(api_->context, entity_, 0, std::string(name).c_str(), value) != 0;
    }
    bool setAnimBool(std::string_view name, bool value) const {
        return api_->animatorParameter(api_->context, entity_, 1, std::string(name).c_str(), value ? 1.0f : 0.0f) != 0;
    }
    bool setAnimTrigger(std::string_view name) const {
        return api_->animatorParameter(api_->context, entity_, 2, std::string(name).c_str(), 1.0f) != 0;
    }
    /// The controller's current state ("" without a controller).
    [[nodiscard]] std::string animState() const {
        char buffer[256];
        const int n = api_->animatorState(api_->context, entity_, buffer, static_cast<int>(sizeof buffer));
        return n < 0 ? std::string() : std::string(buffer, static_cast<std::size_t>(std::min<int>(n, sizeof buffer - 1)));
    }

    // Looks (the entity's Mesh Renderer).
    /// Uses a material asset (project-relative .lmat), or the renderer's own settings with "".
    bool setMaterial(std::string_view path) const { return setMaterialOf(entity_, path); }
    bool setMaterialOf(Entity e, std::string_view path) const {
        return api_->setMaterial(api_->context, e, std::string(path).c_str()) != 0;
    }
    /// Base colour (sRGB 0..1) of the renderer's own settings (not of a shared material).
    bool setColor(Vec3 rgb) const {
        const float c[3] = {rgb.x, rgb.y, rgb.z};
        return api_->setColor(api_->context, entity_, c) != 0;
    }

    // Input actions: named inputs from the project's input settings (Config/Input.json), so the
    // same code works with a keyboard and mouse or a gamepad. Built in: Jump, Fire, Aim,
    // Interact, Sprint, Crouch, Pause, Submit, Cancel, Up, Down, Left, Right; axes MoveX,
    // MoveY (forward +), LookX, LookY (up +).
    [[nodiscard]] bool action(std::string_view name) const { return in(0, 0, name) != 0.0f; }
    /// Pressed since the previous step (once per press).
    [[nodiscard]] bool actionPressed(std::string_view name) const { return in(1, 0, name) != 0.0f; }
    /// -1..1
    [[nodiscard]] float axis(std::string_view name) const { return in(2, 0, name); }
    [[nodiscard]] bool gamepadConnected() const { return in(3, 0, {}) != 0.0f; }
    [[nodiscard]] bool gamepadButton(GamepadButton b) const { return in(4, static_cast<int>(b), {}) != 0.0f; }
    [[nodiscard]] bool gamepadPressed(GamepadButton b) const { return in(5, static_cast<int>(b), {}) != 0.0f; }
    [[nodiscard]] float gamepadAxis(GamepadAxis a) const { return in(6, static_cast<int>(a), {}); }

    // Saved data: kept between runs of the game (progress, high scores, settings).
    void saveNumber(std::string_view key, double value) const {
        api_->save(api_->context, 0, std::string(key).c_str(), nullptr, value, nullptr, 0, nullptr);
    }
    [[nodiscard]] double loadNumber(std::string_view key, double fallback = 0.0) const {
        double v = fallback;
        return api_->save(api_->context, 1, std::string(key).c_str(), nullptr, 0.0, nullptr, 0, &v) != 0 ? v : fallback;
    }
    void saveText(std::string_view key, std::string_view value) const {
        api_->save(api_->context, 2, std::string(key).c_str(), std::string(value).c_str(), 0.0, nullptr, 0, nullptr);
    }
    [[nodiscard]] std::string loadText(std::string_view key, std::string_view fallback = {}) const {
        const std::string k(key);
        const int length = api_->save(api_->context, 3, k.c_str(), nullptr, 0.0, nullptr, 0, nullptr);
        if (length < 0) return std::string(fallback);
        std::string out(static_cast<std::size_t>(length) + 1, '\0');
        api_->save(api_->context, 3, k.c_str(), nullptr, 0.0, out.data(), length + 1, nullptr);
        out.resize(static_cast<std::size_t>(length));
        return out;
    }
    [[nodiscard]] bool hasSave(std::string_view key) const {
        return api_->save(api_->context, 4, std::string(key).c_str(), nullptr, 0.0, nullptr, 0, nullptr) != 0;
    }
    void deleteSave(std::string_view key) const {
        api_->save(api_->context, 5, std::string(key).c_str(), nullptr, 0.0, nullptr, 0, nullptr);
    }
    void deleteAllSaves() const { api_->save(api_->context, 6, "", nullptr, 0.0, nullptr, 0, nullptr); }

    // Debug drawing: shapes on top of the scene for this step (draw them in every update()).
    // Shown in the editor while playing, and in the player after F3.
    void debugLine(Vec3 from, Vec3 to, Vec3 color = Vec3{1.0f, 0.85f, 0.2f}) const { debug(0, from, to, color); }
    void debugBox(Vec3 center, Vec3 halfSize, Vec3 color = Vec3{0.3f, 0.9f, 0.4f}) const {
        debug(1, center, halfSize, color);
    }
    void debugSphere(Vec3 center, float radius, Vec3 color = Vec3{0.4f, 0.7f, 1.0f}) const {
        debug(2, center, Vec3{radius, 0.0f, 0.0f}, color);
    }

    // Timers: run code later or repeatedly (in game time, before update()). They belong to this
    // behaviour and stop with it.
    using TimerId = int;
    /// Calls `fn` once, `seconds` from now.
    TimerId after(float seconds, std::function<void()> fn) { return addTimer(seconds, 0.0f, std::move(fn)); }
    /// Calls `fn` every `seconds` (the first time `seconds` from now).
    TimerId every(float seconds, std::function<void()> fn) {
        return addTimer(seconds, seconds > 0.0f ? seconds : 1e-3f, std::move(fn));
    }
    void cancelTimer(TimerId id) {
        for (Timer& t : timers_) {
            if (t.id == id) t.id = 0;
        }
    }

    // Navigation (a mesh built from the scene's static colliders).
    /// Corners of the shortest walkable way, start and end included; empty if there is none.
    [[nodiscard]] std::vector<Vec3> findPath(Vec3 from, Vec3 to) const {
        const float a[3] = {from.x, from.y, from.z};
        const float b[3] = {to.x, to.y, to.z};
        std::vector<float> out(3 * 128);
        const int n = api_->navigation(api_->context, entity_, 0, a, b, out.data(), 128);
        std::vector<Vec3> path;
        for (int i = 0; i < n && i < 128; ++i) path.push_back({out[i * 3], out[i * 3 + 1], out[i * 3 + 2]});
        return path;
    }
    /// Nav Agent: walk to a point around obstacles and other agents; false if unreachable.
    bool moveTo(Vec3 target) const {
        const float a[3] = {target.x, target.y, target.z};
        return api_->navigation(api_->context, entity_, 1, a, nullptr, nullptr, 0) != 0;
    }
    void stopMoving() const { api_->navigation(api_->context, entity_, 2, nullptr, nullptr, nullptr, 0); }
    [[nodiscard]] bool isMoving() const { return api_->navigation(api_->context, entity_, 3, nullptr, nullptr, nullptr, 0) != 0; }

    // Languages (Content/Localization/<code>.json: {"key": "text"}).
    /// The text of `key` in the player's language (English, then the key, if missing).
    [[nodiscard]] std::string tr(std::string_view key) const { return localized(0, key); }
    /// Switches the language ("pl", "en", ...); false if the game has no such file.
    bool setLanguage(std::string_view code) const {
        return api_->localize(api_->context, 1, std::string(code).c_str(), nullptr, 0) > 0;
    }
    [[nodiscard]] std::string language() const { return localized(2, {}); }
    [[nodiscard]] std::vector<std::string> languages() const {
        std::vector<std::string> out;
        const std::string all = localized(3, {});
        std::size_t start = 0;
        while (start < all.size()) {
            const std::size_t comma = all.find(',', start);
            out.push_back(all.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        return out;
    }
    /// Opens the player's built-in pause menu (Resume, Settings: volume, graphics, language;
    /// Quit). The game is paused while it is open.
    void openGameMenu() const { api_->gameMenu(api_->context, 0); }
    /// The same menu, straight on its settings page (for a main menu's "Options").
    void openGameSettings() const { api_->gameMenu(api_->context, 2); }
    [[nodiscard]] bool gameMenuOpen() const { return api_->gameMenu(api_->context, 1) != 0; }

    // Timelines (the entity's Timeline component: cutscenes, scripted sequences).
    /// Plays the timeline from the start; false if the entity has none.
    bool playTimeline() const { return api_->timeline(api_->context, entity_, 0, nullptr, nullptr) != 0; }
    void stopTimeline() const { api_->timeline(api_->context, entity_, 1, nullptr, nullptr); }
    [[nodiscard]] bool timelinePlaying() const { return api_->timeline(api_->context, entity_, 2, nullptr, nullptr) != 0; }
    [[nodiscard]] float timelineTime() const {
        float t = 0.0f;
        api_->timeline(api_->context, entity_, 3, nullptr, &t);
        return t;
    }
    /// True in the step after any timeline passed an event key with this name.
    [[nodiscard]] bool timelineEvent(std::string_view name) const {
        return api_->timeline(api_->context, entity_, 4, std::string(name).c_str(), nullptr) != 0;
    }

    // Vehicles (the entity's Vehicle component) and ragdolls.
    /// throttle -1..1 (negative = reverse), steering -1..1 (positive = right), brakes 0..1.
    /// Call every update: the input holds until changed.
    void drive(float throttle, float steering, float brake = 0.0f, float handbrake = 0.0f) const {
        const float input[4] = {throttle, steering, brake, handbrake};
        api_->vehicle(api_->context, entity_, 0, input, nullptr);
    }
    /// Forward speed in m/s (negative when reversing).
    [[nodiscard]] float vehicleSpeed() const {
        float speed = 0.0f;
        api_->vehicle(api_->context, entity_, 1, nullptr, &speed);
        return speed;
    }
    /// Turns the model into a ragdoll (animation stops) or back.
    void setRagdoll(bool active) const { api_->ragdoll(api_->context, entity_, active ? 1 : 0); }
    [[nodiscard]] bool isRagdoll() const { return api_->ragdoll(api_->context, entity_, 2) != 0; }

    // Particles (the entity's Particle Emitter).
    /// Emits `count` particles at once (an explosion, a hit).
    void emitParticles(int count) const { api_->particles(api_->context, entity_, 2, count); }
    /// Starts or stops continuous emission (live particles finish their life).
    void setParticlesPlaying(bool playing) const { api_->particles(api_->context, entity_, playing ? 1 : 0, 0); }
    [[nodiscard]] int particleCount() const { return api_->particles(api_->context, entity_, 3, 0); }

    // Sound (the entity's Audio Source component).
    void playSound() const { api_->sound(api_->context, entity_, 1); }
    void stopSound() const { api_->sound(api_->context, entity_, 0); }
    [[nodiscard]] bool soundPlaying() const { return api_->sound(api_->context, entity_, 2) != 0; }
    void playSoundOn(Entity e) const { api_->sound(api_->context, e, 1); }
    /// Mixer buses: "Master", "Music", "SFX", "UI", "Voice" (Audio Source > Bus).
    void setBusVolume(std::string_view bus, float volume) const {
        api_->audioBus(api_->context, std::string(bus).c_str(), 0, volume);
    }
    [[nodiscard]] float busVolume(std::string_view bus) const {
        return api_->audioBus(api_->context, std::string(bus).c_str(), 1, 0.0f);
    }
    void setBusMuted(std::string_view bus, bool muted) const {
        api_->audioBus(api_->context, std::string(bus).c_str(), 2, muted ? 1.0f : 0.0f);
    }
    [[nodiscard]] bool busMuted(std::string_view bus) const {
        return api_->audioBus(api_->context, std::string(bus).c_str(), 3, 0.0f) != 0.0f;
    }

    /// A number from the Script component's Parameters field ("speed=4, jump=6").
    [[nodiscard]] float param(std::string_view key, float fallback) const {
        return static_cast<float>(api_->parameter(api_->context, entity_, std::string(key).c_str(), fallback));
    }

    [[nodiscard]] bool keyDown(Key key) const { return api_->keyDown(api_->context, static_cast<int>(key)) != 0; }
    [[nodiscard]] bool mouseDown(MouseButton button) const {
        return api_->mouseDown(api_->context, static_cast<int>(button)) != 0;
    }
    /// Pixels the mouse moved this frame.
    [[nodiscard]] Vec3 mouseDelta() const {
        float xy[2] = {0.0f, 0.0f};
        api_->mouseDelta(api_->context, xy);
        return {xy[0], xy[1], 0.0f};
    }
    [[nodiscard]] double time() const { return api_->time(api_->context); }
    void log(std::string_view message) const { api_->log(api_->context, 0, std::string(message).c_str()); }
    void warn(std::string_view message) const { api_->log(api_->context, 1, std::string(message).c_str()); }

    // Network games: one player hosts (port 7778 by default; others join its address, on a
    // LAN or through a tunnel like playit.gg), the rest join. Entities with a Network Identity
    // component are shared; their owner moves them (hasAuthority()).
    bool hostGame(int port = 0, std::string_view password = {}) const {
        return api_->network(api_->context, 0, "", std::string(password).c_str(), port, nullptr, 0) != 0;
    }
    /// "192.168.1.20:7778" or a tunnel's address; onConnected() or onDisconnected() follows.
    bool joinGame(std::string_view address, std::string_view password = {}) const {
        return api_->network(api_->context, 1, std::string(address).c_str(), std::string(password).c_str(), 0, nullptr,
                             0) != 0;
    }
    void leaveGame() const { api_->network(api_->context, 2, "", "", 0, nullptr, 0); }
    [[nodiscard]] NetworkState networkState() const {
        return static_cast<NetworkState>(api_->network(api_->context, 3, "", "", 0, nullptr, 0));
    }
    /// Offline or hosting: the game's rules run here.
    [[nodiscard]] bool isServer() const {
        const NetworkState s = networkState();
        return s == NetworkState::Offline || s == NetworkState::Host;
    }
    [[nodiscard]] bool isClient() const {
        const NetworkState s = networkState();
        return s == NetworkState::Joining || s == NetworkState::Client;
    }
    /// This player's id (the host and offline games: 0).
    [[nodiscard]] int playerId() const { return api_->network(api_->context, 4, "", "", 0, nullptr, 0); }
    /// The other players' ids.
    [[nodiscard]] std::vector<int> players() const {
        std::vector<int> out;
        const int n = api_->network(api_->context, 5, "", "", 0, nullptr, 0);
        for (int i = 0; i < n; ++i) out.push_back(api_->network(api_->context, 6, "", "", i, nullptr, 0));
        return out;
    }
    /// Round trip to the host in milliseconds.
    [[nodiscard]] int ping() const { return api_->network(api_->context, 7, "", "", 0, nullptr, 0); }
    [[nodiscard]] std::string networkError() const {
        const int length = api_->network(api_->context, 8, "", "", 0, nullptr, 0);
        if (length <= 0) return {};
        std::string out(static_cast<std::size_t>(length) + 1, '\0');
        api_->network(api_->context, 8, "", "", 0, out.data(), length + 1);
        out.resize(static_cast<std::size_t>(length));
        return out;
    }
    /// Calls onRpc(name, data) on this entity's behaviour where `target` says (next step).
    bool rpc(std::string_view name, std::string_view data = {}, RpcTarget target = RpcTarget::All) const {
        return rpcOn(entity_, name, data, target);
    }
    bool rpcOn(Entity e, std::string_view name, std::string_view data = {}, RpcTarget target = RpcTarget::All) const {
        return api_->rpc(api_->context, e, std::string(name).c_str(), data.data(), static_cast<int>(data.size()),
                         static_cast<int>(target)) != 0;
    }
    /// Calls onRpc on every behaviour (game-wide events: a round starts).
    bool rpcGame(std::string_view name, std::string_view data = {}, RpcTarget target = RpcTarget::All) const {
        return rpcOn(kNoEntity, name, data, target);
    }
    /// The player who owns an entity (-1: not shared).
    [[nodiscard]] int owner(Entity e) const { return api_->netEntity(api_->context, e, 0, 0); }
    [[nodiscard]] int owner() const { return owner(entity_); }
    /// Hosts: gives an entity to a player (their character); 0 gives it back to the host.
    bool setOwner(Entity e, int player) const { return api_->netEntity(api_->context, e, 1, player) != 0; }
    /// Whether this machine moves the entity (always, offline and for what is not shared).
    [[nodiscard]] bool hasAuthority(Entity e) const { return api_->netEntity(api_->context, e, 2, 0) != 0; }
    [[nodiscard]] bool hasAuthority() const { return hasAuthority(entity_); }
    [[nodiscard]] bool isNetworked(Entity e) const { return api_->netEntity(api_->context, e, 3, 0) != 0; }
    /// Values every player sees (who has authority over the entity sets them).
    bool setNetNumber(std::string_view key, double value) const { return netSet(entity_, key, value); }
    [[nodiscard]] double netNumber(std::string_view key, double fallback = 0.0) const { return netGet(entity_, key, fallback); }
    [[nodiscard]] double netNumberOf(Entity e, std::string_view key, double fallback = 0.0) const {
        return netGet(e, key, fallback);
    }
    bool setNetText(std::string_view key, std::string_view text) const { return netSetText(entity_, key, text); }
    [[nodiscard]] std::string netText(std::string_view key, std::string_view fallback = {}) const {
        return netGetText(entity_, key, fallback);
    }
    [[nodiscard]] std::string netTextOf(Entity e, std::string_view key, std::string_view fallback = {}) const {
        return netGetText(e, key, fallback);
    }
    /// The game's own shared values (the score, the round); only the host sets them.
    bool setGameNumber(std::string_view key, double value) const { return netSet(kNoEntity, key, value); }
    [[nodiscard]] double gameNumber(std::string_view key, double fallback = 0.0) const { return netGet(kNoEntity, key, fallback); }
    bool setGameText(std::string_view key, std::string_view text) const { return netSetText(kNoEntity, key, text); }
    [[nodiscard]] std::string gameText(std::string_view key, std::string_view fallback = {}) const {
        return netGetText(kNoEntity, key, fallback);
    }

private:
    [[nodiscard]] std::string localized(int command, std::string_view key) const {
        const std::string k(key);
        const int length = api_->localize(api_->context, command, k.c_str(), nullptr, 0);
        if (length < 0) return k;
        std::string out(static_cast<std::size_t>(length) + 1, '\0');
        api_->localize(api_->context, command, k.c_str(), out.data(), length + 1);
        out.resize(static_cast<std::size_t>(length));
        return out;
    }

    bool netSet(Entity e, std::string_view key, double value) const {
        return api_->netValue(api_->context, e, 0, std::string(key).c_str(), nullptr, value, nullptr, 0, nullptr) != 0;
    }
    bool netSetText(Entity e, std::string_view key, std::string_view text) const {
        return api_->netValue(api_->context, e, 2, std::string(key).c_str(), std::string(text).c_str(), 0.0, nullptr, 0,
                              nullptr) != 0;
    }
    [[nodiscard]] double netGet(Entity e, std::string_view key, double fallback) const {
        double value = fallback;
        if (api_->netValue(api_->context, e, 1, std::string(key).c_str(), nullptr, 0.0, nullptr, 0, &value) == 0) return fallback;
        return value;
    }
    [[nodiscard]] std::string netGetText(Entity e, std::string_view key, std::string_view fallback) const {
        const std::string k(key);
        const int length = api_->netValue(api_->context, e, 3, k.c_str(), nullptr, 0.0, nullptr, 0, nullptr);
        if (length < 0) return std::string(fallback);
        std::string out(static_cast<std::size_t>(length) + 1, '\0');
        api_->netValue(api_->context, e, 3, k.c_str(), nullptr, 0.0, out.data(), length + 1, nullptr);
        out.resize(static_cast<std::size_t>(length));
        return out;
    }

    friend struct detail::Access;
    [[nodiscard]] Vec3 get(Entity e, int which) const {
        float v[3] = {0.0f, 0.0f, 0.0f};
        api_->getTransform(api_->context, e, which, v);
        return {v[0], v[1], v[2]};
    }
    void push(Vec3 f, int impulse) const {
        const float xyz[3] = {f.x, f.y, f.z};
        api_->addForce(api_->context, entity_, xyz, impulse);
    }
    struct Timer {
        TimerId id;
        double due;
        float interval;  // 0 = once
        std::function<void()> fn;
    };
    TimerId addTimer(float seconds, float interval, std::function<void()> fn) {
        const TimerId id = nextTimer_++;
        timers_.push_back({id, clock_ + static_cast<double>(seconds > 0.0f ? seconds : 0.0f), interval, std::move(fn)});
        return id;
    }
    /// Advances this behaviour's timers by dt and runs the ones due (in due order).
    void tickTimers(float dt) {
        clock_ += static_cast<double>(dt);
        for (;;) {
            std::size_t next = timers_.size();
            for (std::size_t i = 0; i < timers_.size(); ++i) {
                if (timers_[i].id != 0 && timers_[i].due <= clock_ && (next == timers_.size() || timers_[i].due < timers_[next].due)) {
                    next = i;
                }
            }
            if (next == timers_.size()) break;
            std::function<void()> fn = timers_[next].fn;  // the callback may add or cancel timers
            if (timers_[next].interval > 0.0f) {
                timers_[next].due += static_cast<double>(timers_[next].interval);
            } else {
                timers_[next].id = 0;
            }
            fn();
        }
        timers_.erase(std::remove_if(timers_.begin(), timers_.end(), [](const Timer& t) { return t.id == 0; }),
                      timers_.end());
    }
    float in(int kind, int code, std::string_view name) const {
        return api_->input(api_->context, kind, code, std::string(name).c_str());
    }
    void debug(int kind, Vec3 a, Vec3 b, Vec3 color) const {
        const float pa[3] = {a.x, a.y, a.z};
        const float pb[3] = {b.x, b.y, b.z};
        const float c[4] = {color.x, color.y, color.z, 1.0f};
        api_->debugDraw(api_->context, kind, pa, pb, c);
    }
    void drawAligned(std::string_view text, float x, float y, float w, float size, int align, Vec3 color,
                     float alpha) const {
        const float box[4] = {x, y, w, size};
        const float c[4] = {color.x, color.y, color.z, alpha};
        api_->drawTextAligned(api_->context, std::string(text).c_str(), box, align, c);
    }
    int ui(int command, std::string_view path, std::string_view name, float* value = nullptr, std::string_view text = {}) const {
        const std::string p(path), n(name), t(text);
        return api_->uiDocument(api_->context, command, p.c_str(), n.c_str(), value, t.c_str(), nullptr, 0);
    }
    void set(Entity e, int which, Vec3 value) const {
        const float v[3] = {value.x, value.y, value.z};
        api_->setTransform(api_->context, e, which, v);
    }

    const EngineApi* api_ = nullptr;
    Entity entity_ = kNoEntity;
    std::vector<Timer> timers_;
    TimerId nextTimer_ = 1;
    double clock_ = 0.0;
};

namespace detail {
struct Access {
    static void bind(Behaviour& b, const EngineApi* api, Entity e) {
        b.api_ = api;
        b.entity_ = e;
    }
    static void tick(Behaviour& b, float dt) { b.tickTimers(dt); }
};
} // namespace detail

} // namespace lumora::script

/// Registers a behaviour class under its name (the Script component's "Behaviour" field).
#define LUMORA_BEHAVIOUR(Type)                                                                     \
    static const ::lumora::script::detail::Registrar lumoraBehaviourRegistrar_##Type(              \
        #Type, []() -> ::lumora::script::Behaviour* { return new Type(); })
