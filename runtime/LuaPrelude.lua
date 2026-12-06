-- Lumora Lua API. Loaded into every Lua state before any game script; embedded into the engine
-- at build time. `engine` (the raw C functions over lumora::script::EngineApi) is passed in and
-- hidden afterwards: scripts use Behaviour methods, vec3, Key and the helpers below.
local engine = ...

---------------------------------------------------------------------------------------------
-- vec3
---------------------------------------------------------------------------------------------
local Vec3 = {}
Vec3.__index = Vec3

local function newVec3(x, y, z)
    return setmetatable({ x = x or 0, y = y or 0, z = z or 0 }, Vec3)
end

-- vec3(x, y, z), vec3(n) = (n, n, n), vec3{1, 2, 3}; also vec3.up() etc.
vec3 = setmetatable({}, {
    __call = function(_, x, y, z)
        if type(x) == "table" then return newVec3(x.x or x[1], x.y or x[2], x.z or x[3]) end
        if x ~= nil and y == nil and z == nil then return newVec3(x, x, x) end
        return newVec3(x, y, z)
    end,
})

function Vec3.__add(a, b) return newVec3(a.x + b.x, a.y + b.y, a.z + b.z) end
function Vec3.__sub(a, b) return newVec3(a.x - b.x, a.y - b.y, a.z - b.z) end
function Vec3.__unm(a) return newVec3(-a.x, -a.y, -a.z) end
function Vec3.__mul(a, b)
    if type(a) == "number" then return newVec3(a * b.x, a * b.y, a * b.z) end
    if type(b) == "number" then return newVec3(a.x * b, a.y * b, a.z * b) end
    return newVec3(a.x * b.x, a.y * b.y, a.z * b.z)
end
function Vec3.__div(a, b)
    if type(b) == "number" then return newVec3(a.x / b, a.y / b, a.z / b) end
    return newVec3(a.x / b.x, a.y / b.y, a.z / b.z)
end
function Vec3.__eq(a, b) return a.x == b.x and a.y == b.y and a.z == b.z end
function Vec3.__tostring(a) return string.format("vec3(%g, %g, %g)", a.x, a.y, a.z) end
function Vec3:length() return math.sqrt(self.x * self.x + self.y * self.y + self.z * self.z) end
function Vec3:normalized()
    local l = self:length()
    if l < 1e-8 then return newVec3(0, 0, 0) end
    return newVec3(self.x / l, self.y / l, self.z / l)
end
function Vec3:dot(b) return self.x * b.x + self.y * b.y + self.z * b.z end
function Vec3:cross(b)
    return newVec3(self.y * b.z - self.z * b.y, self.z * b.x - self.x * b.z, self.x * b.y - self.y * b.x)
end
function Vec3:distance(b) return (self - b):length() end
function Vec3:lerp(b, t) return self + (b - self) * t end
function Vec3:unpack() return self.x, self.y, self.z end

vec3.zero = function() return newVec3(0, 0, 0) end
vec3.up = function() return newVec3(0, 1, 0) end
vec3.forward = function() return newVec3(0, 0, -1) end
vec3.right = function() return newVec3(1, 0, 0) end

---------------------------------------------------------------------------------------------
-- Math helpers
---------------------------------------------------------------------------------------------
function math.clamp(v, lo, hi) return math.max(lo, math.min(hi, v)) end
function math.lerp(a, b, t) return a + (b - a) * t end
function math.sign(v) return v > 0 and 1 or (v < 0 and -1 or 0) end
v3 = vec3
clamp = math.clamp
lerp = math.lerp
sign = math.sign

instance = {
    new = function(kind, parent)
        return engine.createEntity(tostring(kind or "Empty"), parent)
    end,
}
Instance = instance

---------------------------------------------------------------------------------------------
-- Names (keys and buttons are written as strings: "Space", "W", "Left", ...)
---------------------------------------------------------------------------------------------
local keys, mouseButtons, padButtons, padAxes = engine.names()

local function index(list, name, what)
    local i = list[name]
    if i == nil then error(string.format("unknown %s '%s'", what, tostring(name)), 3) end
    return i
end

---------------------------------------------------------------------------------------------
-- Behaviour
---------------------------------------------------------------------------------------------
Behaviour = {}
Behaviour.__index = Behaviour

--- Creates a behaviour class: local Player = Behaviour:extend()
function Behaviour:extend()
    local class = {}
    class.__index = class
    return setmetatable(class, { __index = self })
end

local function vecArgs(v) return v.x, v.y, v.z end

-- Entities and the scene
function Behaviour:name(e) return engine.name(e or self.entity) end
function Behaviour:find(name) return engine.find(name) end
function Behaviour:findAll(name) return engine.findAll(name) end
function Behaviour:tag(e) return engine.getTag(e or self.entity) end
function Behaviour:getTag(e) return engine.getTag(e or self.entity) end
function Behaviour:setTag(a, b)
    if type(a) == "number" and type(b) == "string" then
        return engine.setTag(a, b)
    end
    return engine.setTag(b or self.entity, a)
end
function Behaviour:compareTag(a, b)
    if type(a) == "number" and type(b) == "string" then
        return engine.getTag(a) == b
    end
    return engine.getTag(b or self.entity) == a
end
function Behaviour:findWithTag(tag) return engine.findWithTag(tag) end
function Behaviour:findByTag(tag) return engine.findWithTag(tag) end
function Behaviour:findAllWithTag(tag) return engine.findAllWithTag(tag) end
function Behaviour:findAllByTag(tag) return engine.findAllWithTag(tag) end
local function resolveLayerIndex(layer)
    if type(layer) == "number" then return math.floor(layer) end
    if type(layer) == "string" then return engine.findLayer(layer) end
    return -1
