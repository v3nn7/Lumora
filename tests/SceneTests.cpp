#include "core/CrashHandler.hpp"
#include "scene/Scene.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

#include <fstream>

using namespace lumora;

TEST(Scene, CreateAndFindByUuid) {
    Scene scene;
    const Uuid id = Uuid::generate();
    const entt::entity e = scene.createEntity("Thing", id);
    EXPECT_EQ(scene.findByUuid(id), e);
    EXPECT_EQ(scene.uuidOf(e), id);
    EXPECT_EQ(scene.nameOf(e), "Thing");
    EXPECT_EQ(scene.entityCount(), 1u);
    EXPECT_EQ(scene.roots().size(), 1u);
}

TEST(Scene, DuplicateUuidIsReplaced) {
    Scene scene;
    const Uuid id = Uuid::generate();
    const entt::entity a = scene.createEntity("A", id);
    const entt::entity b = scene.createEntity("B", id);
    EXPECT_EQ(scene.findByUuid(id), a);
    EXPECT_NE(scene.uuidOf(b), id);
}

TEST(Scene, ParentingAndCyclePrevention) {
    Scene scene;
    const auto a = scene.createEntity("A");
    const auto b = scene.createEntity("B");
    const auto c = scene.createEntity("C");
    EXPECT_TRUE(scene.setParent(b, a));
    EXPECT_TRUE(scene.setParent(c, b));
    EXPECT_EQ(scene.roots().size(), 1u);
    EXPECT_FALSE(scene.setParent(a, c)) << "would create a cycle";
    EXPECT_FALSE(scene.setParent(a, a));
    EXPECT_TRUE(scene.isAncestor(a, c));
    EXPECT_EQ(scene.parentOf(c), b);
    EXPECT_TRUE(scene.setParent(c, entt::null));
    EXPECT_EQ(scene.roots().size(), 2u);
    EXPECT_TRUE(scene.childrenOf(b).empty());
}

TEST(Scene, DestroyRemovesSubtree) {
    Scene scene;
    const auto a = scene.createEntity("A");
    const auto b = scene.createEntity("B", Uuid::generate(), a);
    (void)scene.createEntity("C", Uuid::generate(), b);
    const auto d = scene.createEntity("D");
    scene.destroyEntity(a);
    EXPECT_EQ(scene.entityCount(), 1u);
    EXPECT_TRUE(scene.isValid(d));
    EXPECT_FALSE(scene.isValid(b));
    ASSERT_EQ(scene.roots().size(), 1u);
    EXPECT_EQ(scene.roots()[0], d);
}

TEST(Scene, WorldTransformsComposeParentChain) {
    Scene scene;
    const auto parent = scene.createEntity("Parent");
    const auto child = scene.createEntity("Child", Uuid::generate(), parent);
    auto& reg = scene.registry();
    reg.get<TransformComponent>(parent).position = {1, 0, 0};
    reg.get<TransformComponent>(parent).rotationDeg = {0, 90, 0};
    reg.get<TransformComponent>(child).position = {0, 0, -2};
    scene.updateWorldTransforms();
    const glm::vec3 worldPos = glm::vec3(reg.get<WorldTransformComponent>(child).matrix[3]);
    // Rotating (0,0,-2) by +90 deg yaw gives (-2,0,0); plus parent offset (1,0,0).
    EXPECT_NEAR(worldPos.x, -1.0f, 1e-5f);
    EXPECT_NEAR(worldPos.y, 0.0f, 1e-5f);
    EXPECT_NEAR(worldPos.z, 0.0f, 1e-5f);
    const glm::mat4 direct = scene.worldMatrix(child);
    EXPECT_NEAR(direct[3].x, -1.0f, 1e-5f);
}

TEST(Scene, DuplicateCopiesComponentsAndChildren) {
    Scene scene;
    const auto a = scene.createEntity("A");
    auto& mesh = scene.registry().emplace<MeshRendererComponent>(a);
    mesh.roughness = 0.123f;
    (void)scene.createEntity("Child", Uuid::generate(), a);
    const auto copy = scene.duplicateEntity(a);
    ASSERT_NE(copy, entt::entity{entt::null});
    EXPECT_NE(scene.uuidOf(copy), scene.uuidOf(a));
    ASSERT_TRUE(scene.registry().all_of<MeshRendererComponent>(copy));
    EXPECT_FLOAT_EQ(scene.registry().get<MeshRendererComponent>(copy).roughness, 0.123f);
    EXPECT_EQ(scene.childrenOf(copy).size(), 1u);
    ASSERT_EQ(scene.roots().size(), 2u);
    EXPECT_EQ(scene.roots()[1], copy);
    EXPECT_EQ(scene.entityCount(), 4u);
}

