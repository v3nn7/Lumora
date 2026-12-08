#include "TestUtils.hpp"

#include "runtime/AudioWorld.hpp"
#include "core/FileSystem.hpp"
#include "core/PakArchive.hpp"
#include "runtime/PlutoScript.hpp"
#include "runtime/Simulation.hpp"
#include "scene/Hud.hpp"
#include "scene/Scene.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <thread>

using namespace lumora;

namespace {

void write(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

struct LuaWorld {
    test::TempDir dir;
    Scene scene;
    std::unique_ptr<Simulation> sim;

    entt::entity add(const std::string& name, const std::string& behaviour, const std::string& parameters = {}) {
        const entt::entity e = scene.createEntity(name);
        auto& script = scene.registry().emplace<ScriptComponent>(e);
        script.behaviour = behaviour;
        script.parameters = parameters;
        return e;
    }
    void start() {
        sim = std::make_unique<Simulation>(scene);
        sim->setProjectRoot(dir.path());
        sim->setScripts(nullptr);  // Lua and visual scripts only
    }
    glm::vec3 position(entt::entity e) { return scene.registry().get<TransformComponent>(e).position; }
};

} // namespace

TEST(PlutoScript, BehaviourMovesItsEntityAndReadsParameters) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/Mover.lua", R"(
        local Mover = Behaviour:extend()
        function Mover:start()
            self.speed = self:param("speed", 1)
            self:setPosition(vec3(0, 1, 0))
        end
        function Mover:update(dt)
            self:moveBy(vec3(self.speed * dt, 0, 0))
        end
        return Mover
    )");
    const entt::entity e = w.add("Box", "Scripts/Mover.lua", "speed=4");
    w.start();
    for (int i = 0; i < 60; ++i) w.sim->step();
    const glm::vec3 p = w.position(e);
    EXPECT_NEAR(p.x, 4.0f * static_cast<float>(w.sim->simulatedSeconds()), 1e-3f);
    EXPECT_FLOAT_EQ(p.y, 1.0f);
    EXPECT_EQ(w.sim->scriptInstances(), 1u);
}

TEST(PlutoScript, PlainTablesTimersRequireAndOtherEntities) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/util/numbers.lua", "return { double = function(x) return x * 2 end }");
    write(w.dir.path() / "Scripts/Boss.lua", R"(
        local numbers = require("util.numbers")
        local Boss = {}                       -- a plain table also works
        function Boss:start()
            self.ticks = 0
            self:every(0.1, function(me) me.ticks = me.ticks + 1 end)
            self:after(0.25, function(me)
                local target = me:find("Target")
                me:setPositionOf(target, vec3(numbers.double(21), 0, 0))
            end)
        end
        function Boss:update(dt)
            self:setPosition(vec3(self.ticks, 0, 0))
        end
        return Boss
    )");
    const entt::entity boss = w.add("Boss", "Scripts/Boss.lua");
    const entt::entity target = w.scene.createEntity("Target");
    w.start();
    const int steps = static_cast<int>(std::ceil(0.55 / w.sim->fixedStep()));
    for (int i = 0; i < steps; ++i) w.sim->step();
    EXPECT_FLOAT_EQ(w.position(target).x, 42.0f) << "after() ran once, require() loaded the module";
    EXPECT_NEAR(w.position(boss).x, 5.0f, 1.0f) << "every(0.1) ticked about five times";
}

TEST(PlutoScript, ErrorsDisableOnlyTheBrokenBehaviour) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/Broken.lua", R"(
        local B = Behaviour:extend()
        function B:update(dt) error("boom") end
        return B
    )");
    write(w.dir.path() / "Scripts/Syntax.lua", "local B = {  -- missing brace");
    write(w.dir.path() / "Scripts/Good.lua", R"(
        local G = Behaviour:extend()
        function G:update(dt) self:moveBy(vec3(0, 0, 1)) end
        return G
    )");
    w.add("A", "Scripts/Broken.lua");
    w.add("B", "Scripts/Syntax.lua");
    w.add("C", "Scripts/Missing.lua");
    const entt::entity good = w.add("D", "Scripts/Good.lua");
    w.start();
    for (int i = 0; i < 3; ++i) w.sim->step();
    EXPECT_FLOAT_EQ(w.position(good).z, 3.0f);
    EXPECT_EQ(w.sim->scriptInstances(), 1u) << "the failing behaviours were disabled";
}

TEST(PlutoScript, SandboxHasNoFileOrProcessAccess) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/Probe.lua", R"(
        local P = Behaviour:extend()
        function P:start()
            local hidden = (io == nil) and (os.execute == nil) and (dofile == nil) and (loadfile == nil)
                           and (package == nil) and (os.clock ~= nil)
            self:setPosition(vec3(hidden and 1 or -1, 0, 0))
            local ok = pcall(require, "../../etc/passwd")
            self:setScale(vec3(ok and -1 or 1, 1, 1))
        end
        return P
    )");
    const entt::entity e = w.add("Probe", "Scripts/Probe.lua");
    w.start();
    w.sim->step();
    EXPECT_FLOAT_EQ(w.position(e).x, 1.0f);
    EXPECT_FLOAT_EQ(w.scene.registry().get<TransformComponent>(e).scale.x, 1.0f) << "require cannot leave Scripts/";
}

