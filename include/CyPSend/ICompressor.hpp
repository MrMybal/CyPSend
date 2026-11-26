#pragma once

/// @file ICompressor.hpp
/// Optional per-block compression. Core only knows this interface; CyPSend::Zstd provides the
/// Zstandard implementation.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace cypsend {

/// How much CPU a compressor may spend. The engine picks it from the link: a fast LAN gets Fast, a
/// capped relay gets High, because there every saved byte counts more than a CPU cycle.
enum class CompressionEffort : std::uint8_t {
    Fast,
    Balanced,
    High,
};

/// A block compressor.
///
/// Thread-safety: one instance is shared by every session of a TransferManager, so compress() and
/// decompress() must be callable concurrently from several threads.
class ICompressor {
public:
    virtual ~ICompressor() = default;

    ICompressor(const ICompressor &) = delete;
    ICompressor &operator=(const ICompressor &) = delete;

    /// Stable, lower-case name of the format, for example "zstd". The two sides negotiate on it:
    /// blocks are compressed only when both ends have a compressor of the same name.
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;

    /// Compresses one block into `output` (previous content is discarded).
    ///
    /// @return true when `output` holds the compressed block and using it is worthwhile;
    ///         false when the block should travel raw: the data is already compressed, the gain is
    ///         too small (below 5 % for CyPSend::Zstd) or compression failed. `output` is then
    ///         unspecified.
    [[nodiscard]] virtual bool compress(std::span<const std::uint8_t> input,
                                        std::vector<std::uint8_t> &output, CompressionEffort effort) = 0;

    /// Decompresses one block that must expand to exactly `rawSize` bytes.
    ///
    /// The input comes from the network and is untrusted: an implementation must never write more
    /// than `rawSize` bytes, whatever the input claims.
    ///
    /// @return true when `output` holds exactly `rawSize` bytes; false on malformed input or on a
    ///         size mismatch.
    [[nodiscard]] virtual bool decompress(std::span<const std::uint8_t> input, std::size_t rawSize,
                                          std::vector<std::uint8_t> &output) = 0;

protected:
    ICompressor() = default;
};

} // namespace cypsend
