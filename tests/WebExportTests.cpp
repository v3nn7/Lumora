#include "common/GameExporter.hpp"

#include "TestUtils.hpp"
#include "core/FileSystem.hpp"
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

} // namespace
