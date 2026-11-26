#pragma once

/// @file SessionBase.hpp
/// What a sending and a receiving session share: the worker thread and its event loop, the state
/// machine, progress and speed accounting, pause / cancel / rate-limit requests, and the control
/// channel.
///
/// Threading model. A session is driven by three kinds of threads:
///
///   - its worker thread runs run(): every hook (onStart, onFrame, onStep...) executes there, and
///     so does all file I/O, hashing and compression;
///   - backend threads of the transport deliver channel events, which are only queued in the inbox;
///   - application threads call the public API, which only sets flags and wakes the worker.
///
/// So the members a subclass touches from its hooks need no lock. What the public API reads
/// (state, progress, offer, manifest) lives behind `mutex_`.

#include "Channel.hpp"
#include "Messages.hpp"
#include "WorkerThread.hpp"

#include <CyPSend/Manifest.hpp>
#include <CyPSend/TransferConfig.hpp>
#include <CyPSend/TransferManager.hpp>
#include <CyPSend/TransferSession.hpp>
#include <CyPSend/Types.hpp>

#include <CyTransport/IPeerSession.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cypsend::detail {

/// State a TransferManager shares with its sessions. Sessions keep it alive, so a session handle
/// stays usable after its manager is gone.
struct ManagerShared {
    explicit ManagerShared(TransferConfig configuration) : config(std::move(configuration)) {}

    const TransferConfig config;

    std::mutex mutex;
    IncomingOfferHandler offerHandler; // guarded by mutex
};

class SessionBase : public IChannelSink, public std::enable_shared_from_this<SessionBase> {
public:
    using Clock = std::chrono::steady_clock;

    ~SessionBase() override = default;

    // --- Driven by the TransferManager -----------------------------------------------------------

    /// The worker loop. Returns once the session is finished.
    void run(StopToken stop);

    /// Makes the worker finish with ShuttingDown at its next iteration.
    void requestShutdown();

    /// Marks a session that could not even start as Failed. No worker is run for it.
    void failBeforeStart(TransferError error, std::string message);

    /// Hands the session a channel the manager accepted for it. Callable from a backend thread: the
    /// channel reaches onChannelAttached() on the worker thread.
    void attachChannel(const std::shared_ptr<Channel> &channel);

    /// True once run() has returned.
    [[nodiscard]] bool workerExited() const noexcept { return workerExited_.load(std::memory_order_acquire); }

    [[nodiscard]] bool isFinishedNow() const;

    // --- IChannelSink, on backend threads --------------------------------------------------------

    void onChannelFrame(const std::shared_ptr<Channel> &channel, proto::Frame &&frame) override;
    void onChannelWritable(const std::shared_ptr<Channel> &channel) override;
    void onChannelClosed(const std::shared_ptr<Channel> &channel, cytransport::TransportError reason,
                         bool protocolViolation) override;

    // --- The TransferSession surface, any thread -------------------------------------------------

    [[nodiscard]] TransferId idValue() const { return id_; }
    [[nodiscard]] TransferDirection directionValue() const noexcept { return direction_; }
    [[nodiscard]] cytransport::PeerId remotePeerIdValue() const;
    [[nodiscard]] TransferOffer offerValue() const;
    [[nodiscard]] std::shared_ptr<const Manifest> manifestValue() const;
    [[nodiscard]] TransferState stateValue() const;
    [[nodiscard]] TransferError errorValue() const;
    [[nodiscard]] std::string errorMessageValue() const;
    [[nodiscard]] ProgressSnapshot progressValue() const;
    void pauseRequest();
    void resumeRequest();
    void cancelRequest();
    void setRateLimitRequest(std::uint64_t bytesPerSec);
    [[nodiscard]] std::uint64_t rateLimitValue() const noexcept {
        return rateLimit_.load(std::memory_order_acquire);
    }
    void setCallbacksValue(SessionCallbacks callbacks);
    [[nodiscard]] bool waitFinished(std::chrono::milliseconds timeout) const;

protected:
    SessionBase(TransferDirection direction, TransferId id, std::shared_ptr<cytransport::IPeerSession> peer,
                std::shared_ptr<ManagerShared> shared);

    /// A deadline far enough to mean "nothing scheduled": the loop still wakes on events.
    [[nodiscard]] static Clock::time_point idle(Clock::time_point now) noexcept {
        return now + std::chrono::hours{1};
    }

