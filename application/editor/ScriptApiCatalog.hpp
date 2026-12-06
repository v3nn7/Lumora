#pragma once

#include "common/ModuleExport.hpp"

#include <span>

namespace lumora::editor {

/// What the code editor offers while typing a Lua gameplay script: Lumora's Lua API
/// (runtime/LuaPrelude.lua), so completions and the runtime cannot drift apart.
struct ScriptApiEntry {
    enum class Scope {
        Behaviour,    // methods callable on self: self:position(), self:move(v), ...
        Global,       // Behaviour, vec3, print, require, ...
        Key,          // "W", "Space", ...
        MouseButton,  // "Left", "Right", "Middle"
        Member,       // after '.' or ':': vec3 and raycast hit fields/methods
        Tag,          // "Player", "Enemy", "Ground", ...
        PhysicsLayer, // "Default", "Player", "Enemy", "Projectile", "Ground", ...
        AudioBus,     // "Master", "Music", "SFX", "UI", "Voice"
        LuaLumMember, // LuaLum.extend, LuaLum.Signal, LuaLum.Tween, ...
    };
    Scope scope;
    const char* name;       // what is typed and matched
    const char* signature;  // shown in the list, e.g. "setPosition(v)"
    const char* doc;        // one line, shown as the tooltip and in the list
};

[[nodiscard]] LUMORA_EDITOR_API std::span<const ScriptApiEntry> scriptApi();

} // namespace lumora::editor
