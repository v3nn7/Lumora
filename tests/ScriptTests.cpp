// Gameplay scripting and standalone game export tests (Lua and Visual Scripting only).
#include "GltfTestUtils.hpp"
#include "TestUtils.hpp"

#include "common/GameExporter.hpp"
#include "core/PakArchive.hpp"
#include "input/InputState.hpp"
#include "project/Project.hpp"
#include "runtime/PlutoScript.hpp"
#include "runtime/Scripting.hpp"
#include "runtime/Simulation.hpp"
#include "scene/Scene.hpp"
#include "scene/SceneSerializer.hpp"

#include <QProcess>
#include <QString>

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>

using namespace lumora;

TEST(PlutoScripting, PlatformerTemplateRunsWithPlutoScriptsOnly) {
    test::TempDir dir;
    const auto root = dir.path() / "Jump";
    auto project = Project::create(root, "Jump", ProjectTemplate::Platformer);
    ASSERT_TRUE(project.has_value()) << project.error().message;
    EXPECT_TRUE(std::filesystem::exists(root / "Scripts" / "Player.pluto"));
    EXPECT_TRUE(std::filesystem::exists(root / "Scripts" / "FollowCamera.pluto"));
    EXPECT_FALSE(std::filesystem::exists(root / "Scripts" / "Game.cpp"));

    auto scene = SceneSerializer::load(project->defaultScenePath());
    ASSERT_TRUE(scene.has_value()) << scene.error().message;

    InputState input;
    Simulation sim(**scene);
    sim.setProjectRoot(root);
    sim.setScripts(&input);
    for (int i = 0; i < 15; ++i) sim.step();
    EXPECT_EQ(sim.scriptInstances(), 2u) << "Player.pluto and FollowCamera.pluto both run";

    // Moving forward updates the player's position.
    entt::entity player = entt::null;
    for (auto [e, name] : (*scene)->registry().view<NameComponent>().each()) {
        if (name.name == "Player") player = e;
    }
    ASSERT_TRUE(player != entt::null);
    const float zBefore = (*scene)->registry().get<TransformComponent>(player).position.z;
    input.setKey(Key::W, true);
    for (int i = 0; i < 30; ++i) sim.step();
    EXPECT_LT((*scene)->registry().get<TransformComponent>(player).position.z, zBefore - 0.5f);
}

TEST(PlutoScripting, RejectsNonLuaOrVisualScriptBehavioursAndChecksSyntax) {
    test::TempDir dir;
    Scene scene("Test");
    const entt::entity legacy = scene.createEntity("Legacy");
    scene.registry().emplace<ScriptComponent>(legacy).behaviour = "CppBehaviourName";

    Simulation sim(scene);
    sim.setProjectRoot(dir.path());
    sim.setScripts(nullptr);
    sim.step();
    EXPECT_EQ(sim.scriptInstances(), 0u) << "only .lua and .lgraph behaviours are supported";

    std::string error;
    EXPECT_TRUE(PlutoHost::checkSyntax("local x = 1\nreturn { x = x }\n", "Good.lua", error)) << error;
    EXPECT_TRUE(PlutoHost::checkSyntax("local x = 1\nx = x + 2\nreturn { x = x }\n", "Good.pluto", error)) << error;
    EXPECT_FALSE(PlutoHost::checkSyntax("local x = (\nreturn x\n", "Bad.lua", error));
    EXPECT_NE(error.find("Bad.lua"), std::string::npos);
}

