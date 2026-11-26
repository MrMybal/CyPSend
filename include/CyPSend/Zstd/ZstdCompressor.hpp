#pragma once

/// @file ZstdCompressor.hpp
/// CyPSend::Zstd: the ICompressor of CyPSend, backed by Zstandard. The zstd headers stay private
/// to the library.

#include <CyPSend/ICompressor.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace cypsend {

/// Tunables of a ZstdCompressor.
struct ZstdOptions {
    /// Zstandard level used for each effort. Negative levels are the "fast" levels of zstd.
    int fastLevel{-1};
    int balancedLevel{3};
    int highLevel{9};

    /// A block travels compressed only when compression removes at least this fraction of it.
    /// Below, compress() returns false and the block is sent raw: data that is already compressed
    /// (archives, video, images) is not worth the receiver's decompression time.
    double minimumGain{0.05};

    /// Before compressing a block of at least 64 KiB, a 4 KiB sample taken from its middle is
    /// compressed at the fast level. If that sample does not even gain half of `minimumGain`, the
    /// block is declared incompressible without compressing the rest. Disable for data whose
    /// compressibility varies a lot inside one block.
    bool probeBeforeCompressing{true};
};

/// Zstandard block compression. name() returns "zstd".
///
/// Thread-safe: compression and decompression contexts are pooled and reused, one per concurrent
/// caller.
class ZstdCompressor final : public ICompressor {
public:
    explicit ZstdCompressor(ZstdOptions options = {});
    ~ZstdCompressor() override;

    [[nodiscard]] std::string_view name() const noexcept override;

    [[nodiscard]] bool compress(std::span<const std::uint8_t> input, std::vector<std::uint8_t> &output,
                                CompressionEffort effort) override;

    [[nodiscard]] bool decompress(std::span<const std::uint8_t> input, std::size_t rawSize,
                                  std::vector<std::uint8_t> &output) override;

    /// Version of the underlying zstd library, for example "1.5.7".
    [[nodiscard]] static std::string_view libraryVersion() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// The compressor to put in TransferConfig::compressor.
[[nodiscard]] std::shared_ptr<ICompressor> makeZstdCompressor(ZstdOptions options = {});

} // namespace cypsend