TEST(PlutoScript, SandboxLoadsNoBytecodeAndBoundsMemory) {
    test::TempDir dir;
    script::EngineApi api{};
    api.log = [](void*, int, const char*) {};
    PlutoHost host(&api, dir.path());
    std::string error;
    EXPECT_TRUE(host.run("assert(load('return 1 + 1')() == 2)", error)) << error;
    EXPECT_TRUE(host.run("local f = load('return x', 'c', 't', {x = 5}) assert(f() == 5)", error)) << error << ": environments work";
    EXPECT_TRUE(host.run("assert(string.dump == nil)", error)) << error;
    // A binary chunk (Lua 5.4's signature), also when the script asks for binary mode.
    EXPECT_TRUE(host.run(R"(
        local f, e = load("\27LuaT\0\25\147\13\10\26\10")
        assert(f == nil and e:find("binary"), e)
        f, e = load("\27LuaT\0\25\147\13\10\26\10", "c", "b")
        assert(f == nil and e:find("binary"), e)
    )", error)) << error;

    host.setMemoryLimit(host.memoryUsed() + (std::size_t{8} << 20));
    EXPECT_FALSE(host.run("local t = {} for i = 1, 1e6 do t[i] = string.rep('x', 4096) .. i end", error));
    EXPECT_NE(error.find("not enough memory"), std::string::npos) << error;
    EXPECT_TRUE(host.run("local s = string.rep('y', 1000) assert(#s == 1000)", error)) << error << ": still usable afterwards";
}

TEST(PlutoScript, EndlessLoopIsAbortedByTheWatchdog) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/Loop.lua", R"(
        local L = Behaviour:extend()
        function L:update(dt) while true do end end
        return L
    )");
    w.add("Loop", "Scripts/Loop.lua");
    w.start();
    // The default limit is 5 s; the test only checks that the step returns and the behaviour is gone.
    const auto begin = std::chrono::steady_clock::now();
    w.sim->step();
    EXPECT_LT(std::chrono::steady_clock::now() - begin, std::chrono::seconds(30));
    EXPECT_EQ(w.sim->scriptInstances(), 0u);
}

TEST(PlutoScript, SavingTheFileReloadsTheBehaviour) {
    LuaWorld w;
    const auto file = w.dir.path() / "Scripts/Hot.lua";
    write(file, "local H = Behaviour:extend() function H:update() self:setPosition(vec3(1, 0, 0)) end return H");
    const entt::entity e = w.add("Hot", "Scripts/Hot.lua");
    w.start();
    w.sim->step();
    EXPECT_FLOAT_EQ(w.position(e).x, 1.0f);
    write(file, "local H = Behaviour:extend() function H:update() self:setPosition(vec3(2, 0, 0)) end return H");
    std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds(5));
    const int steps = static_cast<int>(std::ceil(1.0 / w.sim->fixedStep()));
    for (int i = 0; i < steps; ++i) w.sim->step();
    EXPECT_FLOAT_EQ(w.position(e).x, 2.0f) << "the new code runs after the file changed";
}

TEST(PlutoScript, DrawsOnTheHud) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/Hud.lua", R"(
        local H = Behaviour:extend()
        function H:update()
            self:drawRect(10, 10, 100, 20, vec3(1, 0, 0), 0.5)
            self:drawText("Score: " .. 3, 10, 40)
        end
        return H
    )");
    w.add("Hud", "Scripts/Hud.lua");
    w.start();
    w.sim->step();
    ASSERT_EQ(w.sim->hud().rects.size(), 1u);
    ASSERT_EQ(w.sim->hud().texts.size(), 1u);
    EXPECT_EQ(w.sim->hud().texts[0].utf8, "Score: 3");
    EXPECT_FLOAT_EQ(w.sim->hud().rects[0].color.a, 0.5f);
}

TEST(PlutoScript, PicturesFontsAndMixerBuses) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/Hud.lua", R"(
        local H = Behaviour:extend()
        function H:update()
            self:drawImage("Content/UI/Heart.png", 10, 10, 32, 32, vec3(1, 0.5, 0.5), 0.75)
            self:drawTextFont("Ready", "Content/Fonts/Title.ttf", 50, 10, 30)
            self:setBusVolume("Music", 0.25)
            self:setBusMuted("SFX", true)
            self.music = self:busVolume("Music")
            self.muted = self:busMuted("SFX")
            if self.music > 0.2 and self.muted then self:drawText("ok", 0, 0) end
        end
        return H
    )");
    w.add("Hud", "Scripts/Hud.lua");
    w.start();
    w.sim->step();
    const HudCanvas& hud = w.sim->hud();
    ASSERT_EQ(hud.images.size(), 1u);
    EXPECT_EQ(hud.images[0].texture, "Content/UI/Heart.png");
    EXPECT_EQ(hud.images[0].size, glm::vec2(32.0f));
    EXPECT_FLOAT_EQ(hud.images[0].color.a, 0.75f);
    ASSERT_GE(hud.texts.size(), 1u);
    EXPECT_EQ(hud.texts[0].font, "Content/Fonts/Title.ttf");
    EXPECT_FLOAT_EQ(hud.texts[0].size, 30.0f);
    if (w.sim->audio() != nullptr && w.sim->audio()->busVolume("Music") >= 0.0f) {
        EXPECT_FLOAT_EQ(w.sim->audio()->busVolume("Music"), 0.25f);
        ASSERT_EQ(hud.texts.size(), 2u) << "the script read the bus back";
    }
}