TEST(GameExport, ExportsForTheOtherPlatformWithItsBuildSupport) {
    test::TempDir dir;
    auto project = Project::create(dir.path() / "Demo", "Demo", ProjectTemplate::BasicScene);
    ASSERT_TRUE(project.has_value()) << project.error().message;
    std::filesystem::create_directories(dir.path() / "Demo" / "Scripts");
    std::ofstream(dir.path() / "Demo" / "Scripts" / "Enemy.lua") << "return {}";
    std::ofstream(dir.path() / "Demo" / "Scripts" / "Hero.pluto") << "return {}";
    std::ofstream(dir.path() / "Demo" / "Scripts" / "Door.lgraph") << "{}";

    // An editor with the other platform's build support next to it (as the Hub installs it).
    const std::string other = app::hostPlatform().starts_with("windows") ? "linux-x64" : "windows-x64";
    const auto editor = dir.path() / "Editor";
    std::filesystem::create_directories(editor / "bin");
    std::ofstream(editor / app::playerExecutable(app::hostPlatform())) << "host player";
    const auto support = editor / "platforms" / other;
    std::filesystem::create_directories(support / "bin");
    std::filesystem::create_directories(support / "plugins" / "platforms");
    std::ofstream(support / app::playerExecutable(other)) << "other player";
    std::ofstream(support / "plugins" / "platforms" / "qpa.bin") << "qt";
    std::filesystem::create_directories(editor / "platforms" / "macos-arm64");  // empty: not support

    const auto targets = app::exportTargets(editor);
    ASSERT_EQ(targets.size(), 4u);
    EXPECT_EQ(targets[0].platform, app::hostPlatform());
    const auto otherIt = std::find_if(targets.begin(), targets.end(),
                                      [&](const app::ExportTarget& t) { return t.platform == other; });
    ASSERT_NE(otherIt, targets.end());
    EXPECT_EQ(otherIt->runtimeRoot, support);
    const auto webIt = std::find_if(targets.begin(), targets.end(),
                                    [](const app::ExportTarget& t) { return t.platform == "web-wasm"; });
    EXPECT_NE(webIt, targets.end());
    const auto androidIt = std::find_if(targets.begin(), targets.end(),
                                        [](const app::ExportTarget& t) { return t.platform == "android-arm64"; });
    EXPECT_NE(androidIt, targets.end());

    std::vector<std::string> warnings;
    const auto out = dir.path() / "Export";
    auto launcher = app::exportGame({dir.path() / "Demo", "Demo", out, support, other, &warnings});
    ASSERT_TRUE(launcher.has_value()) << launcher.error().message;
    EXPECT_TRUE(std::filesystem::exists(out / app::playerExecutable(other)));
    EXPECT_TRUE(std::filesystem::exists(out / "plugins" / "platforms" / "qpa.bin"));
    EXPECT_TRUE(std::filesystem::exists(out / "Game" / "Scripts" / "Enemy.lua"));
    EXPECT_TRUE(std::filesystem::exists(out / "Game" / "Scripts" / "Hero.pluto"));
    EXPECT_TRUE(std::filesystem::exists(out / "Game" / "Scripts" / "Door.lgraph"));
    EXPECT_TRUE(warnings.empty()) << "Lua and visual scripts work on every platform";
    std::ifstream script(*launcher, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(script)), {});
    if (other.starts_with("windows")) {
        EXPECT_EQ(launcher->filename(), "Demo.bat");
        EXPECT_NE(text.find("lumora-editor.exe\" --project \"%~dp0Game\" --play"), std::string::npos);
        EXPECT_NE(text.find("\r\n"), std::string::npos) << "Windows line ends";
    } else {
        EXPECT_EQ(launcher->filename(), "run.sh");
        EXPECT_NE(text.find("chmod +x"), std::string::npos) << "restores the flag Windows drops";
    }

    // Without build support for a platform there is nothing to export with.
    EXPECT_FALSE(app::exportGame({dir.path() / "Demo", "Demo", dir.path() / "Export2", {}, "macos-arm64"}).has_value());
}

