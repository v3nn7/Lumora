#include "core/PakArchive.hpp"

#include <monocypher.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <mutex>
#include <random>

namespace lumora {

namespace {

constexpr char kMagic[8] = {'L', 'M', 'R', 'P', 'A', 'K', '0', '1'};
constexpr std::uint32_t kFormatVersionV1 = 1;
constexpr std::uint32_t kFormatVersion = 2;  // v2 adds optional LZ4 block compression per entry
constexpr std::uint32_t kHeaderSize = 48;  // 8 magic + 4 ver + 4 flags + 8 tocOff + 4 tocPlain + 4 count + 16 salt
constexpr std::size_t kNonceSize = 24;
constexpr std::size_t kMacSize = 16;
constexpr std::uint32_t kEntryFlagLuaBytecode = 1u;
constexpr std::uint32_t kEntryFlagLz4Compressed = 2u;

// Standard LZ4 block compressor (4096-entry hash table, greedy 4-byte match finder, zero dependencies).
std::vector<std::uint8_t> lz4Compress(std::span<const std::uint8_t> src) {
    std::vector<std::uint8_t> dst;
    const std::size_t n = src.size();
    if (n < 16) return dst;
    dst.reserve(n);

    constexpr std::size_t kHashBits = 12;
    constexpr std::size_t kHashSize = 1u << kHashBits;
    constexpr std::size_t kMinMatch = 4;
    constexpr std::size_t kLastLiterals = 5;
    std::array<std::int32_t, kHashSize> hashTable{};
    hashTable.fill(-1);

    auto readU32 = [&](std::size_t p) -> std::uint32_t {
        std::uint32_t v = 0;
        std::memcpy(&v, src.data() + p, 4);
        return v;
    };
    auto hash4 = [](std::uint32_t v) -> std::size_t {
        return static_cast<std::size_t>((v * 2654435761u) >> (32u - kHashBits));
    };
    auto writeExtraLen = [&](std::size_t len) {
        while (len >= 255) {
            dst.push_back(255u);
            len -= 255;
        }
        dst.push_back(static_cast<std::uint8_t>(len));
    };

    const std::size_t mflimit = n - 12;
    const std::size_t matchLimit = n - kLastLiterals;
    std::size_t ip = 0;
    std::size_t anchor = 0;

    while (ip < mflimit) {
        const std::uint32_t seq = readU32(ip);
        const std::size_t h = hash4(seq);
        const std::int32_t refIdx = hashTable[h];
        hashTable[h] = static_cast<std::int32_t>(ip);

        if (refIdx >= 0 && (ip - static_cast<std::size_t>(refIdx)) <= 65535u &&
            readU32(static_cast<std::size_t>(refIdx)) == seq) {
            const std::size_t ref = static_cast<std::size_t>(refIdx);
            const std::size_t litLen = ip - anchor;
            const std::uint16_t offset = static_cast<std::uint16_t>(ip - ref);

            std::size_t matchLen = kMinMatch;
            while (ip + matchLen < matchLimit && src[ref + matchLen] == src[ip + matchLen]) {
                ++matchLen;
            }

            const std::size_t tokenIdx = dst.size();
            dst.push_back(0);
            const std::size_t litToken = std::min<std::size_t>(litLen, 15);
            const std::size_t mlCode = matchLen - kMinMatch;
            const std::size_t mlToken = std::min<std::size_t>(mlCode, 15);
            dst[tokenIdx] = static_cast<std::uint8_t>((litToken << 4) | mlToken);

            if (litLen >= 15) writeExtraLen(litLen - 15);
            if (litLen > 0) dst.insert(dst.end(), src.data() + anchor, src.data() + anchor + litLen);

            dst.push_back(static_cast<std::uint8_t>(offset & 0xFFu));
            dst.push_back(static_cast<std::uint8_t>((offset >> 8) & 0xFFu));
            if (mlCode >= 15) writeExtraLen(mlCode - 15);

            ip += matchLen;
            anchor = ip;
            if (dst.size() + 8 >= n) return {};  // incompressible: abort early
        } else {
            ++ip;
        }
    }

    // Emit final literals.
    const std::size_t lastLit = n - anchor;
    const std::size_t litToken = std::min<std::size_t>(lastLit, 15);
    dst.push_back(static_cast<std::uint8_t>(litToken << 4));
    if (lastLit >= 15) writeExtraLen(lastLit - 15);
    if (lastLit > 0) dst.insert(dst.end(), src.data() + anchor, src.data() + n);
    return dst;
}

bool lz4Decompress(std::span<const std::uint8_t> src, std::size_t expectedSize, std::vector<std::uint8_t>& dst) {
    dst.clear();
    dst.reserve(expectedSize);
    std::size_t ip = 0;
    while (ip < src.size()) {
        const std::uint8_t token = src[ip++];
        std::size_t litLen = token >> 4;
        if (litLen == 15) {
            std::uint8_t s = 0;
            do {
                if (ip >= src.size()) return false;
                s = src[ip++];
                litLen += s;
            } while (s == 255);
        }
        if (ip + litLen > src.size() || dst.size() + litLen > expectedSize) return false;
        dst.insert(dst.end(), src.data() + ip, src.data() + ip + litLen);
        ip += litLen;
        if (ip >= src.size()) break;

        if (ip + 2 > src.size()) return false;
        const std::uint16_t offset = static_cast<std::uint16_t>(src[ip] | (static_cast<std::uint16_t>(src[ip + 1]) << 8));
        ip += 2;
        if (offset == 0 || offset > dst.size()) return false;

        std::size_t matchLen = (token & 0x0Fu) + 4;
        if ((token & 0x0Fu) == 15) {
            std::uint8_t s = 0;
            do {
                if (ip >= src.size()) return false;
                s = src[ip++];
                matchLen += s;
            } while (s == 255);
        }
        if (dst.size() + matchLen > expectedSize) return false;
        const std::size_t matchStart = dst.size() - offset;
        for (std::size_t i = 0; i < matchLen; ++i) {
            dst.push_back(dst[matchStart + i]);  // byte-by-byte supports overlapping RLE matches
        }
    }
    return dst.size() == expectedSize;
}

constexpr std::string_view kDefaultKeyMaterial = "Lumora-Engine-LPak-v1-XChaCha20-Poly1305-RuntimeKey";

std::string normalizePath(std::string_view raw) {
    std::string out(raw);
    std::replace(out.begin(), out.end(), '\\', '/');
    while (out.starts_with("./")) out.erase(0, 2);
    while (!out.empty() && out.front() == '/') out.erase(0, 1);
    return out;
}

void fillRandom(std::span<std::uint8_t> dst) {
    std::random_device rd;
    for (std::size_t i = 0; i < dst.size();) {
        const std::uint32_t v = rd();
        for (int b = 0; b < 4 && i < dst.size(); ++b, ++i) {
            dst[i] = static_cast<std::uint8_t>((v >> (b * 8)) & 0xFFu);
        }
    }
}

std::array<std::uint8_t, 32> deriveArchiveKey(std::span<const std::uint8_t, 16> salt, std::string_view passphrase) {
    const std::string_view secret = passphrase.empty() ? kDefaultKeyMaterial : passphrase;
    std::vector<std::uint8_t> input;
    input.reserve(salt.size() + secret.size());
    input.insert(input.end(), salt.begin(), salt.end());
    input.insert(input.end(), reinterpret_cast<const std::uint8_t*>(secret.data()),
                 reinterpret_cast<const std::uint8_t*>(secret.data()) + secret.size());
    std::array<std::uint8_t, 32> key{};
    crypto_blake2b(key.data(), key.size(), input.data(), input.size());
    crypto_wipe(input.data(), input.size());
    return key;
}

void putU32(std::vector<std::uint8_t>& buf, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) buf.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu));
}

