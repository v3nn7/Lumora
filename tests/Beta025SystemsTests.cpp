#include "scene/GameplaySystems.hpp"
#include "scene/Scene.hpp"
#include "scene/WorldSystems.hpp"

#include <gtest/gtest.h>

#include <filesystem>

using namespace lumora;

TEST(Beta025Systems, PostProcessVolumeBlendingAndPriority) {
    Scene scene("PostProcessTest");
    scene.environment().exposure = 1.0f;
    scene.environment().rainWetness = 0.0f;

    const entt::entity cave = scene.createEntity("CaveVolume");
    auto& tr = scene.registry().get<TransformComponent>(cave);
    tr.position = glm::vec3(10.0f, 0.0f, 0.0f);
    auto& vol = scene.registry().emplace<PostProcessVolumeComponent>(cave);
    vol.halfExtents = glm::vec3(4.0f);
    vol.blendDistance = 2.0f;
    vol.priority = 1;
    vol.exposure = 2.0f;
    vol.rainWetness = 0.8f;
    scene.updateWorldTransforms();

    // Far outside -> base scene environment
    const EnvironmentSettings farEnv = evaluateEnvironmentAt(scene, glm::vec3(0.0f));
    EXPECT_NEAR(farEnv.exposure, 1.0f, 1e-4f);
    EXPECT_NEAR(farEnv.rainWetness, 0.0f, 1e-4f);

    // Halfway into blend zone (distance = 1.0 of 2.0 -> smoothstep(0.5) = 0.5)
    const EnvironmentSettings midEnv = evaluateEnvironmentAt(scene, glm::vec3(5.0f, 0.0f, 0.0f));
    EXPECT_NEAR(midEnv.exposure, 1.5f, 1e-3f);
    EXPECT_NEAR(midEnv.rainWetness, 0.4f, 1e-3f);

    // Inside volume -> full override
    const EnvironmentSettings inEnv = evaluateEnvironmentAt(scene, glm::vec3(10.0f, 0.0f, 0.0f));
    EXPECT_NEAR(inEnv.exposure, 2.0f, 1e-4f);
    EXPECT_NEAR(inEnv.rainWetness, 0.8f, 1e-4f);
}

TEST(Beta025Systems, DynamicDayNightCycleProducesDaySunsetAndNight) {
    const DayNightState noon = computeDayNightState(12.0f);
    const DayNightState sunset = computeDayNightState(18.0f);
    const DayNightState midnight = computeDayNightState(0.0f);

    EXPECT_FALSE(noon.isNight);
    EXPECT_GT(noon.sunDirection.y, 0.8f);
    EXPECT_GT(noon.sunIntensity, 2.5f);

    EXPECT_GT(sunset.skyHorizon.r, sunset.skyHorizon.b);  // warm orange sunset horizon

    EXPECT_TRUE(midnight.isNight);
    EXPECT_LT(midnight.ambientIntensity, noon.ambientIntensity);
    EXPECT_LT(midnight.sunIntensity, 1.0f);
}

TEST(Beta025Systems, FractureEntitySpawnsPhysicsShardsAndHidesOriginal) {
    Scene scene("FractureTest");
    const entt::entity crate = scene.createEntity("Crate");
    scene.registry().emplace<MeshRendererComponent>(crate);
    auto& frac = scene.registry().emplace<FractureComponent>(crate);
    frac.pieceCount = 8;
    frac.scatterImpulse = 4.0f;
    scene.updateWorldTransforms();

    const auto shards = fractureEntity(scene, crate, glm::vec3(0.0f, -0.5f, 0.0f));
    EXPECT_EQ(shards.size(), 8u);
    EXPECT_TRUE(scene.registry().get<FractureComponent>(crate).fractured);
    EXPECT_FALSE(scene.registry().get<MeshRendererComponent>(crate).visible);

    for (entt::entity s : shards) {
        EXPECT_TRUE(scene.registry().all_of<MeshRendererComponent>(s));
        EXPECT_TRUE(scene.registry().all_of<RigidBodyComponent>(s));
        EXPECT_TRUE(scene.registry().all_of<ColliderComponent>(s));
        EXPECT_EQ(scene.registry().get<RigidBodyComponent>(s).motion, BodyMotion::Dynamic);
    }
}

