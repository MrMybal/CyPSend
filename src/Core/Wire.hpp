#pragma once

/// @file Wire.hpp
/// Primitive encoding of the "cypsend/1.0" protocol and of the files CyPSend writes: fixed-width
/// little-endian integers, length-prefixed strings and raw byte runs.
///
/// ByteReader never reads out of bounds and never throws: a read past the end returns zeroes and
/// latches a failure flag, so a decoder reads a whole message and checks ok() once at the end.

#include <CyPSend/Types.hpp>

#include <CyTransport/Types.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cypsend::wire {

class ByteWriter {
public:
    explicit ByteWriter(std::vector<std::uint8_t> &out) noexcept : out_(out) {}

    void u8(std::uint8_t value) { out_.push_back(value); }

    void u16(std::uint16_t value) {
        u8(static_cast<std::uint8_t>(value & 0xFF));
        u8(static_cast<std::uint8_t>(value >> 8));
    }

    void u32(std::uint32_t value) {
        for (int shift = 0; shift < 32; shift += 8) {
            u8(static_cast<std::uint8_t>((value >> shift) & 0xFF));
        }
    }

    void u64(std::uint64_t value) {
        for (int shift = 0; shift < 64; shift += 8) {
            u8(static_cast<std::uint8_t>((value >> shift) & 0xFF));
        }
    }

    void i64(std::int64_t value) { u64(static_cast<std::uint64_t>(value)); }

    void boolean(bool value) { u8(value ? 1 : 0); }

    void bytes(std::span<const std::uint8_t> data) { out_.insert(out_.end(), data.begin(), data.end()); }

    /// A 32-bit length followed by the bytes.
    void blob(std::span<const std::uint8_t> data) {
        u32(static_cast<std::uint32_t>(data.size()));
        bytes(data);
    }

    /// A 32-bit length followed by the UTF-8 bytes, without terminator.
    void string(std::string_view text) {
        u32(static_cast<std::uint32_t>(text.size()));
        out_.insert(out_.end(), text.begin(), text.end());
    }

    template <std::size_t N>
    void array(const std::array<std::uint8_t, N> &value) {
        out_.insert(out_.end(), value.begin(), value.end());
    }

private:
    std::vector<std::uint8_t> &out_;
};

class ByteReader {
public:
    explicit ByteReader(std::span<const std::uint8_t> data) noexcept : data_(data) {}

    /// False once any read went past the end or a length exceeded its limit.
    [[nodiscard]] bool ok() const noexcept { return ok_; }
    [[nodiscard]] std::size_t remaining() const noexcept { return data_.size() - position_; }
    [[nodiscard]] bool atEnd() const noexcept { return position_ == data_.size(); }

    /// True when every read succeeded and the whole input was consumed: the test a decoder ends on.
    [[nodiscard]] bool finished() const noexcept { return ok_ && atEnd(); }

    void fail() noexcept { ok_ = false; }

    [[nodiscard]] std::uint8_t u8() noexcept {
        if (!require(1)) {
            return 0;
        }
        return data_[position_++];
    }

    [[nodiscard]] std::uint16_t u16() noexcept { return static_cast<std::uint16_t>(integer(2)); }
    [[nodiscard]] std::uint32_t u32() noexcept { return static_cast<std::uint32_t>(integer(4)); }
    [[nodiscard]] std::uint64_t u64() noexcept { return integer(8); }
    [[nodiscard]] std::int64_t i64() noexcept { return static_cast<std::int64_t>(integer(8)); }

    /// Any value other than 0 or 1 is a decoding failure, so that a message has one encoding.
    [[nodiscard]] bool boolean() noexcept {
        const std::uint8_t value = u8();
        if (value > 1) {
            ok_ = false;
        }
        return value == 1;
    }

    /// The next `count` bytes, or an empty span on failure. The view aliases the input.
    [[nodiscard]] std::span<const std::uint8_t> bytes(std::size_t count) noexcept {
        if (!require(count)) {
            return {};
        }
        const auto view = data_.subspan(position_, count);
        position_ += count;
        return view;
    }

    /// Everything that is left.
    [[nodiscard]] std::span<const std::uint8_t> rest() noexcept { return bytes(remaining()); }

    [[nodiscard]] std::span<const std::uint8_t> blob(std::size_t maxLength) noexcept {
        const std::uint32_t length = u32();
        if (length > maxLength) {
            ok_ = false;
            return {};
        }
        return bytes(length);
    }

    [[nodiscard]] std::string string(std::size_t maxLength) {
        const auto view = blob(maxLength);
        return std::string(reinterpret_cast<const char *>(view.data()), view.size());
    }

    template <std::size_t N>
    void array(std::array<std::uint8_t, N> &out) noexcept {
        const auto view = bytes(N);
        if (view.size() == N) {
            std::memcpy(out.data(), view.data(), N);
        }
    }

private:
    [[nodiscard]] bool require(std::size_t count) noexcept {
        if (!ok_ || count > remaining()) {
            ok_ = false;
            return false;
        }
        return true;
    }

    [[nodiscard]] std::uint64_t integer(std::size_t width) noexcept {
        if (!require(width)) {
            return 0;
        }
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < width; ++i) {
            value |= static_cast<std::uint64_t>(data_[position_ + i]) << (8 * i);
        }
        position_ += width;
        return value;
    }

    std::span<const std::uint8_t> data_;
    std::size_t position_{0};
    bool ok_{true};
};

} // namespace cypsend::wire
