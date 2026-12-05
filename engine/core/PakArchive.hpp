#pragma once

#include "core/Error.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lumora {

/// Writes a compressed, encrypted, tamper-evident `Game.lpak` archive (LZ4 block compression +
/// XChaCha20-Poly1305 AEAD via Monocypher). Every file payload and the table of contents are
/// authenticated with a per-export random salt and per-entry 192-bit nonces + Poly1305 MACs.
class PakWriter {
public:
    using ProgressCallback = std::function<bool(std::size_t done, std::size_t total, const std::string& path)>;

    void addFile(std::string relativePath, std::span<const std::uint8_t> data, bool isLuaBytecode = false);
    [[nodiscard]] std::size_t fileCount() const noexcept { return entries_.size(); }

    /// Compresses (LZ4 when smaller), encrypts, and writes all queued files to `outputPath`.
    /// Empty `passphrase` uses Lumora's built-in runtime key + random 128-bit salt.
    /// Returning false from `progress` cancels the write cleanly.
    [[nodiscard]] Result<void> write(const std::filesystem::path& outputPath,
                                     std::string_view passphrase = {},
                                     ProgressCallback progress = {}) const;

private:
    struct PendingEntry {
        std::string path;
        std::vector<std::uint8_t> data;
        bool isLuaBytecode = false;
    };
    std::vector<PendingEntry> entries_;
};

/// Reads and authenticates entries from an encrypted `Game.lpak` archive.
class PakReader {
public:
    [[nodiscard]] Result<void> open(const std::filesystem::path& pakPath, std::string_view passphrase = {});
    [[nodiscard]] bool isOpen() const noexcept { return open_; }
    [[nodiscard]] bool contains(std::string_view relativePath) const;
    [[nodiscard]] Result<std::vector<std::uint8_t>> read(std::string_view relativePath,
                                                         bool* outIsLuaBytecode = nullptr) const;
    [[nodiscard]] std::vector<std::string> listFiles() const;

    /// Global mounted archive for exported games (`Game.lpak` next to the player executable).
    [[nodiscard]] static Result<void> mountGlobal(const std::filesystem::path& pakPath,
                                                  std::string_view passphrase = {});
    static void unmountGlobal();
    [[nodiscard]] static bool isGlobalMounted() noexcept;
    [[nodiscard]] static std::optional<std::vector<std::uint8_t>> readGlobal(std::string_view relativePath,
                                                                             bool* outIsLuaBytecode = nullptr);
    /// VFS fallback: resolves an absolute or project-relative path against the mounted archive's root.
    [[nodiscard]] static std::optional<std::vector<std::uint8_t>> readGlobalByPath(const std::filesystem::path& path,
                                                                                   bool* outIsLuaBytecode = nullptr);

private:
    struct Entry {
        std::uint64_t dataOffset = 0;
        std::uint64_t storedSize = 0;
        std::uint64_t plainSize = 0;
        bool isLuaBytecode = false;
        bool isCompressed = false;
    };
    bool open_ = false;
    std::filesystem::path path_;
    std::uint8_t key_[32]{};
    std::unordered_map<std::string, Entry> entries_;
};

} // namespace lumora