TEST(Beta025Systems, VerletClothSimulatorFallsUnderGravityAndRespectsPins) {
    ClothComponent cfg;
    cfg.width = 4;
    cfg.height = 4;
    cfg.spacing = 0.25f;
    cfg.pinTopRow = true;
    cfg.wind = glm::vec3(2.0f, 0.0f, 0.0f);

    ClothSimulator sim;
    sim.initialize(cfg, glm::vec3(0.0f, 2.0f, 0.0f));
    const glm::vec3 pinnedStart = sim.particles()[0].position;
    const glm::vec3 bottomStart = sim.particles().back().position;

    for (int i = 0; i < 20; ++i) {
        sim.step(cfg, 1.0f / 60.0f, 4);
    }

    EXPECT_EQ(sim.particles()[0].position, pinnedStart);
    EXPECT_GT(sim.particles().back().position.x, bottomStart.x);  // wind pushed cloth along +X
}

TEST(Beta025Systems, ReverbZoneEvaluatesStrongestContainingZone) {
    Scene scene("ReverbTest");
    const entt::entity cave = scene.createEntity("Cave");
    auto& z = scene.registry().emplace<ReverbZoneComponent>(cave);
    z.preset = ReverbPreset::Cave;
    z.decaySeconds = 3.5f;
    z.wetMix = 0.7f;
    scene.updateWorldTransforms();

    const ReverbEvaluation inside = evaluateReverbAt(scene, glm::vec3(0.0f));
    EXPECT_TRUE(inside.active);
    EXPECT_EQ(inside.preset, ReverbPreset::Cave);
    EXPECT_NEAR(inside.decaySeconds, 3.5f, 1e-4f);

    const ReverbEvaluation outside = evaluateReverbAt(scene, glm::vec3(50.0f, 0.0f, 0.0f));
    EXPECT_FALSE(outside.active);
}

TEST(Beta025Systems, AnimationStateMachineTransitionsAndBlendSpace2D) {
    AnimationStateMachine sm;
    sm.addState({"Idle", "idle.anim", true, 1.0f});
    sm.addState({"Run", "run.anim", true, 1.0f});
    sm.addTransition({"Idle", "Run", "speed", 0.5f, true, 0.2f});
    sm.addTransition({"Run", "Idle", "speed", 0.2f, false, 0.2f});
    sm.setInitialState("Idle");

    sm.setFloat("speed", 1.2f);
    sm.update(0.016f);
    EXPECT_EQ(sm.currentState(), "Run");
    EXPECT_TRUE(sm.isBlending());

    sm.update(0.25f);
    EXPECT_FALSE(sm.isBlending());
    EXPECT_NEAR(sm.blendAlpha(), 1.0f, 1e-4f);

    const std::vector<BlendPoint2D> pts = {
        {"Idle", {0.0f, 0.0f}}, {"Forward", {0.0f, 1.0f}}, {"Right", {1.0f, 0.0f}}};
    const auto wExact = AnimationStateMachine::evaluateBlendSpace2D(pts, {0.0f, 1.0f});
    ASSERT_EQ(wExact.size(), 3u);
    EXPECT_NEAR(wExact[1], 1.0f, 1e-4f);

    const auto wMid = AnimationStateMachine::evaluateBlendSpace2D(pts, {0.5f, 0.5f});
    EXPECT_NEAR(wMid[0] + wMid[1] + wMid[2], 1.0f, 1e-4f);
}

