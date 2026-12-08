#include "runtime/PlutoScript.hpp"

#include "core/PakArchive.hpp"
#include "runtime/net/NetSession.hpp"

#include "runtime/ScriptNames.hpp"

#include <nlohmann/json.hpp>

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <mutex>
#include <sstream>
#include <system_error>
#include <unordered_set>

namespace lumora {

namespace {

// The prelude, embedded at build time from runtime/LuaPrelude.pluto.
constexpr const char kPrelude[] =
#include "PlutoPrelude.inc"
    ;

using script::Entity;
using script::kNoEntity;

PlutoHost& hostOf(lua_State* L) { return **static_cast<PlutoHost**>(lua_getextraspace(L)); }
const script::EngineApi& api(lua_State* L) { return *hostOf(L).api(); }
void* ctx(lua_State* L) { return hostOf(L).api()->context; }

int takeRef(lua_State* L) { return luaL_ref(L, LUA_REGISTRYINDEX); }
void pushRef(lua_State* L, int ref) { lua_rawgeti(L, LUA_REGISTRYINDEX, ref); }
void releaseRef(lua_State* L, int ref) { luaL_unref(L, LUA_REGISTRYINDEX, ref); }

Entity checkEntity(lua_State* L, int index) {
    if (lua_isnoneornil(L, index)) return kNoEntity;
    return static_cast<Entity>(luaL_checknumber(L, index));
}
void pushEntity(lua_State* L, Entity e) {
    if (e == kNoEntity) {
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, static_cast<double>(e));
    }
}
float num(lua_State* L, int index) { return static_cast<float>(luaL_checknumber(L, index)); }
float optNum(lua_State* L, int index, float fallback) { return static_cast<float>(luaL_optnumber(L, index, fallback)); }
bool truthy(lua_State* L, int index) { return lua_toboolean(L, index) != 0; }
int pushBool(lua_State* L, bool value) {
    lua_pushboolean(L, value ? 1 : 0);
    return 1;
}
int pushVec(lua_State* L, const float* v) {
    lua_pushnumber(L, v[0]);
    lua_pushnumber(L, v[1]);
    lua_pushnumber(L, v[2]);
    return 3;
}

// ---- engine.* (raw API over EngineApi) --------------------------------------------------------

int lLog(lua_State* L) {
    api(L).log(ctx(L), static_cast<int>(luaL_checkinteger(L, 1)), luaL_checkstring(L, 2));
    return 0;
}
int lFind(lua_State* L) {
    pushEntity(L, api(L).find(ctx(L), luaL_checkstring(L, 1)));
    return 1;
}
int lFindAll(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    std::vector<Entity> out(64);
    int total = api(L).findAll(ctx(L), name, out.data(), static_cast<int>(out.size()));
    if (total > static_cast<int>(out.size())) {
        out.resize(static_cast<std::size_t>(total));
        total = api(L).findAll(ctx(L), name, out.data(), total);
    }
    lua_createtable(L, total, 0);
    for (int i = 0; i < total; ++i) {
        lua_pushnumber(L, static_cast<double>(out[static_cast<std::size_t>(i)]));
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}
int lName(lua_State* L) {
    const char* n = api(L).name(ctx(L), checkEntity(L, 1));
    if (n == nullptr) {
        lua_pushnil(L);
    } else {
        lua_pushstring(L, n);
    }
    return 1;
}
int lGetTransform(lua_State* L) {
    float v[3] = {0, 0, 0};
    if (api(L).getTransform(ctx(L), checkEntity(L, 1), static_cast<int>(luaL_checkinteger(L, 2)), v) == 0) {
        lua_pushnil(L);
        return 1;
    }
    return pushVec(L, v);
}
int lSetTransform(lua_State* L) {
    const float v[3] = {num(L, 3), num(L, 4), num(L, 5)};
    return pushBool(L, api(L).setTransform(ctx(L), checkEntity(L, 1), static_cast<int>(luaL_checkinteger(L, 2)), v) != 0);
}
int lKeyDown(lua_State* L) { return pushBool(L, api(L).keyDown(ctx(L), static_cast<int>(luaL_checkinteger(L, 1))) != 0); }
int lTime(lua_State* L) {
    lua_pushnumber(L, api(L).time(ctx(L)));
    return 1;
}
int lGetVelocity(lua_State* L) {
    float v[3] = {0, 0, 0};
    if (api(L).getVelocity(ctx(L), checkEntity(L, 1), v) == 0) return 0;
    return pushVec(L, v);
}
int lSetVelocity(lua_State* L) {
    const float v[3] = {num(L, 2), num(L, 3), num(L, 4)};
    return pushBool(L, api(L).setVelocity(ctx(L), checkEntity(L, 1), v) != 0);
}
int lAddForce(lua_State* L) {
    const float v[3] = {num(L, 2), num(L, 3), num(L, 4)};
    return pushBool(L, api(L).addForce(ctx(L), checkEntity(L, 1), v, truthy(L, 5) ? 1 : 0) != 0);
}
int lRaycast(lua_State* L) {
    const float origin[3] = {num(L, 1), num(L, 2), num(L, 3)};
    const float dir[3] = {num(L, 4), num(L, 5), num(L, 6)};
    const float maxDist = optNum(L, 7, 100.0f);
    script::RayHit hit;
    int ok = 0;
    if (lua_gettop(L) >= 8 && !lua_isnil(L, 8) && api(L).raycastMasked != nullptr) {
        const auto mask = static_cast<std::uint32_t>(luaL_checkinteger(L, 8));
        ok = api(L).raycastMasked(ctx(L), origin, dir, maxDist, mask, &hit);
    } else {
        ok = api(L).raycast(ctx(L), origin, dir, maxDist, &hit);
    }
    if (ok == 0) return pushBool(L, false);
    pushEntity(L, hit.entity);
    pushVec(L, &hit.point.x);
    pushVec(L, &hit.normal.x);
    lua_pushnumber(L, hit.distance);
    return 8;
}
int lClone(lua_State* L) {
    pushEntity(L, api(L).clone(ctx(L), checkEntity(L, 1)));
    return 1;
}
int lDestroy(lua_State* L) {
    api(L).destroy(ctx(L), checkEntity(L, 1));
    return 0;
}
int lMouseDown(lua_State* L) { return pushBool(L, api(L).mouseDown(ctx(L), static_cast<int>(luaL_checkinteger(L, 1))) != 0); }
int lMouseDelta(lua_State* L) {
    float xy[2] = {0, 0};
    api(L).mouseDelta(ctx(L), xy);
    lua_pushnumber(L, xy[0]);
    lua_pushnumber(L, xy[1]);
    return 2;
}
int lMousePosition(lua_State* L) {
    float xy[2] = {0, 0};
    api(L).mousePosition(ctx(L), xy);
    lua_pushnumber(L, xy[0]);
    lua_pushnumber(L, xy[1]);
    return 2;
}
int lParameter(lua_State* L) {
    lua_pushnumber(L, api(L).parameter(ctx(L), checkEntity(L, 1), luaL_checkstring(L, 2), luaL_optnumber(L, 3, 0.0)));
    return 1;
}
int lSound(lua_State* L) {
    return pushBool(L, api(L).sound(ctx(L), checkEntity(L, 1), static_cast<int>(luaL_checkinteger(L, 2))) != 0);
}
int lSpawn(lua_State* L) {
    const float p[3] = {optNum(L, 2, 0), optNum(L, 3, 0), optNum(L, 4, 0)};
    pushEntity(L, api(L).spawn(ctx(L), luaL_checkstring(L, 1), p));
    return 1;
}
int lAnimation(lua_State* L) {
    return pushBool(L, api(L).animation(ctx(L), checkEntity(L, 1), luaL_optstring(L, 2, ""),
                                        static_cast<int>(luaL_checkinteger(L, 3))) != 0);
}
int lAnimationBlend(lua_State* L) {
    return pushBool(L, api(L).animationBlend(ctx(L), checkEntity(L, 1), luaL_checkstring(L, 2), optNum(L, 3, 0.25f)) != 0);
}
int lAnimParam(lua_State* L) {
    if (api(L).abi < 4 || api(L).animatorParameter == nullptr) return pushBool(L, false);
    return pushBool(L, api(L).animatorParameter(ctx(L), checkEntity(L, 1), static_cast<int>(luaL_checkinteger(L, 2)),
                                                luaL_checkstring(L, 3), num(L, 4)) != 0);
}
int lAnimState(lua_State* L) {
    if (api(L).abi < 4 || api(L).animatorState == nullptr) return 0;
    char buffer[256];
    const int n = api(L).animatorState(ctx(L), checkEntity(L, 1), buffer, sizeof buffer);
    if (n < 0) return 0;
    lua_pushlstring(L, buffer, static_cast<std::size_t>(std::min<int>(n, sizeof buffer - 1)));
    return 1;
}
int lCharacter(lua_State* L) {
    const float v[3] = {optNum(L, 3, 0), optNum(L, 4, 0), optNum(L, 5, 0)};
    return pushBool(L, api(L).character(ctx(L), checkEntity(L, 1), static_cast<int>(luaL_checkinteger(L, 2)), v) != 0);
}
int lDrawRect(lua_State* L) {
    const float r[4] = {num(L, 1), num(L, 2), num(L, 3), num(L, 4)};
    const float c[4] = {optNum(L, 5, 1), optNum(L, 6, 1), optNum(L, 7, 1), optNum(L, 8, 1)};
    api(L).drawRect(ctx(L), r, c);
    return 0;
}
int lDrawText(lua_State* L) {
    const float p[3] = {num(L, 2), num(L, 3), optNum(L, 4, 24)};
    const float c[4] = {optNum(L, 5, 1), optNum(L, 6, 1), optNum(L, 7, 1), optNum(L, 8, 1)};
    api(L).drawText(ctx(L), luaL_checkstring(L, 1), p, c);
    return 0;
}
int lDrawTextAligned(lua_State* L) {
    const float box[4] = {num(L, 2), num(L, 3), num(L, 4), optNum(L, 5, 24)};
    const float c[4] = {optNum(L, 7, 1), optNum(L, 8, 1), optNum(L, 9, 1), optNum(L, 10, 1)};
    api(L).drawTextAligned(ctx(L), luaL_checkstring(L, 1), box, static_cast<int>(luaL_checkinteger(L, 6)), c);
    return 0;
}
int lDrawImage(lua_State* L) {
    // texture, x, y, w, h [, r, g, b, a [, u0, v0, u1, v1]]
    const float r[4] = {num(L, 2), num(L, 3), num(L, 4), num(L, 5)};
    const float c[4] = {optNum(L, 6, 1), optNum(L, 7, 1), optNum(L, 8, 1), optNum(L, 9, 1)};
    const float uv[4] = {optNum(L, 10, 0), optNum(L, 11, 0), optNum(L, 12, 1), optNum(L, 13, 1)};
    api(L).drawImage(ctx(L), luaL_checkstring(L, 1), r, uv, c);
    return 0;
}
int lDrawTextFont(lua_State* L) {
    // text, x, y, width, size, align, r, g, b, a, font
    const float box[4] = {num(L, 2), num(L, 3), num(L, 4), optNum(L, 5, 24)};
    const float c[4] = {optNum(L, 7, 1), optNum(L, 8, 1), optNum(L, 9, 1), optNum(L, 10, 1)};
    api(L).drawTextFont(ctx(L), luaL_checkstring(L, 1), box, static_cast<int>(luaL_optinteger(L, 6, 0)), c, luaL_optstring(L, 11, ""));
    return 0;
}
int lUiDocument(lua_State* L) {
    // command, path, name [, value or text]
    const int command = static_cast<int>(luaL_checkinteger(L, 1));
    const char* path = luaL_optstring(L, 2, "");
    const char* name = luaL_optstring(L, 3, "");
    float value = 0.0f;
    const char* text = "";
    if (lua_isnumber(L, 4)) value = static_cast<float>(lua_tonumber(L, 4));
    else if (lua_isboolean(L, 4)) value = lua_toboolean(L, 4) ? 1.0f : 0.0f;
    else if (lua_isstring(L, 4)) text = lua_tostring(L, 4);
    if (command == 9) {
        const int length = api(L).uiDocument(ctx(L), 9, path, name, nullptr, nullptr, nullptr, 0);
        if (length <= 0) {
            lua_pushstring(L, "");
            return 1;
        }
        std::string out(static_cast<std::size_t>(length) + 1, '\0');
        api(L).uiDocument(ctx(L), 9, path, name, nullptr, nullptr, out.data(), length + 1);
        lua_pushlstring(L, out.data(), static_cast<std::size_t>(length));
        return 1;
    }
    const int result = api(L).uiDocument(ctx(L), command, path, name, &value, text, nullptr, 0);
    if (command == 5) {
        lua_pushnumber(L, value);
        return 1;
    }
    lua_pushinteger(L, result);
    return 1;
}
int lAudioBus(lua_State* L) {
    // bus, command (0 set volume, 1 get, 2 mute, 3 muted?), value
    lua_pushnumber(L, api(L).audioBus(ctx(L), luaL_checkstring(L, 1), static_cast<int>(luaL_checkinteger(L, 2)), optNum(L, 3, 0)));
    return 1;
}
int lScreenSize(lua_State* L) {
    float wh[2] = {0, 0};
    api(L).screenSize(ctx(L), wh);
    lua_pushnumber(L, wh[0]);
    lua_pushnumber(L, wh[1]);
    return 2;
}
int lLoadScene(lua_State* L) { return pushBool(L, api(L).loadScene(ctx(L), luaL_checkstring(L, 1)) != 0); }
int lSetMaterial(lua_State* L) {
    return pushBool(L, api(L).setMaterial(ctx(L), checkEntity(L, 1), luaL_optstring(L, 2, "")) != 0);
}
int lSetColor(lua_State* L) {
    const float rgb[3] = {num(L, 2), num(L, 3), num(L, 4)};
    return pushBool(L, api(L).setColor(ctx(L), checkEntity(L, 1), rgb) != 0);
}
int lInputEdge(lua_State* L) {
    return pushBool(L, api(L).inputEdge(ctx(L), static_cast<int>(luaL_checkinteger(L, 1)),
                                        static_cast<int>(luaL_checkinteger(L, 2))) != 0);
}
int lUi(lua_State* L) {
    const float rect[4] = {num(L, 3), num(L, 4), num(L, 5), num(L, 6)};
    float value = optNum(L, 7, 0);
    const float range[2] = {optNum(L, 8, 0), optNum(L, 9, 1)};
    const int result = api(L).ui(ctx(L), static_cast<int>(luaL_checkinteger(L, 1)), luaL_optstring(L, 2, ""), rect, &value, range);
    lua_pushboolean(L, result != 0);
    lua_pushnumber(L, value);
    return 2;
}
int lUiStyle(lua_State* L) {
    const float accent[3] = {num(L, 1), num(L, 2), num(L, 3)};
    api(L).uiStyle(ctx(L), accent, optNum(L, 4, 22));
    return 0;
}
int lParticles(lua_State* L) {
    lua_pushinteger(L, api(L).particles(ctx(L), checkEntity(L, 1), static_cast<int>(luaL_checkinteger(L, 2)),
                                        static_cast<int>(luaL_optinteger(L, 3, 0))));
    return 1;
}
int lDebugDraw(lua_State* L) {
    const float a[3] = {num(L, 2), num(L, 3), num(L, 4)};
    const float b[3] = {num(L, 5), num(L, 6), num(L, 7)};
    const float c[4] = {optNum(L, 8, 1), optNum(L, 9, 0), optNum(L, 10, 0), optNum(L, 11, 1)};
    api(L).debugDraw(ctx(L), static_cast<int>(luaL_checkinteger(L, 1)), a, b, c);
    return 0;
}
int lFindPath(lua_State* L) {
    const float a[3] = {num(L, 1), num(L, 2), num(L, 3)};
    const float b[3] = {num(L, 4), num(L, 5), num(L, 6)};
    std::vector<float> out(3 * 256);
    const int n = api(L).navigation(ctx(L), kNoEntity, 0, a, b, out.data(), 256);
    lua_createtable(L, n * 3, 0);
    for (int i = 0; i < n * 3; ++i) {
        lua_pushnumber(L, out[static_cast<std::size_t>(i)]);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}
int lNavigation(lua_State* L) {
    const float p[3] = {optNum(L, 3, 0), optNum(L, 4, 0), optNum(L, 5, 0)};
    return pushBool(L, api(L).navigation(ctx(L), checkEntity(L, 1), static_cast<int>(luaL_checkinteger(L, 2)), p, nullptr,
                                         nullptr, 0) != 0);
}
int lInput(lua_State* L) {
    lua_pushnumber(L, api(L).input(ctx(L), static_cast<int>(luaL_checkinteger(L, 1)), static_cast<int>(luaL_optinteger(L, 2, 0)),
                                   luaL_optstring(L, 3, "")));
    return 1;
}
int lSaveNumber(lua_State* L) {
    api(L).save(ctx(L), 0, luaL_checkstring(L, 1), nullptr, luaL_checknumber(L, 2), nullptr, 0, nullptr);
    return 0;
}
int lLoadNumber(lua_State* L) {
    double value = luaL_optnumber(L, 2, 0.0);
    if (api(L).save(ctx(L), 1, luaL_checkstring(L, 1), nullptr, 0.0, nullptr, 0, &value) == 0) value = luaL_optnumber(L, 2, 0.0);
    lua_pushnumber(L, value);
    return 1;
}
int lSaveText(lua_State* L) {
    api(L).save(ctx(L), 2, luaL_checkstring(L, 1), luaL_checkstring(L, 2), 0.0, nullptr, 0, nullptr);
    return 0;
}
int lLoadText(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    const int length = api(L).save(ctx(L), 3, key, nullptr, 0.0, nullptr, 0, nullptr);
    if (length < 0) {
        lua_pushstring(L, luaL_optstring(L, 2, ""));
        return 1;
    }
    std::string out(static_cast<std::size_t>(length) + 1, '\0');
    api(L).save(ctx(L), 3, key, nullptr, 0.0, out.data(), length + 1, nullptr);
    lua_pushlstring(L, out.data(), static_cast<std::size_t>(length));
    return 1;
}
int lSave(lua_State* L) {
    return pushBool(L, api(L).save(ctx(L), static_cast<int>(luaL_checkinteger(L, 1)), luaL_optstring(L, 2, ""), nullptr, 0.0,
                                   nullptr, 0, nullptr) != 0);
}
int lVehicle(lua_State* L) {
    const float in[4] = {optNum(L, 2, 0), optNum(L, 3, 0), optNum(L, 4, 0), optNum(L, 5, 0)};
    return pushBool(L, api(L).vehicle(ctx(L), checkEntity(L, 1), 0, in, nullptr) != 0);
}
int lVehicleSpeed(lua_State* L) {
    float out[1] = {0};
    api(L).vehicle(ctx(L), checkEntity(L, 1), 1, nullptr, out);
    lua_pushnumber(L, out[0]);
    return 1;
}
int lRagdoll(lua_State* L) {
    return pushBool(L, api(L).ragdoll(ctx(L), checkEntity(L, 1), static_cast<int>(luaL_checkinteger(L, 2))) != 0);
}
int lLocalize(lua_State* L) {
    const int command = static_cast<int>(luaL_checkinteger(L, 1));
    const char* key = luaL_optstring(L, 2, "");
    const int length = api(L).localize(ctx(L), command, key, nullptr, 0);
    if (length < 0) {
        lua_pushnil(L);
        return 1;
    }
    std::string out(static_cast<std::size_t>(length) + 1, '\0');
    api(L).localize(ctx(L), command, key, out.data(), length + 1);
    lua_pushlstring(L, out.data(), static_cast<std::size_t>(length));
    return 1;
}
int lGameMenu(lua_State* L) {
    lua_pushinteger(L, api(L).gameMenu(ctx(L), static_cast<int>(luaL_checkinteger(L, 1))));
    return 1;
}
int lTimeline(lua_State* L) {
    float out[1] = {0};
    const int r = api(L).timeline(ctx(L), checkEntity(L, 1), static_cast<int>(luaL_checkinteger(L, 2)), luaL_optstring(L, 3, ""), out);
    lua_pushnumber(L, luaL_checkinteger(L, 2) == 3 ? out[0] : static_cast<float>(r));
    return 1;
}
template <std::size_t N>
void pushNameTable(lua_State* L, const std::array<std::string_view, N>& names) {
    lua_createtable(L, 0, static_cast<int>(N));
    for (std::size_t i = 0; i < N; ++i) {
        lua_pushlstring(L, names[i].data(), names[i].size());
        lua_pushinteger(L, static_cast<lua_Integer>(i));
        lua_rawset(L, -3);
    }
}
int lNames(lua_State* L) {
    pushNameTable(L, script_names::kKeys);
    pushNameTable(L, script_names::kMouseButtons);
    pushNameTable(L, script_names::kGamepadButtons);
    pushNameTable(L, script_names::kGamepadAxes);
    return 4;
}

int lNetwork(lua_State* L) {
    const int command = static_cast<int>(luaL_checkinteger(L, 1));
    const char* text = luaL_optstring(L, 2, "");
    const char* text2 = luaL_optstring(L, 3, "");
    const int number = static_cast<int>(luaL_optinteger(L, 4, 0));
    if (command == 8) {
        const int length = api(L).network(ctx(L), 8, text, text2, number, nullptr, 0);
        std::string out(static_cast<std::size_t>(std::max(length, 0)) + 1, '\0');
        api(L).network(ctx(L), 8, text, text2, number, out.data(), length + 1);
        lua_pushlstring(L, out.data(), static_cast<std::size_t>(std::max(length, 0)));
        return 1;
    }
    lua_pushinteger(L, api(L).network(ctx(L), command, text, text2, number, nullptr, 0));
    return 1;
}
int lRpc(lua_State* L) {
    const Entity e = checkEntity(L, 1);
    const char* name = luaL_checkstring(L, 2);
    std::size_t size = 0;
    const char* data = lua_isnoneornil(L, 3) ? "" : luaL_tolstring(L, 3, &size);
    const int target = static_cast<int>(luaL_optinteger(L, 4, 1));
    return pushBool(L, api(L).rpc(ctx(L), e, name, data, static_cast<int>(size), target) != 0);
}
int lNetEntity(lua_State* L) {
    lua_pushinteger(L, api(L).netEntity(ctx(L), checkEntity(L, 1), static_cast<int>(luaL_checkinteger(L, 2)),
                                        static_cast<int>(luaL_optinteger(L, 3, 0))));
    return 1;
}
int lNetValue(lua_State* L) {
    const Entity e = checkEntity(L, 1);
    const int command = static_cast<int>(luaL_checkinteger(L, 2));
    const char* key = luaL_checkstring(L, 3);
    switch (command) {
        case 0: return pushBool(L, api(L).netValue(ctx(L), e, 0, key, nullptr, luaL_checknumber(L, 4), nullptr, 0, nullptr) != 0);
        case 2: {
            const char* text = luaL_tolstring(L, 4, nullptr);
            return pushBool(L, api(L).netValue(ctx(L), e, 2, key, text, 0.0, nullptr, 0, nullptr) != 0);
        }
        case 1: {
            double value = 0.0;
            if (api(L).netValue(ctx(L), e, 1, key, nullptr, 0.0, nullptr, 0, &value) == 0) {
                lua_pushnil(L);
            } else {
                lua_pushnumber(L, value);
            }
            return 1;
        }
        case 3: {
            const int length = api(L).netValue(ctx(L), e, 3, key, nullptr, 0.0, nullptr, 0, nullptr);
            if (length < 0) {
                lua_pushnil(L);
                return 1;
            }
            std::string out(static_cast<std::size_t>(length) + 1, '\0');
            api(L).netValue(ctx(L), e, 3, key, nullptr, 0.0, out.data(), length + 1, nullptr);
            lua_pushlstring(L, out.data(), static_cast<std::size_t>(length));
            return 1;
        }
        default: return pushBool(L, api(L).netValue(ctx(L), e, 4, key, nullptr, 0.0, nullptr, 0, nullptr) != 0);
    }
}

int lSprite2d(lua_State* L) {
    if (api(L).sprite2d == nullptr) return 0;
    const Entity e = checkEntity(L, 1);
    const int cmd = static_cast<int>(luaL_checkinteger(L, 2));
    const int a = static_cast<int>(luaL_optinteger(L, 3, 0));
    const int b = static_cast<int>(luaL_optinteger(L, 4, 0));
    const float f = optNum(L, 5, 0.0f);
    const int flag = lua_isboolean(L, 6) ? (lua_toboolean(L, 6) != 0 ? 1 : 0)
                                         : static_cast<int>(luaL_optinteger(L, 6, 1));
    lua_pushinteger(L, api(L).sprite2d(ctx(L), e, cmd, a, b, f, flag));
    return 1;
}

int lGetTag(lua_State* L) {
    if (api(L).getTag == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    const char* t = api(L).getTag(ctx(L), checkEntity(L, 1));
    if (t == nullptr) lua_pushnil(L);
    else lua_pushstring(L, t);
    return 1;
}

int lSetTag(lua_State* L) {
    if (api(L).setTag == nullptr) return pushBool(L, false);
    const Entity e = checkEntity(L, 1);
    const char* t = luaL_checkstring(L, 2);
    return pushBool(L, api(L).setTag(ctx(L), e, t) != 0);
}

int lFindWithTag(lua_State* L) {
    if (api(L).findByTag == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    const char* tag = luaL_checkstring(L, 1);
    Entity first = kNoEntity;
    const int total = api(L).findByTag(ctx(L), tag, &first, 1);
    pushEntity(L, total > 0 ? first : kNoEntity);
    return 1;
}

int lFindAllWithTag(lua_State* L) {
    if (api(L).findByTag == nullptr) {
        lua_createtable(L, 0, 0);
        return 1;
    }
    const char* tag = luaL_checkstring(L, 1);
    std::vector<Entity> out(64);
    int total = api(L).findByTag(ctx(L), tag, out.data(), static_cast<int>(out.size()));
    if (total > static_cast<int>(out.size())) {
        out.resize(static_cast<std::size_t>(total));
        total = api(L).findByTag(ctx(L), tag, out.data(), total);
    }
    lua_createtable(L, total, 0);
    for (int i = 0; i < total; ++i) {
        lua_pushnumber(L, static_cast<double>(out[static_cast<std::size_t>(i)]));
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

void pushVec3Table(lua_State* L, float x, float y, float z) {
    lua_getglobal(L, "vec3");
    if (lua_isfunction(L, -1)) {
        lua_pushnumber(L, x);
        lua_pushnumber(L, y);
        lua_pushnumber(L, z);
        if (lua_pcall(L, 3, 1, 0) == LUA_OK) return;
        lua_pop(L, 1);
    } else {
        lua_pop(L, 1);
    }
    lua_createtable(L, 0, 3);
    lua_pushnumber(L, x);
    lua_setfield(L, -2, "x");
    lua_pushnumber(L, y);
    lua_setfield(L, -2, "y");
    lua_pushnumber(L, z);
    lua_setfield(L, -2, "z");
}

void pushJsonValueToLua(lua_State* L, const nlohmann::json& v, bool preferVec3 = false) {
    if (v.is_boolean()) {
        lua_pushboolean(L, v.get<bool>() ? 1 : 0);
    } else if (v.is_number()) {
        lua_pushnumber(L, v.get<double>());
    } else if (v.is_string()) {
        const std::string& s = v.get_ref<const std::string&>();
        lua_pushlstring(L, s.data(), s.size());
    } else if (v.is_array()) {
        if (preferVec3 && v.size() == 3 && v[0].is_number() && v[1].is_number() && v[2].is_number()) {
            pushVec3Table(L, v[0].get<float>(), v[1].get<float>(), v[2].get<float>());
            return;
        }
        lua_createtable(L, static_cast<int>(v.size()), 0);
        for (std::size_t i = 0; i < v.size(); ++i) {
            pushJsonValueToLua(L, v[i], false);
            lua_rawseti(L, -2, static_cast<int>(i + 1));
        }
    } else if (v.is_object()) {
        if (preferVec3 && v.contains("x") && v.contains("y") && v.contains("z") &&
            v["x"].is_number() && v["y"].is_number() && v["z"].is_number()) {
            pushVec3Table(L, v["x"].get<float>(), v["y"].get<float>(), v["z"].get<float>());
            return;
        }
        lua_createtable(L, 0, static_cast<int>(v.size()));
        for (const auto& [k, val] : v.items()) {
            lua_pushlstring(L, k.data(), k.size());
            pushJsonValueToLua(L, val, false);
            lua_rawset(L, -3);
        }
    } else {
        lua_pushnil(L);
    }
}

int lLoadObject(lua_State* L) {
    const char* rawPath = luaL_checkstring(L, 1);
    if (rawPath == nullptr || rawPath[0] == '\0') {
        lua_pushnil(L);
        return 1;
    }
    std::string relPath(rawPath);
    std::replace(relPath.begin(), relPath.end(), '\\', '/');
    if (relPath.find("..") != std::string::npos || relPath.front() == '/') {
        lua_pushnil(L);
        return 1;
    }
    std::string jsonText;
    if (auto pakBytes = PakReader::readGlobal(relPath)) {
        jsonText.assign(reinterpret_cast<const char*>(pakBytes->data()), pakBytes->size());
    } else {
        std::ifstream in(hostOf(L).projectRoot() / relPath, std::ios::binary);
        if (!in) {
            lua_pushnil(L);
            return 1;
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        jsonText = ss.str();
    }
    nlohmann::json doc = nlohmann::json::parse(jsonText, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) {
        lua_pushnil(L);
        return 1;
    }
    const std::string scriptPath = doc.value("script", std::string{});
    lua_createtable(L, 0, 8);  // result table
    std::vector<PlutoParamDecl> decls;
    if (!scriptPath.empty()) {
        std::string err;
        const int classRef = hostOf(L).loadClassForObject(scriptPath, err);
        if (classRef != LUA_NOREF) {
            pushRef(L, classRef);
            lua_setmetatable(L, -2);
        }
        std::string src;
        if (auto pakSrc = PakReader::readGlobal(scriptPath)) {
            src.assign(reinterpret_cast<const char*>(pakSrc->data()), pakSrc->size());
        } else {
            std::ifstream sin(hostOf(L).projectRoot() / scriptPath, std::ios::binary);
            if (sin) {
                std::ostringstream ss;
                ss << sin.rdbuf();
                src = ss.str();
            }
        }
        if (!src.empty()) decls = parsePlutoParams(src);
    }
    for (const PlutoParamDecl& d : decls) {
        switch (d.kind) {
            case PlutoParamDecl::Kind::Bool:
                lua_pushboolean(L, d.defaultValue != 0.0f ? 1 : 0);
                break;
            case PlutoParamDecl::Kind::Number:
                lua_pushnumber(L, d.defaultValue);
                break;
            case PlutoParamDecl::Kind::String:
            case PlutoParamDecl::Kind::Prefab:
            case PlutoParamDecl::Kind::Object:
                lua_pushlstring(L, d.defaultString.data(), d.defaultString.size());
                break;
            case PlutoParamDecl::Kind::Vec3:
            case PlutoParamDecl::Kind::Color:
                pushVec3Table(L, d.defaultVec3[0], d.defaultVec3[1], d.defaultVec3[2]);
                break;
            case PlutoParamDecl::Kind::Entity:
                lua_pushnil(L);
                break;
        }
        lua_setfield(L, -2, d.name.c_str());
    }
    if (const auto vals = doc.find("values"); vals != doc.end() && vals->is_object()) {
        for (const auto& [k, v] : vals->items()) {
            bool isVec = false;
            for (const PlutoParamDecl& d : decls) {
                if (d.name == k && (d.kind == PlutoParamDecl::Kind::Vec3 || d.kind == PlutoParamDecl::Kind::Color)) {
                    isVec = true;
                    break;
                }
            }
            pushJsonValueToLua(L, v, isVec);
            lua_setfield(L, -2, k.c_str());
        }
    }
    return 1;
}

int lGetLayer(lua_State* L) {
    if (api(L).getLayer == nullptr) {
        lua_pushinteger(L, 0);
        return 1;
    }
    lua_pushinteger(L, api(L).getLayer(ctx(L), checkEntity(L, 1)));
    return 1;
}

int lSetLayer(lua_State* L) {
    if (api(L).setLayer == nullptr) return pushBool(L, false);
    const Entity e = checkEntity(L, 1);
    const int layer = static_cast<int>(luaL_checkinteger(L, 2));
    return pushBool(L, api(L).setLayer(ctx(L), e, layer) != 0);
}

int lFindLayer(lua_State* L) {
    if (api(L).findLayer == nullptr) {
        lua_pushinteger(L, -1);
        return 1;
    }
    lua_pushinteger(L, api(L).findLayer(ctx(L), luaL_checkstring(L, 1)));
    return 1;
}

int lGetLayerName(lua_State* L) {
    if (api(L).getLayerName == nullptr) {
        lua_pushstring(L, "");
        return 1;
    }
    const char* name = api(L).getLayerName(ctx(L), static_cast<int>(luaL_checkinteger(L, 1)));
    lua_pushstring(L, name != nullptr ? name : "");
    return 1;
}

int lGetLayersCollide(lua_State* L) {
    if (api(L).getLayersCollide == nullptr) return pushBool(L, true);
    const int a = static_cast<int>(luaL_checkinteger(L, 1));
    const int b = static_cast<int>(luaL_checkinteger(L, 2));
    return pushBool(L, api(L).getLayersCollide(ctx(L), a, b) != 0);
}

int lSetLayersCollide(lua_State* L) {
    if (api(L).setLayersCollide != nullptr) {
        const int a = static_cast<int>(luaL_checkinteger(L, 1));
        const int b = static_cast<int>(luaL_checkinteger(L, 2));
        api(L).setLayersCollide(ctx(L), a, b, truthy(L, 3) ? 1 : 0);
    }
    return 0;
}

int lCreateEntity(lua_State* L) {
    if (api(L).createEntity == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    const char* kind = luaL_optstring(L, 1, "Empty");
    const Entity parent = lua_isnumber(L, 2) ? static_cast<Entity>(lua_tointeger(L, 2)) : kNoEntity;
    pushEntity(L, api(L).createEntity(ctx(L), kind, parent));
    return 1;
}

bool readVec3Array(lua_State* L, int idx, std::vector<float>& out) {
    if (!lua_istable(L, idx)) return false;
    const lua_Integer n = luaL_len(L, idx);
    if (n <= 0) return false;
    lua_rawgeti(L, idx, 1);
    const bool nested = lua_istable(L, -1);
    lua_pop(L, 1);
    if (nested) {
        out.reserve(static_cast<std::size_t>(n) * 3);
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, idx, i);
            if (!lua_istable(L, -1)) {
                lua_pop(L, 1);
                return false;
            }
            lua_getfield(L, -1, "x");
            const bool hasNamed = lua_isnumber(L, -1);
            if (hasNamed) {
                const float x = static_cast<float>(lua_tonumber(L, -1));
                lua_getfield(L, -2, "y");
                const float y = static_cast<float>(lua_tonumber(L, -1));
                lua_getfield(L, -3, "z");
                const float z = static_cast<float>(lua_tonumber(L, -1));
                lua_pop(L, 4);
                out.push_back(x);
                out.push_back(y);
                out.push_back(z);
            } else {
                lua_pop(L, 1);
                for (int c = 1; c <= 3; ++c) {
                    lua_rawgeti(L, -1, c);
                    out.push_back(static_cast<float>(lua_tonumber(L, -1)));
                    lua_pop(L, 1);
                }
                lua_pop(L, 1);
            }
        }
        return true;
    }
    if ((n % 3) != 0) return false;
    out.reserve(static_cast<std::size_t>(n));
    for (lua_Integer i = 1; i <= n; ++i) {
        lua_rawgeti(L, idx, i);
        out.push_back(static_cast<float>(lua_tonumber(L, -1)));
        lua_pop(L, 1);
    }
    return true;
}

bool readVec2Array(lua_State* L, int idx, std::vector<float>& out) {
    if (!lua_istable(L, idx)) return false;
    const lua_Integer n = luaL_len(L, idx);
    if (n <= 0) return false;
    lua_rawgeti(L, idx, 1);
    const bool nested = lua_istable(L, -1);
    lua_pop(L, 1);
    if (nested) {
        out.reserve(static_cast<std::size_t>(n) * 2);
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, idx, i);
            if (!lua_istable(L, -1)) {
                lua_pop(L, 1);
                return false;
            }
            lua_rawgeti(L, -1, 1);
            const float u = static_cast<float>(lua_tonumber(L, -1));
            lua_rawgeti(L, -2, 2);
            const float v = static_cast<float>(lua_tonumber(L, -1));
            lua_pop(L, 3);
            out.push_back(u);
            out.push_back(v);
        }
        return true;
    }
    if ((n % 2) != 0) return false;
    out.reserve(static_cast<std::size_t>(n));
    for (lua_Integer i = 1; i <= n; ++i) {
        lua_rawgeti(L, idx, i);
        out.push_back(static_cast<float>(lua_tonumber(L, -1)));
        lua_pop(L, 1);
    }
    return true;
}

int lSetMesh(lua_State* L) {
    if (api(L).setMesh == nullptr) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const Entity e = checkEntity(L, 1);
    std::vector<float> positions;
    if (!readVec3Array(L, 2, positions)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const int vertexCount = static_cast<int>(positions.size() / 3);
    if (!lua_istable(L, 3)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const lua_Integer idxLen = luaL_len(L, 3);
    if (idxLen <= 0 || (idxLen % 3) != 0) {
        lua_pushboolean(L, 0);
        return 1;
    }
    std::vector<std::uint32_t> indices(static_cast<std::size_t>(idxLen));
    for (lua_Integer i = 1; i <= idxLen; ++i) {
        lua_rawgeti(L, 3, i);
        const lua_Integer val = lua_tointeger(L, -1);
        lua_pop(L, 1);
        if (val < 0 || val >= vertexCount) {
            lua_pushboolean(L, 0);
            return 1;
        }
        indices[static_cast<std::size_t>(i - 1)] = static_cast<std::uint32_t>(val);
    }
    std::vector<float> normals;
    const float* normalsPtr = nullptr;
    if (lua_istable(L, 4) && readVec3Array(L, 4, normals) && static_cast<int>(normals.size() / 3) == vertexCount) {
        normalsPtr = normals.data();
    }
    std::vector<float> uvs;
    const float* uvsPtr = nullptr;
    if (lua_istable(L, 5) && readVec2Array(L, 5, uvs) && static_cast<int>(uvs.size() / 2) == vertexCount) {
        uvsPtr = uvs.data();
    }
    const int ok = api(L).setMesh(ctx(L), e, positions.data(), vertexCount, normalsPtr, uvsPtr, indices.data(),
                                  static_cast<int>(indices.size()));
    lua_pushboolean(L, ok != 0 ? 1 : 0);
    return 1;
}

int lSetInstances(lua_State* L) {
    if (api(L).setInstances == nullptr) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const Entity e = checkEntity(L, 1);
    if (lua_isnoneornil(L, 2)) {
        return pushBool(L, api(L).setInstances(ctx(L), e, nullptr, 0, nullptr) != 0);
    }
    if (!lua_istable(L, 2)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const lua_Integer n = luaL_len(L, 2);
    if (n <= 0) {
        return pushBool(L, api(L).setInstances(ctx(L), e, nullptr, 0, nullptr) != 0);
    }
    std::vector<float> matrices(static_cast<std::size_t>(n) * 16, 0.0f);
    for (lua_Integer i = 1; i <= n; ++i) {
        float* m = matrices.data() + static_cast<std::size_t>(i - 1) * 16;
        lua_rawgeti(L, 2, i);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            lua_pushboolean(L, 0);
            return 1;
        }
        const lua_Integer elemLen = luaL_len(L, -1);
        if (elemLen >= 16) {
            for (int k = 1; k <= 16; ++k) {
                lua_rawgeti(L, -1, k);
                m[k - 1] = static_cast<float>(lua_tonumber(L, -1));
                lua_pop(L, 1);
            }
        } else {
            m[0] = 1.0f;
            m[5] = 1.0f;
            m[10] = 1.0f;
            m[15] = 1.0f;
            lua_getfield(L, -1, "x");
            if (lua_isnumber(L, -1)) {
                m[12] = static_cast<float>(lua_tonumber(L, -1));
                lua_getfield(L, -2, "y");
                m[13] = static_cast<float>(lua_tonumber(L, -1));
                lua_getfield(L, -3, "z");
                m[14] = static_cast<float>(lua_tonumber(L, -1));
                lua_pop(L, 3);
            } else {
                lua_pop(L, 1);
                for (int c = 1; c <= 3; ++c) {
                    lua_rawgeti(L, -1, c);
                    m[11 + c] = static_cast<float>(lua_tonumber(L, -1));
                    lua_pop(L, 1);
                }
            }
        }
        lua_pop(L, 1);
    }
    std::vector<float> colors;
    const float* colorsPtr = nullptr;
    if (lua_istable(L, 3) && readVec3Array(L, 3, colors) && static_cast<lua_Integer>(colors.size() / 3) == n) {
        colorsPtr = colors.data();
    }
    return pushBool(L, api(L).setInstances(ctx(L), e, matrices.data(), static_cast<int>(n), colorsPtr) != 0);
}

int lSetVisible(lua_State* L) {
    if (api(L).setVisible == nullptr) return pushBool(L, false);
    const Entity e = checkEntity(L, 1);
    if (lua_isnoneornil(L, 2)) return pushBool(L, api(L).setVisible(ctx(L), e, -1) != 0);
    return pushBool(L, api(L).setVisible(ctx(L), e, lua_toboolean(L, 2) ? 1 : 0) != 0);
}

int lSetEnabled(lua_State* L) {
    if (api(L).setEnabled == nullptr) return pushBool(L, false);
    const Entity e = checkEntity(L, 1);
    if (lua_isnoneornil(L, 2)) return pushBool(L, api(L).setEnabled(ctx(L), e, -1) != 0);
    return pushBool(L, api(L).setEnabled(ctx(L), e, lua_toboolean(L, 2) ? 1 : 0) != 0);
}

int lCursor(lua_State* L) {
    if (api(L).cursor == nullptr) return pushBool(L, false);
    const int cmd = static_cast<int>(luaL_checkinteger(L, 1));
    const int val = lua_isnoneornil(L, 2) ? 0 : (lua_toboolean(L, 2) ? 1 : 0);
    return pushBool(L, api(L).cursor(ctx(L), cmd, val) != 0);
}

int lSetParent(lua_State* L) {
    if (api(L).setParent == nullptr) return pushBool(L, false);
    const Entity child = checkEntity(L, 1);
    const Entity parent = lua_isnoneornil(L, 2) ? kNoEntity : checkEntity(L, 2);
    return pushBool(L, api(L).setParent(ctx(L), child, parent) != 0);
}

int lParentOf(lua_State* L) {
    if (api(L).parentOf == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    pushEntity(L, api(L).parentOf(ctx(L), checkEntity(L, 1)));
    return 1;
}

int lChildrenOf(lua_State* L) {
    lua_newtable(L);
    if (api(L).childrenOf == nullptr) return 1;
    const Entity e = checkEntity(L, 1);
    std::vector<Entity> buf(16);
    const int total = api(L).childrenOf(ctx(L), e, buf.data(), static_cast<int>(buf.size()));
    if (total > static_cast<int>(buf.size())) {
        buf.resize(static_cast<std::size_t>(total));
        api(L).childrenOf(ctx(L), e, buf.data(), total);
    }
    const int n = std::min(total, static_cast<int>(buf.size()));
    for (int i = 0; i < n; ++i) {
        lua_pushinteger(L, static_cast<lua_Integer>(buf[static_cast<std::size_t>(i)]));
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

int lWorldPosition(lua_State* L) {
    float xyz[3]{};
    if (api(L).worldPosition == nullptr || api(L).worldPosition(ctx(L), checkEntity(L, 1), xyz) == 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushnumber(L, xyz[0]);
    lua_pushnumber(L, xyz[1]);
    lua_pushnumber(L, xyz[2]);
    return 3;
}

int lLightControl(lua_State* L) {
    if (api(L).lightControl == nullptr) return pushBool(L, false);
    const Entity e = checkEntity(L, 1);
    const int cmd = static_cast<int>(luaL_checkinteger(L, 2));
    const float vals[3] = {num(L, 3), lua_isnumber(L, 4) ? num(L, 4) : 0.0f, lua_isnumber(L, 5) ? num(L, 5) : 0.0f};
    return pushBool(L, api(L).lightControl(ctx(L), e, cmd, vals) != 0);
}

int lCameraControl(lua_State* L) {
    if (api(L).cameraControl == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    const Entity e = checkEntity(L, 1);
    const int cmd = static_cast<int>(luaL_checkinteger(L, 2));
    const float val = lua_isnumber(L, 3) ? num(L, 3) : 0.0f;
    const int res = api(L).cameraControl(ctx(L), e, cmd, val);
    if (cmd == 1) {
        lua_pushinteger(L, res);
        return 1;
    }
    return pushBool(L, res != 0);
}

int lAngularMotion(lua_State* L) {
    if (api(L).angularMotion == nullptr) {
        lua_pushnil(L);
        return 1;
    }
    const Entity e = checkEntity(L, 1);
    const int cmd = static_cast<int>(luaL_checkinteger(L, 2));
    float xyz[3]{};
    if (cmd == 0) {
        if (api(L).angularMotion(ctx(L), e, 0, xyz) == 0) {
            lua_pushnumber(L, 0.0);
            lua_pushnumber(L, 0.0);
            lua_pushnumber(L, 0.0);
            return 3;
        }
        lua_pushnumber(L, xyz[0]);
        lua_pushnumber(L, xyz[1]);
        lua_pushnumber(L, xyz[2]);
        return 3;
    }
    xyz[0] = num(L, 3);
    xyz[1] = num(L, 4);
    xyz[2] = num(L, 5);
    return pushBool(L, api(L).angularMotion(ctx(L), e, cmd, xyz) != 0);
}

int lOverlapSphere(lua_State* L) {
    lua_newtable(L);
    if (api(L).overlapSphere == nullptr) return 1;
    const float origin[3] = {num(L, 1), num(L, 2), num(L, 3)};
    const float radius = num(L, 4);
    const std::uint32_t mask =
        lua_isnumber(L, 5) ? static_cast<std::uint32_t>(lua_tointeger(L, 5)) : 0xFFFFFFFFu;
    std::vector<Entity> buf(32);
    const int total = api(L).overlapSphere(ctx(L), origin, radius, mask, buf.data(), static_cast<int>(buf.size()));
    if (total > static_cast<int>(buf.size())) {
        buf.resize(static_cast<std::size_t>(total));
        api(L).overlapSphere(ctx(L), origin, radius, mask, buf.data(), total);
    }
    const int n = std::min(total, static_cast<int>(buf.size()));
    for (int i = 0; i < n; ++i) {
        lua_pushinteger(L, static_cast<lua_Integer>(buf[static_cast<std::size_t>(i)]));
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

int lSoundControl(lua_State* L) {
    if (api(L).soundControl == nullptr) return pushBool(L, false);
    const int cmd = static_cast<int>(luaL_checkinteger(L, 1));
    if (cmd == 0) {
        const char* clip = luaL_checkstring(L, 2);
        const float pos[3] = {num(L, 3), num(L, 4), num(L, 5)};
        const float vol = lua_isnumber(L, 6) ? num(L, 6) : 1.0f;
        return pushBool(L, api(L).soundControl(ctx(L), kNoEntity, 0, clip, pos, vol) != 0);
    }
    const Entity e = checkEntity(L, 2);
    const float val = num(L, 3);
    return pushBool(L, api(L).soundControl(ctx(L), e, cmd, nullptr, nullptr, val) != 0);
}

int lSetTexture(lua_State* L) {
    if (api(L).setTexture == nullptr) return pushBool(L, false);
    const Entity e = checkEntity(L, 1);
    const int w = static_cast<int>(luaL_checkinteger(L, 2));
    const int h = static_cast<int>(luaL_checkinteger(L, 3));
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return pushBool(L, false);
    const std::size_t need = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4;
    if (lua_isstring(L, 4)) {
        std::size_t len = 0;
        const char* s = lua_tolstring(L, 4, &len);
        if (len < need) return pushBool(L, false);
        return pushBool(L, api(L).setTexture(ctx(L), e, w, h, reinterpret_cast<const std::uint8_t*>(s)) != 0);
    }
    if (!lua_istable(L, 4)) return pushBool(L, false);
    const lua_Integer n = luaL_len(L, 4);
    if (n < static_cast<lua_Integer>(need)) return pushBool(L, false);
    std::vector<std::uint8_t> rgba(need);
    for (std::size_t i = 0; i < need; ++i) {
        lua_rawgeti(L, 4, static_cast<lua_Integer>(i + 1));
        const lua_Integer v = lua_tointeger(L, -1);
        lua_pop(L, 1);
        rgba[i] = static_cast<std::uint8_t>(std::clamp<lua_Integer>(v, 0, 255));
    }
    return pushBool(L, api(L).setTexture(ctx(L), e, w, h, rgba.data()) != 0);
}

const luaL_Reg kEngine[] = {
    {"log", lLog}, {"find", lFind}, {"findAll", lFindAll}, {"name", lName},
    {"getTransform", lGetTransform}, {"setTransform", lSetTransform}, {"keyDown", lKeyDown}, {"time", lTime},
    {"getVelocity", lGetVelocity}, {"setVelocity", lSetVelocity}, {"addForce", lAddForce}, {"raycast", lRaycast},
    {"clone", lClone}, {"destroy", lDestroy}, {"mouseDown", lMouseDown}, {"mouseDelta", lMouseDelta},
    {"mousePosition", lMousePosition}, {"parameter", lParameter}, {"sound", lSound}, {"spawn", lSpawn},
    {"animation", lAnimation}, {"animationBlend", lAnimationBlend}, {"animParam", lAnimParam}, {"animState", lAnimState},
    {"character", lCharacter}, {"drawRect", lDrawRect}, {"drawText", lDrawText}, {"drawTextAligned", lDrawTextAligned},
    {"drawImage", lDrawImage}, {"drawTextFont", lDrawTextFont}, {"audioBus", lAudioBus}, {"uiDocument", lUiDocument},
    {"screenSize", lScreenSize}, {"loadScene", lLoadScene}, {"setMaterial", lSetMaterial}, {"setColor", lSetColor},
    {"inputEdge", lInputEdge}, {"ui", lUi}, {"uiStyle", lUiStyle}, {"particles", lParticles}, {"debugDraw", lDebugDraw},
    {"findPath", lFindPath}, {"navigation", lNavigation}, {"input", lInput}, {"saveNumber", lSaveNumber},
    {"loadNumber", lLoadNumber}, {"saveText", lSaveText}, {"loadText", lLoadText}, {"save", lSave},
    {"vehicle", lVehicle}, {"vehicleSpeed", lVehicleSpeed}, {"ragdoll", lRagdoll}, {"localize", lLocalize},
    {"gameMenu", lGameMenu}, {"timeline", lTimeline}, {"names", lNames}, {"network", lNetwork}, {"rpc", lRpc},
    {"netEntity", lNetEntity}, {"netValue", lNetValue}, {"sprite2d", lSprite2d},
    {"getTag", lGetTag}, {"setTag", lSetTag}, {"findWithTag", lFindWithTag}, {"findAllWithTag", lFindAllWithTag},
    {"getLayer", lGetLayer}, {"setLayer", lSetLayer}, {"findLayer", lFindLayer}, {"getLayerName", lGetLayerName},
    {"getLayersCollide", lGetLayersCollide}, {"setLayersCollide", lSetLayersCollide},
    {"loadObject", lLoadObject}, {"createEntity", lCreateEntity}, {"setMesh", lSetMesh},
    {"setInstances", lSetInstances}, {"setVisible", lSetVisible}, {"setEnabled", lSetEnabled}, {"cursor", lCursor},
    {"setParent", lSetParent}, {"parentOf", lParentOf}, {"childrenOf", lChildrenOf}, {"worldPosition", lWorldPosition},
    {"lightControl", lLightControl}, {"cameraControl", lCameraControl}, {"angularMotion", lAngularMotion},
    {"overlapSphere", lOverlapSphere}, {"soundControl", lSoundControl}, {"setTexture", lSetTexture},
    {nullptr, nullptr},
};

// ---- Sandbox ----------------------------------------------------------------------------------

std::string readFile(const std::filesystem::path& path, bool& ok) {
    std::ifstream in(path, std::ios::binary);
    ok = static_cast<bool>(in);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

bool safeRelative(std::string_view relative) {
    if (relative.empty() || relative.front() == '/' || relative.front() == '\\') return false;
    if (relative.find(':') != std::string_view::npos) return false;
    const std::filesystem::path p(relative);
    return std::none_of(p.begin(), p.end(), [](const std::filesystem::path& part) { return part == ".."; });
}

/// Compiles Pluto (Lua 5.4.8) source text and pushes the chunk onto the stack (text-only sandbox).
bool compileAndLoad(lua_State* L, std::string_view code, const std::string& chunkName, int envIdx, bool,
                    std::string& error) {
    const std::string preprocessed = preprocessPlutoSource(code);
    const int status = luaL_loadbufferx(L, preprocessed.data(), preprocessed.size(), chunkName.c_str(), "t");
    if (status != LUA_OK) {
        const char* msg = lua_tostring(L, -1);
        error = msg != nullptr ? msg : "failed to compile Pluto chunk";
        lua_pop(L, 1);
        return false;
    }
    if (envIdx != 0) {
        lua_pushvalue(L, envIdx);
        lua_setupvalue(L, -2, 1);
    }
    return true;
}

/// require("util.math") loads Scripts/util/math.pluto (or .pluto) once and returns what it returned.
int lRequire(lua_State* L) {
    std::string name = luaL_checkstring(L, 1);
    lua_getfield(L, LUA_REGISTRYINDEX, "lumora.modules");
    lua_getfield(L, -1, name.c_str());
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    std::string base = name;
    std::replace(base.begin(), base.end(), '.', '/');
    std::string relative = "Scripts/" + base + ".pluto";
    if (!safeRelative(relative)) {
        luaL_error(L, "require: invalid module name '%s'", name.c_str());
    }

    // 1. Check mounted encrypted Game.lpak first (supports stripped binary bytecode).
    for (const char* ext : {".pluto", ".lua"}) {
        const std::string candidate = "Scripts/" + base + ext;
        bool isBytecode = false;
        if (auto pakBytes = PakReader::readGlobal(candidate, &isBytecode)) {
            const std::string chunk = "@" + candidate;
            const int status = luaL_loadbufferx(L, reinterpret_cast<const char*>(pakBytes->data()), pakBytes->size(),
                                                chunk.c_str(), isBytecode ? "b" : "t");
            if (status != LUA_OK) lua_error(L);
            lua_call(L, 0, 1);
            if (lua_isnil(L, -1)) {
                lua_pop(L, 1);
                lua_pushboolean(L, 1);
            }
            lua_pushvalue(L, -1);
            lua_setfield(L, -3, name.c_str());
            return 1;
        }
    }

    bool ok = false;
    std::string code = readFile(hostOf(L).projectRoot() / relative, ok);
    if (!ok) {
        relative = "Scripts/" + base + ".lua";
        code = readFile(hostOf(L).projectRoot() / relative, ok);
    }
    if (!ok) {
        luaL_error(L, "require: %s not found", relative.c_str());
    }
    const std::string chunk = "@" + relative;
    std::string err;
    if (!compileAndLoad(L, code, chunk, 0, hostOf(L).nativeCodeGenActive(), err)) {
        lua_pushlstring(L, err.data(), err.size());
        lua_error(L);
    }
    lua_call(L, 0, 1);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
    }
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, name.c_str());
    return 1;
}

int traceback(lua_State* L) {
    const char* message = lua_tostring(L, 1);
    if (message == nullptr) {
        if (luaL_callmeta(L, 1, "__tostring") && lua_type(L, -1) == LUA_TSTRING) {
            message = lua_tostring(L, -1);
        } else {
            message = lua_pushfstring(L, "(error object is a %s value)", luaL_typename(L, 1));
        }
    }
    luaL_traceback(L, L, message, 1);
    return 1;
}

void watchdogHook(lua_State* L, lua_Debug*) {
    if (hostOf(L).overDeadline()) luaL_error(L, "the script ran for too long (an endless loop?)");
}

int stackDepth(lua_State* L) {
    int depth = 0;
    lua_Debug ar{};
    while (lua_getstack(L, depth, &ar)) ++depth;
    return depth;
}

// ---- Pluto Debugger state & single-step callback ----------------------------------------------

struct LuaDebugState {
    std::mutex mutex;
    std::unordered_map<std::string, std::set<int>> breakpoints;
    pluto_debug::PauseHandler handler;
    pluto_debug::Action stepMode = pluto_debug::Action::Continue;
    int stepDepth = 0;
    std::string stepOutOriginFile;
    int stepOutOriginLine = 0;
    std::string lastFile;
    int lastLine = 0;
    int lastDepth = -1;
    bool stopped = false;
};

LuaDebugState& debugState() {
    static LuaDebugState s;
    return s;
}

bool debuggerActive() {
    auto& d = debugState();
    std::scoped_lock lock(d.mutex);
    if (!d.handler || d.stopped) return false;
    return !d.breakpoints.empty() || d.stepMode != pluto_debug::Action::Continue;
}

std::string formatLuaValue(lua_State* L, int idx) {
    const int absIdx = lua_absindex(L, idx);
    const int t = lua_type(L, absIdx);
    switch (t) {
        case LUA_TNIL: return "nil";
        case LUA_TBOOLEAN: return lua_toboolean(L, absIdx) ? "true" : "false";
        case LUA_TNUMBER: {
            const double v = lua_tonumber(L, absIdx);
            if (std::isfinite(v) && std::floor(v) == v && std::abs(v) < 1e15) {
                return std::to_string(static_cast<long long>(v));
            }
            return std::format("{:.4g}", v);
        }
        case LUA_TSTRING: {
            std::size_t len = 0;
            const char* s = lua_tolstring(L, absIdx, &len);
            std::string out(s, std::min<std::size_t>(len, 80));
            if (len > 80) out += "...";
            return "\"" + out + "\"";
        }
        case LUA_TFUNCTION: return "function";
        case LUA_TTABLE: {
            // Detect vec3 tables ({ x, y, z } numbers) for readable display.
            lua_getfield(L, absIdx, "x");
            lua_getfield(L, absIdx, "y");
            lua_getfield(L, absIdx, "z");
            const bool isVec = lua_isnumber(L, -3) && lua_isnumber(L, -2) && lua_isnumber(L, -1);
            if (isVec) {
                const double x = lua_tonumber(L, -3), y = lua_tonumber(L, -2), z = lua_tonumber(L, -1);
                lua_pop(L, 3);
                return std::format("vec3({:.3g}, {:.3g}, {:.3g})", x, y, z);
            }
            lua_pop(L, 3);
            const auto n = static_cast<int>(lua_rawlen(L, absIdx));
            return n > 0 ? std::format("table[{}]", n) : std::string("table");
        }
        default: return lua_typename(L, t);
    }
}

void debugStepCallback(lua_State* L, lua_Debug* ar) {
    if (hostOf(L).overDeadline()) luaL_error(L, "the script ran for too long (an endless loop?)");
    if (ar == nullptr || ar->event != LUA_HOOKLINE) return;
    lua_Debug info = *ar;
    if (!lua_getinfo(L, "Snl", &info)) return;
    if (info.source == nullptr || info.source[0] != '@' || info.currentline <= 0) return;

    PlutoHost& host = hostOf(L);
    const std::string fileKey = pluto_debug::keyOf(host.projectRoot() / (info.source + 1));
    const int line = info.currentline;
    const int depth = stackDepth(L);

    pluto_debug::PauseHandler handler;
    bool shouldPause = false;
    {
        auto& d = debugState();
        std::scoped_lock lock(d.mutex);
        if (!d.handler || d.stopped) return;
        // Deduplicate multiple bytecode instructions belonging to the same source line.
        if (fileKey == d.lastFile && line == d.lastLine && depth == d.lastDepth) return;
        d.lastFile = fileKey;
        d.lastLine = line;
        d.lastDepth = depth;

        const auto bpIt = d.breakpoints.find(fileKey);
        const bool hitBp = bpIt != d.breakpoints.end() && bpIt->second.contains(line);
        bool hitStep = false;
        if (d.stepMode == pluto_debug::Action::StepInto) {
            hitStep = true;
        } else if (d.stepMode == pluto_debug::Action::StepOver && depth <= d.stepDepth) {
            hitStep = true;
        } else if (d.stepMode == pluto_debug::Action::StepOut && depth < d.stepDepth) {
            // Skip any remaining return-value store on the caller's call line so StepOut lands on the next line.
            if (!(fileKey == d.stepOutOriginFile && line == d.stepOutOriginLine)) {
                hitStep = true;
            }
        }
        if (hitBp || hitStep) {
            shouldPause = true;
            handler = d.handler;
        }
    }
    if (!shouldPause) return;

    // Build PauseState: stack trace, local variables, and `self` fields.
    pluto_debug::PauseState state;
    state.file = fileKey;
    state.line = line;
    for (int level = 0; level < 32; ++level) {
        lua_Debug f{};
        if (!lua_getstack(L, level, &f)) break;
        if (!lua_getinfo(L, "Snl", &f)) break;
        pluto_debug::StackFrame sf;
        if (f.source != nullptr && f.source[0] == '@') {
            sf.file = pluto_debug::keyOf(host.projectRoot() / (f.source + 1));
        } else {
            sf.file = f.short_src;
        }
        sf.function = (f.name != nullptr && f.name[0] != '\0') ? f.name : "<chunk>";
        sf.line = f.currentline;
        state.stack.push_back(std::move(sf));
    }
    lua_Debug topAr{};
    if (lua_getstack(L, 0, &topAr)) {
        for (int i = 1; i <= 64; ++i) {
            const char* name = lua_getlocal(L, &topAr, i);
            if (name == nullptr) break;
            if (name[0] != '(') {  // skip internal temporaries
                const int t = lua_type(L, -1);
                state.locals.push_back({name, lua_typename(L, t), formatLuaValue(L, -1)});
                if (std::string_view(name) == "self" && t == LUA_TTABLE) {
                    lua_pushnil(L);
                    int count = 0;
                    while (lua_next(L, -2) != 0 && count < 64) {
                        if (lua_type(L, -2) == LUA_TSTRING) {
                            const char* k = lua_tostring(L, -2);
                            if (k != nullptr && k[0] != '_') {
                                state.selfFields.push_back(
                                    {k, lua_typename(L, lua_type(L, -1)), formatLuaValue(L, -1)});
                                ++count;
                            }
                        }
                        lua_pop(L, 1);  // value
                    }
                    if (count >= 64) lua_pop(L, 1);  // remaining key
                    std::sort(state.selfFields.begin(), state.selfFields.end(),
                              [](const pluto_debug::LocalVar& a, const pluto_debug::LocalVar& b) { return a.name < b.name; });
                }
            }
            lua_pop(L, 1);
        }
    }

    // Suspend watchdog while paused at the breakpoint.
    const auto pauseStart = std::chrono::steady_clock::now();
    const pluto_debug::Action action = handler(state);
    host.extendDeadline(std::chrono::steady_clock::now() - pauseStart);

    // Record caller's line if stepping out so we land on the line AFTER the call.
    std::string callerFile;
    int callerLine = 0;
    if (action == pluto_debug::Action::StepOut) {
        lua_Debug caller{};
        if (lua_getstack(L, 1, &caller) && lua_getinfo(L, "Sl", &caller) &&
            caller.source != nullptr && caller.source[0] == '@') {
            callerFile = pluto_debug::keyOf(host.projectRoot() / (caller.source + 1));
            callerLine = caller.currentline;
        }
    }

    auto& d = debugState();
    std::scoped_lock lock(d.mutex);
    d.stepOutOriginFile.clear();
    d.stepOutOriginLine = 0;
    switch (action) {
        case pluto_debug::Action::Continue:
            d.stepMode = pluto_debug::Action::Continue;
            break;
        case pluto_debug::Action::StepInto:
            d.stepMode = pluto_debug::Action::StepInto;
            d.stepDepth = depth;
            break;
        case pluto_debug::Action::StepOver:
            d.stepMode = pluto_debug::Action::StepOver;
            d.stepDepth = depth;
            break;
        case pluto_debug::Action::StepOut:
            d.stepMode = pluto_debug::Action::StepOut;
            d.stepDepth = depth;
            d.stepOutOriginFile = std::move(callerFile);
            d.stepOutOriginLine = callerLine;
            break;
        case pluto_debug::Action::Stop:
            d.stepMode = pluto_debug::Action::Continue;
            d.stopped = true;
            break;
    }
}

/// lua_Alloc with a budget: growing past the limit fails (Pluto raises "not enough memory" in the
/// script); shrinking and freeing always work.
void* limitedAlloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize) {
    auto& memory = *static_cast<PlutoHost::Memory*>(ud);
    const std::size_t old = ptr != nullptr ? osize : 0;  // without ptr, osize is a type tag
    if (nsize == 0) {
        std::free(ptr);
        memory.used -= old;
        return nullptr;
    }
    if (nsize > old && memory.used - old + nsize > memory.limit) return nullptr;
    void* grown = std::realloc(ptr, nsize);
    if (grown != nullptr) memory.used = memory.used - old + nsize;
    return grown;
}

int panic(lua_State* L) {
    const char* message = lua_tostring(L, -1);
    std::fprintf(stderr, "Pluto: unprotected error: %s\n", message != nullptr ? message : "(not a string)");
    return 0;
}

/// Sandboxed load(source [, chunkname [, mode [, env]]]): source text only, rejects binary chunks.
int lLoad(lua_State* L) {
    std::size_t len = 0;
    const char* src = luaL_checklstring(L, 1, &len);
    const char* chunk = luaL_optstring(L, 2, "=(load)");
    // Reject binary chunks unconditionally (even if caller passed mode "b").
    if (len > 0 && static_cast<unsigned char>(src[0]) == 27u) {
        lua_pushnil(L);
        lua_pushliteral(L, "attempt to load a binary chunk (mode is 't')");
        return 2;
    }
    if (lua_isstring(L, 3)) {
        const char* mode = lua_tostring(L, 3);
        if (mode != nullptr && std::strchr(mode, 't') == nullptr) {
            lua_pushnil(L);
            lua_pushliteral(L, "attempt to load a binary chunk (mode is 't')");
            return 2;
        }
    }
    const int envIdx = (lua_gettop(L) >= 4 && lua_istable(L, 4)) ? 4 : 0;
    std::string err;
    if (!compileAndLoad(L, std::string_view(src, len), chunk, envIdx, false, err)) {
        lua_pushnil(L);
        lua_pushlstring(L, err.data(), err.size());
        return 2;
    }
    return 1;
}

} // namespace

// ---- PlutoHost ----------------------------------------------------------------------------------

PlutoHost::PlutoHost(const script::EngineApi* api, std::filesystem::path projectRoot) : api_(api), root_(std::move(projectRoot)) {
    L_ = lua_newstate(limitedAlloc, &memory_, luaL_makeseed(nullptr));
    if (L_ == nullptr) return;
    *static_cast<PlutoHost**>(lua_getextraspace(L_)) = this;
    lua_atpanic(L_, panic);

    // Open ONLY safe standard libraries (no io, os, package, debug).
    static const luaL_Reg kSafeLibs[] = {
        {LUA_GNAME, luaopen_base},
        {LUA_TABLIBNAME, luaopen_table},
        {LUA_STRLIBNAME, luaopen_string},
        {LUA_MATHLIBNAME, luaopen_math},
        {LUA_UTF8LIBNAME, luaopen_utf8},
        {LUA_COLIBNAME, luaopen_coroutine},
        {LUA_OSLIBNAME, luaopen_os},
        {nullptr, nullptr},
    };
    for (const luaL_Reg* lib = kSafeLibs; lib->func != nullptr; ++lib) {
        luaL_requiref(L_, lib->name, lib->func, 1);
        lua_pop(L_, 1);
    }
    // Strip unsafe globals, string.dump, and all process/file functions from `os` (keep clock/time/date/difftime).
    for (const char* blocked : {"dofile", "loadfile", "collectgarbage"}) {
        lua_pushnil(L_);
        lua_setglobal(L_, blocked);
    }
    lua_getglobal(L_, "os");
    if (lua_istable(L_, -1)) {
        for (const char* blocked : {"execute", "exit", "getenv", "remove", "rename", "setlocale", "tmpname"}) {
            lua_pushnil(L_);
            lua_setfield(L_, -2, blocked);
        }
    }
    lua_pop(L_, 1);
    lua_getglobal(L_, "string");
    if (lua_istable(L_, -1)) {
        lua_pushnil(L_);
        lua_setfield(L_, -2, "dump");
    }
    lua_pop(L_, 1);

    lua_pushcfunction(L_, lLoad);
    lua_setglobal(L_, "load");
    lua_newtable(L_);
    lua_setfield(L_, LUA_REGISTRYINDEX, "lumora.modules");
    lua_pushcfunction(L_, lRequire);
    lua_setglobal(L_, "require");

    // Prelude: returns the `lumora` table used to build classes and instances.
    std::string error;
    lua_pushcfunction(L_, traceback);
    if (!compileAndLoad(L_, std::string_view(kPrelude, sizeof kPrelude - 1), "=PlutoPrelude.pluto", 0, false, error)) {
        api_->log(api_->context, 2, error.c_str());
        lua_pop(L_, 1);
        return;
    }
    lua_newtable(L_);
    luaL_setfuncs(L_, kEngine, 0);
    deadline_ = std::chrono::steady_clock::now() + timeLimit_;
    lua_sethook(L_, watchdogHook, LUA_MASKCOUNT, 10000);
    if (lua_pcall(L_, 1, 1, -3) != LUA_OK) {
        const char* msg = lua_tostring(L_, -1);
        api_->log(api_->context, 2, msg != nullptr ? msg : "Pluto prelude failed");
        lua_pop(L_, 2);
        return;
    }
    lua_setfield(L_, LUA_REGISTRYINDEX, "lumora.host");
    lua_pop(L_, 1);  // traceback

    // Generational GC: collects short-lived per-frame vec3/table temporaries in microseconds
    // instead of scanning the entire live heap, eliminating GC frame-time spikes.
    lua_gc(L_, LUA_GCGEN, 20, 100);
    // Cache traceback C-function in the registry & keep watchdog hook installed persistently.
    lua_pushcfunction(L_, traceback);
    lua_setfield(L_, LUA_REGISTRYINDEX, "lumora.traceback");
    lua_sethook(L_, watchdogHook, LUA_MASKCOUNT, 20000);
    ready_ = true;
}

PlutoHost::~PlutoHost() {
    if (L_ != nullptr) lua_close(L_);
}

void PlutoHost::stepGarbageCollector(int kbBudget) noexcept {
    if (L_ != nullptr && kbBudget > 0) {
        lua_gc(L_, LUA_GCSTEP, kbBudget);
    }
}

void PlutoHost::collectGarbage() noexcept {
    if (L_ != nullptr) {
        lua_gc(L_, LUA_GCCOLLECT, 0);
    }
}

bool PlutoHost::protectedCall(int args, int results, std::string& error) {
    const bool debugging = debuggerActive();
    if (debugging) {
        auto& d = debugState();
        std::scoped_lock lock(d.mutex);
        d.lastFile.clear();
        d.lastLine = 0;
        d.lastDepth = -1;
        lua_sethook(L_, debugStepCallback, LUA_MASKLINE | LUA_MASKCOUNT, 20000);
    }

    const int base = lua_gettop(L_) - args;  // the function's index
    lua_getfield(L_, LUA_REGISTRYINDEX, "lumora.traceback");
    lua_insert(L_, base);
    deadline_ = std::chrono::steady_clock::now() + timeLimit_;
    const int status = lua_pcall(L_, args, results, base);
    if (debugging) {
        lua_sethook(L_, watchdogHook, LUA_MASKCOUNT, 20000);
    }
    lua_remove(L_, base);
    if (status != LUA_OK) {
        error = lua_tostring(L_, -1) != nullptr ? lua_tostring(L_, -1) : "unknown Pluto error";
        lua_pop(L_, 1);
        return false;
    }
    return true;
}

bool PlutoHost::run(const std::string& code, std::string& error) {
    if (L_ == nullptr) {
        error = "Pluto is not available";
        return false;
    }
    if (!compileAndLoad(L_, code, "=chunk", 0, codeGenReady_ && !debuggerActive(), error)) return false;
    if (!protectedCall(0, 0, error)) {
        lua_gc(L_, LUA_GCCOLLECT, 0);
        return false;
    }
    return true;
}

int PlutoHost::loadClass(const std::string& file, std::string& error) {
    if (const auto it = classes_.find(file); it != classes_.end()) return it->second.ref;
    if (!safeRelative(file)) {
        error = std::format("'{}' must be a path inside the project", file);
        return LUA_NOREF;
    }
    const std::string chunk = "@" + file;
    std::filesystem::file_time_type modified{};
    bool loadedFromPak = false;
    bool isBytecode = false;
    if (auto pakBytes = PakReader::readGlobal(file, &isBytecode)) {
        const int status = luaL_loadbufferx(L_, reinterpret_cast<const char*>(pakBytes->data()), pakBytes->size(),
                                            chunk.c_str(), isBytecode ? "b" : "t");
        if (status != LUA_OK) {
            const char* msg = lua_tostring(L_, -1);
            error = msg != nullptr ? msg : "bytecode load error";
            lua_pop(L_, 1);
            classes_[file] = {LUA_NOREF, modified};
            return LUA_NOREF;
        }
        loadedFromPak = true;
    }
    if (!loadedFromPak) {
        const std::filesystem::path path = root_ / file;
        bool ok = false;
        const std::string code = readFile(path, ok);
        if (!ok) {
            error = std::format("{} not found", file);
            return LUA_NOREF;
        }
        std::error_code ec;
        modified = std::filesystem::last_write_time(path, ec);

        const bool compileNative = codeGenReady_ && !debuggerActive();
        if (!compileAndLoad(L_, code, chunk, 0, compileNative, error)) {
            classes_[file] = {LUA_NOREF, modified};  // remembered so the editor only reports it again after a change
            return LUA_NOREF;
        }
    }
    int envRef = LUA_NOREF;
    lua_getfield(L_, LUA_REGISTRYINDEX, "lumora.host");
    lua_getfield(L_, -1, "makeScriptEnv");
    lua_remove(L_, -2);
    if (lua_isfunction(L_, -1) && protectedCall(0, 1, error)) {
        lua_pushvalue(L_, -1);
        envRef = takeRef(L_);
        lua_setupvalue(L_, -2, 1);  // set _ENV of loaded chunk
    } else {
        lua_pop(L_, 1);
    }
    if (!protectedCall(0, 1, error)) {
        if (envRef != LUA_NOREF) releaseRef(L_, envRef);
        classes_[file] = {LUA_NOREF, modified};
        return LUA_NOREF;
    }
    // lumora.class(result, file, env)
    lua_getfield(L_, LUA_REGISTRYINDEX, "lumora.host");
    lua_getfield(L_, -1, "class");
    lua_remove(L_, -2);
    lua_insert(L_, -2);
    lua_pushstring(L_, file.c_str());
    if (envRef != LUA_NOREF) {
        pushRef(L_, envRef);
        releaseRef(L_, envRef);
    } else {
        lua_pushnil(L_);
    }
    if (!protectedCall(3, 1, error)) {
        classes_[file] = {LUA_NOREF, modified};
        return LUA_NOREF;
    }
    const int ref = takeRef(L_);
    classes_[file] = {ref, modified};
    return ref;
}

std::unique_ptr<PlutoInstance> PlutoHost::create(const std::string& file, Entity entity, std::string& error) {
    if (L_ == nullptr || !ready_) {
        error = "Pluto is not available";
        return nullptr;
    }
    const bool cachedFailure = classes_.contains(file) && classes_[file].ref == LUA_NOREF;
    const int classRef = loadClass(file, error);
    if (classRef == LUA_NOREF) {
        if (cachedFailure && error.empty()) error = std::format("{} failed to load (fix it and save)", file);
        return nullptr;
    }
    lua_getfield(L_, LUA_REGISTRYINDEX, "lumora.host");
    lua_getfield(L_, -1, "new");
    lua_remove(L_, -2);
    pushRef(L_, classRef);
    lua_pushinteger(L_, static_cast<lua_Integer>(entity));
    if (!protectedCall(2, 1, error)) return nullptr;
    const int ref = takeRef(L_);
    return std::unique_ptr<PlutoInstance>(new PlutoInstance(*this, ref, file));
}

void PlutoHost::applyExports(PlutoInstance& instance, std::string_view parameters, std::string_view exportedJson,
                           const std::function<script::Entity(std::string_view)>& resolveEntity) {
    if (L_ == nullptr || !ready_ || instance.ref_ == LUA_NOREF) return;

    std::string source;
    if (auto pakBytes = PakReader::readGlobal(instance.file_)) {
        source.assign(reinterpret_cast<const char*>(pakBytes->data()), pakBytes->size());
    } else {
        std::ifstream in(root_ / instance.file_, std::ios::binary);
        if (in) {
            std::ostringstream ss;
            ss << in.rdbuf();
            source = ss.str();
        }
    }
    const std::vector<PlutoParamDecl> decls = source.empty() ? std::vector<PlutoParamDecl>{} : parsePlutoParams(source);

    pushRef(L_, instance.ref_);  // stack: [self]
    for (const PlutoParamDecl& d : decls) {
        switch (d.kind) {
            case PlutoParamDecl::Kind::Bool:
                lua_pushboolean(L_, d.defaultValue != 0.0f ? 1 : 0);
                break;
            case PlutoParamDecl::Kind::Number:
                lua_pushnumber(L_, d.defaultValue);
                break;
            case PlutoParamDecl::Kind::String:
            case PlutoParamDecl::Kind::Prefab:
            case PlutoParamDecl::Kind::Object:
                lua_pushlstring(L_, d.defaultString.data(), d.defaultString.size());
                break;
            case PlutoParamDecl::Kind::Vec3:
            case PlutoParamDecl::Kind::Color:
                pushVec3Table(L_, d.defaultVec3[0], d.defaultVec3[1], d.defaultVec3[2]);
                break;
            case PlutoParamDecl::Kind::Entity:
                if (resolveEntity && !d.defaultString.empty()) {
                    const Entity e = resolveEntity(d.defaultString);
                    if (e != kNoEntity) lua_pushnumber(L_, static_cast<double>(e));
                    else lua_pushnil(L_);
                } else {
                    lua_pushnil(L_);
                }
                break;
        }
        lua_setfield(L_, -2, d.name.c_str());
    }

    // Apply legacy `parameters` ("speed=4, flag=1")
    auto trim = [](std::string_view v) {
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.remove_suffix(1);
        return v;
    };
    std::string_view rest = parameters;
    while (!rest.empty()) {
        const std::size_t end = rest.find_first_of(",;");
        const std::string_view item = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
        const std::size_t eq = item.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string key(trim(item.substr(0, eq)));
        const std::string valStr(trim(item.substr(eq + 1)));
        if (key.empty() || valStr.empty()) continue;
        char* endPtr = nullptr;
        const double numVal = std::strtod(valStr.c_str(), &endPtr);
        if (endPtr == valStr.c_str() || *endPtr != '\0') continue;
        bool isBool = false;
        for (const PlutoParamDecl& d : decls) {
            if (d.name == key && d.kind == PlutoParamDecl::Kind::Bool) {
                isBool = true;
                break;
            }
        }
        if (isBool) lua_pushboolean(L_, numVal != 0.0 ? 1 : 0);
        else lua_pushnumber(L_, numVal);
        lua_setfield(L_, -2, key.c_str());
    }

    // Apply typed JSON overrides (`exportedJson`)
    if (!exportedJson.empty()) {
        const nlohmann::json ov = nlohmann::json::parse(exportedJson, nullptr, false);
        if (ov.is_object()) {
            for (const auto& [k, v] : ov.items()) {
                PlutoParamDecl::Kind kind = PlutoParamDecl::Kind::String;
                bool hasDecl = false;
                for (const PlutoParamDecl& d : decls) {
                    if (d.name == k) {
                        kind = d.kind;
                        hasDecl = true;
                        break;
                    }
                }
                if (hasDecl && kind == PlutoParamDecl::Kind::Entity) {
                    if (v.is_string() && resolveEntity) {
                        const Entity e = resolveEntity(v.get<std::string>());
                        if (e != kNoEntity) lua_pushnumber(L_, static_cast<double>(e));
                        else lua_pushnil(L_);
                    } else {
                        lua_pushnil(L_);
                    }
                } else {
                    const bool preferVec = hasDecl && (kind == PlutoParamDecl::Kind::Vec3 || kind == PlutoParamDecl::Kind::Color);
                    pushJsonValueToLua(L_, v, preferVec);
                }
                lua_setfield(L_, -2, k.c_str());
            }
        }
    }
    lua_pop(L_, 1);  // pop self
}

bool PlutoHost::rebindInstance(PlutoInstance& instance, std::string& error) {
    if (L_ == nullptr || !ready_ || instance.ref_ == LUA_NOREF) {
        error = "Pluto is not available";
        return false;
    }
    const int classRef = loadClass(instance.file_, error);
    if (classRef == LUA_NOREF) return false;
    pushRef(L_, instance.ref_);
    pushRef(L_, classRef);
    lua_setmetatable(L_, -2);
    lua_pop(L_, 1);
    return true;
}

double PlutoHost::gcMemoryKiB() const noexcept {
    if (L_ == nullptr) return 0.0;
    const int kb = lua_gc(L_, LUA_GCCOUNT, 0);
    const int rem = lua_gc(L_, LUA_GCCOUNTB, 0);
    return static_cast<double>(kb) + static_cast<double>(rem) / 1024.0;
}

std::vector<std::string> PlutoHost::changedFiles() {
    std::vector<std::string> changed;
    for (auto it = classes_.begin(); it != classes_.end();) {
        std::error_code ec;
        const auto modified = std::filesystem::last_write_time(root_ / it->first, ec);
        if (!ec && modified != it->second.modified) {
            changed.push_back(it->first);
            if (it->second.ref != LUA_NOREF) releaseRef(L_, it->second.ref);
            it = classes_.erase(it);
        } else {
            ++it;
        }
    }
    if (!changed.empty()) {
        // Modules loaded with require() are reloaded too.
        lua_newtable(L_);
        lua_setfield(L_, LUA_REGISTRYINDEX, "lumora.modules");
    }
    return changed;
}

bool PlutoHost::invalidateFile(const std::string& file) {
    if (L_ == nullptr) return false;
    bool removed = false;
    if (const auto it = classes_.find(file); it != classes_.end()) {
        if (it->second.ref != LUA_NOREF) releaseRef(L_, it->second.ref);
        classes_.erase(it);
        removed = true;
    }
    lua_newtable(L_);
    lua_setfield(L_, LUA_REGISTRYINDEX, "lumora.modules");
    return removed;
}

std::vector<std::string> PlutoHost::invalidateAll() {
    std::vector<std::string> files;
    if (L_ == nullptr) return files;
    files.reserve(classes_.size());
    for (auto& [file, entry] : classes_) {
        files.push_back(file);
        if (entry.ref != LUA_NOREF) releaseRef(L_, entry.ref);
    }
    classes_.clear();
    lua_newtable(L_);
    lua_setfield(L_, LUA_REGISTRYINDEX, "lumora.modules");
    return files;
}

// ---- PlutoInstance ------------------------------------------------------------------------------

PlutoInstance::~PlutoInstance() {
    if (host_.L_ != nullptr && ref_ != LUA_NOREF) releaseRef(host_.L_, ref_);
}

struct CurrentSelfGuard {
    lua_State* L = nullptr;
    int prevRef = LUA_NOREF;
    CurrentSelfGuard(lua_State* state, int selfRef) : L(state) {
        lua_getfield(L, LUA_REGISTRYINDEX, "lumora.host");
        lua_getfield(L, -1, "setCurrentSelf");
        lua_remove(L, -2);
        if (lua_isfunction(L, -1)) {
            pushRef(L, selfRef);
            if (lua_pcall(L, 1, 1, 0) == LUA_OK) {
                prevRef = takeRef(L);
            } else {
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }
    }
    ~CurrentSelfGuard() {
        if (L == nullptr) return;
        lua_getfield(L, LUA_REGISTRYINDEX, "lumora.host");
        lua_getfield(L, -1, "setCurrentSelf");
        lua_remove(L, -2);
        if (lua_isfunction(L, -1)) {
            if (prevRef != LUA_NOREF) pushRef(L, prevRef);
            else lua_pushnil(L);
            if (lua_pcall(L, 1, 0, 0) != LUA_OK) lua_pop(L, 1);
        } else {
            lua_pop(L, 1);
        }
        if (prevRef != LUA_NOREF) releaseRef(L, prevRef);
    }
};

// kind: 0 no argument, 1 number, 2 entity
bool PlutoInstance::call(const char* method, int kind, double number) {
    lua_State* L = host_.L_;
    pushRef(L, ref_);
    lua_getfield(L, -1, method);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 2);
        return true;  // the behaviour does not define it
    }
    CurrentSelfGuard selfGuard(L, ref_);
    lua_insert(L, -2);  // method, self
    int args = 1;
    if (kind == 1) {
        lua_pushnumber(L, number);
        ++args;
    } else if (kind == 2) {
        pushEntity(L, static_cast<Entity>(static_cast<std::uint64_t>(number)));
        ++args;
    }
    return host_.protectedCall(args, 0, error_);
}

bool PlutoInstance::start() { return call("start", 0, 0.0); }

bool PlutoInstance::onReload() { return call("onReload", 0, 0.0); }

bool PlutoInstance::update(float dt) {
    if (!call("_tick", 1, dt)) return false;
    return call("update", 1, dt);
}

bool PlutoInstance::network(const net::NetScriptEvent& event) {
    static constexpr const char* kMethods[] = {"onRpc", "onPlayerJoined", "onPlayerLeft", "onConnected", "onDisconnected"};
    lua_State* L = host_.L_;
    pushRef(L, ref_);
    lua_getfield(L, -1, kMethods[static_cast<int>(event.kind)]);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 2);
        return true;  // the behaviour does not define it
    }
    CurrentSelfGuard selfGuard(L, ref_);
    lua_insert(L, -2);  // method, self
    int args = 1;
    switch (event.kind) {
        case net::NetScriptEvent::Kind::Rpc:
            lua_pushlstring(L, event.name.data(), event.name.size());
            lua_pushlstring(L, event.data.data(), event.data.size());
            lua_pushinteger(L, static_cast<lua_Integer>(event.peer));
            args += 3;
            break;
        case net::NetScriptEvent::Kind::PeerJoined:
        case net::NetScriptEvent::Kind::PeerLeft:
            lua_pushinteger(L, static_cast<lua_Integer>(event.peer));
            ++args;
            break;
        case net::NetScriptEvent::Kind::Connected: break;
        case net::NetScriptEvent::Kind::Disconnected:
            lua_pushlstring(L, event.data.data(), event.data.size());
            ++args;
            break;
    }
    return host_.protectedCall(args, 0, error_);
}

bool PlutoInstance::collision(Entity other) {
    // Entity ids fit a double exactly (EnTT ids are 32-bit).
    return call("onCollision", 2, static_cast<double>(other));
}

bool PlutoHost::checkSyntax(std::string_view code, std::string_view chunkName, std::string& error) {
    error.clear();
    lua_State* L = luaL_newstate();
    if (L == nullptr) {
        error = "out of memory";
        return false;
    }
    const std::string label = chunkName.empty() ? std::string("=script.pluto") : ("=" + std::string(chunkName));
    const std::string preprocessed = preprocessPlutoSource(code);
    const int status = luaL_loadbufferx(L, preprocessed.data(), preprocessed.size(), label.c_str(), "t");
    if (status != LUA_OK) {
        const char* msg = lua_tostring(L, -1);
        error = msg != nullptr ? msg : "syntax error";
        lua_close(L);
        return false;
    }
    lua_close(L);
    return true;
}

bool PlutoHost::compileBytecode(std::string_view code, std::string_view chunkName,
                              std::vector<std::uint8_t>& outBytecode, std::string& error, bool stripDebugInfo) {
    outBytecode.clear();
    error.clear();
    lua_State* L = luaL_newstate();
    if (L == nullptr) {
        error = "out of memory";
        return false;
    }
    const std::string label = chunkName.empty() ? std::string("=script.pluto") : ("=" + std::string(chunkName));
    const std::string preprocessed = preprocessPlutoSource(code);
    if (luaL_loadbufferx(L, preprocessed.data(), preprocessed.size(), label.c_str(), "t") != LUA_OK) {
        const char* msg = lua_tostring(L, -1);
        error = msg != nullptr ? msg : "syntax error";
        lua_close(L);
        return false;
    }
    auto writer = [](lua_State*, const void* p, std::size_t sz, void* ud) -> int {
        auto* dst = static_cast<std::vector<std::uint8_t>*>(ud);
        const auto* bytes = static_cast<const std::uint8_t*>(p);
        dst->insert(dst->end(), bytes, bytes + sz);
        return 0;
    };
    const int dumpStatus = lua_dump(L, writer, &outBytecode, stripDebugInfo ? 1 : 0);
    lua_close(L);
    if (dumpStatus != 0) {
        outBytecode.clear();
        error = "lua_dump failed";
        return false;
    }
    return true;
}

std::vector<PlutoParamDecl> parsePlutoParams(std::string_view source) {
    std::vector<PlutoParamDecl> out;
    std::unordered_set<std::string> seen;

    auto trim = [](std::string_view sv) -> std::string_view {
        while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) sv.remove_prefix(1);
        while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) sv.remove_suffix(1);
        return sv;
    };

    auto tryParseFloat = [](std::string_view tok, float& value) -> bool {
        if (tok.empty()) return false;
        std::string s(tok);
        char* end = nullptr;
        const float v = std::strtof(s.c_str(), &end);
        if (end == s.c_str() || *end != '\0') return false;
        value = v;
        return true;
    };

    auto tokenize = [](std::string_view sv) -> std::vector<std::string_view> {
        std::vector<std::string_view> toks;
        std::size_t i = 0;
        while (i < sv.size()) {
            while (i < sv.size() && (sv[i] == ' ' || sv[i] == '\t' || sv[i] == ',')) ++i;
            if (i >= sv.size()) break;
            if (sv[i] == '=') {
                toks.push_back(sv.substr(i, 1));
                ++i;
                continue;
            }
            const std::size_t start = i;
            while (i < sv.size() && sv[i] != ' ' && sv[i] != '\t' && sv[i] != ',' && sv[i] != '=') ++i;
            toks.push_back(sv.substr(start, i - start));
        }
        return toks;
    };

    // Pass 1: explicit `--@param <name> [number|bool] [=] [default] [min..max]` annotations.
    std::size_t pos = 0;
    while (pos < source.size()) {
        const std::size_t nl = source.find('\n', pos);
        const std::string_view line = trim(source.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos));
        pos = nl == std::string_view::npos ? source.size() : nl + 1;

        if (line.size() < 8 || line.substr(0, 2) != "--") continue;
        std::string_view rest = trim(line.substr(2));
        if (rest.starts_with("@export")) {
            rest = trim(rest.substr(7));
        } else if (rest.starts_with("@param")) {
            rest = trim(rest.substr(6));
        } else {
            continue;
        }
        const auto toks = tokenize(rest);
        if (toks.empty()) continue;

        PlutoParamDecl decl;
        decl.name = std::string(toks[0]);
        if (decl.name.empty() || seen.contains(decl.name)) continue;

        std::size_t idx = 1;
        if (idx < toks.size()) {
            std::string t(toks[idx]);
            std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (t == "bool" || t == "boolean") {
                decl.kind = PlutoParamDecl::Kind::Bool;
                ++idx;
            } else if (t == "number" || t == "float" || t == "int" || t == "integer") {
                decl.kind = PlutoParamDecl::Kind::Number;
                ++idx;
            } else if (t == "string" || t == "text") {
                decl.kind = PlutoParamDecl::Kind::String;
                ++idx;
            } else if (t == "vec3") {
                decl.kind = PlutoParamDecl::Kind::Vec3;
                ++idx;
            } else if (t == "color" || t == "rgb") {
                decl.kind = PlutoParamDecl::Kind::Color;
                decl.defaultVec3[0] = decl.defaultVec3[1] = decl.defaultVec3[2] = 1.0f;
                ++idx;
            } else if (t == "entity") {
                decl.kind = PlutoParamDecl::Kind::Entity;
                ++idx;
            } else if (t == "prefab") {
                decl.kind = PlutoParamDecl::Kind::Prefab;
                ++idx;
            } else if (t == "object" || t == "lobj" || t == "PlutoObject") {
                decl.kind = PlutoParamDecl::Kind::Object;
                ++idx;
            }
        }
        if (idx < toks.size() && toks[idx] == "=") ++idx;
        if (idx < toks.size()) {
            if (decl.kind == PlutoParamDecl::Kind::Bool) {
                std::string v(toks[idx]);
                std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (v == "true" || v == "1") {
                    decl.defaultValue = 1.0f;
                    ++idx;
                } else if (v == "false" || v == "0") {
                    decl.defaultValue = 0.0f;
                    ++idx;
                }
            } else if (decl.kind == PlutoParamDecl::Kind::Number) {
                float num = 0.0f;
                if (tryParseFloat(toks[idx], num)) {
                    decl.defaultValue = num;
                    ++idx;
                }
            } else if (decl.kind == PlutoParamDecl::Kind::String || decl.kind == PlutoParamDecl::Kind::Prefab ||
                       decl.kind == PlutoParamDecl::Kind::Object || decl.kind == PlutoParamDecl::Kind::Entity) {
                const std::size_t eqPos = rest.find('=');
                if (eqPos != std::string_view::npos) {
                    std::string_view rawVal = trim(rest.substr(eqPos + 1));
                    if (rawVal.size() >= 2 &&
                        ((rawVal.front() == '"' && rawVal.back() == '"') || (rawVal.front() == '\'' && rawVal.back() == '\''))) {
                        rawVal = rawVal.substr(1, rawVal.size() - 2);
                    }
                    decl.defaultString = std::string(rawVal);
                }
            } else if (decl.kind == PlutoParamDecl::Kind::Vec3 || decl.kind == PlutoParamDecl::Kind::Color) {
                const std::size_t open = rest.find('(');
                const std::size_t close = rest.find(')', open == std::string_view::npos ? 0 : open);
                if (open != std::string_view::npos && close != std::string_view::npos && close > open + 1) {
                    const auto comps = tokenize(rest.substr(open + 1, close - open - 1));
                    for (std::size_t ci = 0; ci < 3 && ci < comps.size(); ++ci) {
                        (void)tryParseFloat(comps[ci], decl.defaultVec3[ci]);
                    }
                }
            }
        }
        if (idx < toks.size() && decl.kind == PlutoParamDecl::Kind::Number) {
            const std::size_t dots = toks[idx].find("..");
            if (dots != std::string_view::npos) {
                float lo = 0.0f;
                float hi = 0.0f;
                if (tryParseFloat(toks[idx].substr(0, dots), lo) &&
                    tryParseFloat(toks[idx].substr(dots + 2), hi) && hi > lo) {
                    decl.hasRange = true;
                    decl.minValue = lo;
                    decl.maxValue = hi;
                }
            }
        }
        seen.insert(decl.name);
        out.push_back(std::move(decl));
    }

    // Pass 2: discover `self:param("name", default)` calls not already declared via `--@param`.
    std::size_t search = 0;
    while (search < source.size()) {
        const std::size_t hit = source.find(":param(", search);
        if (hit == std::string_view::npos) break;
        search = hit + 7;
        while (search < source.size() && (source[search] == ' ' || source[search] == '\t')) ++search;
        if (search >= source.size() || (source[search] != '"' && source[search] != '\'')) continue;
        const char quote = source[search++];
        const std::size_t endQuote = source.find(quote, search);
        if (endQuote == std::string_view::npos) break;
        const std::string name(source.substr(search, endQuote - search));
        search = endQuote + 1;
        if (name.empty() || seen.contains(name)) continue;

        float def = 0.0f;
        const std::size_t comma = source.find(',', search);
        const std::size_t close = source.find(')', search);
        if (comma != std::string_view::npos && close != std::string_view::npos && comma < close) {
            const std::string_view defTok = trim(source.substr(comma + 1, close - comma - 1));
            (void)tryParseFloat(defTok, def);
        }
        PlutoParamDecl decl;
        decl.name = name;
        decl.kind = PlutoParamDecl::Kind::Number;
        decl.defaultValue = def;
        seen.insert(decl.name);
        out.push_back(std::move(decl));
    }

    return out;
}

std::string preprocessPlutoSource(std::string_view source) {
    std::string out;
    out.reserve(source.size() + 64);

    bool inBlockComment = false;
    std::size_t pos = 0;
    while (pos < source.size()) {
        const std::size_t nl = source.find('\n', pos);
        const bool hasNl = nl != std::string_view::npos;
        std::string_view line = source.substr(pos, hasNl ? nl - pos : source.size() - pos);
        pos = hasNl ? nl + 1 : source.size();

        bool hasCr = false;
        if (!line.empty() && line.back() == '\r') {
            hasCr = true;
            line.remove_suffix(1);
        }

        if (inBlockComment) {
            const std::size_t endBlock = line.find("]]");
            if (endBlock != std::string_view::npos) inBlockComment = false;
            out.append(line);
            if (hasCr) out.push_back('\r');
            if (hasNl) out.push_back('\n');
            continue;
        }

        // Pass A: replace `!=` with `~=` outside strings and `--` comments on this line.
        std::string lineBuf(line);
        {
            char q = 0;
            for (std::size_t i = 0; i < lineBuf.size(); ++i) {
                const char c = lineBuf[i];
                if (q != 0) {
                    if (c == '\\' && i + 1 < lineBuf.size()) ++i;
                    else if (c == q) q = 0;
                    continue;
                }
                if (c == '-' && i + 1 < lineBuf.size() && lineBuf[i + 1] == '-') break;
                if (c == '"' || c == '\'' || c == '`') {
                    q = c;
                    continue;
                }
                if (c == '!' && i + 1 < lineBuf.size() && lineBuf[i + 1] == '=') {
                    lineBuf[i] = '~';
                }
            }
        }
        line = lineBuf;

        // Pass B: statement-level `x++` or `x--` (preserving optional trailing `-- comment`).
        auto trimSv = [](std::string_view sv) {
            while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
            while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t')) sv.remove_suffix(1);
            return sv;
        };
        std::string_view codePart = line;
        std::string_view trailingCmt;
        for (std::size_t i = 0; i + 1 < line.size(); ++i) {
            if (line[i] == '-' && line[i + 1] == '-' && (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t')) {
                codePart = line.substr(0, i);
                trailingCmt = line.substr(i);
                break;
            }
        }
        const std::string_view trimmedLine = trimSv(codePart);
        if (trimmedLine.size() >= 3 && (trimmedLine.ends_with("++") || trimmedLine.ends_with("--"))) {
            const std::string_view lhs = trimmedLine.substr(0, trimmedLine.size() - 2);
            const bool isLvalue = !lhs.empty() &&
                                  (std::isalpha(static_cast<unsigned char>(lhs.front())) || lhs.front() == '_') &&
                                  (std::isalnum(static_cast<unsigned char>(lhs.back())) || lhs.back() == '_' ||
                                   lhs.back() == ']') &&
                                  lhs.find(' ') == std::string_view::npos &&
                                  lhs.find('\t') == std::string_view::npos &&
                                  !lhs.starts_with("--");
            if (isLvalue) {
                const std::size_t indentLen = line.find_first_not_of(" \t");
                const std::string_view indent =
                    indentLen == std::string_view::npos ? std::string_view{} : line.substr(0, indentLen);
                out.append(indent);
                out.append(lhs);
                out.append(" = ");
                out.append(lhs);
                out.append(trimmedLine.ends_with("++") ? " + 1" : " - 1");
                if (!trailingCmt.empty()) {
                    out.push_back(' ');
                    out.append(trailingCmt);
                }
                if (hasCr) out.push_back('\r');
                if (hasNl) out.push_back('\n');
                continue;
            }
        }

        // Scan line outside strings & comments for top-level compound assignment (+=, -=, *=, /=, %=, ^=, ..=).
        int parenDepth = 0;
        int bracketDepth = 0;
        int braceDepth = 0;
        char quote = 0;
        std::size_t commentStart = std::string_view::npos;
        std::size_t opPos = std::string_view::npos;
        std::size_t opLen = 0;

        for (std::size_t i = 0; i < line.size(); ++i) {
            const char c = line[i];
            if (quote != 0) {
                if (c == '\\' && i + 1 < line.size()) {
                    ++i;
                } else if (c == quote) {
                    quote = 0;
                }
                continue;
            }
            if (c == '-' && i + 1 < line.size() && line[i + 1] == '-') {
                if (i + 3 < line.size() && line[i + 2] == '[' && line[i + 3] == '[') {
                    const std::size_t closeSameLine = line.find("]]", i + 4);
                    if (closeSameLine == std::string_view::npos) inBlockComment = true;
                }
                commentStart = i;
                break;
            }
            if (c == '"' || c == '\'' || c == '`') {
                quote = c;
                continue;
            }
            if (c == '(') ++parenDepth;
            else if (c == ')' && parenDepth > 0) --parenDepth;
            else if (c == '[') ++bracketDepth;
            else if (c == ']' && bracketDepth > 0) --bracketDepth;
            else if (c == '{') ++braceDepth;
            else if (c == '}' && braceDepth > 0) --braceDepth;

            if (parenDepth == 0 && bracketDepth == 0 && braceDepth == 0 && opPos == std::string_view::npos) {
                if (c == '.' && i + 2 < line.size() && line[i + 1] == '.' && line[i + 2] == '=') {
                    opPos = i;
                    opLen = 3;
                } else if ((c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '^') &&
                           i + 1 < line.size() && line[i + 1] == '=') {
                    opPos = i;
                    opLen = 2;
                }
            }
        }

        bool rewrote = false;
        if (opPos != std::string_view::npos) {
            const std::string_view rawLhs = line.substr(0, opPos);
            const std::string_view lhs = trimSv(rawLhs);
            const std::string_view op = line.substr(opPos, opLen - 1);
            const std::size_t rhsEnd = commentStart == std::string_view::npos ? line.size() : commentStart;
            const std::string_view rhs = trimSv(line.substr(opPos + opLen, rhsEnd - (opPos + opLen)));
            const std::string_view trailingComment =
                commentStart == std::string_view::npos ? std::string_view{} : line.substr(commentStart);

            // Ensure LHS is a valid lvalue (identifier/field/index) and not `local x += 1` or empty.
            if (!lhs.empty() && !rhs.empty() && !lhs.starts_with("local ") && !lhs.starts_with("local\t") &&
                (std::isalpha(static_cast<unsigned char>(lhs.front())) || lhs.front() == '_')) {
                const std::size_t indentLen = rawLhs.find_first_not_of(" \t");
                const std::string_view indent =
                    indentLen == std::string_view::npos ? std::string_view{} : rawLhs.substr(0, indentLen);
                out.append(indent);
                out.append(lhs);
                out.append(" = ");
                out.append(lhs);
                out.push_back(' ');
                out.append(op);
                out.append(" (");
                out.append(rhs);
                out.push_back(')');
                if (!trailingComment.empty()) {
                    out.push_back(' ');
                    out.append(trailingComment);
                }
                rewrote = true;
            }
        }

        if (!rewrote) out.append(line);
        if (hasCr) out.push_back('\r');
        if (hasNl) out.push_back('\n');
    }
    return out;
}

namespace pluto_debug {

std::string keyOf(const std::filesystem::path& file) {
    std::error_code ec;
    std::filesystem::path p = std::filesystem::weakly_canonical(file, ec);
    if (ec) p = std::filesystem::absolute(file, ec).lexically_normal();
    std::string s = p.generic_string();
#if defined(_WIN32)
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
    return s;
}

void setBreakpoints(const std::string& fileKey, const std::set<int>& lines) {
    auto& d = debugState();
    std::scoped_lock lock(d.mutex);
    if (lines.empty()) {
        d.breakpoints.erase(fileKey);
    } else {
        d.breakpoints[fileKey] = lines;
    }
}

std::set<int> breakpoints(const std::string& fileKey) {
    auto& d = debugState();
    std::scoped_lock lock(d.mutex);
    if (const auto it = d.breakpoints.find(fileKey); it != d.breakpoints.end()) return it->second;
    return {};
}

void clearBreakpoints() {
    auto& d = debugState();
    std::scoped_lock lock(d.mutex);
    d.breakpoints.clear();
}

bool hasAnyBreakpoints() {
    auto& d = debugState();
    std::scoped_lock lock(d.mutex);
    return !d.breakpoints.empty();
}

void setHandler(PauseHandler handler) {
    auto& d = debugState();
    std::scoped_lock lock(d.mutex);
    d.handler = std::move(handler);
    d.stepMode = Action::Continue;
    d.stopped = false;
}

void reset() {
    auto& d = debugState();
    std::scoped_lock lock(d.mutex);
    d.stepMode = Action::Continue;
    d.stepDepth = 0;
    d.stopped = false;
}

} // namespace pluto_debug

} // namespace lumora