TEST(PlutoScript, DebuggerBreakpointsStepLocalsAndSelf) {
    LuaWorld w;
    const auto file = w.dir.path() / "Scripts" / "Dbg.lua";
    write(file,
          "local D = Behaviour:extend()\n"      // line 1
          "local function addOne(n)\n"          // line 2
          "    local doubled = n * 2\n"         // line 3
          "    return doubled + 1\n"            // line 4
          "end\n"                               // line 5
          "function D:start()\n"                // line 6
          "    self.score = 10\n"               // line 7
          "    local x = addOne(self.score)\n"  // line 8
          "    self.score = x\n"                // line 9
          "end\n"                               // line 10
          "return D\n");                        // line 11

    struct Guard {
        ~Guard() {
            pluto_debug::setHandler({});
            pluto_debug::clearBreakpoints();
            pluto_debug::reset();
        }
    } guard;

    const std::string key = pluto_debug::keyOf(file);
    pluto_debug::setBreakpoints(key, {8});

    std::vector<int> pausedLines;
    std::string seenSelfScore;
    std::string seenLocalDoubled;
    std::size_t maxStackDepth = 0;

    pluto_debug::setHandler([&](const pluto_debug::PauseState& s) -> pluto_debug::Action {
        pausedLines.push_back(s.line);
        maxStackDepth = std::max(maxStackDepth, s.stack.size());
        for (const auto& f : s.selfFields) {
            if (f.name == "score" && seenSelfScore.empty()) seenSelfScore = f.value;
        }
        for (const auto& l : s.locals) {
            if (l.name == "doubled") seenLocalDoubled = l.value;
        }
        if (pausedLines.size() == 1) return pluto_debug::Action::StepInto;  // line 8 -> enters addOne (line 3)
        if (pausedLines.size() == 2) return pluto_debug::Action::StepOver;  // line 3 -> line 4
        if (pausedLines.size() == 3) return pluto_debug::Action::StepOut;   // line 4 -> back to start (line 9)
        return pluto_debug::Action::Continue;
    });

    w.add("Hero", "Scripts/Dbg.lua");
    w.start();
    w.sim->step();

    ASSERT_EQ(pausedLines.size(), 4u);
    EXPECT_EQ(pausedLines[0], 8);
    EXPECT_EQ(pausedLines[1], 3);
    EXPECT_EQ(pausedLines[2], 4);
    EXPECT_EQ(pausedLines[3], 9);
    EXPECT_EQ(seenSelfScore, "10");
    EXPECT_EQ(seenLocalDoubled, "20");
    EXPECT_GE(maxStackDepth, 2u);
}

TEST(PlutoScript, PlutoSyntaxFeaturesAndModules) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/mathx/helpers.pluto", R"(
local M = {}
function M.sumEven(limit)
    local acc = 0
    for i = 1, limit do
        if i % 2 == 0 then
            acc = acc + i
        end
    end
    return acc
end
return M
)");
    write(w.dir.path() / "Scripts/TypedRunner.pluto", R"(
local helpers = require("mathx.helpers")
local Runner = Pluto.extend()

function Runner:start()
    local total = helpers.sumEven(10) -- 2+4+6+8+10 = 30
    local v = vec3(1, 2, 3)
    self.value = total + v.x + v.y + v.z -- 36
    self.label = string.format("val=%d", self.value // 1) -- Lua 5.4 integer division
    self:setPosition(vec3(self.value, 0, 0))
end

function Runner:update(dt)
    local p = self:position()
    p.y = p.y + dt * 10
    self:setPosition(p)
    self:drawText(self.label, 10, 10)
end

return Runner
)");

    const entt::entity e = w.add("Runner", "Scripts/TypedRunner.pluto");
    w.start();
    for (int i = 0; i < 10; ++i) w.sim->step();

    const glm::vec3 pos = w.scene.registry().get<TransformComponent>(e).position;
    EXPECT_FLOAT_EQ(pos.x, 36.0f) << "Pluto require(.pluto), Lua 5.4 integer div, vec3 worked";
    EXPECT_NEAR(pos.y, 10.0f / 6.0f, 0.05f) << "update(dt) ran for 10 steps";
    ASSERT_FALSE(w.sim->hud().texts.empty());
    EXPECT_EQ(w.sim->hud().texts.back().utf8, "val=36");
}

TEST(PlutoScript, InstantHotReloadDuringPlayModeWithoutRestart) {
    LuaWorld w;
    const auto scriptPath = w.dir.path() / "Scripts/HotMover.pluto";
    write(scriptPath, R"(
local Mover = Behaviour:extend()
function Mover:update(dt)
    local p = self:position()
    p.x = p.x + 1.0
    self:setPosition(p)
end
return Mover
)");

    const entt::entity e = w.add("Hero", "Scripts/HotMover.pluto");
    w.start();
    w.sim->step();
    EXPECT_FLOAT_EQ(w.scene.registry().get<TransformComponent>(e).position.x, 1.0f);

    // Overwrite the script and trigger immediate hot-reload during Play mode (no Stop -> Play).
    write(scriptPath, R"(
local Mover = Behaviour:extend()
function Mover:update(dt)
    local p = self:position()
    p.x = p.x + 10.0
    self:setPosition(p)
end
return Mover
)");
    ASSERT_TRUE(w.sim->reloadScript(scriptPath));
    w.sim->step();

    // Entity preserved its previous x=1.0 position and applied the new +10.0 behaviour immediately.
    EXPECT_FLOAT_EQ(w.scene.registry().get<TransformComponent>(e).position.x, 11.0f);
}

TEST(PlutoScript, Api2DPhysicsAndSprites) {
    LuaWorld w;
    const auto scriptPath = w.dir.path() / "Scripts/Hero2D.pluto";
    write(scriptPath, R"(
local Hero2D = Behaviour:extend()
function Hero2D:start()
    self:setSpriteFrame(2)
    self:setSpriteFlip(true, false)
    self:playSpriteAnim(0, 4, 12.0, true)
    self:setVelocity2D(6.0, 0.0)
end
function Hero2D:update(dt)
    local hit = self:raycast2D(self:position().x, self:position().y, 1.0, 0.0, 10.0)
    if hit then
        self:setSpriteFlip(false, true)
    end
end
return Hero2D
)");

    const entt::entity wall = w.scene.createEntity("Wall");
    w.scene.registry().get<TransformComponent>(wall).position = {5.0f, 0.0f, 0.0f};
    w.scene.registry().emplace<BoxCollider2DComponent>(wall).size = {1.0f, 4.0f};

    const entt::entity e = w.add("Hero2D", "Scripts/Hero2D.pluto");
    w.scene.registry().get<TransformComponent>(e).position = {0.0f, 0.0f, 0.0f};
    auto& rb = w.scene.registry().emplace<RigidBody2DComponent>(e);
    rb.gravityScale = 0.0f;
    w.scene.registry().emplace<BoxCollider2DComponent>(e).size = {0.8f, 0.8f};
    w.scene.registry().emplace<SpriteRendererComponent>(e);
    auto& anim = w.scene.registry().emplace<SpriteAnimatorComponent>(e);
    anim.columns = 4;
    anim.rows = 1;
    anim.frameCount = 4;
    anim.playing = false;

    w.start();
    for (int i = 0; i < 15; ++i) w.sim->step();

    const auto& tr = w.scene.registry().get<TransformComponent>(e);
    const auto& sr = w.scene.registry().get<SpriteRendererComponent>(e);
    EXPECT_GT(tr.position.x, 0.5f) << "setVelocity2D should move entity along +X";
    EXPECT_NEAR(tr.position.z, 0.0f, 1e-3f) << "2D physics locks Z";
    EXPECT_TRUE(sr.flipY) << "raycast2D hit the wall at +X and set flipY=true";
    EXPECT_TRUE(w.scene.registry().get<SpriteAnimatorComponent>(e).playing);
}