    // --- Hooks, worker thread --------------------------------------------------------------------

    /// First thing the worker does. May take long; poll stopRequested().
    virtual void onStart() = 0;

    /// A frame the base does not handle itself (it handles Pause, Resume, RateLimit and Abort).
    virtual void onFrame(const std::shared_ptr<Channel> &channel, proto::Frame &frame) = 0;

    /// A data channel was attached by the manager (receiver only).
    virtual void onChannelAttached(const std::shared_ptr<Channel> &channel);

    /// Does the pending work and returns when to be called again at the latest. Returning `now`
    /// asks for another call right after the pending events were handled.
    [[nodiscard]] virtual Clock::time_point onStep(Clock::time_point now) = 0;

    /// The local rate limit changed (setMaxBandwidthBytesPerSec).
    virtual void onRateLimitChanged(std::uint64_t bytesPerSec);

    /// The session is about to enter the final state `state`: release files, persist or delete
    /// partial data. Channels are still open.
    virtual void onFinishing(TransferState state, TransferError error);

    // --- Helpers for the subclasses, worker thread -----------------------------------------------

    /// Counters behind ProgressSnapshot. Modified through updateProgress() only.
    struct Counters {
        std::uint64_t bytesTotal{0};
        std::uint64_t bytesDone{0};
        std::uint64_t bytesResumed{0};
        std::uint64_t blocksTotal{0};
        std::uint64_t blocksDone{0};
        std::uint64_t blocksResumed{0};
        std::uint64_t wireBytes{0};
        std::uint64_t bytesHashed{0};
        std::uint64_t filesTotal{0};
        std::uint64_t filesCompleted{0};
        std::string currentFile;
        std::uint32_t activeStreams{0};
        std::uint64_t bandwidthLimit{0};
        cytransport::ConnectionMode linkMode{cytransport::ConnectionMode::Unknown};
    };

    template <class Fn>
    void updateProgress(Fn &&fn) {
        std::lock_guard lock(mutex_);
        fn(counters_);
        progressDirty_ = true;
    }

    /// Counts `bytes` of payload as moved during this session, for the speed figures.
    void noteTransferred(std::uint64_t bytes);

    /// Sets the non-final state the session is naturally in. Paused is derived from it.
    void setNaturalState(TransferState state);

    /// Ends the session. Tells the peer why unless `notifyPeer` is false (it already knows, or it
    /// is the one who told us), closes the channels and reports the final state. Idempotent.
    void finish(TransferState state, TransferError error, std::string message, bool notifyPeer = true);

    void failProtocol(std::string message) {
        finish(TransferState::Failed, TransferError::ProtocolError, std::move(message));
    }

    /// True once finish() ran. Hooks should return promptly when it is set.
    [[nodiscard]] bool done() const noexcept { return done_; }

    /// True when the session should stop what it is doing: cancel, shutdown or already finished.
    [[nodiscard]] bool stopRequested() const noexcept;

    [[nodiscard]] bool paused() const noexcept { return appliedLocalPause_ || remotePaused_; }
    [[nodiscard]] std::uint64_t remoteRateLimit() const noexcept { return remoteRateLimit_; }

    void setOffer(TransferOffer offer);
    void setManifest(std::shared_ptr<const Manifest> manifest);

    /// Queues a frame on the control channel, if there is one.
    void sendControl(std::vector<std::uint8_t> frame);

    /// Wakes the worker loop. Callable from any thread.
    void wake();

    [[nodiscard]] const TransferConfig &config() const noexcept { return shared_->config; }

    const TransferDirection direction_;
    const TransferId id_;
    const std::shared_ptr<cytransport::IPeerSession> peer_;
    const std::shared_ptr<ManagerShared> shared_;

    /// The channels of the session. Worker thread only.
    std::shared_ptr<Channel> control_;
    std::vector<std::shared_ptr<Channel>> data_;

private:
    struct Event {
        enum class Kind { Frame, Closed, Attached };
        Kind kind{Kind::Frame};
        std::shared_ptr<Channel> channel;
        proto::Frame frame;
        cytransport::TransportError reason{cytransport::TransportError::None};
        bool protocolViolation{false};
    };

