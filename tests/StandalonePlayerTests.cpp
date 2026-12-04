#include "StandalonePlayer.hpp"

#include "TestUtils.hpp"
#include "project/Project.hpp"
#include "scene/Components.hpp"
#include "scene/SceneSerializer.hpp"

#include <gtest/gtest.h>

using namespace lumora;
using namespace lumora::player;

namespace {

TEST(StandalonePlayerTest, RunsHeadlessProjectWithoutQt) {
    test::TempDir tmp("lumora_standalone_player");
    auto proj = Project::create(tmp.path() / "Game", "StandaloneDemo", ProjectTemplate::BasicScene);
    ASSERT_TRUE(proj.has_value());

    StandalonePlayerConfig cfg;
    cfg.projectPath = proj->rootDir();
    cfg.headless = true;
    cfg.enableAudio = false;
    cfg.maxFrames = 5;
    cfg.width = 640;
    cfg.height = 360;

    StandalonePlayer player;
    ASSERT_TRUE(player.initialize(cfg).has_value());
    EXPECT_TRUE(player.isInitialized());
    EXPECT_EQ(player.run(), 0);
    EXPECT_EQ(player.frameCount(), 5u);
    EXPECT_FALSE(player.isInitialized());  // cleanly shut down after run()
}

TEST(StandalonePlayerTest, ResizeUpdatesCameraAspect) {
    StandalonePlayerConfig cfg;
    cfg.headless = true;
    cfg.enableAudio = false;
    cfg.width = 800;
    cfg.height = 600;

    StandalonePlayer player;
    ASSERT_TRUE(player.initialize(cfg).has_value());
    player.onResize(1920, 1080);
    ASSERT_TRUE(player.stepFrame(1.0 / 60.0));
    const auto cam = player.activeCameraView();
    EXPECT_NEAR(cam.aspect, 1920.0f / 1080.0f, 1e-4f);
    player.shutdown();
}

} // namespace