TEST(PlutoScript, PlutoFrameworkAndExtensionWork) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/PlutoDemo.pluto", R"(
local Demo = Pluto.extend()
function Demo:start()
    self.sig = Pluto.Signal.new()
    self.fired = 0
    self.sig:connect(function(v) self.fired = self.fired + v end)
    self.sig:fire(3)

    self.pool = Pluto.Pool.new(function() return { x = 0 } end, function(o) o.x = 0 end, 2)
    local item = self.pool:acquire()
    item.x = 42
    self.pool:release(item)

    self.sm = Pluto.StateMachine.new("Idle", {
        Idle = {},
        Active = {},
    })
    self.sm:transition("Active")

    Pluto.Tween.to(0, 10, 0.1, "quadOut", function(val)
        self:setPosition(vec3(val, self.fired, self.pool:size()))
    end)
    Pluto.Timer.after(0.05, function()
        self:setScale(vec3(2, 2, 2))
    end)

    -- EventBus + Reactive Store + Spring + Coroutine Task + BehaviorTree + Quest
    self.store = Pluto.Store.new({ hp = 100 })
    self.store:watch("hp", function(newVal) Pluto.EventBus.emit("hp_changed", newVal) end)
    self.lastHp = 100
    Pluto.EventBus.subscribe("hp_changed", function(v) self.lastHp = v end)
    self.store:set("hp", 75)

    self.spring = Pluto.Spring.new(0, 200, 20)
    self.spring:setTarget(5)

    self.quests = Pluto.Quest.new()
    self.quests:register("q1", "Test Quest", { { id = "step", required = 2 } })
    self.quests:start("q1")
    self.quests:advance("q1", "step", 2)

    local bt = Pluto.BehaviorTree.selector({
        Pluto.BehaviorTree.sequence({
            Pluto.BehaviorTree.condition(function(bb) return bb.ready end),
            Pluto.BehaviorTree.action(function(bb) bb.ran = true return "Success" end),
        }),
    })
    local bb = { ready = true, ran = false }
    bt(bb, 0.016)
    assert(bb.ran and self.quests:isCompleted("q1") and self.lastHp == 75)

    Pluto.Task.spawn(function()
        Pluto.Task.wait(0.05)
        self:setRotation(vec3(0, 90, 0))
    end)
end
function Demo:update(dt)
    Pluto.update(dt)
    self.spring:update(dt)
end
return Demo
)");
    const entt::entity e = w.add("Demo", "Scripts/PlutoDemo.pluto");
    w.start();
    for (int i = 0; i < 20; ++i) w.sim->step();

    const auto& tr = w.scene.registry().get<TransformComponent>(e);
    EXPECT_NEAR(tr.position.x, 10.0f, 1e-2f);
    EXPECT_NEAR(tr.position.y, 3.0f, 1e-2f);
    EXPECT_NEAR(tr.position.z, 2.0f, 1e-2f);
    EXPECT_NEAR(tr.scale.x, 2.0f, 1e-2f);
    EXPECT_NEAR(tr.rotationDeg.y, 90.0f, 1e-2f);
}

TEST(PlutoScript, Api2DCameraShakeTargetAndLight2D) {
    LuaWorld w;
    const auto scriptPath = w.dir.path() / "Scripts/CamLight2D.pluto";
    write(scriptPath, R"(
local Controller = Pluto.extend()
function Controller:start()
    self:setCamera2DTarget("Hero")
    self:shakeCamera2D(0.45, 0.3)
    local lamp = self:find("Lamp")
    self:setLight2D(3.5, 12.0, lamp)
end
return Controller
)");

    const entt::entity cam = w.scene.createEntity("MainCamera");
    w.scene.registry().emplace<CameraComponent>(cam).primary = true;
    w.scene.registry().emplace<Camera2DFollowComponent>(cam);

    const entt::entity lamp = w.scene.createEntity("Lamp");
    w.scene.registry().emplace<Light2DComponent>(lamp);

    (void)w.add("Hero", "Scripts/CamLight2D.pluto");
    w.start();
    w.sim->step();

    const auto& follow = w.scene.registry().get<Camera2DFollowComponent>(cam);
    EXPECT_EQ(follow.targetName, "Hero");
    EXPECT_NEAR(follow.shakeIntensity, 0.45f, 0.01f);
    EXPECT_GT(follow.shakeDuration, 0.0f);

    const auto& l2d = w.scene.registry().get<Light2DComponent>(lamp);
    EXPECT_NEAR(l2d.intensity, 3.5f, 0.01f);
    EXPECT_NEAR(l2d.radius, 12.0f, 0.01f);
}