TEST(Scene, PrimaryCameraPrefersPrimaryFlag) {
    Scene scene;
    const auto a = scene.createEntity("A");
    scene.registry().emplace<CameraComponent>(a).primary = false;
    EXPECT_EQ(scene.primaryCamera(), a);
    const auto b = scene.createEntity("B");
    scene.registry().emplace<CameraComponent>(b).primary = true;
    EXPECT_EQ(scene.primaryCamera(), b);
}

#include "scene/Prefab.hpp"
#include "TestUtils.hpp"

TEST(Prefab, SavesAndInstantiatesASubtree) {
    Scene scene("Prefabs");
    const entt::entity car = scene.createEntity("Car");
    scene.registry().get<TransformComponent>(car).position = glm::vec3(1.0f, 2.0f, 3.0f);
    scene.registry().emplace<MeshRendererComponent>(car).baseColor = glm::vec3(1.0f, 0.0f, 0.0f);
    const entt::entity wheel = scene.createEntity("Wheel", Uuid::generate(), car);
    scene.registry().emplace<RotatorComponent>(wheel).speedDeg = 90.0f;
    (void)scene.createEntity("Hubcap", Uuid::generate(), wheel);
    scene.updateWorldTransforms();

    test::TempDir dir;
    const auto file = dir.path() / "Prefabs" / "Car.lprefab";
    ASSERT_TRUE(savePrefab(scene, car, file).has_value());
    EXPECT_TRUE(isPrefabFile(file));
    auto prefab = loadPrefab(file);
    ASSERT_TRUE(prefab.has_value()) << prefab.error().message;

    Scene target("Level");
    const entt::entity parking = target.createEntity("Parking");
    auto first = instantiatePrefab(target, *prefab, parking);
    auto second = instantiatePrefab(target, *prefab);
    ASSERT_TRUE(first.has_value() && second.has_value());
    EXPECT_EQ(target.entityCount(), 1u + 2u * 3u);
    EXPECT_NE(target.uuidOf(*first), target.uuidOf(*second)) << "every instance has its own identity";
    EXPECT_NE(target.uuidOf(*first), scene.uuidOf(car));
    EXPECT_EQ(target.parentOf(*first), parking);
    EXPECT_TRUE(target.parentOf(*second) == entt::null);
    EXPECT_EQ(target.nameOf(*first), "Car");
    EXPECT_EQ(target.registry().get<TransformComponent>(*first).position, glm::vec3(1.0f, 2.0f, 3.0f));
    EXPECT_EQ(target.registry().get<MeshRendererComponent>(*first).baseColor, glm::vec3(1.0f, 0.0f, 0.0f));
    ASSERT_EQ(target.childrenOf(*first).size(), 1u);
    const entt::entity copiedWheel = target.childrenOf(*first)[0];
    EXPECT_EQ(target.nameOf(copiedWheel), "Wheel");
    EXPECT_FLOAT_EQ(target.registry().get<RotatorComponent>(copiedWheel).speedDeg, 90.0f);
    ASSERT_EQ(target.childrenOf(copiedWheel).size(), 1u);
    EXPECT_EQ(target.nameOf(target.childrenOf(copiedWheel)[0]), "Hubcap");

    EXPECT_FALSE(loadPrefab(dir.path() / "missing.lprefab").has_value());
    const auto bogus = dir.path() / "bogus.lprefab";
    std::ofstream(bogus) << "{\"format\": \"something else\"}";
    EXPECT_FALSE(loadPrefab(bogus).has_value());
}

TEST(Scene, CopyIntoKeepsEntitiesOrderAndOnlyTheListedComponents) {
    Scene scene("Live");
    const entt::entity a = scene.createEntity("A");
    const entt::entity b = scene.createEntity("B", Uuid::generate(), a);
    const entt::entity c = scene.createEntity("C");
    scene.destroyEntity(c);  // a released identifier in the middle
    const entt::entity d = scene.createEntity("D");
    scene.registry().emplace<MeshRendererComponent>(d).baseColor = glm::vec3(0.25f);
    scene.registry().emplace<MeshRendererComponent>(a).baseColor = glm::vec3(0.5f);
    scene.registry().emplace<LightComponent>(b).intensity = 7.0f;
    scene.registry().emplace<RotatorComponent>(a);
    scene.environment().fogDensity = 0.123f;
    scene.updateWorldTransforms();

    Scene copy("Old");
    (void)copy.createEntity("Leftover");
    scene.copyInto<IdComponent, NameComponent, TransformComponent, WorldTransformComponent, HierarchyComponent,
                   MeshRendererComponent, LightComponent>(copy);
    EXPECT_EQ(copy.entityCount(), 3u);
    for (const entt::entity e : {a, b, d}) {
        EXPECT_TRUE(copy.isValid(e));
        EXPECT_EQ(copy.uuidOf(e), scene.uuidOf(e));
        EXPECT_EQ(copy.nameOf(e), scene.nameOf(e));
    }
    EXPECT_EQ(copy.parentOf(b), a);
    EXPECT_EQ(copy.roots(), scene.roots());
    EXPECT_FLOAT_EQ(copy.environment().fogDensity, 0.123f);
    EXPECT_FLOAT_EQ(copy.registry().get<LightComponent>(b).intensity, 7.0f);
    EXPECT_FALSE(copy.registry().all_of<RotatorComponent>(a)) << "not listed: not copied";
    // Views visit the copy's entities in the live scene's order.
    std::vector<entt::entity> live, copied;
    for (auto [e, m] : scene.registry().view<MeshRendererComponent>().each()) live.push_back(e);
    for (auto [e, m] : copy.registry().view<MeshRendererComponent>().each()) copied.push_back(e);
    EXPECT_EQ(copied, live);
    // Copying again replaces what the copy held.
    scene.registry().remove<LightComponent>(b);
    scene.copyInto<IdComponent, NameComponent, TransformComponent, WorldTransformComponent, HierarchyComponent,
                   MeshRendererComponent, LightComponent>(copy);
    EXPECT_FALSE(copy.registry().all_of<LightComponent>(b));
}

