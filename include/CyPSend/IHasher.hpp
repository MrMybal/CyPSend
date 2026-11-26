#pragma once

/// @file IHasher.hpp
/// The hash function CyPSend verifies blocks and files with. Core only knows this interface;
/// CyPSend::Blake3 provides the BLAKE3 implementation.

#include <CyPSend/Types.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string_view>

namespace cypsend {

/// An incremental 256-bit hash.
///
/// One instance hashes one message at a time and is used by one thread at a time. A session creates
/// its own instances through the HasherFactory, so implementations need no internal locking.
class IHasher {
public:
    virtual ~IHasher() = default;

    IHasher(const IHasher &) = delete;
    IHasher &operator=(const IHasher &) = delete;

    /// Stable, lower-case name of the algorithm, for example "blake3". Both ends of a transfer
    /// must report the same name: it is part of the offer, and a mismatch refuses the transfer.
    [[nodiscard]] virtual std::string_view algorithm() const noexcept = 0;

    /// Starts a new message, discarding any input fed so far.
    virtual void reset() = 0;

    /// Feeds more input. May be called any number of times, also with an empty span.
    virtual void update(std::span<const std::uint8_t> data) = 0;

    /// Digest of everything fed since the last reset(). Does not reset the hasher.
    [[nodiscard]] virtual Hash256 finalize() = 0;

protected:
    IHasher() = default;
};

/// Creates hashers. Must be callable from any thread, concurrently.
using HasherFactory = std::function<std::unique_ptr<IHasher>()>;

/// Digest of one buffer: reset(), update(), finalize().
[[nodiscard]] inline Hash256 hashBytes(IHasher &hasher, std::span<const std::uint8_t> data) {
    hasher.reset();
    hasher.update(data);
    return hasher.finalize();
}

} // namespace cypsend
