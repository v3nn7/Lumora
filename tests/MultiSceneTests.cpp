#include "scene/MultiScene.hpp"

#include "TestUtils.hpp"
#include "scene/Components.hpp"
#include "scene/Scene.hpp"
#include "scene/SceneSerializer.hpp"

#include <gtest/gtest.h>

using namespace lumora;

namespace {

TEST(MultiSceneTest, LoadAdditiveUnloadAndSaveSubScene) {
    test::TempDir tmp("lumora_multiscene");
    const auto subPath = tmp.path() / "LightingSub.lscene";
    const auto subSavedPath = tmp.path() / "LightingSub_Saved.lscene";

    // Author a sub-scene on disk.
    {
        Scene sub("Lighting");
        const entt::entity rig = sub.createEntity("LightRig");
        const entt::entity lamp = sub.createEntity("KeyLamp", Uuid::generate(), rig);
        sub.registry().emplace<LightComponent>(lamp).intensity = 4.5f;
        ASSERT_TRUE(SceneSerializer::save(sub, subPath).has_value());
    }

    // Primary scene with its own entity.
    Scene mainScene("Main");
    const entt::entity hero = mainScene.createEntity("Hero");
    ASSERT_EQ(mainScene.entityCount(), 1u);

    MultiSceneManager mgr;
    auto id1 = mgr.loadAdditive(mainScene, subPath);
    ASSERT_TRUE(id1.has_value());
    EXPECT_EQ(mainScene.entityCount(), 3u);
    EXPECT_EQ(mgr.entityCount(mainScene, *id1), 2u);
    EXPECT_EQ(MultiSceneManager::subSceneOf(mainScene, hero), kPrimarySceneId);

    // Loading the same sub-scene a second time remaps colliding UUIDs cleanly.
    auto id2 = mgr.loadAdditive(mainScene, subPath, "LightingCopy");
    ASSERT_TRUE(id2.has_value());
    EXPECT_NE(*id1, *id2);
    EXPECT_EQ(mainScene.entityCount(), 5u);
    EXPECT_EQ(mgr.entityCount(mainScene, *id2), 2u);

    // Save sub-scene 1 back to disk and verify it contains only its 2 entities.
    ASSERT_TRUE(mgr.saveSubScene(mainScene, *id1, subSavedPath).has_value());
    auto reloaded = SceneSerializer::load(subSavedPath);
    ASSERT_TRUE(reloaded.has_value());
    EXPECT_EQ((*reloaded)->entityCount(), 2u);

    // Unload sub-scene 1: primary entity and sub-scene 2 remain intact.
    ASSERT_TRUE(mgr.unloadSubScene(mainScene, *id1).has_value());
    EXPECT_EQ(mainScene.entityCount(), 3u);
    EXPECT_TRUE(mainScene.isValid(hero));

    // Unload all remaining sub-scenes.
    mgr.unloadAll(mainScene);
    EXPECT_EQ(mainScene.entityCount(), 1u);
    EXPECT_TRUE(mainScene.isValid(hero));
    EXPECT_TRUE(mgr.subScenes().empty());
}

} // namespace