end
local function normalizeLayerMask(self, mask)
    if mask == nil then return 0xFFFFFFFF end
    if type(mask) == "number" then return math.floor(mask) & 0xFFFFFFFF end
    if type(mask) == "string" or type(mask) == "table" then return self:layerMask(mask) end
    return 0xFFFFFFFF
end
function Behaviour:layerIndex(e) return engine.getLayer(e or self.entity) end
function Behaviour:layer(e) return engine.getLayerName(engine.getLayer(e or self.entity)) end
function Behaviour:setLayer(a, b)
    local ent, layer = self.entity, a
    if type(a) == "number" and b ~= nil then
        if type(b) == "string" then
            ent, layer = a, b
        else
            ent, layer = b, a
        end
    elseif b ~= nil then
        ent, layer = b, a
    end
    local idx = resolveLayerIndex(layer)
    if idx < 0 or idx >= 32 then return false end
    return engine.setLayer(ent, idx)
end
function Behaviour:layerMask(...)
    local mask = 0
    local n = select("#", ...)
    for i = 1, n do
        local v = select(i, ...)
        if type(v) == "table" then
            for _, item in ipairs(v) do
                local idx = resolveLayerIndex(item)
                if idx >= 0 and idx < 32 then mask = mask | (1 << idx) end
            end
        else
            local idx = resolveLayerIndex(v)
            if idx >= 0 and idx < 32 then mask = mask | (1 << idx) end
        end
    end
    return mask
end
function Behaviour:layersCollide(a, b)
    local la, lb = resolveLayerIndex(a), resolveLayerIndex(b)
    if la < 0 or lb < 0 then return false end
    return engine.getLayersCollide(la, lb)
end
function Behaviour:setLayersCollide(a, b, collide)
    local la, lb = resolveLayerIndex(a), resolveLayerIndex(b)
    if la < 0 or lb < 0 then return false end
    engine.setLayersCollide(la, lb, collide and true or false)
    return true
end
function Behaviour:clone(e) return engine.clone(e or self.entity) end
function Behaviour:spawn(prefab, position) return engine.spawn(prefab, vecArgs(position or vec3())) end
function Behaviour:destroy(e) engine.destroy(e or self.entity) end
function Behaviour:loadScene(path) return engine.loadScene(path) end
function Behaviour:param(name, fallback) return engine.parameter(self.entity, name, fallback or 0) end
function Behaviour:loadObject(path) return engine.loadObject(path) end
function Behaviour:exists(e) return engine.getTransform(e or self.entity, 0) ~= nil end

-- Transform
local function getT(e, which) return vec3(engine.getTransform(e, which)) end
function Behaviour:position() return getT(self.entity, 0) end
function Behaviour:rotation() return getT(self.entity, 1) end
function Behaviour:scale() return getT(self.entity, 2) end
function Behaviour:positionOf(e) return getT(e, 0) end
function Behaviour:rotationOf(e) return getT(e, 1) end
function Behaviour:setPosition(v) engine.setTransform(self.entity, 0, vecArgs(v)) end
function Behaviour:setRotation(v) engine.setTransform(self.entity, 1, vecArgs(v)) end
function Behaviour:setScale(v) engine.setTransform(self.entity, 2, vecArgs(v)) end
function Behaviour:setPositionOf(e, v) engine.setTransform(e, 0, vecArgs(v)) end
function Behaviour:setRotationOf(e, v) engine.setTransform(e, 1, vecArgs(v)) end
function Behaviour:moveBy(v) self:setPosition(self:position() + v) end
function Behaviour:rotateBy(v) self:setRotation(self:rotation() + v) end

-- Physics
function Behaviour:velocity(e) local x, y, z = engine.getVelocity(e or self.entity); return vec3(x or 0, y or 0, z or 0) end
function Behaviour:setVelocity(v, e) engine.setVelocity(e or self.entity, vecArgs(v)) end
function Behaviour:addForce(v, e) engine.addForce(e or self.entity, v.x, v.y, v.z, false) end
function Behaviour:setVelocity2D(vx, vy, e) engine.setVelocity(e or self.entity, vx, vy, 0) end
function Behaviour:addForce2D(fx, fy, e) engine.addForce(e or self.entity, fx, fy, 0, false) end
function Behaviour:addImpulse2D(ix, iy, e) engine.addForce(e or self.entity, ix, iy, 0, true) end
function Behaviour:raycast2D(ox, oy, dx, dy, maxDistance, layerMask)
    local mask = normalizeLayerMask(self, layerMask)
    local e, px, py, pz, nx, ny, nz, d = engine.raycast(ox, oy, 0, dx, dy, 0, maxDistance or 1000, mask)
    if not e then return nil end
    return { entity = e, point = vec3(px, py, pz), normal = vec3(nx, ny, nz), distance = d }
end
function Behaviour:setSpriteFrame(frame, e) return engine.sprite2d(e or self.entity, 0, frame, 0, 0, 0) ~= 0 end
function Behaviour:spriteFrame(e) return engine.sprite2d(e or self.entity, 1, 0, 0, 0, 0) end
function Behaviour:setSpriteFlip(flipX, flipY, e)
    return engine.sprite2d(e or self.entity, 2, flipX and 1 or 0, flipY and 1 or 0, 0, 0) ~= 0
end
function Behaviour:playSpriteAnim(startFrame, frameCount, fps, loop, e)
    return engine.sprite2d(e or self.entity, 3, startFrame or 0, frameCount or 1, fps or 12, loop == nil and true or loop) ~= 0
end
function Behaviour:stopSpriteAnim(e) return engine.sprite2d(e or self.entity, 4, 0, 0, 0, 0) ~= 0 end
function Behaviour:shakeCamera2D(intensity, duration)
    return engine.sprite2d(self.entity, 5, math.floor((intensity or 0.3) * 1000), 0, duration or 0.25, 0) ~= 0
