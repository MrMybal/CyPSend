#pragma once

/// @file Blake3Hasher.hpp
/// CyPSend::Blake3: the IHasher of CyPSend, backed by the official C implementation of BLAKE3.
/// The BLAKE3 headers stay private to the library.

#include <CyPSend/IHasher.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace cypsend {

/// BLAKE3 with its default 256-bit output. algorithm() returns "blake3".
///
/// The implementation picks the widest instruction set of the running CPU (SSE2, SSE4.1, AVX2,
/// AVX-512, NEON) when the library was built with them, and falls back to portable C otherwise.
class Blake3Hasher final : public IHasher {
public:
    Blake3Hasher();
    ~Blake3Hasher() override;

    [[nodiscard]] std::string_view algorithm() const noexcept override;
    void reset() override;
    void update(std::span<const std::uint8_t> data) override;
    [[nodiscard]] Hash256 finalize() override;

    /// Version of the underlying BLAKE3 library, for example "1.8.7".
    [[nodiscard]] static std::string_view libraryVersion() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// The factory to put in TransferConfig::hasherFactory.
[[nodiscard]] HasherFactory makeBlake3HasherFactory();

/// BLAKE3 digest of one buffer.
[[nodiscard]] Hash256 blake3(std::span<const std::uint8_t> data);

} // namespace cypsend
