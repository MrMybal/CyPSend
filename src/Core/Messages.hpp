#pragma once

/// @file Messages.hpp
/// The messages of the "cypsend/1.0" protocol and their binary form.
///
/// Framing. Every stream carries a sequence of frames:
///
///     +--------+----------------------+-----------------+
///     | type   | payload length       | payload         |
///     | 1 byte | 4 bytes, little end. | `length` bytes  |
///     +--------+----------------------+-----------------+
///
/// Streams. A transfer uses one control stream and N data streams, all opened by the sender with
/// the protocol id "cypsend/1.0". The first frame of every stream is a Hello that tells which
/// transfer the stream belongs to and what it carries.
///
/// Sequence (S = sender, R = receiver):
///
///     S -> R  control  Hello, Offer
///     R -> S  control  OfferReply                 accept or decline
///     S -> R  control  ManifestPart ...           the serialized manifest, in pieces
///     R -> S  control  ResumeBitfield             blocks the receiver already holds
///     S -> R  data     Hello, Block ...           only the missing blocks, spread over N streams
///     R -> S  control  BlockNack                  a block failed its hash: send it again
///     R -> S  control  Complete                   every file verified and in place
///
/// At any time, in either direction on the control stream: Pause, Resume, RateLimit, Abort.
///
/// Frames of an unknown type are skipped, which leaves room for minor protocol revisions.

#include <CyPSend/Types.hpp>

#include <CyTransport/Types.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace cypsend::proto {

inline constexpr std::size_t kFrameHeaderSize = 5;

/// Largest payload a frame may carry: the largest block plus its header, with room to spare.
inline constexpr std::size_t kMaxFramePayload = 4 * 1024 * 1024;

/// Size of the pieces a serialized manifest is sent in.
inline constexpr std::size_t kManifestPartSize = 256 * 1024;

inline constexpr std::uint32_t kHelloMagic = 0x53505943; // "CYPS" read as little-endian
inline constexpr std::size_t kMaxNameLength = 1024;
inline constexpr std::size_t kMaxMessageLength = 4096;
inline constexpr std::size_t kMaxCompressors = 16;

enum class FrameType : std::uint8_t {
    Hello = 1,
    Offer = 2,
    OfferReply = 3,
    ManifestPart = 4,
    ResumeBitfield = 5,
    Block = 6,
    BlockNack = 7,
    Pause = 8,
    Resume = 9,
    RateLimit = 10,
    Complete = 11,
    Abort = 12,
};

enum class StreamRole : std::uint8_t {
    Control = 1,
    Data = 2,
};

/// A decoded frame: its type and its payload.
struct Frame {
    FrameType type{};
    std::vector<std::uint8_t> payload;
};

// ---------------------------------------------------------------------------------------------------
// Messages
// ---------------------------------------------------------------------------------------------------

struct HelloMsg {
    std::uint16_t versionMajor{kProtocolVersionMajor};
    std::uint16_t versionMinor{kProtocolVersionMinor};
    StreamRole role{StreamRole::Control};
    TransferId transferId;
};

struct OfferMsg {
    std::string name;
    bool isDirectory{false};
    std::uint64_t fileCount{0};
    std::uint64_t totalBytes{0};
    std::uint64_t blockCount{0};
    cytransport::PeerId senderFingerprint;
    std::string senderName;
    std::string hashAlgorithm;
    Hash256 manifestHash{};
    std::uint64_t manifestBytes{0};
    /// Names of the compressors the sender can use, preferred first.
    std::vector<std::string> compressors;
};

struct OfferReplyMsg {
    bool accepted{false};
    /// Why the offer was declined (TransferError::Rejected for a plain refusal).
    TransferError reason{TransferError::None};
    std::string message;
    /// The compressor the receiver picked among the offered ones, or empty for none.
    std::string compressor;
};

struct ManifestPartMsg {
    bool last{false};
    std::span<const std::uint8_t> data;
};

struct ResumeBitfieldMsg {
    std::uint64_t blockCount{0};
    std::span<const std::uint8_t> bits;
};

inline constexpr std::uint8_t kBlockFlagCompressed = 0x01;
inline constexpr std::size_t kBlockHeaderSize = 13;

struct BlockMsg {
    std::uint64_t index{0};
    std::uint8_t flags{0};
    std::uint32_t rawSize{0};
    /// `rawSize` bytes, or fewer when kBlockFlagCompressed is set.
    std::span<const std::uint8_t> data;
};

struct AbortMsg {
    TransferError code{TransferError::InternalError};
    std::string message;
};

// ---------------------------------------------------------------------------------------------------
// Encoding. Each function returns one complete frame, header included.
// ---------------------------------------------------------------------------------------------------

