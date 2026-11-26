#pragma once

/// @file TransferConfig.hpp
/// Settings of a TransferManager, and the policy that adapts a transfer to the link it runs on.

#include <CyPSend/ICompressor.hpp>
#include <CyPSend/IHasher.hpp>
#include <CyPSend/Types.hpp>

#include <CyTransport/Types.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace cypsend {

/// When blocks are compressed. Compression needs a compressor of the same name on both ends;
/// without one, every mode behaves like Off.
enum class CompressionMode : std::uint8_t {
    Auto,     ///< Chosen from the link: off on loopback, fast on a LAN, stronger on slower links.
    Off,      ///< Never compress.
    Fast,     ///< Always try, with CompressionEffort::Fast.
    Balanced, ///< Always try, with CompressionEffort::Balanced.
    High,     ///< Always try, with CompressionEffort::High.
};

/// What a receiver does when a finished file would replace an existing one.
enum class ConflictPolicy : std::uint8_t {
    Rename,    ///< Keep both: the new file becomes "name (1).ext", "name (2).ext", ...
    Overwrite, ///< Replace the existing file.
};

/// Settings shared by every session of a TransferManager. Copied when the manager is created.
struct TransferConfig {
    // --- Integrity and compression ---------------------------------------------------------------

    /// Creates the hashers of the sessions. Mandatory: without it every transfer fails with
    /// NoHasher. CyPSend::Blake3 provides makeBlake3HasherFactory().
    HasherFactory hasherFactory;

    /// Optional block compressor, shared by every session. CyPSend::Zstd provides
    /// makeZstdCompressor().
    std::shared_ptr<ICompressor> compressor;

    CompressionMode compression{CompressionMode::Auto};

    // --- Identity --------------------------------------------------------------------------------

    /// Name sent in the offers, for the user of the other device. Not authenticated.
    std::string localName;

    // --- Link adaptation -------------------------------------------------------------------------

    /// Data streams a sender opens on a loopback or LAN link. Clamped to [1, 16].
    std::uint32_t maxParallelStreams{4};

    /// Data streams on a direct WAN or client-server link, where more streams mostly add
    /// congestion. Clamped to [1, maxParallelStreams].
    std::uint32_t maxParallelStreamsWan{2};

    /// Default bandwidth cap of new sessions, in bytes per second. 0 means unlimited. A session
    /// changes its own cap with TransferSession::setMaxBandwidthBytesPerSec().
    std::uint64_t maxBandwidthBytesPerSec{0};

    /// Cap applied on top of the previous one while the link is ConnectionMode::Relayed, so that a
    /// transfer does not monopolise a community relay (for example a Syncthing relay). The transfer
    /// then also drops to a single data stream. 0 removes this cap.
    std::uint64_t relayedMaxBandwidthBytesPerSec{1024 * 1024};

    // --- Receiving -------------------------------------------------------------------------------

    /// Where ReceiveSession::accept() stores a transfer when it is called without a directory.
    std::filesystem::path defaultDownloadDirectory;

    ConflictPolicy conflictPolicy{ConflictPolicy::Rename};

    /// Re-read every finished file and compare its hash with the manifest before it leaves its
    /// ".cypsend.part" name. Costs one sequential read per file.
    bool verifyFilesAfterTransfer{true};

    /// On resume, re-hash the blocks a ".cypsend.state" file claims before trusting them. Protects
    /// against a state file that outlived a crash or a truncated part file.
    bool verifyPartialDataOnResume{true};

    /// Treat a destination file that already has the size and the hash of a manifest entry as
    /// received. Makes sending the same folder twice nearly free.
    bool skipIdenticalExistingFiles{true};

    /// Keep the ".cypsend.part" and ".cypsend.state" files when a transfer is cancelled. They are
    /// always kept when it fails, so that it can be resumed.
    bool keepPartialFilesOnCancel{false};

    /// Decline an offer the application has not answered after this long. Zero waits for ever.
    std::chrono::milliseconds offerTimeout{0};

    /// How often the ".cypsend.state" files of the files in progress are rewritten. They are also
    /// written whenever a session stops.
    std::chrono::milliseconds stateSaveInterval{1000};

    /// Received bytes one stream may hold in memory, waiting for the disk, before the stream is
    /// told to stop reading. This is the receive-side backpressure bound, per stream.
    std::size_t receiveBufferBytes{4 * 1024 * 1024};

    /// Largest manifest a receiver accepts, in bytes. An offer announcing more is refused.
    std::uint64_t maxManifestBytes{256ULL * 1024 * 1024};

    // --- Sending ---------------------------------------------------------------------------------

    /// Follow symbolic links found in the sources. Off by default: links are skipped.
    bool followSymlinks{false};

    // --- Notifications ---------------------------------------------------------------------------

    /// Minimum time between two SessionCallbacks::onProgress calls. Zero reports every block.
    std::chrono::milliseconds progressInterval{100};
};

/// How a transfer behaves on a given link. Recomputed by a sender twice per second, since the mode
/// of a session may change while it lives (Relayed becoming DirectWAN_P2P, for example).
struct LinkPolicy {
    /// Data streams to spread the blocks over. At least 1.
    std::uint32_t parallelStreams{1};

    /// Bandwidth cap in bytes per second. 0 means unlimited.
    std::uint64_t bandwidthLimitBytesPerSec{0};

    /// Whether blocks should go through the compressor, and with which effort.
    bool compress{false};
    CompressionEffort effort{CompressionEffort::Fast};
};

/// Derives the policy from the link metrics of the transport session.
///
/// | Mode                        | Streams                 | Cap                              | Auto
/// compression | | --------------------------- | ----------------------- | -------------------------------- |
/// ---------------- | | Loopback                    | `maxParallelStreams`    | `sessionLimit` | off | |
/// DirectLAN                   | `maxParallelStreams`    | `sessionLimit`                   | Fast | |
/// DirectWAN_P2P, ClientServer | `maxParallelStreamsWan` | `sessionLimit`                   | Balanced | |
/// Unknown                     | `maxParallelStreamsWan` | `sessionLimit`                   | Fast | |
/// Relayed                     | 1                       | the lower of it and the relay cap | High |
///
/// A link that loses more than 5 % of its packets, or whose estimated bandwidth is below 8 Mbit/s,
/// is also brought down to one stream: parallel streams only help when the link has room to spare.
///
/// @param sessionLimit Cap asked for this session, in bytes per second; 0 means none.
[[nodiscard]] LinkPolicy computeLinkPolicy(const cytransport::LinkMetrics &metrics,
                                           const TransferConfig &config, std::uint64_t sessionLimit) noexcept;

} // namespace cypsend