void putU64(std::vector<std::uint8_t>& buf, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) buf.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu));
}

bool getU32(std::span<const std::uint8_t> buf, std::size_t& off, std::uint32_t& v) {
    if (off + 4 > buf.size()) return false;
    v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(buf[off + i]) << (i * 8);
    off += 4;
    return true;
}

bool getU64(std::span<const std::uint8_t> buf, std::size_t& off, std::uint64_t& v) {
    if (off + 8 > buf.size()) return false;
    v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(buf[off + i]) << (i * 8);
    off += 8;
    return true;
}

std::mutex gGlobalPakMutex;
PakReader gGlobalPak;
std::filesystem::path gGlobalMountRoot;

} // namespace

void PakWriter::addFile(std::string relativePath, std::span<const std::uint8_t> data, bool isLuaBytecode) {
    PendingEntry e;
    e.path = normalizePath(relativePath);
    if (e.path.empty()) return;
    e.data.assign(data.begin(), data.end());
    e.isLuaBytecode = isLuaBytecode;
    for (auto& existing : entries_) {
        if (existing.path == e.path) {
            existing = std::move(e);
            return;
        }
    }
    entries_.push_back(std::move(e));
}

Result<void> PakWriter::write(const std::filesystem::path& outputPath, std::string_view passphrase,
                              ProgressCallback progress) const {
    std::error_code ec;
    if (outputPath.has_parent_path()) std::filesystem::create_directories(outputPath.parent_path(), ec);
    std::ofstream out(outputPath, std::ios::binary | std::ios::trunc);
    if (!out) return makeError("cannot open {} for writing", outputPath.string());

    std::array<std::uint8_t, 16> salt{};
    fillRandom(salt);
    std::array<std::uint8_t, 32> key = deriveArchiveKey(salt, passphrase);

    // Reserve header bytes (patched at the end once TOC offset & size are known).
    std::array<std::uint8_t, kHeaderSize> header{};
    out.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));

    std::vector<std::uint8_t> tocPlain;
    std::uint64_t offset = kHeaderSize;
    std::uint32_t archiveFlags = 1u;  // bit 0 = encrypted

    std::size_t doneCount = 0;
    const std::size_t totalCount = entries_.size();
    for (const PendingEntry& entry : entries_) {
        if (progress && !progress(doneCount, totalCount, entry.path)) {
            out.close();
            std::filesystem::remove(outputPath, ec);
            crypto_wipe(key.data(), key.size());
            return makeError("export cancelled");
        }
        if (entry.isLuaBytecode) archiveFlags |= 2u;

        // Compress with LZ4 block when it meaningfully shrinks the entry; skip incompressible formats.
        std::vector<std::uint8_t> compressed = lz4Compress(entry.data);
        const bool useCompressed = !compressed.empty() && (compressed.size() + 8 < entry.data.size());
        if (useCompressed) archiveFlags |= 4u;
        const std::span<const std::uint8_t> payload = useCompressed ? std::span<const std::uint8_t>(compressed)
                                                                    : std::span<const std::uint8_t>(entry.data);

        std::array<std::uint8_t, kNonceSize> nonce{};
        std::array<std::uint8_t, kMacSize> mac{};
        fillRandom(nonce);

        std::vector<std::uint8_t> cipher(payload.size());
        crypto_aead_lock(cipher.data(), mac.data(), key.data(), nonce.data(),
                         reinterpret_cast<const std::uint8_t*>(entry.path.data()), entry.path.size(),
                         payload.data(), payload.size());

        // Record v2 TOC entry: pathLen (u32), path, dataOffset (u64), storedSize (u64), plainSize (u64), flags (u32).
        const std::uint32_t entryFlags =
            (entry.isLuaBytecode ? kEntryFlagLuaBytecode : 0u) | (useCompressed ? kEntryFlagLz4Compressed : 0u);
        putU32(tocPlain, static_cast<std::uint32_t>(entry.path.size()));
        tocPlain.insert(tocPlain.end(), entry.path.begin(), entry.path.end());
        putU64(tocPlain, offset);
        putU64(tocPlain, static_cast<std::uint64_t>(payload.size()));
        putU64(tocPlain, static_cast<std::uint64_t>(entry.data.size()));
        putU32(tocPlain, entryFlags);

        out.write(reinterpret_cast<const char*>(nonce.data()), static_cast<std::streamsize>(nonce.size()));
        out.write(reinterpret_cast<const char*>(mac.data()), static_cast<std::streamsize>(mac.size()));
        if (!cipher.empty()) {
            out.write(reinterpret_cast<const char*>(cipher.data()), static_cast<std::streamsize>(cipher.size()));
        }
        offset += kNonceSize + kMacSize + cipher.size();
        ++doneCount;
    }
    if (progress) (void)progress(totalCount, totalCount, {});

    // Encrypt and append TOC.
    const std::uint64_t tocOffset = offset;
    std::array<std::uint8_t, kNonceSize> tocNonce{};
    std::array<std::uint8_t, kMacSize> tocMac{};
    fillRandom(tocNonce);
    std::vector<std::uint8_t> tocCipher(tocPlain.size());
    crypto_aead_lock(tocCipher.data(), tocMac.data(), key.data(), tocNonce.data(),
                     reinterpret_cast<const std::uint8_t*>(kMagic), sizeof(kMagic),
                     tocPlain.data(), tocPlain.size());
    out.write(reinterpret_cast<const char*>(tocNonce.data()), static_cast<std::streamsize>(tocNonce.size()));
    out.write(reinterpret_cast<const char*>(tocMac.data()), static_cast<std::streamsize>(tocMac.size()));
    if (!tocCipher.empty()) {
        out.write(reinterpret_cast<const char*>(tocCipher.data()), static_cast<std::streamsize>(tocCipher.size()));
    }

    // Build and write final 48-byte header at offset 0.
    std::vector<std::uint8_t> hdr;
    hdr.reserve(kHeaderSize);
    hdr.insert(hdr.end(), kMagic, kMagic + sizeof(kMagic));
    putU32(hdr, kFormatVersion);
    putU32(hdr, archiveFlags);
    putU64(hdr, tocOffset);
    putU32(hdr, static_cast<std::uint32_t>(tocPlain.size()));
    putU32(hdr, static_cast<std::uint32_t>(entries_.size()));
    hdr.insert(hdr.end(), salt.begin(), salt.end());

    out.seekp(0);
    out.write(reinterpret_cast<const char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
    out.flush();
    crypto_wipe(key.data(), key.size());
    if (!out) return makeError("failed writing {}", outputPath.string());
    return {};
}

