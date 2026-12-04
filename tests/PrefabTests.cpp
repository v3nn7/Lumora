#include "scene/Prefab.hpp"

#include "TestUtils.hpp"
#include "scene/Components.hpp"
#include "scene/Scene.hpp"

#include <gtest/gtest.h>

using namespace lumora;

namespace {

TEST(PrefabTest, NestedPrefabWithOverridesRoundTrip) {
    test::TempDir tmp("lumora_nested_prefab");
    const auto wheelFile = tmp.path() / "Content/Prefabs/Wheel.lprefab";
    const auto carFile = tmp.path() / "Content/Prefabs/Car.lprefab";

    // Create Wheel prefab.
    {
        Scene s("AuthorWheel");
        const entt::entity wheel = s.createEntity("Wheel");
        s.registry().emplace<MeshRendererComponent>(wheel).mesh = MeshPrimitive::Cylinder;
        const entt::entity hub = s.createEntity("HubCap", Uuid::generate(), wheel);
        s.registry().get<TransformComponent>(hub).scale = glm::vec3(0.5f);
        ASSERT_TRUE(savePrefab(s, wheel, wheelFile).has_value());
    }

    // Create Car prefab containing two nested Wheel instances with overridden positions & names.
    {
        Scene s("AuthorCar");
        const entt::entity car = s.createEntity("Car");
        auto w1 = instantiatePrefabFile(s, wheelFile, tmp.path(), car);
        ASSERT_TRUE(w1.has_value());
        s.rename(*w1, "FrontLeftWheel");
        s.registry().get<TransformComponent>(*w1).position = glm::vec3(-1.0f, 0.0f, 2.0f);

        auto w2 = instantiatePrefabFile(s, wheelFile, tmp.path(), car);
        ASSERT_TRUE(w2.has_value());
        s.rename(*w2, "FrontRightWheel");
        s.registry().get<TransformComponent>(*w2).position = glm::vec3(1.0f, 0.0f, 2.0f);

        const auto carJson = prefabToJson(s, car);
        EXPECT_EQ(carJson.value("version", 0), 2);
        ASSERT_EQ(carJson["entities"].size(), 3u);  // Car + 2 nested prefabRef records (not duplicated hubs)
        EXPECT_EQ(carJson["entities"][1].value("prefabRef", ""), "Content/Prefabs/Wheel.lprefab");
        ASSERT_TRUE(savePrefab(s, car, carFile).has_value());
    }

    // Instantiate Car into a fresh scene and verify nested hierarchy + overrides.
    Scene target("Game");
    auto carRoot = instantiatePrefabFile(target, carFile, tmp.path());
    ASSERT_TRUE(carRoot.has_value());
    EXPECT_EQ(target.nameOf(*carRoot), "Car");
    ASSERT_EQ(target.childrenOf(*carRoot).size(), 2u);

    const entt::entity fl = target.childrenOf(*carRoot)[0];
    const entt::entity fr = target.childrenOf(*carRoot)[1];
    EXPECT_EQ(target.nameOf(fl), "FrontLeftWheel");
    EXPECT_EQ(target.nameOf(fr), "FrontRightWheel");
    EXPECT_FLOAT_EQ(target.registry().get<TransformComponent>(fl).position.x, -1.0f);
    EXPECT_FLOAT_EQ(target.registry().get<TransformComponent>(fr).position.x, 1.0f);
    // Each nested wheel still has its own HubCap child from Wheel.lprefab.
    ASSERT_EQ(target.childrenOf(fl).size(), 1u);
    EXPECT_EQ(target.nameOf(target.childrenOf(fl)[0]), "HubCap");
    ASSERT_EQ(target.childrenOf(fr).size(), 1u);
    EXPECT_EQ(target.nameOf(target.childrenOf(fr)[0]), "HubCap");
}

TEST(PrefabTest, DetectsCircularNestedPrefabs) {
    nlohmann::json prefabA = {
        {"format", "lumora.prefab"},
        {"version", 2},
        {"entities",
         {{{"uuid", "11111111-1111-4111-8111-111111111111"}, {"name", "A"}},
          {{"uuid", "22222222-2222-4222-8222-222222222222"},
           {"name", "RefB"},
           {"parent", "11111111-1111-4111-8111-111111111111"},
           {"prefabRef", "B.lprefab"}}}}};
    nlohmann::json prefabB = {
        {"format", "lumora.prefab"},
        {"version", 2},
        {"entities",
         {{{"uuid", "33333333-3333-4333-8333-333333333333"}, {"name", "B"}},
          {{"uuid", "44444444-4444-4444-8444-444444444444"},
           {"name", "RefA"},
           {"parent", "33333333-3333-4333-8333-333333333333"},
           {"prefabRef", "A.lprefab"}}}}};

    PrefabResolver resolver = [&](const std::string& key) -> Result<nlohmann::json> {
        if (key == "A.lprefab") return prefabA;
        if (key == "B.lprefab") return prefabB;
        return makeError("not found");
    };

    Scene scene("CycleTest");
    auto res = instantiatePrefab(scene, prefabA, entt::null, resolver, "A.lprefab");
    EXPECT_FALSE(res.has_value());
    EXPECT_NE(res.error().message.find("circular"), std::string::npos);
}

TEST(PrefabTest, UnpackRemovesPrefabLink) {
    Scene s("Unpack");
    const entt::entity e = s.createEntity("Linked");
    s.registry().emplace<PrefabInstanceComponent>(e, PrefabInstanceComponent{"Content/Prefabs/X.lprefab", false});
    EXPECT_TRUE(s.registry().all_of<PrefabInstanceComponent>(e));
    unpackPrefabInstance(s, e, true);
    EXPECT_FALSE(s.registry().all_of<PrefabInstanceComponent>(e));
}

} // namespace