[[nodiscard]] std::vector<std::uint8_t> encodeHello(const HelloMsg &message);
[[nodiscard]] std::vector<std::uint8_t> encodeOffer(const OfferMsg &message);
[[nodiscard]] std::vector<std::uint8_t> encodeOfferReply(const OfferReplyMsg &message);
[[nodiscard]] std::vector<std::uint8_t> encodeManifestPart(std::span<const std::uint8_t> data, bool last);
[[nodiscard]] std::vector<std::uint8_t> encodeResumeBitfield(std::uint64_t blockCount,
                                                             std::span<const std::uint8_t> bits);
[[nodiscard]] std::vector<std::uint8_t> encodeBlockNack(std::uint64_t index);
[[nodiscard]] std::vector<std::uint8_t> encodeRateLimit(std::uint64_t bytesPerSec);
[[nodiscard]] std::vector<std::uint8_t> encodeAbort(const AbortMsg &message);
/// Pause, Resume and Complete carry no payload.
[[nodiscard]] std::vector<std::uint8_t> encodeEmpty(FrameType type);

/// Starts a Block frame: the frame header and the block header, with `payloadReserve` bytes of
/// capacity for the data. The caller appends the data, then calls finishFrame().
[[nodiscard]] std::vector<std::uint8_t> beginBlockFrame(std::uint64_t index, std::uint8_t flags,
                                                        std::uint32_t rawSize, std::size_t payloadReserve);

/// Writes the final payload length into the header of a frame built in place.
void finishFrame(std::vector<std::uint8_t> &frame) noexcept;

// ---------------------------------------------------------------------------------------------------
// Decoding. Each function takes the payload of a frame and returns nullopt when it is malformed:
// truncated, with trailing bytes, or holding a value out of range. Spans alias the payload.
// ---------------------------------------------------------------------------------------------------

[[nodiscard]] std::optional<HelloMsg> decodeHello(std::span<const std::uint8_t> payload);
[[nodiscard]] std::optional<OfferMsg> decodeOffer(std::span<const std::uint8_t> payload);
[[nodiscard]] std::optional<OfferReplyMsg> decodeOfferReply(std::span<const std::uint8_t> payload);
[[nodiscard]] std::optional<ManifestPartMsg> decodeManifestPart(std::span<const std::uint8_t> payload);
[[nodiscard]] std::optional<ResumeBitfieldMsg> decodeResumeBitfield(std::span<const std::uint8_t> payload);
[[nodiscard]] std::optional<BlockMsg> decodeBlock(std::span<const std::uint8_t> payload);
[[nodiscard]] std::optional<std::uint64_t> decodeBlockNack(std::span<const std::uint8_t> payload);
[[nodiscard]] std::optional<std::uint64_t> decodeRateLimit(std::span<const std::uint8_t> payload);
[[nodiscard]] std::optional<AbortMsg> decodeAbort(std::span<const std::uint8_t> payload);

// ---------------------------------------------------------------------------------------------------
// FrameParser
// ---------------------------------------------------------------------------------------------------

/// Cuts a byte stream back into frames. The transport delivers bytes in arbitrary pieces, so the
/// parser keeps the partial frame between two calls.
class FrameParser {
public:
    explicit FrameParser(std::size_t maxPayload = kMaxFramePayload) noexcept : maxPayload_(maxPayload) {}

    /// Consumes `data` and calls `sink(Frame &&)` for every frame it completes.
    /// @return false when a frame announces a payload larger than the limit. The stream is then
    ///         unusable: the parser cannot find the next frame boundary.
    template <class Sink>
    [[nodiscard]] bool feed(std::span<const std::uint8_t> data, Sink &&sink) {
        while (!data.empty()) {
            if (headerFill_ < kFrameHeaderSize) {
                const std::size_t take = std::min(kFrameHeaderSize - headerFill_, data.size());
                std::memcpy(header_ + headerFill_, data.data(), take);
                headerFill_ += take;
                data = data.subspan(take);
                if (headerFill_ < kFrameHeaderSize) {
                    break;
                }
                const std::size_t length = static_cast<std::size_t>(header_[1]) |
                                           (static_cast<std::size_t>(header_[2]) << 8) |
                                           (static_cast<std::size_t>(header_[3]) << 16) |
                                           (static_cast<std::size_t>(header_[4]) << 24);
                if (length > maxPayload_) {
                    return false;
                }
                payload_.clear();
                payload_.reserve(length);
                expected_ = length;
            }
            const std::size_t take = std::min(expected_ - payload_.size(), data.size());
            payload_.insert(payload_.end(), data.begin(), data.begin() + static_cast<std::ptrdiff_t>(take));
            data = data.subspan(take);
            if (payload_.size() == expected_) {
                Frame frame;
                frame.type = static_cast<FrameType>(header_[0]);
                frame.payload = std::move(payload_);
                payload_ = {};
                headerFill_ = 0;
                expected_ = 0;
                sink(std::move(frame));
            }
        }
        return true;
    }

private:
    std::size_t maxPayload_;
    std::uint8_t header_[kFrameHeaderSize]{};
    std::size_t headerFill_{0};
    std::size_t expected_{0};
    std::vector<std::uint8_t> payload_;
};

} // namespace cypsend::proto
