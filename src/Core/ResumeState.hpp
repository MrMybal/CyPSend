#pragma once

/// @file ResumeState.hpp
/// The ".cypsend.state" file that sits next to a ".cypsend.part" file: which blocks of that file
/// are already written. It is what makes an interrupted transfer resumable.
///
///     8 bytes  magic "CYPSTATE"         u32  format version (1)
///     32 bytes content hash of the file the part belongs to
///     u64      file size                u32  block size          u64  block count
///     bitfield (block count + 7) / 8 bytes, one bit per block of this file
///     u64      FNV-1a checksum of everything above
///
/// The content hash ties the state to one exact content: if the source changed since, the hash in
/// the new manifest differs and the stale part is discarded instead of being mixed with new data.

#include <CyPSend/Bitfield.hpp>
#include <CyPSend/Types.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>

namespace cypsend {

struct ResumeState {
    Hash256 contentHash{};
    std::uint64_t fileSize{0};
    std::uint32_t blockSize{0};
    /// One bit per block of the file, indexed from the first block of the file.
    Bitfield blocks;
};

/// Writes the state atomically: to a temporary file first, then renamed over the previous state,
/// so a crash leaves either the old state or the new one, never a torn file.
[[nodiscard]] bool saveResumeState(const std::filesystem::path &path, const ResumeState &state);

/// Reads a state file. Returns nullopt when it is missing, truncated, corrupt or of another version.
[[nodiscard]] std::optional<ResumeState> loadResumeState(const std::filesystem::path &path);

} // namespace cypsend
