#include "Messages.hpp"

#include "Wire.hpp"

#include <algorithm>

namespace cypsend::proto {

namespace {

using wire::ByteReader;
using wire::ByteWriter;

/// Starts a frame: the type, then a length placeholder that finishFrame() fills in.
[[nodiscard]] std::vector<std::uint8_t> beginFrame(FrameType type, std::size_t payloadReserve = 0) {
    std::vector<std::uint8_t> frame;
    frame.reserve(kFrameHeaderSize + payloadReserve);
    frame.push_back(static_cast<std::uint8_t>(type));
    frame.insert(frame.end(), 4, std::uint8_t{0});
    return frame;
}

[[nodiscard]] bool isKnownError(std::uint8_t code) noexcept {
    return code <= static_cast<std::uint8_t>(TransferError::InternalError);
}

} // namespace

void finishFrame(std::vector<std::uint8_t> &frame) noexcept {
    const std::size_t length = frame.size() - kFrameHeaderSize;
    frame[1] = static_cast<std::uint8_t>(length & 0xFF);
    frame[2] = static_cast<std::uint8_t>((length >> 8) & 0xFF);
    frame[3] = static_cast<std::uint8_t>((length >> 16) & 0xFF);
    frame[4] = static_cast<std::uint8_t>((length >> 24) & 0xFF);
}

// --- Hello -----------------------------------------------------------------------------------------

std::vector<std::uint8_t> encodeHello(const HelloMsg &message) {
    auto frame = beginFrame(FrameType::Hello, 32);
    ByteWriter writer(frame);
    writer.u32(kHelloMagic);
    writer.u16(message.versionMajor);
    writer.u16(message.versionMinor);
    writer.u8(static_cast<std::uint8_t>(message.role));
    writer.array(message.transferId.bytes);
    finishFrame(frame);
    return frame;
}

std::optional<HelloMsg> decodeHello(std::span<const std::uint8_t> payload) {
    ByteReader reader(payload);
    HelloMsg message;
    if (reader.u32() != kHelloMagic) {
        return std::nullopt;
    }
    message.versionMajor = reader.u16();
    message.versionMinor = reader.u16();
    const std::uint8_t role = reader.u8();
    reader.array(message.transferId.bytes);
    // A newer minor version may append fields: what follows is ignored on purpose.
    if (!reader.ok()) {
        return std::nullopt;
    }
    if (role != static_cast<std::uint8_t>(StreamRole::Control) &&
        role != static_cast<std::uint8_t>(StreamRole::Data)) {
        return std::nullopt;
    }
    message.role = static_cast<StreamRole>(role);
    return message;
}

// --- Offer -----------------------------------------------------------------------------------------

std::vector<std::uint8_t> encodeOffer(const OfferMsg &message) {
    auto frame = beginFrame(FrameType::Offer, 256);
    ByteWriter writer(frame);
    writer.string(message.name);
    writer.boolean(message.isDirectory);
    writer.u64(message.fileCount);
    writer.u64(message.totalBytes);
    writer.u64(message.blockCount);
    writer.bytes(message.senderFingerprint.bytes());
    writer.string(message.senderName);
    writer.string(message.hashAlgorithm);
    writer.array(message.manifestHash);
    writer.u64(message.manifestBytes);
    writer.u8(static_cast<std::uint8_t>(std::min(message.compressors.size(), kMaxCompressors)));
    for (std::size_t i = 0; i < message.compressors.size() && i < kMaxCompressors; ++i) {
        writer.string(message.compressors[i]);
    }
    finishFrame(frame);
    return frame;
}

std::optional<OfferMsg> decodeOffer(std::span<const std::uint8_t> payload) {
    ByteReader reader(payload);
    OfferMsg message;
    message.name = reader.string(kMaxNameLength);
    message.isDirectory = reader.boolean();
    message.fileCount = reader.u64();
    message.totalBytes = reader.u64();
    message.blockCount = reader.u64();
    const auto fingerprint = cytransport::PeerId::fromBytes(reader.bytes(cytransport::PeerId::kSize));
    message.senderName = reader.string(kMaxNameLength);
    message.hashAlgorithm = reader.string(64);
    reader.array(message.manifestHash);
    message.manifestBytes = reader.u64();
    const std::uint8_t compressorCount = reader.u8();
    if (compressorCount > kMaxCompressors) {
        return std::nullopt;
    }
    for (std::uint8_t i = 0; i < compressorCount; ++i) {
        message.compressors.push_back(reader.string(64));
    }
    if (!reader.finished() || !fingerprint) {
        return std::nullopt;
    }
    message.senderFingerprint = *fingerprint;
    return message;
}

// --- OfferReply ------------------------------------------------------------------------------------

std::vector<std::uint8_t> encodeOfferReply(const OfferReplyMsg &message) {
    auto frame = beginFrame(FrameType::OfferReply, 64);
    ByteWriter writer(frame);
    writer.boolean(message.accepted);
    writer.u8(static_cast<std::uint8_t>(message.reason));
    writer.string(std::string_view(message.message).substr(0, kMaxMessageLength));
    writer.string(message.compressor);
    finishFrame(frame);
    return frame;
}

std::optional<OfferReplyMsg> decodeOfferReply(std::span<const std::uint8_t> payload) {
    ByteReader reader(payload);
    OfferReplyMsg message;
    message.accepted = reader.boolean();
    const std::uint8_t reason = reader.u8();
    message.message = reader.string(kMaxMessageLength);
    message.compressor = reader.string(64);
    if (!reader.finished()) {
        return std::nullopt;
    }
    // An error code this build does not know still means "declined".
    message.reason = isKnownError(reason) ? static_cast<TransferError>(reason) : TransferError::RemoteError;
    return message;
}

// --- ManifestPart ----------------------------------------------------------------------------------

std::vector<std::uint8_t> encodeManifestPart(std::span<const std::uint8_t> data, bool last) {
    auto frame = beginFrame(FrameType::ManifestPart, 1 + data.size());
    ByteWriter writer(frame);
    writer.boolean(last);
    writer.bytes(data);
    finishFrame(frame);
    return frame;
}

std::optional<ManifestPartMsg> decodeManifestPart(std::span<const std::uint8_t> payload) {
    ByteReader reader(payload);
    ManifestPartMsg message;
    message.last = reader.boolean();
    message.data = reader.rest();
    if (!reader.ok()) {
        return std::nullopt;
    }
    return message;
}

// --- ResumeBitfield --------------------------------------------------------------------------------

std::vector<std::uint8_t> encodeResumeBitfield(std::uint64_t blockCount, std::span<const std::uint8_t> bits) {
    auto frame = beginFrame(FrameType::ResumeBitfield, 8 + bits.size());
    ByteWriter writer(frame);
    writer.u64(blockCount);
    writer.bytes(bits);
    finishFrame(frame);
    return frame;
}

std::optional<ResumeBitfieldMsg> decodeResumeBitfield(std::span<const std::uint8_t> payload) {
    ByteReader reader(payload);
    ResumeBitfieldMsg message;
    message.blockCount = reader.u64();
    message.bits = reader.rest();
    if (!reader.ok()) {
        return std::nullopt;
    }
    if (message.bits.size() != (message.blockCount + 7) / 8) {
        return std::nullopt;
    }
    return message;
}

// --- Block -----------------------------------------------------------------------------------------

std::vector<std::uint8_t> beginBlockFrame(std::uint64_t index, std::uint8_t flags, std::uint32_t rawSize,
                                          std::size_t payloadReserve) {
    auto frame = beginFrame(FrameType::Block, kBlockHeaderSize + payloadReserve);
    ByteWriter writer(frame);
    writer.u64(index);
    writer.u8(flags);
    writer.u32(rawSize);
    return frame;
}

std::optional<BlockMsg> decodeBlock(std::span<const std::uint8_t> payload) {
    ByteReader reader(payload);
    BlockMsg message;
    message.index = reader.u64();
    message.flags = reader.u8();
    message.rawSize = reader.u32();
    message.data = reader.rest();
    if (!reader.ok()) {
        return std::nullopt;
    }
    const bool compressed = (message.flags & kBlockFlagCompressed) != 0;
    if ((message.flags & ~kBlockFlagCompressed) != 0) {
        return std::nullopt;
    }
    // A raw block has exactly its size; a compressed one is only sent when it is smaller.
    if (compressed ? message.data.size() >= message.rawSize : message.data.size() != message.rawSize) {
        return std::nullopt;
    }
    return message;
}

// --- Small messages --------------------------------------------------------------------------------

namespace {

[[nodiscard]] std::vector<std::uint8_t> encodeU64(FrameType type, std::uint64_t value) {
    auto frame = beginFrame(type, 8);
    ByteWriter writer(frame);
    writer.u64(value);
    finishFrame(frame);
    return frame;
}

[[nodiscard]] std::optional<std::uint64_t> decodeU64(std::span<const std::uint8_t> payload) {
    ByteReader reader(payload);
    const std::uint64_t value = reader.u64();
    if (!reader.finished()) {
        return std::nullopt;
    }
    return value;
}

} // namespace

std::vector<std::uint8_t> encodeBlockNack(std::uint64_t index) {
    return encodeU64(FrameType::BlockNack, index);
}
std::optional<std::uint64_t> decodeBlockNack(std::span<const std::uint8_t> payload) {
    return decodeU64(payload);
}

std::vector<std::uint8_t> encodeRateLimit(std::uint64_t bytesPerSec) {
    return encodeU64(FrameType::RateLimit, bytesPerSec);
}
std::optional<std::uint64_t> decodeRateLimit(std::span<const std::uint8_t> payload) {
    return decodeU64(payload);
}

std::vector<std::uint8_t> encodeEmpty(FrameType type) {
    auto frame = beginFrame(type);
    finishFrame(frame);
    return frame;
}

std::vector<std::uint8_t> encodeAbort(const AbortMsg &message) {
    auto frame = beginFrame(FrameType::Abort, 16 + message.message.size());
    ByteWriter writer(frame);
    writer.u8(static_cast<std::uint8_t>(message.code));
    writer.string(std::string_view(message.message).substr(0, kMaxMessageLength));
    finishFrame(frame);
    return frame;
}

std::optional<AbortMsg> decodeAbort(std::span<const std::uint8_t> payload) {
    ByteReader reader(payload);
    AbortMsg message;
    const std::uint8_t code = reader.u8();
    message.message = reader.string(kMaxMessageLength);
    if (!reader.finished()) {
        return std::nullopt;
    }
    message.code = isKnownError(code) ? static_cast<TransferError>(code) : TransferError::RemoteError;
    return message;
}

} // namespace cypsend::proto