Result<void> PakReader::open(const std::filesystem::path& pakPath, std::string_view passphrase) {
    open_ = false;
    entries_.clear();
    path_ = pakPath;

    std::ifstream in(pakPath, std::ios::binary);
    if (!in) return makeError("cannot open archive {}", pakPath.string());

    std::array<std::uint8_t, kHeaderSize> hdr{};
    in.read(reinterpret_cast<char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
    if (!in || std::memcmp(hdr.data(), kMagic, sizeof(kMagic)) != 0) {
        return makeError("invalid LPak header: {}", pakPath.string());
    }

    std::size_t off = sizeof(kMagic);
    std::uint32_t version = 0, flags = 0, tocSize = 0, count = 0;
    std::uint64_t tocOffset = 0;
    if (!getU32(hdr, off, version) || !getU32(hdr, off, flags) || !getU64(hdr, off, tocOffset) ||
        !getU32(hdr, off, tocSize) || !getU32(hdr, off, count) ||
        (version != kFormatVersionV1 && version != kFormatVersion)) {
        return makeError("unsupported LPak version in {}", pakPath.string());
    }
    std::array<std::uint8_t, 16> salt{};
    std::memcpy(salt.data(), hdr.data() + off, salt.size());
    const auto key = deriveArchiveKey(salt, passphrase);
    std::memcpy(key_, key.data(), sizeof(key_));

    // Read and authenticate encrypted TOC.
    in.seekg(static_cast<std::streamoff>(tocOffset));
    std::array<std::uint8_t, kNonceSize> tocNonce{};
    std::array<std::uint8_t, kMacSize> tocMac{};
    std::vector<std::uint8_t> tocCipher(tocSize);
    in.read(reinterpret_cast<char*>(tocNonce.data()), static_cast<std::streamsize>(tocNonce.size()));
    in.read(reinterpret_cast<char*>(tocMac.data()), static_cast<std::streamsize>(tocMac.size()));
    if (tocSize > 0) {
        in.read(reinterpret_cast<char*>(tocCipher.data()), static_cast<std::streamsize>(tocCipher.size()));
    }
    if (!in) return makeError("truncated LPak TOC in {}", pakPath.string());

    std::vector<std::uint8_t> tocPlain(tocSize);
    if (crypto_aead_unlock(tocPlain.data(), tocMac.data(), key_, tocNonce.data(),
                           reinterpret_cast<const std::uint8_t*>(kMagic), sizeof(kMagic),
                           tocCipher.data(), tocCipher.size()) != 0) {
        return makeError("LPak TOC authentication failed (corrupted or wrong key)");
    }

    std::size_t tOff = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t pathLen = 0, entryFlags = 0;
        std::uint64_t dataOffset = 0, storedSize = 0, plainSize = 0;
        if (!getU32(tocPlain, tOff, pathLen) || tOff + pathLen > tocPlain.size()) {
            return makeError("malformed LPak TOC path");
        }
        std::string entryPath(reinterpret_cast<const char*>(tocPlain.data() + tOff), pathLen);
        tOff += pathLen;
        if (version == kFormatVersionV1) {
            if (!getU64(tocPlain, tOff, dataOffset) || !getU64(tocPlain, tOff, plainSize) ||
                !getU32(tocPlain, tOff, entryFlags)) {
                return makeError("malformed LPak TOC entry");
            }
            storedSize = plainSize;
        } else {
            if (!getU64(tocPlain, tOff, dataOffset) || !getU64(tocPlain, tOff, storedSize) ||
                !getU64(tocPlain, tOff, plainSize) || !getU32(tocPlain, tOff, entryFlags)) {
                return makeError("malformed LPak TOC entry");
            }
        }
        entries_.emplace(std::move(entryPath),
                         Entry{dataOffset, storedSize, plainSize, (entryFlags & kEntryFlagLuaBytecode) != 0u,
                               (entryFlags & kEntryFlagLz4Compressed) != 0u});
    }

    open_ = true;
    return {};
}