end
function Behaviour:setCamera2DTarget(target)
    local ent = type(target) == "string" and self:find(target) or (target or self.entity)
    if not ent then return false end
    return engine.sprite2d(ent, 6, 0, 0, 0, 0) ~= 0
end
function Behaviour:setLight2D(intensity, radius, e)
    return engine.sprite2d(e or self.entity, 7, math.floor((intensity or 1.0) * 1000), 0, radius or 0, 0) ~= 0
end
-- Physics Joints (Fixed=0, Hinge=1, Ball=2, Slider=3, Distance=4)
function Behaviour:setJointMotor(speed, force, e)
    return engine.sprite2d(e or self.entity, 8, 0, 0, speed or 0, math.floor((force or 0) * 1000)) ~= 0
end
local kJointTypes = { fixed = 0, hinge = 1, ball = 2, slider = 3, distance = 4 }
function Behaviour:attachJoint(target, jointType, maxDistance, spring, e)
    local targetEnt = -1
    if type(target) == "string" then
        targetEnt = self:find(target) or -1
    elseif type(target) == "number" then
        targetEnt = target
    end
    local tId = type(jointType) == "string" and (kJointTypes[string.lower(jointType)] or 4) or (jointType or 4)
    return engine.sprite2d(e or self.entity, 9, tId, targetEnt, maxDistance or 1.0, math.floor((spring or 0.0) * 1000)) ~= 0
end
function Behaviour:breakJoint(e)
    return engine.sprite2d(e or self.entity, 10, 0, 0, 0, 0) ~= 0
end
function Behaviour:addImpulse(v, e) engine.addForce(e or self.entity, v.x, v.y, v.z, true) end
--- Returns nil, or { entity, point, normal, distance }.
function Behaviour:raycast(origin, direction, maxDistance, layerMask)
    local d = direction:normalized()
    local mask = normalizeLayerMask(self, layerMask)
    local e, px, py, pz, nx, ny, nz, dist = engine.raycast(origin.x, origin.y, origin.z, d.x, d.y, d.z, maxDistance or 100, mask)
    if e == false then return nil end
    return { entity = e, point = vec3(px, py, pz), normal = vec3(nx, ny, nz), distance = dist }
end

-- Character controller
function Behaviour:move(velocity) engine.character(self.entity, 0, vecArgs(velocity)) end
function Behaviour:jump(speed) return engine.character(self.entity, 1, speed or 6, 0, 0) end
function Behaviour:grounded() return engine.character(self.entity, 2, 0, 0, 0) end

-- Vehicles and ragdolls
function Behaviour:drive(throttle, steering, brake, handbrake) engine.vehicle(self.entity, throttle, steering, brake or 0, handbrake or 0) end
function Behaviour:vehicleSpeed() return engine.vehicleSpeed(self.entity) end
function Behaviour:setRagdoll(active) engine.ragdoll(self.entity, active and 1 or 0) end
function Behaviour:isRagdoll() return engine.ragdoll(self.entity, 2) end

-- Input
function Behaviour:keyDown(key) return engine.keyDown(index(keys, key, "key")) end
function Behaviour:keyPressed(key) return engine.inputEdge(2, index(keys, key, "key")) end
function Behaviour:mouseDown(button) return engine.mouseDown(index(mouseButtons, button or "Left", "mouse button")) end
function Behaviour:mousePressed(button) return engine.inputEdge(0, index(mouseButtons, button or "Left", "mouse button")) end
function Behaviour:mouseReleased(button) return engine.inputEdge(1, index(mouseButtons, button or "Left", "mouse button")) end
function Behaviour:mouseDelta() local x, y = engine.mouseDelta(); return vec3(x, y, 0) end
function Behaviour:mousePosition() local x, y = engine.mousePosition(); return vec3(x, y, 0) end
function Behaviour:action(name) return engine.input(0, 0, name) ~= 0 end
function Behaviour:actionPressed(name) return engine.input(1, 0, name) ~= 0 end
function Behaviour:axis(name) return engine.input(2, 0, name) end
function Behaviour:gamepadConnected() return engine.input(3, 0, "") ~= 0 end
function Behaviour:gamepadButton(b) return engine.input(4, index(padButtons, b, "gamepad button"), "") ~= 0 end
function Behaviour:gamepadPressed(b) return engine.input(5, index(padButtons, b, "gamepad button"), "") ~= 0 end
function Behaviour:gamepadAxis(a) return engine.input(6, index(padAxes, a, "gamepad axis"), "") end
function Behaviour:touchCount() return engine.input(7, 0, "") end
function Behaviour:touchPosition(i)
    local idx = math.max(0, math.floor((i or 1) - 1))
    return vec3(engine.input(8, idx, ""), engine.input(9, idx, ""), 0)
end
function Behaviour:touchDelta(i)
    local idx = math.max(0, math.floor((i or 1) - 1))
    return vec3(engine.input(10, idx, ""), engine.input(11, idx, ""), 0)
end
function Behaviour:pinchDelta() return engine.input(12, 0, "") end
function Behaviour:isMobile() return engine.input(13, 0, "") ~= 0 end

-- Time and logging
function Behaviour:time() return engine.time() end
function Behaviour:log(...) engine.log(0, table.concat(table.pack(...), " ", 1, select("#", ...))) end
function Behaviour:warn(...) engine.log(1, table.concat(table.pack(...), " ", 1, select("#", ...))) end

-- Timers (run before update; cancel with the returned id)
function Behaviour:after(seconds, fn)
    self._timers = self._timers or {}
    self._nextTimer = (self._nextTimer or 0) + 1
    self._timers[self._nextTimer] = { left = seconds, fn = fn }
    return self._nextTimer
end
function Behaviour:every(seconds, fn)
    local id = self:after(seconds, fn)
    self._timers[id].interval = math.max(seconds, 1e-3)
    return id
