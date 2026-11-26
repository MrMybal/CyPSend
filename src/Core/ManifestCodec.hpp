#pragma once

/// @file ManifestCodec.hpp
/// Binary form of a Manifest, as sent in the ManifestPart frames. The hash of these bytes is the
/// manifest hash announced in the offer: it identifies the content of a transfer.
///
///     u32  magic "CYPM"            u16  format version (1)
///     str  name                    u8   isDirectory
///     str  hashAlgorithm           u64  entry count
///     per entry:  u8 type, str path, u64 size, i64 modifiedTime, u32 blockSize, 32 bytes contentHash
///     u64  block hash count        32 bytes per block hash
///
/// Integers are little-endian; a string is a u32 length followed by UTF-8 bytes. Block ranges
/// (firstBlock, blockCount) are not stored: they follow from the sizes, so they cannot disagree.

#include <CyPSend/Manifest.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace cypsend {

[[nodiscard]] std::vector<std::uint8_t> serializeManifest(const Manifest &manifest);

/// Parses and validates a manifest received from a peer. Returns nullopt unless every rule holds:
/// known format version, safe and strictly ascending paths, block sizes within
/// [kMinBlockSize, kMaxBlockSize], directories of size zero, as many block hashes as the file sizes
/// call for, no trailing bytes.
[[nodiscard]] std::optional<Manifest> parseManifest(std::span<const std::uint8_t> bytes);

/// Recomputes firstBlock and blockCount of every entry, and the totals, from sizes and block sizes.
/// Returns false when the totals overflow.
[[nodiscard]] bool assignBlockRanges(Manifest &manifest) noexcept;

} // namespace cypsend
