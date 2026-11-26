#pragma once

/// @file Types.hpp
/// Vocabulary types of CyPSend: hashes, transfer identifiers, states, error codes, the offer a
/// sender makes and the progress snapshot a session reports. Everything here is a value type.

#include <CyTransport/Types.hpp>

#include <array>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace cypsend {

/// Protocol id the CyPSend streams are opened with on a CyTransport session.
inline constexpr std::string_view kProtocolId = "cypsend/1.0";

/// Major and minor version of the wire protocol. Peers with a different major refuse each other.
inline constexpr std::uint16_t kProtocolVersionMajor = 1;
inline constexpr std::uint16_t kProtocolVersionMinor = 0;

/// One mebibyte. Speeds reported in "MB/s" by ProgressSnapshot use this unit.
inline constexpr double kBytesPerMegabyte = 1024.0 * 1024.0;

// ---------------------------------------------------------------------------------------------------
// Hash256
// ---------------------------------------------------------------------------------------------------

/// A 256-bit digest, as produced by IHasher (BLAKE3 with CyPSend::Blake3).
using Hash256 = std::array<std::uint8_t, 32>;

/// Lower-case hexadecimal form of a byte array, two digits per byte.
template <std::size_t N>
[[nodiscard]] inline std::string toHex(const std::array<std::uint8_t, N> &bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out(N * 2, '0');
    for (std::size_t i = 0; i < N; ++i) {
        out[2 * i] = kDigits[bytes[i] >> 4];
        out[2 * i + 1] = kDigits[bytes[i] & 0x0F];
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------
// TransferId
// ---------------------------------------------------------------------------------------------------

/// Random 128-bit identifier of one transfer attempt, chosen by the sender. It ties the control
/// stream and the data streams of a transfer together; it does not identify the content (the
/// manifest hash does), so a resumed transfer has a new id.
struct TransferId {
    std::array<std::uint8_t, 16> bytes{};

    [[nodiscard]] std::string toHex() const { return cypsend::toHex(bytes); }

    [[nodiscard]] friend bool operator==(const TransferId &a, const TransferId &b) noexcept {
        return a.bytes == b.bytes;
    }
    [[nodiscard]] friend bool operator<(const TransferId &a, const TransferId &b) noexcept {
        return a.bytes < b.bytes;
    }
};

// ---------------------------------------------------------------------------------------------------
// Direction, state, errors
// ---------------------------------------------------------------------------------------------------

enum class TransferDirection : std::uint8_t {
    Send,
    Receive,
};

/// Life cycle of a session.
///
///   Pending ──► Negotiating ──► Transferring ◄──► Paused
///                                    │
///                                    ▼
///                                Verifying ──► Completed
///
/// Cancelled and Failed are reachable from every non-final state. Completed, Cancelled and Failed
/// are final: a finished session never changes again.
enum class TransferState : std::uint8_t {
    Pending,      ///< Created. A sender scans its sources and hashes their blocks in this state.
    Negotiating,  ///< Offer exchanged; waiting for consent, then for the manifest and the bitfield.
    Transferring, ///< Blocks are flowing.
    Verifying,    ///< Sender awaits confirmation; receiver performs the final integrity check.
    Completed,    ///< Files verified and in place; on a sender, the receiver confirmed this.
    Paused,       ///< Suspended by either side; resume() continues.
    Cancelled,    ///< Stopped on purpose: cancel() on either side, or the offer was declined.
    Failed,       ///< Stopped by an error. See TransferError. Partial data is kept for a later resume.
};

[[nodiscard]] constexpr bool isFinished(TransferState state) noexcept {
    return state == TransferState::Completed || state == TransferState::Cancelled ||
           state == TransferState::Failed;
}

[[nodiscard]] constexpr std::string_view toString(TransferState state) noexcept {
    switch (state) {
    case TransferState::Pending:
        return "Pending";
    case TransferState::Negotiating:
        return "Negotiating";
    case TransferState::Transferring:
        return "Transferring";
    case TransferState::Verifying:
        return "Verifying";
    case TransferState::Completed:
        return "Completed";
    case TransferState::Paused:
        return "Paused";
    case TransferState::Cancelled:
        return "Cancelled";
    case TransferState::Failed:
        return "Failed";
    }
    return "Invalid";
}

/// Why a session failed or was cancelled. No CyPSend interface reports failure through an exception.
enum class TransferError : std::uint8_t {
    None = 0,              ///< No error. With state Cancelled: cancelled by the local application.
    InvalidArgument,       ///< Null session, empty source list, duplicate source names, no destination.
    NoHasher,              ///< TransferConfig::hasherFactory is empty.
    SourceNotFound,        ///< A source path does not exist or cannot be read.
    SourceChanged,         ///< A source file changed after its blocks were hashed.
    IoError,               ///< Reading or writing a file failed.
    InsufficientSpace,     ///< The destination volume cannot hold the missing bytes.
    UnsafePath,            ///< The manifest names a path that would escape the destination directory.
    Rejected,              ///< The receiver declined the offer.
    CancelledByPeer,       ///< The remote application cancelled the transfer.
    Disconnected,          ///< The transport session or a stream was lost. Resumable.
    PeerUnsupported,       ///< The peer has no CyPSend handler, or speaks another protocol version.
    HashAlgorithmMismatch, ///< The two sides do not use the same IHasher algorithm.
    ProtocolError,         ///< The peer sent a malformed or unexpected message.
    IntegrityError,        ///< A block or a file kept failing its hash verification.
    Timeout,               ///< The offer was not answered in time.
    RemoteError,           ///< The peer reported a failure of its own (see errorMessage()).
    ShuttingDown,          ///< TransferManager::shutdown() stopped the session. Resumable.
    InternalError,         ///< Unexpected failure inside the library.
    CompletionUnconfirmed, ///< All blocks sent, then the link was lost before confirmation. Local only;
                           ///< files may already be complete. Retry to reconcile with the receiver.
};

[[nodiscard]] constexpr std::string_view toString(TransferError error) noexcept {
    switch (error) {
    case TransferError::None:
        return "None";
    case TransferError::InvalidArgument:
        return "InvalidArgument";
    case TransferError::NoHasher:
        return "NoHasher";
    case TransferError::SourceNotFound:
        return "SourceNotFound";
    case TransferError::SourceChanged:
        return "SourceChanged";
    case TransferError::IoError:
        return "IoError";
    case TransferError::InsufficientSpace:
        return "InsufficientSpace";
    case TransferError::UnsafePath:
        return "UnsafePath";
    case TransferError::Rejected:
        return "Rejected";
    case TransferError::CancelledByPeer:
        return "CancelledByPeer";
    case TransferError::Disconnected:
        return "Disconnected";
    case TransferError::PeerUnsupported:
        return "PeerUnsupported";
    case TransferError::HashAlgorithmMismatch:
        return "HashAlgorithmMismatch";
    case TransferError::ProtocolError:
        return "ProtocolError";
    case TransferError::IntegrityError:
        return "IntegrityError";
    case TransferError::Timeout:
        return "Timeout";
    case TransferError::RemoteError:
        return "RemoteError";
    case TransferError::ShuttingDown:
        return "ShuttingDown";
    case TransferError::InternalError:
        return "InternalError";
    case TransferError::CompletionUnconfirmed:
        return "CompletionUnconfirmed";
    }
    return "Invalid";
}

// ---------------------------------------------------------------------------------------------------
// TransferOffer
// ---------------------------------------------------------------------------------------------------

/// What a sender proposes before any file data moves. The receiving application decides on it in
/// its IncomingOfferHandler (see TransferManager).
struct TransferOffer {
    TransferId id;

    /// Display name of the transfer: the file or folder name, or "N items" for several sources.
    std::string name;

    /// True when the transfer holds a folder or several sources, false for one single file.
    bool isDirectory{false};

    /// Number of regular files, and the sum of their sizes in bytes.
    std::uint64_t fileCount{0};
    std::uint64_t totalBytes{0};

    /// Identity of the sender. This is the PeerId the transport authenticated, not a value the
    /// sender merely claims: an offer whose claimed fingerprint differs is refused before the
    /// application sees it.
    cytransport::PeerId senderFingerprint;

    /// Free-form name the sender gives itself (TransferConfig::localName). Not authenticated.
    std::string senderName;

    /// Name of the hash algorithm of the manifest, for example "blake3".
    std::string hashAlgorithm;
};

// ---------------------------------------------------------------------------------------------------
// ProgressSnapshot
// ---------------------------------------------------------------------------------------------------

/// State of a session at one instant. A plain value: TransferSession::progress() returns a copy
/// that never changes afterwards and may be read from any thread.
struct ProgressSnapshot {
    TransferState state{TransferState::Pending};
    TransferError error{TransferError::None};

    /// Payload bytes of the whole transfer, and how many of them are done. `bytesTransferred`
    /// includes `bytesResumed`, the bytes the receiver already held when the session started.
    std::uint64_t bytesTotal{0};
    std::uint64_t bytesTransferred{0};
    std::uint64_t bytesResumed{0};

    /// The same three figures in blocks. `blocksResumed` is the population of the resume bitfield.
    std::uint64_t blocksTotal{0};
    std::uint64_t blocksTransferred{0};
    std::uint64_t blocksResumed{0};

    /// Bytes that actually crossed the link for the blocks of this session, after compression.
    std::uint64_t wireBytes{0};

    /// While a sender is Pending: bytes of the sources hashed so far.
    std::uint64_t bytesHashed{0};

    std::uint64_t filesTotal{0};
    std::uint64_t filesCompleted{0};

    /// Relative path of the file the last block belonged to. Empty before the first block.
    std::string currentFile;

    /// Speeds in mebibytes per second (see kBytesPerMegabyte). The instant speed covers the last
    /// two seconds, the average covers the time spent in Transferring since the session started.
    /// Resumed bytes do not count.
    double instantSpeedMBps{0.0};
    double averageSpeedMBps{0.0};

    /// Estimated time left, from the instant speed. Empty while the speed is unknown or zero.
    std::optional<std::chrono::seconds> estimatedTimeRemaining;

    /// Time since the session was created.
    std::chrono::milliseconds elapsed{0};

    /// Data streams currently used, the bandwidth cap in force (0 means none) and the kind of link,
    /// as last read from the LinkMetrics of the transport session.
    std::uint32_t activeStreams{0};
    std::uint64_t bandwidthLimitBytesPerSec{0};
    cytransport::ConnectionMode linkMode{cytransport::ConnectionMode::Unknown};

    /// Done fraction in [0, 1]. An empty transfer counts as done once it is Completed.
    [[nodiscard]] double fraction() const noexcept {
        if (bytesTotal == 0) {
            return state == TransferState::Completed ? 1.0 : 0.0;
        }
        return static_cast<double>(bytesTransferred) / static_cast<double>(bytesTotal);
    }
};

} // namespace cypsend
