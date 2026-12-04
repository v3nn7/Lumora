#include "assets/AssetSearch.hpp"

#include <algorithm>
#include <cctype>

namespace lumora::assets {

namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

bool isSeparator(char c) noexcept {
    return c == '/' || c == '\\' || c == '_' || c == '-' || c == '.' || c == ' ';
}

/// Scores a single query token against a lowercase haystack.
int scoreToken(std::string_view token, std::string_view text) {
    if (token.empty()) return 1;
    // Exact substring match scores highest.
    if (const auto pos = text.find(token); pos != std::string_view::npos) {
        int bonus = 100;
        if (pos == 0) bonus += 40;
        else if (isSeparator(text[pos - 1])) bonus += 25;
        if (text.size() == token.size()) bonus += 50;
        return bonus - static_cast<int>(pos);
    }
    // Ordered subsequence fuzzy match.
    std::size_t qi = 0;
    int score = 0;
    int consecutive = 0;
    for (std::size_t ti = 0; ti < text.size() && qi < token.size(); ++ti) {
        if (text[ti] == token[qi]) {
            score += 10 + consecutive * 6;
            if (ti == 0 || isSeparator(text[ti - 1])) score += 12;
            ++consecutive;
            ++qi;
        } else {
            consecutive = 0;
        }
    }
    return qi == token.size() ? std::max(score, 1) : 0;
}

std::vector<std::string> splitTokens(std::string_view query) {
    std::vector<std::string> tokens;
    std::string current;
    for (unsigned char c : query) {
        if (std::isspace(c)) {
            if (!current.empty()) {
                tokens.push_back(std::move(current));
                current.clear();
            }
        } else {
            current.push_back(static_cast<char>(std::tolower(c)));
        }
    }
    if (!current.empty()) tokens.push_back(std::move(current));
    return tokens;
}

} // namespace

AssetKind classifyAsset(const std::filesystem::path& path) {
    const std::string ext = toLowerAscii(path.extension().string());
    if (ext == ".lscene") return AssetKind::Scene;
    if (ext == ".glb" || ext == ".gltf" || ext == ".fbx" || ext == ".obj" || ext == ".lmesh") return AssetKind::Model;
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp" || ext == ".webp" ||
        ext == ".ktx2" || ext == ".hdr" || ext == ".exr") {
        return AssetKind::Texture;
    }
    if (ext == ".lmat") return AssetKind::Material;
    if (ext == ".lmgraph") return AssetKind::MaterialGraph;
    if (ext == ".lprefab") return AssetKind::Prefab;
    if (ext == ".luau" || ext == ".lualum" || ext == ".lua") return AssetKind::Script;
    if (ext == ".lgraph") return AssetKind::VisualScript;
    if (ext == ".wav" || ext == ".flac" || ext == ".mp3" || ext == ".ogg") return AssetKind::Audio;
    if (ext == ".lui") return AssetKind::UiDocument;
    if (ext == ".lanim") return AssetKind::Animator;
    if (ext == ".ltimeline") return AssetKind::Timeline;
    return AssetKind::Other;
}

std::string_view assetKindName(AssetKind kind) noexcept {
    switch (kind) {
        case AssetKind::Any: return "All";
        case AssetKind::Scene: return "Scene";
        case AssetKind::Model: return "Model";
        case AssetKind::Texture: return "Texture";
        case AssetKind::Material: return "Material";
        case AssetKind::MaterialGraph: return "Material Graph";
        case AssetKind::Prefab: return "Prefab";
        case AssetKind::Script: return "Script";
        case AssetKind::VisualScript: return "Visual Script";
        case AssetKind::Audio: return "Audio";
        case AssetKind::UiDocument: return "UI Document";
        case AssetKind::Animator: return "Animator";
        case AssetKind::Timeline: return "Timeline";
        case AssetKind::Other: return "Other";
    }
    return "Other";
}

void AssetSearchIndex::rebuild(const std::filesystem::path& projectRoot) {
    root_ = projectRoot;
    entries_.clear();
    if (projectRoot.empty()) return;

    std::error_code ec;
    if (!std::filesystem::exists(projectRoot, ec)) return;

    auto it = std::filesystem::recursive_directory_iterator(
        projectRoot, std::filesystem::directory_options::skip_permission_denied, ec);
    const auto end = std::filesystem::recursive_directory_iterator();

    for (; !ec && it != end; it.increment(ec)) {
        const auto& path = it->path();
        const std::string fname = path.filename().string();
        if (fname.empty()) continue;

        if (it->is_directory(ec)) {
            // Skip hidden directories and top-level Saved/ editor cache.
            if (fname[0] == '.' || (it.depth() == 0 && fname == "Saved")) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        if (fname[0] == '.') continue;

        std::error_code relEc;
        const auto rel = std::filesystem::relative(path, projectRoot, relEc);
        if (relEc) continue;

        AssetSearchEntry entry;
        entry.relativePath = rel.generic_string();
        entry.filename = fname;
        entry.absolutePath = path;
        entry.kind = classifyAsset(path);
        entry.sizeBytes = it->file_size(relEc);
        if (relEc) entry.sizeBytes = 0;
        entries_.push_back(std::move(entry));
    }

    std::ranges::sort(entries_, [](const AssetSearchEntry& a, const AssetSearchEntry& b) {
        return a.relativePath < b.relativePath;
    });
}

int AssetSearchIndex::fuzzyScore(std::string_view query, std::string_view filename, std::string_view relativePath) {
    const auto tokens = splitTokens(query);
    if (tokens.empty()) return 1;

    const std::string lowerFile = toLowerAscii(filename);
    const std::string lowerRel = toLowerAscii(relativePath);

    int total = 0;
    for (const auto& token : tokens) {
        const int fileScore = scoreToken(token, lowerFile);
        const int pathScore = scoreToken(token, lowerRel);
        if (fileScore == 0 && pathScore == 0) return 0;
        // Prefer matches in the filename over directory components.
        total += std::max(fileScore * 2, pathScore);
    }
    return total;
}

std::vector<AssetSearchMatch> AssetSearchIndex::search(std::string_view query, AssetKind filter,
                                                       std::size_t maxResults) const {
    std::vector<AssetSearchMatch> matches;
    matches.reserve(std::min(entries_.size(), maxResults));

    for (const auto& entry : entries_) {
        if (filter != AssetKind::Any && entry.kind != filter) continue;
        const int score = fuzzyScore(query, entry.filename, entry.relativePath);
        if (score <= 0) continue;
        matches.push_back(AssetSearchMatch{entry, score});
    }

    std::ranges::stable_sort(matches, [](const AssetSearchMatch& a, const AssetSearchMatch& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.entry.relativePath < b.entry.relativePath;
    });

    if (matches.size() > maxResults) matches.resize(maxResults);
    return matches;
}

} // namespace lumora::assets