end
function Behaviour:cancelTimer(id) if self._timers then self._timers[id] = nil end end
function Behaviour:_tick(dt)
    local timers = self._timers
    if not timers then return end
    for id, t in pairs(timers) do
        t.left = t.left - dt
        if t.left <= 0 then
            if t.interval then t.left = t.left + t.interval else timers[id] = nil end
            t.fn(self)
        end
    end
end

-- Audio, animation, particles, rendering
function Behaviour:playSound(e) engine.sound(e or self.entity, 1) end
function Behaviour:stopSound(e) engine.sound(e or self.entity, 0) end
function Behaviour:soundPlaying(e) return engine.sound(e or self.entity, 2) end
function Behaviour:playAnimation(clip) return engine.animation(self.entity, clip or "", 1) end
function Behaviour:stopAnimation() engine.animation(self.entity, "", 0) end
function Behaviour:animationPlaying() return engine.animation(self.entity, "", 2) end
function Behaviour:crossfadeAnimation(clip, seconds) return engine.animationBlend(self.entity, clip, seconds or 0.25) end
--- Animator state machine parameters (see the Animator component's Controller).
function Behaviour:setAnimFloat(name, value) engine.animParam(self.entity, 0, name, value) end
function Behaviour:setAnimBool(name, value) engine.animParam(self.entity, 1, name, value and 1 or 0) end
function Behaviour:setAnimTrigger(name) engine.animParam(self.entity, 2, name, 1) end
function Behaviour:animState() return engine.animState(self.entity) end
function Behaviour:emitParticles(count, e) engine.particles(e or self.entity, 2, count or 20) end
function Behaviour:setParticlesPlaying(playing, e) engine.particles(e or self.entity, playing and 1 or 0, 0) end
function Behaviour:particleCount(e) return engine.particles(e or self.entity, 3, 0) end
function Behaviour:setColor(rgb, e) engine.setColor(e or self.entity, rgb.x, rgb.y, rgb.z) end
function Behaviour:setMaterial(path, e) return engine.setMaterial(e or self.entity, path or "") end

-- HUD (pixels, origin top-left; colours are vec3 0..1)
local white = { x = 1, y = 1, z = 1 }
function Behaviour:screenSize() return engine.screenSize() end
function Behaviour:drawRect(x, y, w, h, color, alpha)
    color = color or white
    engine.drawRect(x, y, w, h, color.x, color.y, color.z, alpha or 1)
end
function Behaviour:drawText(text, x, y, size, color, alpha)
    color = color or white
    engine.drawText(tostring(text), x, y, size or 24, color.x, color.y, color.z, alpha or 1)
end
function Behaviour:drawTextCentered(text, x, y, size, color, alpha)
    color = color or white
    engine.drawTextAligned(tostring(text), x, y, 0, size or 24, 1, color.x, color.y, color.z, alpha or 1)
end
function Behaviour:drawTextRight(text, x, y, size, color, alpha)
    color = color or white
    engine.drawTextAligned(tostring(text), x, y, 0, size or 24, 2, color.x, color.y, color.z, alpha or 1)
end
-- A picture: a texture of the project ("Content/UI/Heart.png"), tinted by color
function Behaviour:drawImage(texture, x, y, w, h, color, alpha)
    color = color or white
    engine.drawImage(texture, x, y, w, h, color.x, color.y, color.z, alpha or 1)
end
-- Text in a font of the project ("Content/Fonts/Title.ttf")
function Behaviour:drawTextFont(text, font, x, y, size, color, alpha)
    color = color or white
    engine.drawTextFont(tostring(text), x, y, 0, size or 24, 0, color.x, color.y, color.z, alpha or 1, font)
end
-- Audio mixer buses ("Master", "Music", "SFX", "UI", "Voice")
function Behaviour:setBusVolume(bus, volume) engine.audioBus(bus, 0, volume) end
function Behaviour:busVolume(bus) return engine.audioBus(bus, 1, 0) end
function Behaviour:setBusMuted(bus, muted) engine.audioBus(bus, 2, muted and 1 or 0) end
function Behaviour:busMuted(bus) return engine.audioBus(bus, 3, 0) ~= 0 end
-- UI documents (.lui, made in the UI Editor): open one, then use its widgets by name
function Behaviour:openUi(path) return engine.uiDocument(0, path, "") ~= 0 end
function Behaviour:closeUi(path) engine.uiDocument(1, path or "", "") end
function Behaviour:uiOpen(path) return engine.uiDocument(2, path, "") ~= 0 end
function Behaviour:uiClicked(name) return engine.uiDocument(3, "", name) ~= 0 end
function Behaviour:uiChanged(name) return engine.uiDocument(4, "", name) ~= 0 end
function Behaviour:uiValue(name) return engine.uiDocument(5, "", name) end
function Behaviour:setUiValue(name, value) engine.uiDocument(6, "", name, value) end
function Behaviour:setUiText(name, text) engine.uiDocument(7, "", name, tostring(text)) end
function Behaviour:setUiVisible(name, visible) engine.uiDocument(8, "", name, visible and 1 or 0) end
function Behaviour:uiText(name) return engine.uiDocument(9, "", name) end
-- Network games: one player hosts, the others join its address. Entities with a Network
-- Identity are shared; their owner moves them. Handlers: onRpc(name, data, sender),
-- onPlayerJoined(player), onPlayerLeft(player), onConnected(), onDisconnected(reason).
local networkStates = { "offline", "joining", "host", "client" }
local rpcTargets = { host = 0, all = 1, others = 2, owner = 3 }
local function rpcTarget(target) return rpcTargets[string.lower(target or "all")] or 1 end
function Behaviour:hostGame(port, password) return engine.network(0, "", password or "", port or 0) ~= 0 end
function Behaviour:joinGame(address, password) return engine.network(1, address, password or "", 0) ~= 0 end
function Behaviour:leaveGame() engine.network(2) end
function Behaviour:networkState() return networkStates[engine.network(3) + 1] end
function Behaviour:isServer() local s = engine.network(3) return s == 0 or s == 2 end
function Behaviour:isClient() local s = engine.network(3) return s == 1 or s == 3 end
function Behaviour:playerId() return engine.network(4) end
function Behaviour:players()
    local list = {}
    for i = 0, engine.network(5) - 1 do list[#list + 1] = engine.network(6, "", "", i) end
    return list
end
function Behaviour:ping() return engine.network(7) end
function Behaviour:networkError() return engine.network(8) end
-- target: "all" (default), "host", "others" or "owner"; data: a string (or anything tostring takes)
function Behaviour:rpc(name, data, target) return engine.rpc(self.entity, name, data, rpcTarget(target)) end
function Behaviour:rpcOn(entity, name, data, target) return engine.rpc(entity, name, data, rpcTarget(target)) end
function Behaviour:rpcGame(name, data, target) return engine.rpc(nil, name, data, rpcTarget(target)) end
function Behaviour:owner(e) return engine.netEntity(e or self.entity, 0) end
function Behaviour:setOwner(e, player) return engine.netEntity(e, 1, player) ~= 0 end
function Behaviour:hasAuthority(e) return engine.netEntity(e or self.entity, 2) ~= 0 end
function Behaviour:isNetworked(e) return engine.netEntity(e or self.entity, 3) ~= 0 end
function Behaviour:setNetNumber(key, value, e) return engine.netValue(e or self.entity, 0, key, value) end
function Behaviour:netNumber(key, fallback, e)
    local v = engine.netValue(e or self.entity, 1, key)
    if v == nil then return fallback or 0 end
    return v
end
function Behaviour:setNetText(key, text, e) return engine.netValue(e or self.entity, 2, key, tostring(text)) end
function Behaviour:netText(key, fallback, e) return engine.netValue(e or self.entity, 3, key) or fallback or "" end
function Behaviour:setGameNumber(key, value) return engine.netValue(nil, 0, key, value) end
function Behaviour:gameNumber(key, fallback)
    local v = engine.netValue(nil, 1, key)
    if v == nil then return fallback or 0 end
    return v
end
function Behaviour:setGameText(key, text) return engine.netValue(nil, 2, key, tostring(text)) end
function Behaviour:gameText(key, fallback) return engine.netValue(nil, 3, key) or fallback or "" end
-- Game UI widgets (immediate mode: call every update)
function Behaviour:button(text, x, y, w, h) return (engine.ui(0, text, x, y, w or 220, h or 48, 0, 0, 0)) end
function Behaviour:checkbox(text, value, x, y, w, h)
    local changed, v = engine.ui(1, text, x, y, w or 260, h or 40, value and 1 or 0, 0, 0)
    return v ~= 0, changed
end
function Behaviour:slider(text, value, min, max, x, y, w, h)
    local changed, v = engine.ui(2, text, x, y, w or 320, h or 40, value, min, max)
    return v, changed
end
function Behaviour:panel(x, y, w, h) engine.ui(3, "", x, y, w, h, 0, 0, 0) end
function Behaviour:uiStyle(accent, fontSize) engine.uiStyle(accent.x, accent.y, accent.z, fontSize or 22) end

-- Debug drawing (one step)
local red, green = { x = 1, y = 0, z = 0 }, { x = 0, y = 1, z = 0 }
function Behaviour:debugLine(a, b, color)
    color = color or red
    engine.debugDraw(0, a.x, a.y, a.z, b.x, b.y, b.z, color.x, color.y, color.z, 1)
end
function Behaviour:debugBox(center, halfSize, color)
    color = color or green
    engine.debugDraw(1, center.x, center.y, center.z, halfSize.x, halfSize.y, halfSize.z, color.x, color.y, color.z, 1)
end
function Behaviour:debugSphere(center, radius, color)
    color = color or green
    engine.debugDraw(2, center.x, center.y, center.z, radius, radius, radius, color.x, color.y, color.z, 1)
end

-- Navigation
function Behaviour:findPath(from, to)
    local flat = engine.findPath(from.x, from.y, from.z, to.x, to.y, to.z)
    local points = {}
    for i = 1, #flat, 3 do points[#points + 1] = vec3(flat[i], flat[i + 1], flat[i + 2]) end
    return points
end
function Behaviour:moveTo(target) return engine.navigation(self.entity, 1, vecArgs(target)) end
function Behaviour:stopMoving() engine.navigation(self.entity, 2, 0, 0, 0) end
function Behaviour:isMoving() return engine.navigation(self.entity, 3, 0, 0, 0) end

-- Saved game data
function Behaviour:saveNumber(key, value) engine.saveNumber(key, value) end
function Behaviour:loadNumber(key, fallback) return engine.loadNumber(key, fallback or 0) end
function Behaviour:saveText(key, value) engine.saveText(key, tostring(value)) end
function Behaviour:loadText(key, fallback) return engine.loadText(key, fallback or "") end
function Behaviour:hasSave(key) return engine.save(4, key) end
function Behaviour:deleteSave(key) engine.save(5, key) end
function Behaviour:deleteAllSaves() engine.save(6, "") end

-- Localization, game menu, timelines
function Behaviour:tr(key) return engine.localize(0, key) or key end
function Behaviour:setLanguage(code) return engine.localize(1, code) ~= nil end
function Behaviour:language() return engine.localize(2, "") or "" end
function Behaviour:openGameMenu() engine.gameMenu(0) end
function Behaviour:openGameSettings() engine.gameMenu(2) end
function Behaviour:gameMenuOpen() return engine.gameMenu(1) ~= 0 end
function Behaviour:playTimeline(e) return engine.timeline(e or self.entity, 0, "") ~= 0 end
function Behaviour:stopTimeline(e) engine.timeline(e or self.entity, 1, "") end
function Behaviour:timelinePlaying(e) return engine.timeline(e or self.entity, 2, "") ~= 0 end
function Behaviour:timelineTime(e) return engine.timeline(e or self.entity, 3, "") end
function Behaviour:timelineEvent(name) return engine.timeline(nil, 4, name) ~= 0 end

-- print goes to the console
function print(...)
    local parts = table.pack(...)
    for i = 1, parts.n do parts[i] = tostring(parts[i]) end
    engine.log(0, table.concat(parts, " ", 1, parts.n))
end

---------------------------------------------------------------------------------------------
-- LuaLum: Official Lumora Luau Gameplay Framework (Signal, Tween, Timer, StateMachine, Pool, Math)
---------------------------------------------------------------------------------------------
LuaLum = {
    version = "0.2.5-beta.1",
}

function LuaLum.extend()
    return Behaviour:extend()
end

function LuaLum.loadObject(path)
    return engine.loadObject(path)
end

-- LuaLum.Math
LuaLum.Math = {}
function LuaLum.Math.clamp(v, lo, hi) return math.max(lo, math.min(hi, v)) end
function LuaLum.Math.lerp(a, b, t) return a + (b - a) * t end
function LuaLum.Math.inverseLerp(a, b, v)
    if math.abs(b - a) < 1e-8 then return 0 end
    return LuaLum.Math.clamp((v - a) / (b - a), 0, 1)
end
function LuaLum.Math.remap(inMin, inMax, outMin, outMax, v)
    return LuaLum.Math.lerp(outMin, outMax, LuaLum.Math.inverseLerp(inMin, inMax, v))
end
function LuaLum.Math.damp(a, b, lambda, dt)
    return LuaLum.Math.lerp(a, b, 1 - math.exp(-lambda * dt))
end
function LuaLum.Math.smoothstep(e0, e1, x)
    local t = LuaLum.Math.inverseLerp(e0, e1, x)
    return t * t * (3 - 2 * t)
end
function LuaLum.Math.approach(current, target, maxDelta)
    if current < target then return math.min(current + maxDelta, target) end
    return math.max(current - maxDelta, target)
end
function LuaLum.Math.sign(v) return v > 0 and 1 or (v < 0 and -1 or 0) end

-- LuaLum.Signal
LuaLum.Signal = {}
LuaLum.Signal.__index = LuaLum.Signal
function LuaLum.Signal.new()
    return setmetatable({ _listeners = {} }, LuaLum.Signal)
end
function LuaLum.Signal:connect(fn)
    local conn = { fn = fn, connected = true, once = false }
    table.insert(self._listeners, conn)
    return {
        disconnect = function() conn.connected = false end,
    }
end
function LuaLum.Signal:once(fn)
    local conn = { fn = fn, connected = true, once = true }
    table.insert(self._listeners, conn)
    return {
        disconnect = function() conn.connected = false end,
    }
end
function LuaLum.Signal:fire(...)
    local nextList = {}
    for _, c in ipairs(self._listeners) do
        if c.connected then
            if c.once then c.connected = false end
            c.fn(...)
            if c.connected then table.insert(nextList, c) end
        end
    end
    self._listeners = nextList
end
function LuaLum.Signal:disconnectAll()
    self._listeners = {}
end

-- LuaLum.Tween
LuaLum.Tween = { _active = {} }
LuaLum.Tween.Ease = {
    linear = function(t) return t end,
    quadIn = function(t) return t * t end,
    quadOut = function(t) return 1 - (1 - t) * (1 - t) end,
    quadInOut = function(t) return t < 0.5 and 2 * t * t or 1 - ((-2 * t + 2) ^ 2) / 2 end,
    cubicIn = function(t) return t * t * t end,
    cubicOut = function(t) return 1 - (1 - t) ^ 3 end,
    cubicInOut = function(t) return t < 0.5 and 4 * t * t * t or 1 - ((-2 * t + 2) ^ 3) / 2 end,
    backOut = function(t)
        local c1 = 1.70158
        local c3 = c1 + 1
        return 1 + c3 * ((t - 1) ^ 3) + c1 * ((t - 1) ^ 2)
    end,
    bounceOut = function(t)
        local n1, d1 = 7.5625, 2.75
        if t < 1 / d1 then return n1 * t * t
        elseif t < 2 / d1 then t = t - 1.5 / d1; return n1 * t * t + 0.75
        elseif t < 2.5 / d1 then t = t - 2.25 / d1; return n1 * t * t + 0.9375
        else t = t - 2.625 / d1; return n1 * t * t + 0.984375 end
    end,
}
function LuaLum.Tween.to(from, to, duration, easeName, onUpdate, onComplete)
    local easeFn = type(easeName) == "function" and easeName or (LuaLum.Tween.Ease[easeName or "quadOut"] or LuaLum.Tween.Ease.quadOut)
    local tw = {
        from = from,
        to = to,
        duration = math.max(duration or 0.001, 1e-4),
        elapsed = 0,
        ease = easeFn,
        onUpdate = onUpdate,
        onComplete = onComplete,
        cancelled = false,
    }
    table.insert(LuaLum.Tween._active, tw)
    return { cancel = function() tw.cancelled = true end }
end
function LuaLum.Tween.update(dt)
    local keep = {}
    for _, tw in ipairs(LuaLum.Tween._active) do
        if not tw.cancelled then
            tw.elapsed = tw.elapsed + dt
            local raw = math.min(tw.elapsed / tw.duration, 1)
            local alpha = tw.ease(raw)
            local val
            if type(tw.from) == "table" and tw.from.lerp then
                val = tw.from:lerp(tw.to, alpha)
            else
                val = tw.from + (tw.to - tw.from) * alpha
            end
            if tw.onUpdate then tw.onUpdate(val, raw) end
            if raw >= 1 then
                if tw.onComplete then tw.onComplete() end
            else
                table.insert(keep, tw)
            end
        end
    end
    LuaLum.Tween._active = keep
end

-- LuaLum.Timer
LuaLum.Timer = { _tasks = {}, _nextId = 1 }
function LuaLum.Timer.after(delay, fn)
    local id = LuaLum.Timer._nextId
    LuaLum.Timer._nextId = id + 1
    table.insert(LuaLum.Timer._tasks, { id = id, remaining = math.max(delay, 0), interval = nil, fn = fn, cancelled = false })
    return id
end
function LuaLum.Timer.every(interval, fn)
    local id = LuaLum.Timer._nextId
    LuaLum.Timer._nextId = id + 1
    local iv = math.max(interval, 1e-4)
    table.insert(LuaLum.Timer._tasks, { id = id, remaining = iv, interval = iv, fn = fn, cancelled = false })
    return id
end
function LuaLum.Timer.cancel(id)
    for _, t in ipairs(LuaLum.Timer._tasks) do
        if t.id == id then t.cancelled = true end
    end
end
function LuaLum.Timer.update(dt)
    local keep = {}
    for _, t in ipairs(LuaLum.Timer._tasks) do
        if not t.cancelled then
            t.remaining = t.remaining - dt
            if t.remaining <= 0 then
                t.fn()
                if t.interval and not t.cancelled then
                    t.remaining = t.interval
                    table.insert(keep, t)
                end
            else
                table.insert(keep, t)
            end
        end
    end
    LuaLum.Timer._tasks = keep
end

-- LuaLum.StateMachine
LuaLum.StateMachine = {}
LuaLum.StateMachine.__index = LuaLum.StateMachine
function LuaLum.StateMachine.new(initial, states)
    local sm = setmetatable({ _states = states or {}, _current = initial }, LuaLum.StateMachine)
    local s = sm._states[initial]
    if s and s.onEnter then s.onEnter(sm) end
    return sm
end
function LuaLum.StateMachine:current() return self._current end
function LuaLum.StateMachine:transition(name)
    if name == self._current or not self._states[name] then return false end
    local prev = self._states[self._current]
    if prev and prev.onExit then prev.onExit(self) end
    self._current = name
    local nextS = self._states[name]
    if nextS and nextS.onEnter then nextS.onEnter(self) end
    return true
end
function LuaLum.StateMachine:update(dt)
    local s = self._states[self._current]
    if s and s.onUpdate then s.onUpdate(self, dt) end
end

-- LuaLum.Pool
LuaLum.Pool = {}
LuaLum.Pool.__index = LuaLum.Pool
function LuaLum.Pool.new(factory, reset, initialSize)
    local pool = setmetatable({ _factory = factory, _reset = reset, _free = {} }, LuaLum.Pool)
    for _ = 1, (initialSize or 0) do
        table.insert(pool._free, factory())
    end
    return pool
end
function LuaLum.Pool:acquire()
    local n = #self._free
    if n > 0 then
        local obj = self._free[n]
        self._free[n] = nil
        return obj
    end
    return self._factory()
end
function LuaLum.Pool:release(obj)
    if self._reset then self._reset(obj) end
    table.insert(self._free, obj)
end
function LuaLum.Pool:size() return #self._free end

-- LuaLum.EventBus (decoupled global pub/sub)
LuaLum.EventBus = { _topics = {} }
function LuaLum.EventBus.subscribe(topic, fn)
    if not LuaLum.EventBus._topics[topic] then
        LuaLum.EventBus._topics[topic] = LuaLum.Signal.new()
    end
    return LuaLum.EventBus._topics[topic]:connect(fn)
end
function LuaLum.EventBus.once(topic, fn)
    if not LuaLum.EventBus._topics[topic] then
        LuaLum.EventBus._topics[topic] = LuaLum.Signal.new()
    end
    return LuaLum.EventBus._topics[topic]:once(fn)
end
function LuaLum.EventBus.emit(topic, ...)
    local sig = LuaLum.EventBus._topics[topic]
    if sig then sig:fire(...) end
end
function LuaLum.EventBus.clear(topic)
    if topic then LuaLum.EventBus._topics[topic] = nil else LuaLum.EventBus._topics = {} end
end

-- LuaLum.Spring (critically/under-damped harmonic spring for camera shake, UI & weapon sway)
LuaLum.Spring = {}
LuaLum.Spring.__index = LuaLum.Spring
function LuaLum.Spring.new(initial, stiffness, damping)
    local isVec = type(initial) == "table" and initial.lerp ~= nil
    local zero = isVec and vec3(0, 0, 0) or 0
    return setmetatable({
        value = initial or 0,
        target = initial or 0,
        velocity = zero,
        stiffness = stiffness or 180,
        damping = damping or 18,
    }, LuaLum.Spring)
end
function LuaLum.Spring:setTarget(t) self.target = t end
function LuaLum.Spring:impulse(v) self.velocity = self.velocity + v end
function LuaLum.Spring:update(dt)
    local clamped = math.min(dt, 0.05)
    local accel = (self.target - self.value) * self.stiffness - self.velocity * self.damping
    self.velocity = self.velocity + accel * clamped
    self.value = self.value + self.velocity * clamped
    return self.value
end

-- LuaLum.Task (coroutine scheduler with LuaLum.Task.wait(seconds))
LuaLum.Task = { _running = {} }
function LuaLum.Task.spawn(fn)
    local co = coroutine.create(fn)
    local ok, waitSec = coroutine.resume(co)
    if ok and coroutine.status(co) ~= "dead" then
        table.insert(LuaLum.Task._running, { co = co, wait = tonumber(waitSec) or 0 })
    end
    return co
end
function LuaLum.Task.wait(seconds)
    return coroutine.yield(seconds or 0)
end
function LuaLum.Task.update(dt)
    local keep = {}
    for _, item in ipairs(LuaLum.Task._running) do
        item.wait = item.wait - dt
        if item.wait <= 0 then
            local ok, nextWait = coroutine.resume(item.co)
            if ok and coroutine.status(item.co) ~= "dead" then
                item.wait = tonumber(nextWait) or 0
                table.insert(keep, item)
            end
        else
            table.insert(keep, item)
        end
    end
    LuaLum.Task._running = keep
end

-- LuaLum.Store (reactive observable state for HUD/inventory/HP)
LuaLum.Store = {}
LuaLum.Store.__index = LuaLum.Store
function LuaLum.Store.new(initial)
    local data = {}
    if initial then
        for k, v in pairs(initial) do data[k] = v end
    end
    return setmetatable({ _data = data, _watchers = {} }, LuaLum.Store)
end
function LuaLum.Store:get(key) return self._data[key] end
function LuaLum.Store:set(key, val)
    local prev = self._data[key]
    if prev == val then return end
    self._data[key] = val
    local sig = self._watchers[key]
    if sig then sig:fire(val, prev) end
end
function LuaLum.Store:watch(key, fn)
    if not self._watchers[key] then self._watchers[key] = LuaLum.Signal.new() end
    return self._watchers[key]:connect(fn)
end

-- LuaLum.BehaviorTree (Luau-native AI Behavior Tree builder)
LuaLum.BehaviorTree = {}
function LuaLum.BehaviorTree.action(fn)
    return function(bb, dt) return fn(bb, dt) end
end
function LuaLum.BehaviorTree.condition(fn)
    return function(bb, dt) return fn(bb, dt) and "Success" or "Failure" end
end
function LuaLum.BehaviorTree.sequence(children)
    return function(bb, dt)
        for _, c in ipairs(children) do
            local s = c(bb, dt)
            if s ~= "Success" then return s end
        end
        return "Success"
    end
end
function LuaLum.BehaviorTree.selector(children)
    return function(bb, dt)
        for _, c in ipairs(children) do
            local s = c(bb, dt)
            if s ~= "Failure" then return s end
        end
        return "Failure"
    end
end
function LuaLum.BehaviorTree.inverter(child)
    return function(bb, dt)
        local s = child(bb, dt)
        if s == "Success" then return "Failure" elseif s == "Failure" then return "Success" end
        return s
    end
end

-- LuaLum.Quest (Luau-native quest & objective tracker with onCompleted signal)
LuaLum.Quest = {}
LuaLum.Quest.__index = LuaLum.Quest
function LuaLum.Quest.new()
    return setmetatable({ _quests = {}, onCompleted = LuaLum.Signal.new() }, LuaLum.Quest)
end
function LuaLum.Quest:register(id, title, objectives)
    local objs = {}
    for _, o in ipairs(objectives or {}) do
        objs[o.id] = { id = o.id, required = o.required or 1, progress = 0 }
    end
    self._quests[id] = { id = id, title = title, active = false, completed = false, objectives = objs }
end
function LuaLum.Quest:start(id)
    local q = self._quests[id]
    if q then q.active = true end
end
function LuaLum.Quest:advance(id, objId, delta)
    local q = self._quests[id]
    if not q or not q.active or q.completed then return false end
    local obj = q.objectives[objId]
    if not obj then return false end
    obj.progress = math.min(obj.progress + (delta or 1), obj.required)
    local done = true
    for _, o in pairs(q.objectives) do
        if o.progress < o.required then done = false break end
    end
    if done then
        q.completed = true
        q.active = false
        self.onCompleted:fire(id, q.title)
    end
    return true
end
function LuaLum.Quest:isCompleted(id)
    local q = self._quests[id]
    return q ~= nil and q.completed
end

-- Unified tick helper: advances Tweens, Timers, and Coroutine Tasks in one call.
function LuaLum.update(dt)
    LuaLum.Tween.update(dt)
    LuaLum.Timer.update(dt)
    LuaLum.Task.update(dt)
end

---------------------------------------------------------------------------------------------
-- Called by the engine
---------------------------------------------------------------------------------------------
local lumora = {}
local _currentSelf = nil

function lumora.setCurrentSelf(inst)
    local prev = _currentSelf
    _currentSelf = inst
    return prev
end

-- Expose all Behaviour methods as globals so scripts can call moveBy(...), keyDown(...),
-- setUiText(...), findWithTag(...), etc. without needing to prefix `self:` every time.
for k, fn in pairs(Behaviour) do
    if type(fn) == "function" and k ~= "extend" and k ~= "_tick" and _G[k] == nil then
        _G[k] = function(...)
            if _currentSelf == nil then
                error(k .. "() requires an active Behaviour instance", 2)
            end
            return fn(_currentSelf, ...)
        end
    end
end

function lumora.makeScriptEnv()
    local env = {}
    return setmetatable(env, {
        __index = function(_, k)
            if k == "self" then return _currentSelf end
            if _currentSelf ~= nil then
                local v = rawget(_currentSelf, k)
                if v ~= nil then return v end
            end
            return _G[k]
        end,
    })
end

--- Turns whatever a script file returned (or flat globals in `env`) into a class.
function lumora.class(value, file, env)
    if value == nil and type(env) == "table" then
        local cls = Behaviour:extend()
        local lifecycle = {
            "start", "update", "onCollision", "onReload",
            "onRpc", "onPlayerJoined", "onPlayerLeft", "onConnected", "onDisconnected",
        }
        for _, name in ipairs(lifecycle) do
            local fn = rawget(env, name)
            if type(fn) == "function" then
                cls[name] = function(_, ...)
                    return fn(...)
                end
            end
        end
        return cls
    end
    if type(value) ~= "table" then
        error(file .. " must return a behaviour table or define lifecycle functions (start/update)", 0)
    end
    if getmetatable(value) == nil then
        value.__index = value.__index or value
        setmetatable(value, { __index = Behaviour })
    end
    return value
end

function lumora.new(class, entity)
    return setmetatable({ entity = entity }, class)
end

return lumora
