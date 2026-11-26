#include <CyPSend/Manifest.hpp>

#include "ManifestCodec.hpp"
#include "Wire.hpp"

#include <algorithm>
#include <limits>

namespace cypsend {

namespace {

constexpr std::uint32_t kManifestMagic = 0x4D505943; // "CYPM" read as little-endian
constexpr std::uint16_t kManifestVersion = 1;

/// Smallest encoding of one entry: type, empty path, size, time, block size, content hash.
constexpr std::size_t kMinEntryBytes = 1 + 4 + 8 + 8 + 4 + 32;

} // namespace

BlockLocation locateBlock(const Manifest &manifest, std::uint64_t blockIndex) noexcept {
    // firstBlock + blockCount never decreases along the entries, so the owner of a block is the
    // first entry whose range ends after it. Entries without blocks are skipped for free.
    const auto owner = std::partition_point(manifest.entries.begin(), manifest.entries.end(),
                                            [blockIndex](const ManifestEntry &entry) {
                                                return entry.firstBlock + entry.blockCount <= blockIndex;
                                            });
    BlockLocation location;
    if (owner == manifest.entries.end()) {
        return location;
    }
    const std::uint64_t local = blockIndex - owner->firstBlock;
    location.entryIndex = static_cast<std::size_t>(owner - manifest.entries.begin());
    location.offset = local * owner->blockSize;
    location.size =
        static_cast<std::uint32_t>(std::min<std::uint64_t>(owner->blockSize, owner->size - location.offset));
    return location;
}

bool assignBlockRanges(Manifest &manifest) noexcept {
    std::uint64_t nextBlock = 0;
    std::uint64_t totalBytes = 0;
    std::uint64_t fileCount = 0;
    for (ManifestEntry &entry : manifest.entries) {
        entry.firstBlock = nextBlock;
        if (entry.type == EntryType::File) {
            entry.blockCount = blockCountFor(entry.size, entry.blockSize);
            ++fileCount;
        } else {
            entry.blockCount = 0;
        }
        if (entry.size > std::numeric_limits<std::uint64_t>::max() - totalBytes ||
            entry.blockCount > std::numeric_limits<std::uint64_t>::max() - nextBlock) {
            return false;
        }
        totalBytes += entry.size;
        nextBlock += entry.blockCount;
    }
    manifest.totalBytes = totalBytes;
    manifest.fileCount = fileCount;
    return true;
}

std::vector<std::uint8_t> serializeManifest(const Manifest &manifest) {
    std::vector<std::uint8_t> out;
    out.reserve(64 + manifest.entries.size() * 96 + manifest.blockHashes.size() * 32);
    wire::ByteWriter writer(out);
    writer.u32(kManifestMagic);
    writer.u16(kManifestVersion);
    writer.string(manifest.name);
    writer.boolean(manifest.isDirectory);
    writer.string(manifest.hashAlgorithm);
    writer.u64(manifest.entries.size());
    for (const ManifestEntry &entry : manifest.entries) {
        writer.u8(static_cast<std::uint8_t>(entry.type));
        writer.string(entry.path);
        writer.u64(entry.size);
        writer.i64(entry.modifiedTime);
        writer.u32(entry.blockSize);
        writer.array(entry.contentHash);
    }
    writer.u64(manifest.blockHashes.size());
    for (const Hash256 &hash : manifest.blockHashes) {
        writer.array(hash);
    }
    return out;
}

std::optional<Manifest> parseManifest(std::span<const std::uint8_t> bytes) {
    wire::ByteReader reader(bytes);
    if (reader.u32() != kManifestMagic || reader.u16() != kManifestVersion) {
        return std::nullopt;
    }
    Manifest manifest;
    manifest.name = reader.string(1024);
    manifest.isDirectory = reader.boolean();
    manifest.hashAlgorithm = reader.string(64);
    const std::uint64_t entryCount = reader.u64();
    // Bound the count by what the input can hold before reserving anything for it.
    if (!reader.ok() || entryCount > reader.remaining() / kMinEntryBytes) {
        return std::nullopt;
    }
    manifest.entries.reserve(static_cast<std::size_t>(entryCount));
    for (std::uint64_t i = 0; i < entryCount; ++i) {
        ManifestEntry entry;
        const std::uint8_t type = reader.u8();
        entry.path = reader.string(4096);
        entry.size = reader.u64();
        entry.modifiedTime = reader.i64();
        entry.blockSize = reader.u32();
        reader.array(entry.contentHash);
        if (!reader.ok() || type > static_cast<std::uint8_t>(EntryType::Directory)) {
            return std::nullopt;
        }
        entry.type = static_cast<EntryType>(type);
        if (!isSafeRelativePath(entry.path)) {
            return std::nullopt;
        }
        if (entry.type == EntryType::Directory) {
            if (entry.size != 0) {
                return std::nullopt;
            }
        } else if (entry.blockSize < kMinBlockSize || entry.blockSize > kMaxBlockSize) {
            return std::nullopt;
        }
        // Strictly ascending paths: no duplicate, and one manifest has one encoding.
        if (!manifest.entries.empty() && !(manifest.entries.back().path < entry.path)) {
            return std::nullopt;
        }
        manifest.entries.push_back(std::move(entry));
    }
    if (!assignBlockRanges(manifest)) {
        return std::nullopt;
    }
    const std::uint64_t expectedBlocks =
        manifest.entries.empty() ? 0
                                 : manifest.entries.back().firstBlock + manifest.entries.back().blockCount;
    const std::uint64_t hashCount = reader.u64();
    if (!reader.ok() || hashCount != expectedBlocks || hashCount != reader.remaining() / 32 ||
        reader.remaining() % 32 != 0) {
        return std::nullopt;
    }
    manifest.blockHashes.resize(static_cast<std::size_t>(hashCount));
    for (Hash256 &hash : manifest.blockHashes) {
        reader.array(hash);
    }
    if (!reader.finished()) {
        return std::nullopt;
    }
    return manifest;
}

} // namespace cypsend