TEST(PlutoScript, ParsePlutoParamAnnotationsAndCalls) {
    const std::string src = R"(
--@param speed number 5 0..20
--@param jumpForce = 12.5
-- @param doubleJump bool true
local Player = Pluto.extend()
function Player:start()
    self.speed = self:param("speed", 5)
    self.gravity = self:param("gravity", 9.81)
end
return Player
)";
    const auto params = parsePlutoParams(src);
    ASSERT_EQ(params.size(), 4u);

    EXPECT_EQ(params[0].name, "speed");
    EXPECT_EQ(params[0].kind, PlutoParamDecl::Kind::Number);
    EXPECT_FLOAT_EQ(params[0].defaultValue, 5.0f);
    EXPECT_TRUE(params[0].hasRange);
    EXPECT_FLOAT_EQ(params[0].minValue, 0.0f);
    EXPECT_FLOAT_EQ(params[0].maxValue, 20.0f);

    EXPECT_EQ(params[1].name, "jumpForce");
    EXPECT_EQ(params[1].kind, PlutoParamDecl::Kind::Number);
    EXPECT_FLOAT_EQ(params[1].defaultValue, 12.5f);
    EXPECT_FALSE(params[1].hasRange);

    EXPECT_EQ(params[2].name, "doubleJump");
    EXPECT_EQ(params[2].kind, PlutoParamDecl::Kind::Bool);
    EXPECT_FLOAT_EQ(params[2].defaultValue, 1.0f);

    EXPECT_EQ(params[3].name, "gravity");
    EXPECT_EQ(params[3].kind, PlutoParamDecl::Kind::Number);
    EXPECT_NEAR(params[3].defaultValue, 9.81f, 1e-3f);
}

TEST(PlutoScript, HotReloadPreservesSelfStateAndCallsOnReload) {
    LuaWorld w;
    const auto scriptPath = w.dir.path() / "Scripts/Stateful.pluto";
    write(scriptPath, R"(
local Stateful = Pluto.extend()
function Stateful:start()
    self.hp = 77
    self.reloads = 0
end
function Stateful:update(dt)
    self.hp = self.hp + 1
    self:setPosition(vec3(self.hp, self.reloads, 0))
end
return Stateful
)");
    const entt::entity e = w.add("Hero", "Scripts/Stateful.pluto");
    w.start();
    w.sim->step();
    EXPECT_FLOAT_EQ(w.position(e).x, 78.0f);
    EXPECT_FLOAT_EQ(w.position(e).y, 0.0f);

    // Hot-reload with updated logic + onReload(): self.hp (78) must be preserved, NOT reset to 77!
    write(scriptPath, R"(
local Stateful = Pluto.extend()
function Stateful:start()
    self.hp = 1
    self.reloads = 0
end
function Stateful:onReload()
    self.reloads = (self.reloads or 0) + 1
end
function Stateful:update(dt)
    self.hp = self.hp + 10
    self:setPosition(vec3(self.hp, self.reloads, 0))
end
return Stateful
)");
    ASSERT_TRUE(w.sim->reloadScript(scriptPath));
    w.sim->step();

    EXPECT_FLOAT_EQ(w.position(e).x, 88.0f) << "self.hp=78 was preserved and +10 applied";
    EXPECT_FLOAT_EQ(w.position(e).y, 1.0f) << "onReload() was invoked on the live instance";
}

TEST(PlutoScript, ReportsVmTelemetryAndGcMemory) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/Tel.pluto", R"(
local T = Pluto.extend()
function T:update(dt)
    local tmp = { 1, 2, 3, 4 }
    self.acc = (self.acc or 0) + tmp[4]
end
return T
)");
    (void)w.add("Tel", "Scripts/Tel.pluto");
    w.start();
    w.sim->step();

    const auto tel = w.sim->scriptTelemetry();
    EXPECT_EQ(tel.instanceCount, 1u);
    EXPECT_GT(tel.gcMemoryKiB, 1.0);
    EXPECT_GE(tel.updateMs, 0.0);
    EXPECT_GE(tel.gcMs, 0.0);
}

TEST(PlutoScript, EncryptedGameLpakStrippedBytecodeRunsWithoutSourceOnDisk) {
    test::TempDir dir;
    const std::string helperSrc = R"(
-- TOP_SECRET_HELPER_COMMENT
local secretMultiplierVar = 7
return { mul = function(x) return x * secretMultiplierVar end }
)";
    const std::string heroSrc = R"(
-- TOP_SECRET_HERO_COMMENT
local M = require("SecretMath")
local Hero = Pluto.extend()
function Hero:start()
    local secretLocalVariableName = M.mul(6)
    self:setPosition(vec3(secretLocalVariableName, 0, 0))