    void post(Event event);
    void dispatch(Event &event);
    void handleClosed(Event &event);
    void handleAbort(const proto::Frame &frame);
    void applyRequests();
    void refreshState();
    void maybeReportProgress(bool force);
    [[nodiscard]] ProgressSnapshot snapshotLocked(Clock::time_point now) const;
    void notifyState(TransferState state, TransferError error);

    // --- Inbox -----------------------------------------------------------------------------------
    std::mutex inboxMutex_;
    std::condition_variable inboxCv_;
    std::deque<Event> inbox_;
    bool wake_{false};
    bool accepting_{true};

    // --- Requests from the API -------------------------------------------------------------------
    std::atomic<bool> cancelRequested_{false};
    std::atomic<bool> shutdownRequested_{false};
    std::atomic<bool> pauseRequested_{false};
    std::atomic<std::uint64_t> rateLimit_{0};

    // --- Worker-only state -----------------------------------------------------------------------
    StopToken stop_;
    bool done_{false};
    /// Set when a data stream was reset while the control stream is still up: the peer is given a
    /// moment to say why on the control stream before the session fails with Disconnected.
    bool dataLost_{false};
    Clock::time_point dataLostDeadline_{};
    bool appliedLocalPause_{false};
    bool sentLocalPause_{false};
    bool remotePaused_{false};
    std::uint64_t appliedRateLimit_{0};
    std::uint64_t remoteRateLimit_{0};
    TransferState naturalState_{TransferState::Pending};
    Clock::time_point lastProgressReport_{};
    bool progressDirty_{false};

    // --- Shared with the API, guarded by mutex_ --------------------------------------------------
    mutable std::mutex mutex_;
    mutable std::condition_variable finishedCv_;
    TransferState state_{TransferState::Pending};
    TransferError error_{TransferError::None};
    std::string errorMessage_;
    bool finishedPublished_{false};
    TransferOffer offer_;
    std::shared_ptr<const Manifest> manifest_;
    Counters counters_;
    SessionCallbacks callbacks_;

    // Speed accounting, guarded by mutex_.
    const Clock::time_point created_;
    std::uint64_t sessionBytes_{0};
    Clock::duration activeTime_{0};
    bool active_{false};
    Clock::time_point activeSince_{};
    mutable std::deque<std::pair<Clock::time_point, std::uint64_t>> samples_;

    std::atomic<bool> workerExited_{false};
};

/// Implements the TransferSession interface on top of SessionBase, for SendSession and
/// ReceiveSession alike.
template <class Interface>
class SessionFacade : public Interface, public SessionBase {
public:
    [[nodiscard]] TransferId id() const override { return idValue(); }
    [[nodiscard]] TransferDirection direction() const noexcept override { return directionValue(); }
    [[nodiscard]] cytransport::PeerId remotePeerId() const override { return remotePeerIdValue(); }
    [[nodiscard]] TransferOffer offer() const override { return offerValue(); }
    [[nodiscard]] std::shared_ptr<const Manifest> manifest() const override { return manifestValue(); }
    [[nodiscard]] TransferState state() const override { return stateValue(); }
    [[nodiscard]] TransferError error() const override { return errorValue(); }
    [[nodiscard]] std::string errorMessage() const override { return errorMessageValue(); }
    [[nodiscard]] ProgressSnapshot progress() const override { return progressValue(); }
    void pause() override { pauseRequest(); }
    void resume() override { resumeRequest(); }
    void cancel() override { cancelRequest(); }
    void setMaxBandwidthBytesPerSec(std::uint64_t bytesPerSec) override { setRateLimitRequest(bytesPerSec); }
    [[nodiscard]] std::uint64_t maxBandwidthBytesPerSec() const override { return rateLimitValue(); }
    void setCallbacks(SessionCallbacks callbacks) override { setCallbacksValue(std::move(callbacks)); }
    [[nodiscard]] bool waitUntilFinished(std::chrono::milliseconds timeout) const override {
        return waitFinished(timeout);
    }

protected:
    using SessionBase::SessionBase;
};

/// Maps the reason a channel closed to the error of the session.
[[nodiscard]] TransferError errorFromTransport(cytransport::TransportError reason,
                                               bool protocolViolation) noexcept;

/// Makes a random transfer id.
[[nodiscard]] TransferId makeTransferId();

} // namespace cypsend::detail
