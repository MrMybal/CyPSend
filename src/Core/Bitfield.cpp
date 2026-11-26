#include <CyPSend/Bitfield.hpp>

#include <algorithm>
#include <bit>

namespace cypsend {

namespace {

/// Mask of the bits of the last byte that belong to the bitfield.
[[nodiscard]] std::uint8_t lastByteMask(std::size_t bitCount) noexcept {
    const std::size_t used = bitCount & 7U;
    return used == 0 ? std::uint8_t{0xFF} : static_cast<std::uint8_t>((1U << used) - 1U);
}

} // namespace

Bitfield::Bitfield(std::size_t bitCount) : bytes_((bitCount + 7) / 8, std::uint8_t{0}), bitCount_(bitCount) {}

std::optional<Bitfield> Bitfield::fromBytes(std::span<const std::uint8_t> bytes, std::size_t bitCount) {
    if (bytes.size() != (bitCount + 7) / 8) {
        return std::nullopt;
    }
    if (!bytes.empty() && (bytes.back() & static_cast<std::uint8_t>(~lastByteMask(bitCount))) != 0) {
        return std::nullopt;
    }
    Bitfield field;
    field.bytes_.assign(bytes.begin(), bytes.end());
    field.bitCount_ = bitCount;
    std::size_t population = 0;
    for (const std::uint8_t byte : field.bytes_) {
        population += static_cast<std::size_t>(std::popcount(static_cast<unsigned>(byte)));
    }
    field.setCount_ = population;
    return field;
}

void Bitfield::set(std::size_t index, bool value) noexcept {
    std::uint8_t &byte = bytes_[index >> 3];
    const auto mask = static_cast<std::uint8_t>(1U << (index & 7U));
    const bool current = (byte & mask) != 0;
    if (current == value) {
        return;
    }
    if (value) {
        byte = static_cast<std::uint8_t>(byte | mask);
        ++setCount_;
    } else {
        byte = static_cast<std::uint8_t>(byte & static_cast<std::uint8_t>(~mask));
        --setCount_;
    }
}

void Bitfield::setAll() noexcept {
    std::fill(bytes_.begin(), bytes_.end(), std::uint8_t{0xFF});
    if (!bytes_.empty()) {
        bytes_.back() = lastByteMask(bitCount_);
    }
    setCount_ = bitCount_;
}

void Bitfield::clearAll() noexcept {
    std::fill(bytes_.begin(), bytes_.end(), std::uint8_t{0});
    setCount_ = 0;
}

std::size_t Bitfield::firstClear(std::size_t from) const noexcept {
    if (from >= bitCount_ || setCount_ == bitCount_) {
        return bitCount_;
    }
    std::size_t index = from;
    // Finish the byte `from` falls in, bit by bit.
    while (index < bitCount_ && (index & 7U) != 0) {
        if (!test(index)) {
            return index;
        }
        ++index;
    }
    // Then skip whole bytes that are full.
    while (index + 8 <= bitCount_ && bytes_[index >> 3] == 0xFF) {
        index += 8;
    }
    while (index < bitCount_) {
        if (!test(index)) {
            return index;
        }
        ++index;
    }
    return bitCount_;
}

} // namespace cypsend