TEST(Scene, ParallelWorldTransformUpdateMatchesSequentialAndFastPath) {
    Scene scene("ParallelTransforms");
    std::vector<entt::entity> all;
    all.reserve(512);
    for (int i = 0; i < 256; ++i) {
        const entt::entity root = scene.createEntity("R" + std::to_string(i));
        auto& rt = scene.registry().get<TransformComponent>(root);
        rt.position = {static_cast<float>(i), 2.0f, -static_cast<float>(i) * 0.5f};
        rt.scale = {1.5f, 2.0f, 0.75f};
        if ((i & 1) == 1) rt.rotationDeg = {15.0f, static_cast<float>(i % 90), -10.0f};
        all.push_back(root);

        const entt::entity child = scene.createEntity("C" + std::to_string(i), Uuid{}, root);
        auto& ct = scene.registry().get<TransformComponent>(child);
        ct.position = {0.5f, -1.0f, 3.0f};
        ct.scale = {0.5f, 0.5f, 0.5f};
        if ((i & 2) == 2) ct.rotationDeg = {0.0f, 45.0f, 0.0f};
        all.push_back(child);
    }

    scene.updateWorldTransforms();

    for (const entt::entity e : all) {
        const glm::mat4& parallel = scene.registry().get<WorldTransformComponent>(e).matrix;
        const glm::mat4 expected = scene.worldMatrix(e);
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                EXPECT_NEAR(parallel[col][row], expected[col][row], 1e-4f);
            }
        }
    }
}

TEST(CrashHandler, WritesFormattedReportWithStackTrace) {
    const auto dir = std::filesystem::temp_directory_path() / "lumora_crash_handler_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    const auto report = CrashHandler::writeReport("unit-test-probe", dir);
    ASSERT_FALSE(report.empty());
    ASSERT_TRUE(std::filesystem::exists(report));

    std::ifstream in(report);
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    EXPECT_NE(text.find("Lumora Engine Crash Report"), std::string::npos);
    EXPECT_NE(text.find("Reason: unit-test-probe"), std::string::npos);
    EXPECT_NE(text.find("Stack frames ("), std::string::npos);

    std::filesystem::remove_all(dir, ec);
}

#include "scene/SceneSerializer.hpp"

TEST(Scene, UnityStyleTagsCreateFindDuplicateAndSerialize) {
    Scene scene("Tags");
    const entt::entity p = scene.createEntity("Hero");
    const entt::entity e1 = scene.createEntity("GoblinA");
    const entt::entity e2 = scene.createEntity("GoblinB");
    EXPECT_EQ(scene.tagOf(p), "Untagged");

    scene.setTag(p, "Player");
    scene.addTag("Boss");
    scene.setTag(e1, "Enemy");
    scene.setTag(e2, "Enemy");

    EXPECT_TRUE(scene.hasTag(p, "Player"));
    EXPECT_EQ(scene.findByTag("Player"), p);
    EXPECT_EQ(scene.findAllByTag("Enemy").size(), 2u);
    EXPECT_NE(std::ranges::find(scene.tags(), "Boss"), scene.tags().end());

    const entt::entity copy = scene.duplicateEntity(p);
    EXPECT_EQ(scene.tagOf(copy), "Player");

    const auto json = SceneSerializer::toJson(scene);
    auto loaded = SceneSerializer::fromJson(json);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    EXPECT_EQ((*loaded)->findAllByTag("Enemy").size(), 2u);
    EXPECT_EQ((*loaded)->findAllByTag("Player").size(), 2u);
    EXPECT_NE(std::ranges::find((*loaded)->tags(), "Boss"), (*loaded)->tags().end());
}
