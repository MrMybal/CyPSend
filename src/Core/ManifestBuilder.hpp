#pragma once

/// @file ManifestBuilder.hpp
/// Sender side: turns a list of files and folders into a Manifest. The sources are scanned, cut
/// into blocks of an adapted size, and read once to compute the hash of every block and of every
/// whole file.

#include <CyPSend/IHasher.hpp>
#include <CyPSend/Manifest.hpp>
#include <CyPSend/Types.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace cypsend {

struct BuiltManifest {
    Manifest manifest;
    /// Local path of every manifest entry, in the same order.
    std::vector<std::filesystem::path> localPaths;
};

struct ManifestBuildOptions {
    /// Display name of the transfer. Empty selects the single source's name, or "N items".
    std::string name;
    bool followSymlinks{false};
    /// Polled between blocks; returning true abandons the build.
    std::function<bool()> shouldStop;
    /// Called after each hashed block with the bytes hashed so far and the file being read.
    std::function<void(std::uint64_t bytesHashed, const std::string &currentPath)> onProgress;
    /// Called once the sources are scanned, before any hashing, with the sizes found.
    std::function<void(const Manifest &scanned)> onScanned;
};

struct ManifestBuildResult {
    bool stopped{false};
    TransferError error{TransferError::None};
    std::string message;

    [[nodiscard]] bool ok() const noexcept { return !stopped && error == TransferError::None; }
};

/// Builds the manifest of `sources`.
/// @param blockHasher,fileHasher Two independent hashers of the same algorithm: one digests each
///                               block, the other runs over each whole file.
[[nodiscard]] ManifestBuildResult buildManifest(const std::vector<std::filesystem::path> &sources,
                                                const ManifestBuildOptions &options, IHasher &blockHasher,
                                                IHasher &fileHasher, BuiltManifest &out);

/// Seconds since the Unix epoch of a file time, and back.
[[nodiscard]] std::int64_t toUnixSeconds(std::filesystem::file_time_type time) noexcept;
[[nodiscard]] std::filesystem::file_time_type fromUnixSeconds(std::int64_t seconds) noexcept;

} // namespace cypsend
