#pragma once

/// @file TransferSession.hpp
/// One transfer in progress: what both directions share (state, progress, pause, cancel, bandwidth
/// cap), plus SendSession and ReceiveSession for what is specific to each side.

#include <CyPSend/Manifest.hpp>
#include <CyPSend/Types.hpp>

#include <CyTransport/Types.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cypsend {

/// Event handlers of a session. Any member may be left empty.
///
/// Both run on the worker thread of the session, one at a time, never re-entrantly from inside a
/// call the application makes. They must return quickly: while one runs, the transfer waits. Every
/// TransferSession method may be called from inside them, and so may the transport.
struct SessionCallbacks {
    /// The state changed. `error` is None unless the new state is Failed or Cancelled. A final
    /// state (see isFinished) is reported exactly once and is the last call of the session.
    std::function<void(TransferState state, TransferError error)> onStateChanged;

    /// Progress was made. Called at most once per TransferConfig::progressInterval.
    std::function<void(const ProgressSnapshot &progress)> onProgress;
};

/// A transfer, seen from either side.
///
/// Thread-safety: every method may be called concurrently from any thread, including from inside a
/// callback of the session or of the transport.
///
/// Ownership: sessions are handed out as std::shared_ptr. The TransferManager keeps a session
/// running whether or not the application holds a handle; a handle kept after the session finished
/// stays valid and keeps reporting the final state and progress.
class TransferSession {
public:
    virtual ~TransferSession() = default;

    TransferSession(const TransferSession &) = delete;
    TransferSession &operator=(const TransferSession &) = delete;

    [[nodiscard]] virtual TransferId id() const = 0;
    [[nodiscard]] virtual TransferDirection direction() const noexcept = 0;

    /// Identity of the remote peer, as authenticated by the transport.
    [[nodiscard]] virtual cytransport::PeerId remotePeerId() const = 0;

    /// The offer of this transfer. On a sender its sizes are zero until the sources were scanned.
    [[nodiscard]] virtual TransferOffer offer() const = 0;

    /// The manifest, or nullptr while it is not known: before the sources are hashed on a sender,
    /// before the offer is accepted on a receiver.
    [[nodiscard]] virtual std::shared_ptr<const Manifest> manifest() const = 0;

    [[nodiscard]] virtual TransferState state() const = 0;

    /// The reason of a Failed or Cancelled state, and a human-readable detail for logs.
    [[nodiscard]] virtual TransferError error() const = 0;
    [[nodiscard]] virtual std::string errorMessage() const = 0;

    /// A consistent snapshot of the progress. Cheap enough to poll from a UI on every frame.
    [[nodiscard]] virtual ProgressSnapshot progress() const = 0;

    // --- Control ---------------------------------------------------------------------------------

    /// Suspends the transfer on both sides. Blocks already on their way are still written. The
    /// state becomes Paused once blocks would otherwise be flowing. No effect on a finished session.
    virtual void pause() = 0;

    /// Continues after pause(). A transfer paused by the peer stays paused until the peer resumes.
    virtual void resume() = 0;

    /// Stops the transfer for good and tells the peer. The state becomes Cancelled. On a receiver
    /// the partial files are deleted unless TransferConfig::keepPartialFilesOnCancel is set. No
    /// effect on a finished session.
    virtual void cancel() = 0;

    /// Caps the transfer, in bytes per second; 0 removes the cap. The cap is enforced by the
    /// sender: a receiver forwards it, and the lower of the two sides' caps applies. The relay cap
    /// of TransferConfig still applies on top while the link is relayed.
    virtual void setMaxBandwidthBytesPerSec(std::uint64_t bytesPerSec) = 0;

    /// The cap last set on this side, 0 when none.
    [[nodiscard]] virtual std::uint64_t maxBandwidthBytesPerSec() const = 0;

    // --- Notifications ---------------------------------------------------------------------------

    /// Installs or replaces the event handlers. If the session is already finished, onStateChanged
    /// is not replayed: read state() after installing them.
    virtual void setCallbacks(SessionCallbacks callbacks) = 0;

    /// Blocks until the session is finished or `timeout` elapsed. Returns true when it is finished.
    /// Must not be called from a callback of the same session.
    [[nodiscard]] virtual bool waitUntilFinished(std::chrono::milliseconds timeout) const = 0;

protected:
    TransferSession() = default;
};

/// The sending side of a transfer. Created by TransferManager::send().
class SendSession : public TransferSession {
public:
    /// The files and folders this session sends, as given to TransferManager::send().
    [[nodiscard]] virtual std::vector<std::filesystem::path> sources() const = 0;

protected:
    SendSession() = default;
};

/// The receiving side of a transfer. Created by the TransferManager when a peer makes an offer and
/// handed to the application's IncomingOfferHandler, which must answer with accept() or reject().
class ReceiveSession : public TransferSession {
public:
    /// Accepts the offer and stores the transfer under `destinationDirectory`, which is created if
    /// needed. An empty path selects TransferConfig::defaultDownloadDirectory.
    ///
    /// If part of the same content is already there, as ".cypsend.part" files left by an
    /// interrupted transfer or as identical finished files, only the missing blocks are requested.
    ///
    /// May be called from inside the IncomingOfferHandler or later from any thread. Only the first
    /// answer counts; calls made after it, or after the offer timed out, have no effect.
    virtual void accept(std::filesystem::path destinationDirectory = {}) = 0;

    /// Declines the offer. Both sides end in Cancelled with the error Rejected. `reason` is passed
    /// to the sender as its errorMessage().
    virtual void reject(std::string reason = {}) = 0;

    /// The directory given to accept(), empty before.
    [[nodiscard]] virtual std::filesystem::path destinationDirectory() const = 0;

    /// Final paths of the files received and verified so far, in manifest order. Complete once the
    /// state is Completed. A file may have been renamed by ConflictPolicy::Rename.
    [[nodiscard]] virtual std::vector<std::filesystem::path> receivedFiles() const = 0;

protected:
    ReceiveSession() = default;
};

} // namespace cypsend
