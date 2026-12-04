#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace lumora::assets {

enum class AssetKind : std::uint8_t {
    Any = 0,
    Scene,
    Model,
    Texture,
    Material,
    MaterialGraph,
    Prefab,
    Script,
    VisualScript,
    Audio,
    UiDocument,
    Animator,
    Timeline,
    Other
};

[[nodiscard]] AssetKind classifyAsset(const std::filesystem::path& path);
[[nodiscard]] std::string_view assetKindName(AssetKind kind) noexcept;

struct AssetSearchEntry {
    std::string relativePath;  // POSIX-style relative to project root
    std::string filename;
    std::filesystem::path absolutePath;
    AssetKind kind = AssetKind::Other;
    std::uint64_t sizeBytes = 0;
};

struct AssetSearchMatch {
    AssetSearchEntry entry;
    int score = 0;
};

/// Project-wide recursive asset index with fuzzy subsequence + token search and category filtering.
/// Ignores hidden entries (dot-prefixed) and the editor's Saved/ directory.
class AssetSearchIndex {
public:
    void rebuild(const std::filesystem::path& projectRoot);

    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
    [[nodiscard]] const std::vector<AssetSearchEntry>& entries() const noexcept { return entries_; }

    /// Fuzzy-matches `query` against filename and relative path, optionally restricted to `filter`.
    /// Empty `query` returns all entries matching `filter`, sorted alphabetically.
    [[nodiscard]] std::vector<AssetSearchMatch> search(std::string_view query,
                                                       AssetKind filter = AssetKind::Any,
                                                       std::size_t maxResults = 256) const;

    /// Computes a fuzzy match score (>0 on match, 0 on mismatch) between `query` and `candidate`.
    [[nodiscard]] static int fuzzyScore(std::string_view query, std::string_view filename,
                                        std::string_view relativePath);

private:
    std::filesystem::path root_;
    std::vector<AssetSearchEntry> entries_;
};

} // namespace lumora::assets