end
return Hero
)";

    std::vector<std::uint8_t> helperBc, heroBc;
    std::string err;
    ASSERT_TRUE(PlutoHost::compileBytecode(helperSrc, "Scripts/SecretMath.pluto", helperBc, err, true)) << err;
    ASSERT_TRUE(PlutoHost::compileBytecode(heroSrc, "Scripts/SecretHero.pluto", heroBc, err, true)) << err;

    // Stripped bytecode must not contain comments or local variable debug names.
    const std::string heroBcStr(reinterpret_cast<const char*>(heroBc.data()), heroBc.size());
    EXPECT_EQ(heroBcStr.find("TOP_SECRET_HERO_COMMENT"), std::string::npos);
    EXPECT_EQ(heroBcStr.find("secretLocalVariableName"), std::string::npos);

    const auto pakPath = dir.path() / "Game.lpak";
    PakWriter writer;
    writer.addFile("Scripts/SecretMath.pluto", helperBc, true);
    writer.addFile("Scripts/SecretHero.pluto", heroBc, true);
    // Add a repetitive 32 KiB JSON scene to verify LZ4 block compression shrinks Game.lpak significantly.
    std::string bigScene;
    for (int i = 0; i < 400; ++i) {
        bigScene += "{\"name\":\"Prop\",\"transform\":{\"position\":[0,0,0],\"scale\":[1,1,1]}},\n";
    }
    writer.addFile("Content/Scenes/Big.lscene",
                   std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bigScene.data()), bigScene.size()),
                   false);
    std::size_t progressCallbacks = 0;
    ASSERT_TRUE(writer.write(pakPath, {}, [&](std::size_t, std::size_t, const std::string&) {
        ++progressCallbacks;
        return true;
    }).has_value());
    EXPECT_GE(progressCallbacks, 3u);
    EXPECT_LT(std::filesystem::file_size(pakPath), bigScene.size() / 4) << "LZ4 compression must shrink repetitive scenes";

    // Tamper detection: flipping a single byte in the encrypted archive must fail authentication.
    const auto tamperedPath = dir.path() / "Tampered.lpak";
    std::filesystem::copy_file(pakPath, tamperedPath);
    {
        std::fstream f(tamperedPath, std::ios::binary | std::ios::in | std::ios::out);
        f.seekg(64);
        char b = 0;
        f.read(&b, 1);
        b ^= 0x5A;
        f.seekp(64);
        f.write(&b, 1);
    }
    PakReader badReader;
    if (badReader.open(tamperedPath).has_value()) {
        // If byte 64 was in payload rather than TOC, reading the entry must fail Poly1305 MAC.
        EXPECT_FALSE(badReader.read("Scripts/SecretMath.pluto").has_value());
    }

    // Mount encrypted Game.lpak and run Simulation with ZERO source files on disk.
    ASSERT_TRUE(PakReader::mountGlobal(pakPath).has_value());
    // Also verify Full VFS + LZ4 decompression: fs::readBinaryFile & fs::readTextFile read from Game.lpak.
    auto vfsBytes = fs::readBinaryFile(dir.path() / "Scripts/SecretHero.pluto");
    ASSERT_TRUE(vfsBytes.has_value()) << "VFS fallback must read packed entries via fs::readBinaryFile";
    EXPECT_EQ(vfsBytes->size(), heroBc.size());
    auto vfsScene = fs::readTextFile(dir.path() / "Content/Scenes/Big.lscene");
    ASSERT_TRUE(vfsScene.has_value());
    EXPECT_EQ(*vfsScene, bigScene) << "LZ4-compressed + encrypted scene must round-trip bit-identically";

    Scene scene("PakTest");
    const entt::entity hero = scene.createEntity("Hero");
    scene.registry().emplace<ScriptComponent>(hero).behaviour = "Scripts/SecretHero.pluto";
    Simulation sim(scene);
    sim.setProjectRoot(dir.path());
    sim.setScripts(nullptr);
    sim.step();
    PakReader::unmountGlobal();

    EXPECT_FLOAT_EQ(scene.registry().get<TransformComponent>(hero).position.x, 42.0f);
}

TEST(PlutoScript, PhysicsJointMotorAttachAndBreakFromPluto) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/JointCtrl.pluto", R"(
local J = Pluto.extend()
function J:start()
    assert(self:attachJoint("Anchor", "hinge", 2.0, 4.0))
    assert(self:setJointMotor(90.0, 50.0))
    self.stepCount = 0
end
function J:update(dt)
    self.stepCount = self.stepCount + 1
    if self.stepCount == 3 then
        assert(self:breakJoint())
    end
end
return J
)");
    const entt::entity anchor = w.scene.createEntity("Anchor");
    w.scene.registry().emplace<ColliderComponent>(anchor);

    const entt::entity door = w.add("Door", "Scripts/JointCtrl.pluto");
    w.scene.registry().emplace<ColliderComponent>(door);
    w.scene.registry().emplace<RigidBodyComponent>(door);

    w.start();
    w.sim->step();
    ASSERT_TRUE(w.scene.registry().all_of<JointComponent>(door));
    const auto& jc = w.scene.registry().get<JointComponent>(door);
    EXPECT_EQ(jc.type, JointType::Hinge);
    EXPECT_EQ(jc.connectedTo, "Anchor");
    EXPECT_FLOAT_EQ(jc.motorSpeed, 90.0f);
    EXPECT_FLOAT_EQ(jc.motorForce, 50.0f);

    w.sim->step();
    w.sim->step();
    EXPECT_FALSE(w.scene.registry().all_of<JointComponent>(door)) << "breakJoint() detached the joint";
}

