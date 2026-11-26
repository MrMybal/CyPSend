#pragma once

/// @file Manifest.hpp
/// The manifest of a transfer: every file and folder it holds, how each file is cut into blocks,
/// and the hash of every block. The sender builds it before the offer, the receiver gets it once
/// the offer is accepted and verifies each block against it.

#include <CyPSend/Types.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cypsend {

// ---------------------------------------------------------------------------------------------------
// Block sizing
// ---------------------------------------------------------------------------------------------------

inline constexpr std::uint32_t kMinBlockSize = 64 * 1024;
inline constexpr std::uint32_t kMaxBlockSize = 2 * 1024 * 1024;

/// Block size used for a file of `fileSize` bytes.
///
/// Small files get small blocks, so that a lost connection costs little and many small files do
/// not each waste a large buffer. Large files get large blocks, which keeps the manifest and the
/// bitfield small and the per-block overhead negligible.
///
/// | File size            | Block size |
/// | -------------------- | ---------- |
/// | below 8 MiB          | 64 KiB     |
/// | 8 MiB to 256 MiB     | 512 KiB    |
/// | 256 MiB to 2 GiB     | 1 MiB      |
/// | 2 GiB and above      | 2 MiB      |
[[nodiscard]] constexpr std::uint32_t chooseBlockSize(std::uint64_t fileSize) noexcept {
    constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
    if (fileSize < 8 * kMiB) {
        return 64 * 1024;
    }
    if (fileSize < 256 * kMiB) {
        return 512 * 1024;
    }
    if (fileSize < 2048 * kMiB) {
        return 1024 * 1024;
    }
    return 2 * 1024 * 1024;
}

/// Number of blocks of a file: ceil(fileSize / blockSize). An empty file has no block.
[[nodiscard]] constexpr std::uint64_t blockCountFor(std::uint64_t fileSize,
                                                    std::uint32_t blockSize) noexcept {
    return blockSize == 0 ? 0 : (fileSize + blockSize - 1) / blockSize;
}

// ---------------------------------------------------------------------------------------------------
// Manifest
// ---------------------------------------------------------------------------------------------------

enum class EntryType : std::uint8_t {
    File,
    Directory, ///< Listed only for empty folders; the others exist through the files they hold.
};

/// One file or empty folder of a transfer.
struct ManifestEntry {
    EntryType type{EntryType::File};

    /// Path relative to the destination directory. UTF-8, components separated by '/', never
    /// absolute and never holding "." or ".." (see isSafeRelativePath).
    std::string path;

    /// Size in bytes. 0 for a directory.
    std::uint64_t size{0};

    /// Last modification time in seconds since the Unix epoch, 0 when unknown. The receiver
    /// restores it on the finished file.
    std::int64_t modifiedTime{0};

    /// Size of the blocks of this file. The last block may be shorter.
    std::uint32_t blockSize{0};

    /// Blocks of the transfer are numbered globally: this file owns the indices
    /// [firstBlock, firstBlock + blockCount).
    std::uint64_t firstBlock{0};
    std::uint64_t blockCount{0};

    /// Hash of the whole content of the file. Checked once more on the finished file.
    Hash256 contentHash{};
};

/// Where a block lives.
struct BlockLocation {
    std::size_t entryIndex{0}; ///< Index into Manifest::entries.
    std::uint64_t offset{0};   ///< Byte offset inside that file.
    std::uint32_t size{0};     ///< Size of the block in bytes.
};

/// Everything a transfer holds.
struct Manifest {
    /// Display name of the transfer, as shown in the offer.
    std::string name;

    /// True when the transfer holds a folder or several sources.
    bool isDirectory{false};

    /// IHasher::algorithm() of the hasher every digest below was computed with.
    std::string hashAlgorithm;

    /// Files and empty folders, sorted by path.
    std::vector<ManifestEntry> entries;

    /// Digest of every block, indexed by global block number.
    std::vector<Hash256> blockHashes;

    std::uint64_t fileCount{0};
    std::uint64_t totalBytes{0};

    [[nodiscard]] std::uint64_t blockCount() const noexcept { return blockHashes.size(); }
};

/// Finds the file, offset and size of a block. @pre blockIndex < manifest.blockCount()
[[nodiscard]] BlockLocation locateBlock(const Manifest &manifest, std::uint64_t blockIndex) noexcept;

/// True when `path` is acceptable as ManifestEntry::path: not empty, at most 4096 bytes, relative,
/// '/' separated, without empty, "." or ".." components, without backslash, control character or
/// NUL, and without a drive or stream designator (':') in its first component.
///
/// A receiver refuses a manifest holding any path that fails this test, so a hostile sender cannot
/// write outside the destination directory.
[[nodiscard]] bool isSafeRelativePath(std::string_view path) noexcept;

} // namespace cypsend
