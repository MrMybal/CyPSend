#pragma once

/// @file Bitfield.hpp
/// One bit per block: which blocks of a transfer the receiver already holds. The same layout is
/// used in memory, on the wire (the resume message) and on disk (the .cypsend.state files).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace cypsend {

/// A fixed-size set of bits with a constant-time population count.
///
/// Layout: bit `i` lives in byte `i / 8` at mask `1 << (i % 8)`. The unused bits of the last byte
/// are always zero, so two bitfields of the same size are equal exactly when their bytes are.
///
/// Not thread-safe: a Bitfield is a plain value, guard shared instances yourself.
class Bitfield {
public:
    Bitfield() = default;

    /// `bitCount` bits, all clear.
    explicit Bitfield(std::size_t bitCount);

    /// Rebuilds a bitfield from its byte form. Returns nullopt when `bytes` does not hold exactly
    /// (bitCount + 7) / 8 bytes or when a padding bit of the last byte is set.
    [[nodiscard]] static std::optional<Bitfield> fromBytes(std::span<const std::uint8_t> bytes,
                                                           std::size_t bitCount);

    /// Number of bits.
    [[nodiscard]] std::size_t size() const noexcept { return bitCount_; }

    /// Number of set bits.
    [[nodiscard]] std::size_t count() const noexcept { return setCount_; }

    [[nodiscard]] bool all() const noexcept { return setCount_ == bitCount_; }
    [[nodiscard]] bool none() const noexcept { return setCount_ == 0; }

    /// @pre index < size()
    [[nodiscard]] bool test(std::size_t index) const noexcept {
        return (bytes_[index >> 3] & static_cast<std::uint8_t>(1U << (index & 7U))) != 0;
    }

    /// Sets or clears one bit. @pre index < size()
    void set(std::size_t index, bool value = true) noexcept;

    void setAll() noexcept;
    void clearAll() noexcept;

    /// Index of the first clear bit at or after `from`, or size() when there is none.
    [[nodiscard]] std::size_t firstClear(std::size_t from = 0) const noexcept;

    /// The byte form, (size() + 7) / 8 bytes.
    [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept { return bytes_; }

    [[nodiscard]] friend bool operator==(const Bitfield &a, const Bitfield &b) noexcept {
        return a.bitCount_ == b.bitCount_ && a.bytes_ == b.bytes_;
    }

private:
    std::vector<std::uint8_t> bytes_;
    std::size_t bitCount_{0};
    std::size_t setCount_{0};
};

} // namespace cypsend