TEST(PlutoScript, UnityStyleTagsQueryCompareAndMutateFromPluto) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/TagProbe.pluto", R"(
local T = Pluto.extend()
function T:start()
    assert(self:tag() == "Player")
    assert(self:compareTag("Player"))
    local boss = self:findWithTag("Boss")
    assert(boss ~= nil)
    assert(self:compareTag(boss, "Boss"))
    assert(self:compareTag("Boss", boss))
    local enemies = self:findAllWithTag("Enemy")
    assert(#enemies == 2)
    self:setTag(boss, "Defeated")
    assert(self:tag(boss) == "Defeated")
    self:setPosition(vec3(#enemies, 7, 0))
end
return T
)");
    const entt::entity player = w.add("Hero", "Scripts/TagProbe.pluto");
    w.scene.setTag(player, "Player");
    const entt::entity boss = w.scene.createEntity("Dragon");
    w.scene.setTag(boss, "Boss");
    const entt::entity e1 = w.scene.createEntity("Slime1");
    const entt::entity e2 = w.scene.createEntity("Slime2");
    w.scene.setTag(e1, "Enemy");
    w.scene.setTag(e2, "Enemy");

    w.start();
    w.sim->step();
    EXPECT_FLOAT_EQ(w.scene.registry().get<TransformComponent>(player).position.x, 2.0f);
    EXPECT_FLOAT_EQ(w.scene.registry().get<TransformComponent>(player).position.y, 7.0f);
    EXPECT_EQ(w.scene.tagOf(boss), "Defeated");
}

TEST(PlutoScript, PhysicsLayersCollisionMatrixAndMaskedRaycastFromPluto) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/LayerProbe.pluto", R"(
local L = Pluto.extend()
function L:start()
    assert(self:layer() == "Player")
    assert(self:layerIndex() == 1)
    assert(self:layersCollide("Player", "Projectile"))
    self:setLayersCollide("Player", "Projectile", false)
    assert(not self:layersCollide("Player", "Projectile"))

    local hitAny = self:raycast(vec3(0, 0, 0), vec3(1, 0, 0), 30)
    assert(hitAny ~= nil and self:name(hitAny.entity) == "Enemy")

    local wallMask = self:layerMask("Wall")
    local hitWall = self:raycast(vec3(0, 0, 0), vec3(1, 0, 0), 30, wallMask)
    assert(hitWall ~= nil and self:name(hitWall.entity) == "Wall")

    local hitWall2D = self:raycast2D(0, 0, 1, 0, 30, {"Wall"})
    assert(hitWall2D ~= nil and self:name(hitWall2D.entity) == "Wall")

    local hitNone = self:raycast(vec3(0, 0, 0), vec3(1, 0, 0), 30, "Ground")
    assert(hitNone == nil)

    self:setLayer("Enemy")
    assert(self:layer() == "Enemy")
    self:setPosition(vec3(42, 0, 0))
end
return L
)");
    const entt::entity probe = w.add("Probe", "Scripts/LayerProbe.pluto");
    ASSERT_TRUE(w.scene.setLayerByName(probe, "Player"));

    const entt::entity enemy = w.scene.createEntity("Enemy");
    ASSERT_TRUE(w.scene.setLayerByName(enemy, "Enemy"));
    w.scene.registry().get<TransformComponent>(enemy).position = {3.0f, 0.0f, 0.0f};
    w.scene.registry().emplace<ColliderComponent>(enemy).size = {1.0f, 2.0f, 2.0f};

    const entt::entity wall = w.scene.createEntity("Wall");
    ASSERT_TRUE(w.scene.setLayerByName(wall, "Wall"));
    w.scene.registry().get<TransformComponent>(wall).position = {7.0f, 0.0f, 0.0f};
    w.scene.registry().emplace<ColliderComponent>(wall).size = {1.0f, 2.0f, 2.0f};

    w.start();
    w.sim->step();
    EXPECT_FLOAT_EQ(w.scene.registry().get<TransformComponent>(probe).position.x, 42.0f);
    EXPECT_EQ(w.scene.layerName(w.scene.layerOf(probe)), "Enemy");
    EXPECT_FALSE(w.scene.canLayersCollide(*w.scene.findLayer("Player"), *w.scene.findLayer("Projectile")));
}

TEST(PlutoScript, ExportedScriptFieldsAndPlutoObjectAssets) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/WeaponData.pluto", R"(
--@export damage number = 10 1..500
--@export displayName string = "Rusty Sword"
--@export tint color = (1, 1, 1)
--@export automatic bool = false
local WeaponData = Pluto.extend()
function WeaponData:totalDamage(mult)
    return self.damage * (mult or 1)
end
return WeaponData
)");
    write(w.dir.path() / "Content/Items/LaserRifle.pobj", R"({
  "format": "lumora.object",
  "version": 1,
  "script": "Scripts/WeaponData.pluto",
  "values": {
    "damage": 35,
    "displayName": "Laser Rifle",
    "tint": [0.2, 0.8, 1.0],
    "automatic": true
  }
})");
    write(w.dir.path() / "Scripts/Equip.pluto", R"(
--@export speed number = 5 0..50
--@export heroName string = "Alex"
--@export offset vec3 = (1, 2, 3)
--@export target entity
--@export weapon object
local Equip = Pluto.extend()
function Equip:start()
    assert(self.speed == 12)
    assert(self.heroName == "Nova")
    assert(self.offset.x == 4 and self.offset.y == 5 and self.offset.z == 6)
    assert(self.target ~= nil and self:name(self.target) == "TargetDummy")
    local wpn = self:loadObject(self.weapon)
    assert(wpn ~= nil)
    assert(wpn.damage == 35)
    assert(wpn.displayName == "Laser Rifle")
    assert(wpn.automatic == true)
    assert(wpn.tint.z == 1.0)
    assert(wpn:totalDamage(2) == 70)
    self:setPosition(vec3(wpn:totalDamage(2), self.speed, 0))
end
return Equip
)");
    const entt::entity dummy = w.scene.createEntity("TargetDummy");
    const entt::entity holder = w.add("Holder", "Scripts/Equip.pluto");
    auto& sc = w.scene.registry().get<ScriptComponent>(holder);
    sc.exportedJson = std::string(R"({"speed":12,"heroName":"Nova","offset":[4,5,6],"target":")") +
                      w.scene.uuidOf(dummy).toString() +
                      R"(","weapon":"Content/Items/LaserRifle.pobj"})";

    w.start();
    w.sim->step();
    EXPECT_FLOAT_EQ(w.scene.registry().get<TransformComponent>(holder).position.x, 70.0f);
    EXPECT_FLOAT_EQ(w.scene.registry().get<TransformComponent>(holder).position.y, 12.0f);
}

TEST(PlutoScript, OptionalSelfAndFlatLifecycleFunctionsWorkWithoutBoilerplate) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/FlatMover.pluto", R"(
--@export speed number = 6
function start()
    setTag("Player")
    local x = 1
    x += 2   -- 3
    x *= 2   -- 6
    x -= 5   -- 1
    x++      -- 2
    x++      -- 3
    x--      -- 2
    assert(x != 99)
    local Cube = instance.new("Cube")
    assert(Cube ~= nil)
    setPositionOf(Cube, v3(9, 8, 7))
    setPosition(v3(x, clamp(10, 0, 2), 0))
end

function update(dt)
    moveBy(vec3(speed * dt, 0, 0))
end
)");
    const entt::entity e = w.add("Mover", "Scripts/FlatMover.pluto");
    w.start();
    for (int i = 0; i < 30; ++i) w.sim->step();
    EXPECT_EQ(w.scene.tagOf(e), "Player");
    EXPECT_NEAR(w.scene.registry().get<TransformComponent>(e).position.x, 5.0f, 1e-4f);
    EXPECT_NEAR(w.scene.registry().get<TransformComponent>(e).position.y, 2.0f, 1e-4f);
}