bool PakReader::contains(std::string_view relativePath) const {
    return open_ && entries_.contains(normalizePath(relativePath));
}

Result<std::vector<std::uint8_t>> PakReader::read(std::string_view relativePath, bool* outIsLuaBytecode) const {
    if (!open_) return makeError("LPak archive is not open");
    const std::string keyPath = normalizePath(relativePath);
    const auto it = entries_.find(keyPath);
    if (it == entries_.end()) return makeError("missing LPak entry: {}", keyPath);

    std::ifstream in(path_, std::ios::binary);
    if (!in) return makeError("cannot reopen archive {}", path_.string());
    in.seekg(static_cast<std::streamoff>(it->second.dataOffset));

    std::array<std::uint8_t, kNonceSize> nonce{};
    std::array<std::uint8_t, kMacSize> mac{};
    std::vector<std::uint8_t> cipher(static_cast<std::size_t>(it->second.storedSize));
    in.read(reinterpret_cast<char*>(nonce.data()), static_cast<std::streamsize>(nonce.size()));
    in.read(reinterpret_cast<char*>(mac.data()), static_cast<std::streamsize>(mac.size()));
    if (!cipher.empty()) {
        in.read(reinterpret_cast<char*>(cipher.data()), static_cast<std::streamsize>(cipher.size()));
    }
    if (!in) return makeError("truncated LPak payload: {}", keyPath);

    std::vector<std::uint8_t> decrypted(cipher.size());
    if (crypto_aead_unlock(decrypted.data(), mac.data(), key_, nonce.data(),
                           reinterpret_cast<const std::uint8_t*>(keyPath.data()), keyPath.size(),
                           cipher.data(), cipher.size()) != 0) {
        return makeError("LPak entry tampered or invalid MAC: {}", keyPath);
    }
    if (outIsLuaBytecode != nullptr) *outIsLuaBytecode = it->second.isLuaBytecode;
    if (it->second.isCompressed) {
        std::vector<std::uint8_t> plain;
        if (!lz4Decompress(decrypted, static_cast<std::size_t>(it->second.plainSize), plain)) {
            return makeError("LPak LZ4 decompression failed: {}", keyPath);
        }
        return plain;
    }
    return decrypted;
}

