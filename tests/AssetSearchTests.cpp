#include "assets/AssetSearch.hpp"

#include "TestUtils.hpp"

#include <gtest/gtest.h>

#include <fstream>

using namespace lumora::assets;

namespace {

void touchFile(const std::filesystem::path& path, std::string_view content = "x") {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << content;
}

TEST(AssetSearchTest, IndexesProjectAndIgnoresSavedAndHidden) {
    lumora::test::TempDir tmp("lumora_asset_search");
    touchFile(tmp.path() / "Content/Scenes/Main.lscene");
    touchFile(tmp.path() / "Content/Models/HeroCharacter.glb");
    touchFile(tmp.path() / "Content/Materials/HeroSkin.lmat");
    touchFile(tmp.path() / "Content/Prefabs/EnemyTurret.lprefab");
    touchFile(tmp.path() / "Scripts/PlayerController.lualum");
    touchFile(tmp.path() / "Saved/TextureCache/cache.ltex");
    touchFile(tmp.path() / ".git/config");

    AssetSearchIndex index;
    index.rebuild(tmp.path());

    EXPECT_EQ(index.size(), 5u);

    const auto all = index.search("");
    EXPECT_EQ(all.size(), 5u);
}

TEST(AssetSearchTest, FuzzyRankingAndCategoryFiltering) {
    lumora::test::TempDir tmp("lumora_asset_search_fuzzy");
    touchFile(tmp.path() / "Content/Models/PlayerShip.glb");
    touchFile(tmp.path() / "Scripts/PlayerController.lualum");
    touchFile(tmp.path() / "Content/Textures/player_albedo.png");
    touchFile(tmp.path() / "Content/Prefabs/PlayerSpawn.lprefab");

    AssetSearchIndex index;
    index.rebuild(tmp.path());

    const auto fuzzy = index.search("plctrl");
    ASSERT_FALSE(fuzzy.empty());
    EXPECT_EQ(fuzzy.front().entry.filename, "PlayerController.lualum");

    const auto scriptsOnly = index.search("player", AssetKind::Script);
    ASSERT_EQ(scriptsOnly.size(), 1u);
    EXPECT_EQ(scriptsOnly.front().entry.kind, AssetKind::Script);

    const auto prefabsOnly = index.search("", AssetKind::Prefab);
    ASSERT_EQ(prefabsOnly.size(), 1u);
    EXPECT_EQ(prefabsOnly.front().entry.filename, "PlayerSpawn.lprefab");
}

} // namespace