TEST(PlutoScript, CustomRuntimeMeshBuffersCanBeCreatedAndUpdated) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/ProcMesh.pluto", R"(
function start()
    local ok = setMesh(
        { vec3(0, 0, 0), vec3(1, 0, 0), vec3(0, 1, 0) },
        { 0, 1, 2 }
    )
    assert(ok)
    local bad = setMesh({ 0, 0, 0, 1, 0, 0, 0, 1, 0 }, { 0, 1, 99 })
    assert(not bad)
    self_other = instance.new("Empty")
    assert(setMeshOf(self_other, { 0,0,0, 2,0,0, 2,0,2, 0,0,2 }, { 0,1,2, 0,2,3 }))
end

function update(dt)
    setMesh({ vec3(0, 0, 0), vec3(2, 0, 0), vec3(0, 2, 0) }, { 0, 1, 2 })
end
)");
    const entt::entity e = w.add("Proc", "Scripts/ProcMesh.pluto");
    w.start();
    w.sim->step();
    const auto& mr = w.scene.registry().get<MeshRendererComponent>(e);
    ASSERT_TRUE(mr.meshAsset.starts_with("runtime://mesh/"));
    const auto* proc = w.scene.proceduralMesh(mr.meshAsset);
    ASSERT_NE(proc, nullptr);
    ASSERT_NE(proc->data, nullptr);
    EXPECT_EQ(proc->data->vertices.size(), 3u);
    EXPECT_EQ(proc->data->indices.size(), 3u);
    EXPECT_GE(proc->version, 2u);
    EXPECT_FLOAT_EQ(proc->data->bounds.max.x, 2.0f);
}

TEST(PlutoScript, CursorInstancingScaleOfAndVisibilityEnabledWork) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/EngineExtras.pluto", R"(
function start()
    setCursorLocked(true)
    assert(cursorLocked())
    setCursorVisible(false)
    assert(not cursorVisible())

    local box = instance.new("Cube")
    setScaleOf(box, vec3(2, 3, 4))
    local sc = scaleOf(box)
    assert(sc.x == 2 and sc.y == 3 and sc.z == 4)

    setVisibleOf(box, false)
    assert(not isVisible(box))
    setVisibleOf(box, true)
    assert(isVisible(box))

    setEnabledOf(box, false)
    assert(not isEnabled(box))

    assert(setInstancesOf(box, { vec3(0, 0, 0), vec3(5, 0, 0), vec3(10, 0, 0) },
                               { vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1) }))
end
)");
    const entt::entity e = w.add("Driver", "Scripts/EngineExtras.pluto");
    (void)e;
    w.start();
    w.sim->step();
    EXPECT_TRUE(w.scene.cursorLocked());
    EXPECT_FALSE(w.scene.cursorVisible());
}

TEST(PlutoScript, HierarchyLightCameraOverlapTextureAndCapsuleWork) {
    LuaWorld w;
    write(w.dir.path() / "Scripts/FullEngine.pluto", R"(
function start()
    local cap = instance.new("Capsule")
    setPositionOf(cap, vec3(10, 0, 0))
    local child = instance.new("Cube")
    setPositionOf(child, vec3(0, 2, 0))
    assert(setParent(cap, child))
    assert(parentOf(child) == cap)
    assert(#childrenOf(cap) == 1)
    local wp = worldPosition(child)
    assert(wp.x == 10 and wp.y == 2)

    local light = instance.new("Light")
    assert(setLightColor(vec3(1, 0.5, 0.25), light))
    assert(setLightIntensity(8, light))
    assert(setLightRange(25, light))

    local cam = instance.new("Camera")
    assert(setCameraFov(90, cam))
    assert(cameraFov(cam) == 90)
    assert(setMainCamera(cam))

    assert(setTextureData(2, 2, {
        255,0,0,255, 0,255,0,255,
        0,0,255,255, 255,255,255,255
    }, child))
end

function update(dt)
    local hits = overlapSphere(vec3(10, 0, 0), 3.0)
    setPosition(vec3(#hits, 0, 0))
end
)");
    const entt::entity driver = w.add("Driver", "Scripts/FullEngine.pluto");
    w.start();
    w.sim->step();
    w.sim->step();
    EXPECT_EQ(w.sim->scriptInstances(), 1u);
    EXPECT_GE(w.position(driver).x, 1.0f);
    auto findNamed = [&](std::string_view n) -> entt::entity {
        for (auto [ent, nc] : w.scene.registry().view<NameComponent>().each()) {
            if (nc.name == n) return ent;
        }
        return entt::null;
    };
    const entt::entity cap = findNamed("Capsule");
    ASSERT_TRUE(cap != entt::null);
    EXPECT_EQ(w.scene.registry().get<MeshRendererComponent>(cap).mesh, MeshPrimitive::Capsule);
    const entt::entity child = findNamed("Cube");
    ASSERT_TRUE(child != entt::null);
    const auto& mr = w.scene.registry().get<MeshRendererComponent>(child);
    ASSERT_TRUE(mr.baseColorTexture.starts_with("runtime://tex/"));
    const auto* pt = w.scene.proceduralTexture(mr.baseColorTexture);
    ASSERT_NE(pt, nullptr);
    EXPECT_EQ(pt->width, 2u);
    EXPECT_EQ(pt->height, 2u);
}