std::vector<std::string> PakReader::listFiles() const {
    std::vector<std::string> out;
    out.reserve(entries_.size());
    for (const auto& [k, _] : entries_) out.push_back(k);
    std::sort(out.begin(), out.end());
    return out;
}

Result<void> PakReader::mountGlobal(const std::filesystem::path& pakPath, std::string_view passphrase) {
    std::scoped_lock lock(gGlobalPakMutex);
    auto res = gGlobalPak.open(pakPath, passphrase);
    if (res) {
        std::error_code ec;
        gGlobalMountRoot = std::filesystem::weakly_canonical(pakPath.parent_path(), ec);
        if (ec) gGlobalMountRoot = pakPath.parent_path();
    }
    return res;
}

void PakReader::unmountGlobal() {
    std::scoped_lock lock(gGlobalPakMutex);
    gGlobalPak = PakReader{};
    gGlobalMountRoot.clear();
}

bool PakReader::isGlobalMounted() noexcept {
    std::scoped_lock lock(gGlobalPakMutex);
    return gGlobalPak.isOpen();
}

std::optional<std::vector<std::uint8_t>> PakReader::readGlobal(std::string_view relativePath, bool* outIsLuaBytecode) {
    std::scoped_lock lock(gGlobalPakMutex);
    if (!gGlobalPak.isOpen() || !gGlobalPak.contains(relativePath)) return std::nullopt;
    auto res = gGlobalPak.read(relativePath, outIsLuaBytecode);
    if (!res) return std::nullopt;
    return std::move(*res);
}

std::optional<std::vector<std::uint8_t>> PakReader::readGlobalByPath(const std::filesystem::path& path,
                                                                     bool* outIsLuaBytecode) {
    std::scoped_lock lock(gGlobalPakMutex);
    if (!gGlobalPak.isOpen()) return std::nullopt;
    std::string rel;
    if (path.is_absolute() && !gGlobalMountRoot.empty()) {
        std::error_code ec;
        const auto canon = std::filesystem::weakly_canonical(path, ec);
        const auto r = std::filesystem::relative(ec ? path : canon, gGlobalMountRoot, ec);
        if (ec || r.empty()) return std::nullopt;
        rel = r.generic_string();
        if (rel.starts_with("..")) return std::nullopt;
    } else {
        rel = path.generic_string();
    }
    if (!gGlobalPak.contains(rel)) return std::nullopt;
    auto res = gGlobalPak.read(rel, outIsLuaBytecode);
    if (!res) return std::nullopt;
    return std::move(*res);
}

} // namespace lumora