TEST(GameExport, WritesARunnableStandaloneGame) {
    test::TempDir dir;
    auto project = Project::create(dir.path() / "Demo", "Demo", ProjectTemplate::BasicScene);
    ASSERT_TRUE(project.has_value()) << project.error().message;
    std::filesystem::create_directories(dir.path() / "Demo" / "Saved" / "Cache");
    std::ofstream(dir.path() / "Demo" / "Saved" / "Cache" / "junk.bin") << "editor state";
    std::filesystem::create_directories(dir.path() / "Demo" / "Scripts" / "ai");
    std::ofstream(dir.path() / "Demo" / "Scripts" / "ai" / "Enemy.lua") << "return {}";
    std::ofstream(dir.path() / "Demo" / "Scripts" / "Logic.lgraph") << "{}";
    std::filesystem::create_directories(dir.path() / "Demo" / "Content" / "Textures");
    const auto png = test::solidPng(8, 8, 200, 40, 40);
    std::ofstream(dir.path() / "Demo" / "Content" / "Textures" / "Logo.png", std::ios::binary)
        .write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));

    const std::filesystem::path out = dir.path() / "Export";
    std::size_t lastTotal = 0;
    app::GameExport request{dir.path() / "Demo", "Demo", out, {}};
    request.progress = [&](std::size_t, std::size_t total, const std::string&) {
        lastTotal = total;
        return true;
    };
    auto launcher = app::exportGame(request);
    ASSERT_TRUE(launcher.has_value()) << launcher.error().message;
    EXPECT_GE(lastTotal, 1u) << "the picture was cooked";
    EXPECT_FALSE(std::filesystem::is_empty(out / "Game" / "Cooked" / "Textures"));
    EXPECT_TRUE(std::filesystem::exists(out / "Game" / "Content" / "Textures" / "Logo.png")) << "sources stay";
    EXPECT_TRUE(std::filesystem::exists(*launcher));
    EXPECT_TRUE(std::filesystem::exists(out / "Game" / "Demo.lumora"));
    EXPECT_TRUE(std::filesystem::exists(out / "Game" / "Content" / "Scenes" / "Main.lscene"));
    EXPECT_FALSE(std::filesystem::exists(out / "Game" / "Saved" / "Cache")) << "editor state stays behind";
    EXPECT_TRUE(std::filesystem::exists(out / "Game" / "Scripts" / "ai" / "Enemy.lua")) << "Lua runs from source";
    EXPECT_TRUE(std::filesystem::exists(out / "Game" / "Scripts" / "Logic.lgraph")) << "Visual scripts run from source";
    EXPECT_FALSE(app::exportGame({dir.path() / "Demo", "Demo", out, {}}).has_value()) << "never overwrites";

    // The exported runtime opens the exported game on its own.
#if defined(_WIN32)
    const QString player = QString::fromStdString((out / "bin" / "lumora-editor.exe").string());
#else
    const QString player = QString::fromStdString((out / "bin" / "lumora-editor").string());
#endif
    QProcess run;
    run.start(player, {QStringLiteral("--headless"), QStringLiteral("--project"),
                       QString::fromStdString((out / "Game").string()), QStringLiteral("--validate")});
    ASSERT_TRUE(run.waitForFinished(60000));
    EXPECT_EQ(run.exitCode(), 0) << run.readAllStandardError().toStdString();
    EXPECT_TRUE(run.readAllStandardOutput().contains("Project 'Demo' OK"));
}

TEST(GameExport, PacksAndEncryptsScriptsIntoGameLpak) {
    test::TempDir dir;
    auto project = Project::create(dir.path() / "Demo", "Demo", ProjectTemplate::BasicScene);
    ASSERT_TRUE(project.has_value()) << project.error().message;
    std::filesystem::create_directories(dir.path() / "Demo" / "Scripts");
    std::ofstream(dir.path() / "Demo" / "Scripts" / "Hero.pluto")
        << "-- SECRET_EXPORT_COMMENT\nlocal H = Pluto.extend()\nfunction H:start() local hiddenName = 99 end\nreturn H\n";

    const std::string target = app::hostPlatform();
    const auto fakeRuntime = dir.path() / "Runtime";
    std::filesystem::create_directories((fakeRuntime / app::playerExecutable(target)).parent_path());
    std::ofstream(fakeRuntime / app::playerExecutable(target)) << "player";

    app::GameExport req;
    req.projectRoot = dir.path() / "Demo";
    req.name = "Demo";
    req.output = dir.path() / "ExportPacked";
    req.runtimeRoot = fakeRuntime;
    req.platform = target;
    req.packAndEncrypt = true;

    auto launcher = app::exportGame(req);
    ASSERT_TRUE(launcher.has_value()) << launcher.error().message;
    const auto pakPath = req.output / "Game" / "Game.lpak";
    ASSERT_TRUE(std::filesystem::exists(pakPath));
    EXPECT_FALSE(std::filesystem::exists(req.output / "Game" / "Scripts" / "Hero.pluto"))
        << "plain-text Pluto source must not be shipped when packAndEncrypt is enabled";

    PakReader reader;
    ASSERT_TRUE(reader.open(pakPath).has_value());
    bool isBytecode = false;
    auto bytes = reader.read("Scripts/Hero.pluto", &isBytecode);
    ASSERT_TRUE(bytes.has_value());
    EXPECT_TRUE(isBytecode);
    const std::string bc(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    EXPECT_EQ(bc.find("SECRET_EXPORT_COMMENT"), std::string::npos);
    EXPECT_EQ(bc.find("hiddenName"), std::string::npos);
}

