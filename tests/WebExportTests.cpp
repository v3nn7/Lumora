#include "common/GameExporter.hpp"

#include "TestUtils.hpp"
#include "core/FileSystem.hpp"
#include "input/InputState.hpp"
#include "project/Project.hpp"

#include <gtest/gtest.h>

#include <fstream>

using namespace lumora;
using namespace lumora::app;

namespace {

TEST(WebExportTest, ExportsWebWasmPackageWithHtmlAndServer) {
    test::TempDir tmp("lumora_web_export");
    auto proj = Project::create(tmp.path() / "MyWebGame", "MyWebGame", ProjectTemplate::BasicScene);
    ASSERT_TRUE(proj.has_value());

    // Place a mock web-wasm runtime to verify copying.
    const auto mockRuntime = tmp.path() / "web_runtime";
    std::filesystem::create_directories(mockRuntime / "bin");
    {
        std::ofstream(mockRuntime / "bin/lumora-player.js") << "// mock js";
        std::ofstream(mockRuntime / "bin/lumora-player.wasm", std::ios::binary) << "\0asm";
    }

    GameExport req;
    req.projectRoot = proj->rootDir();
    req.name = "MyWebGame";
    req.output = tmp.path() / "dist_web";
    req.runtimeRoot = mockRuntime;
    req.platform = "web-wasm";
    std::vector<std::string> warnings;
    req.warnings = &warnings;

    auto entry = exportGame(req);
    ASSERT_TRUE(entry.has_value()) << entry.error().message;
    EXPECT_EQ(entry->filename(), "index.html");
    EXPECT_TRUE(std::filesystem::exists(req.output / "index.html"));
    EXPECT_TRUE(std::filesystem::exists(req.output / "serve.py"));
    EXPECT_TRUE(std::filesystem::exists(req.output / "lumora-web.json"));
    EXPECT_TRUE(std::filesystem::exists(req.output / "run-web.bat"));
    EXPECT_TRUE(std::filesystem::exists(req.output / "lumora-player.js"));
    EXPECT_TRUE(std::filesystem::exists(req.output / "lumora-player.wasm"));
    EXPECT_TRUE(std::filesystem::exists(req.output / "Game/MyWebGame.lumora"));
    EXPECT_FALSE(std::filesystem::exists(req.output / "Game/Saved"));
    EXPECT_TRUE(warnings.empty());

    auto html = fs::readTextFile(*entry);
    ASSERT_TRUE(html.has_value());
    EXPECT_NE(html->find("navigator.gpu"), std::string::npos);
    EXPECT_NE(html->find("MyWebGame"), std::string::npos);
}

TEST(AndroidExportTest, ExportsAndroidGradleProjectWithManifestAndGameAssets) {
    test::TempDir tmp("lumora_android_export");
    auto proj = Project::create(tmp.path() / "MyMobileGame", "MyMobileGame", ProjectTemplate::BasicScene);
    ASSERT_TRUE(proj.has_value());

    // Place a mock android-arm64 runtime library to verify jniLibs copying.
    const auto mockRuntime = tmp.path() / "android_runtime";
    std::filesystem::create_directories(mockRuntime / "lib");
    {
        std::ofstream(mockRuntime / "lib/libLumora_arm64-v8a.so", std::ios::binary) << "\x7f" "ELF";
    }

    GameExport req;
    req.projectRoot = proj->rootDir();
    req.name = "MyMobileGame";
    req.output = tmp.path() / "dist_android";
    req.runtimeRoot = mockRuntime;
    req.platform = "android-arm64";
    req.androidPackageId = "com.example.mobilegame";
    req.androidVersionName = "1.2.0";
    req.androidVersionCode = 5;
    std::vector<std::string> warnings;
    req.warnings = &warnings;

    auto entry = exportGame(req);
    ASSERT_TRUE(entry.has_value()) << entry.error().message;
    EXPECT_EQ(entry->filename(), "build.gradle.kts");
    EXPECT_TRUE(std::filesystem::exists(req.output / "settings.gradle.kts"));
    EXPECT_TRUE(std::filesystem::exists(req.output / "build.gradle.kts"));
    EXPECT_TRUE(std::filesystem::exists(req.output / "app/build.gradle.kts"));
    EXPECT_TRUE(std::filesystem::exists(req.output / "app/src/main/AndroidManifest.xml"));
    EXPECT_TRUE(std::filesystem::exists(req.output / "app/src/main/jniLibs/arm64-v8a/libLumora_arm64-v8a.so"));
    EXPECT_TRUE(std::filesystem::exists(req.output / "app/src/main/assets/Game/MyMobileGame.lumora"));
    EXPECT_TRUE(warnings.empty());

    auto manifest = fs::readTextFile(req.output / "app/src/main/AndroidManifest.xml");
    ASSERT_TRUE(manifest.has_value());
    EXPECT_NE(manifest->find("com.example.mobilegame"), std::string::npos);
    EXPECT_NE(manifest->find("android.hardware.vulkan.version"), std::string::npos);
    EXPECT_NE(manifest->find("--project assets:/Game --play"), std::string::npos);
}

TEST(InputTouchTest, TracksMultiTouchPointsAndPinchDelta) {
    InputState input;
    EXPECT_EQ(input.touchCount(), 0u);
    input.setTouch(1, {100.0f, 200.0f}, {5.0f, -3.0f}, true);
    input.setTouch(2, {300.0f, 250.0f}, {-2.0f, 4.0f}, true);
    input.addPinchDelta(1.5f);
    EXPECT_EQ(input.touchCount(), 2u);
    EXPECT_FLOAT_EQ(input.touchAt(0).position.x, 100.0f);
    EXPECT_FLOAT_EQ(input.touchAt(1).delta.y, 4.0f);
    EXPECT_FLOAT_EQ(input.pinchDelta(), 1.5f);

    input.endFrame();
    EXPECT_EQ(input.touchCount(), 2u);
    EXPECT_FLOAT_EQ(input.touchAt(0).delta.x, 0.0f);
    EXPECT_FLOAT_EQ(input.pinchDelta(), 0.0f);

    input.setTouch(1, {100.0f, 200.0f}, {0.0f, 0.0f}, false);
    EXPECT_EQ(input.touchCount(), 1u);
    input.clearTouches();
    EXPECT_EQ(input.touchCount(), 0u);
}

} // namespace