TEST(Beta025Systems, BehaviorTreeSelectorSequenceAndInverter) {
    BtBlackboard bb;
    bb.setBool("seesPlayer", true);
    bb.setFloat("distance", 2.0f);

    std::vector<std::unique_ptr<BtNode>> chaseSeq;
    chaseSeq.push_back(std::make_unique<BtAction>([](BtBlackboard& b, float) {
        return b.getBool("seesPlayer") ? BtStatus::Success : BtStatus::Failure;
    }));
    chaseSeq.push_back(std::make_unique<BtAction>([](BtBlackboard& b, float) {
        b.setString("state", "Attack");
        return BtStatus::Success;
    }));

    std::vector<std::unique_ptr<BtNode>> rootChildren;
    rootChildren.push_back(std::make_unique<BtSequence>(std::move(chaseSeq)));
    rootChildren.push_back(std::make_unique<BtAction>([](BtBlackboard& b, float) {
        b.setString("state", "Patrol");
        return BtStatus::Success;
    }));

    BtSelector root(std::move(rootChildren));
    EXPECT_EQ(root.tick(bb, 0.016f), BtStatus::Success);
    EXPECT_EQ(bb.getString("state"), "Attack");

    bb.setBool("seesPlayer", false);
    EXPECT_EQ(root.tick(bb, 0.016f), BtStatus::Success);
    EXPECT_EQ(bb.getString("state"), "Patrol");

    BtInverter inv(std::make_unique<BtAction>([](BtBlackboard&, float) { return BtStatus::Failure; }));
    EXPECT_EQ(inv.tick(bb, 0.016f), BtStatus::Success);
}

TEST(Beta025Systems, SaveSystemWritesListsLoadsAndDeletesSlots) {
    const auto tmpDir = std::filesystem::temp_directory_path() / "lumora_save_system_test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);

    SaveSystem saves(tmpDir);
    EXPECT_TRUE(saves.saveSlot("slot1", {{"level", 3}, {"hp", 85.5}}));
    const auto slots = saves.listSlots();
    ASSERT_EQ(slots.size(), 1u);
    EXPECT_EQ(slots[0], "slot1");

    const auto loaded = saves.loadSlot("slot1");
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ((*loaded)["level"].get<int>(), 3);

    EXPECT_TRUE(saves.deleteSlot("slot1"));
    EXPECT_FALSE(saves.loadSlot("slot1").has_value());
    std::filesystem::remove_all(tmpDir, ec);
}

TEST(Beta025Systems, InputActionMapRebindingAndJsonRoundTrip) {
    InputActionMap map;
    map.bind("Jump", {"keyboard", "Space"});
    map.bind("Jump", {"gamepad", "South"});
    EXPECT_TRUE(map.matches("Jump", "keyboard", "Space"));
    EXPECT_TRUE(map.matches("Jump", "gamepad", "South"));

    map.rebind("Jump", {"keyboard", "KeyK"});
    EXPECT_FALSE(map.matches("Jump", "keyboard", "Space"));
    EXPECT_TRUE(map.matches("Jump", "keyboard", "KeyK"));

    InputActionMap restored;
    restored.fromJson(map.toJson());
    EXPECT_TRUE(restored.matches("Jump", "keyboard", "KeyK"));
}

TEST(Beta025Systems, DialogueGraphBranchingAndQuestTrackerCompletion) {
    DialogueGraph dlg;
    dlg.addNode({"start", "Blacksmith", "Need a sword?", {
        {"Give me the quest", "accepted", "", "has_quest"},
        {"Secret option", "secret", "vip_pass", ""}
    }});
    dlg.addNode({"accepted", "Blacksmith", "Bring 3 iron ore.", {}});

    ASSERT_TRUE(dlg.start("start"));
    EXPECT_EQ(dlg.availableChoices().size(), 1u);  // vip_pass not set yet
    EXPECT_TRUE(dlg.choose(0));
    EXPECT_TRUE(dlg.hasFlag("has_quest"));
    ASSERT_NE(dlg.current(), nullptr);
    EXPECT_EQ(dlg.current()->id, "accepted");

    QuestTracker tracker;
    tracker.registerQuest({"q_iron", "Iron Forge", false, false, {{"ore", "Collect Iron Ore", 3, 0}}});
    EXPECT_TRUE(tracker.startQuest("q_iron"));
    EXPECT_TRUE(tracker.advanceObjective("q_iron", "ore", 2));
    EXPECT_FALSE(tracker.isCompleted("q_iron"));
    EXPECT_TRUE(tracker.advanceObjective("q_iron", "ore", 1));
    EXPECT_TRUE(tracker.isCompleted("q_iron"));
}
