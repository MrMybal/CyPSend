#include "SessionBase.hpp"

#include <algorithm>
#include <cmath>
#include <random>

namespace cypsend::detail {

using cytransport::TransportError;

namespace {

/// The worker never sleeps longer than this, so timers (offer timeout, state saving, link policy)
/// need no wake-up of their own.
constexpr auto kMaxIdle = std::chrono::milliseconds{200};

/// How long a peer has to explain, on the control stream, why a data stream was reset.
constexpr auto kDataLossGrace = std::chrono::seconds{2};

constexpr auto kSpeedWindow = std::chrono::seconds{2};
constexpr auto kSampleSpacing = std::chrono::milliseconds{100};

[[nodiscard]] double toSeconds(SessionBase::Clock::duration duration) noexcept {
    return std::chrono::duration<double>(duration).count();
}

} // namespace

TransferError errorFromTransport(TransportError reason, bool protocolViolation) noexcept {
    if (protocolViolation) {
        return TransferError::ProtocolError;
    }
    if (reason == TransportError::ProtocolNotSupported) {
        return TransferError::PeerUnsupported;
    }
    return TransferError::Disconnected;
}

TransferId makeTransferId() {
    static std::atomic<std::uint64_t> counter{0};
    std::random_device device;
    // Mixed with a clock and a counter: std::random_device is allowed to be weak on some targets,
    // and an id only has to be unique among the transfers of two peers.
    std::seed_seq seed{
        static_cast<std::uint64_t>(device()), static_cast<std::uint64_t>(device()),
        static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()),
        static_cast<std::uint64_t>(std::chrono::system_clock::now().time_since_epoch().count()),
        counter.fetch_add(1)};
    std::mt19937_64 engine(seed);
    TransferId id;
    for (std::size_t i = 0; i < id.bytes.size(); i += 8) {
        const std::uint64_t value = engine();
        for (std::size_t j = 0; j < 8; ++j) {
            id.bytes[i + j] = static_cast<std::uint8_t>((value >> (8 * j)) & 0xFF);
        }
    }
    return id;
}

SessionBase::SessionBase(TransferDirection direction, TransferId id,
                         std::shared_ptr<cytransport::IPeerSession> peer,
                         std::shared_ptr<ManagerShared> shared)
    : direction_(direction), id_(id), peer_(std::move(peer)), shared_(std::move(shared)),
      rateLimit_(shared_->config.maxBandwidthBytesPerSec),
      appliedRateLimit_(shared_->config.maxBandwidthBytesPerSec), created_(Clock::now()) {
    offer_.id = id_;
}

// ---------------------------------------------------------------------------------------------------
// Worker loop
// ---------------------------------------------------------------------------------------------------

void SessionBase::run(StopToken stop) {
    stop_ = std::move(stop);
    onStart();

    Clock::time_point deadline = Clock::now();
    while (!done_) {
        std::deque<Event> events;
        {
            std::unique_lock lock(inboxMutex_);
            inboxCv_.wait_until(lock, deadline, [this] { return wake_ || !inbox_.empty(); });
            events.swap(inbox_);
            wake_ = false;
        }
        for (Event &event : events) {
            if (done_) {
                break;
            }
            dispatch(event);
            // Per event, not per batch: with a zero interval every block is reported.
            if (!done_) {
                maybeReportProgress(false);
            }
        }
        if (done_) {
            break;
        }

        if (shutdownRequested_.load(std::memory_order_acquire) || stop_.stop_requested()) {
            finish(TransferState::Failed, TransferError::ShuttingDown, "the transfer manager was shut down");
            break;
        }
        if (cancelRequested_.load(std::memory_order_acquire)) {
            finish(TransferState::Cancelled, TransferError::None, "cancelled");
            break;
        }
        if (dataLost_ && Clock::now() >= dataLostDeadline_) {
            finish(TransferState::Failed, TransferError::Disconnected, "a data stream was reset");
            break;
        }
        applyRequests();

        const Clock::time_point now = Clock::now();
        deadline = std::min(onStep(now), now + kMaxIdle);
        if (done_) {
            break;
        }
        maybeReportProgress(false);
    }

    {
        std::lock_guard lock(inboxMutex_);
        accepting_ = false;
        inbox_.clear();
    }
    workerExited_.store(true, std::memory_order_release);
}

void SessionBase::requestShutdown() {
    shutdownRequested_.store(true, std::memory_order_release);
    wake();
}

void SessionBase::failBeforeStart(TransferError error, std::string message) {
    done_ = true;
    {
        std::lock_guard lock(mutex_);
        state_ = TransferState::Failed;
        error_ = error;
        errorMessage_ = std::move(message);
        finishedPublished_ = true;
    }
    workerExited_.store(true, std::memory_order_release);
    finishedCv_.notify_all();
}

bool SessionBase::stopRequested() const noexcept {
    return done_ || cancelRequested_.load(std::memory_order_acquire) ||
           shutdownRequested_.load(std::memory_order_acquire) || stop_.stop_requested();
}

void SessionBase::wake() {
    {
        std::lock_guard lock(inboxMutex_);
        wake_ = true;
    }
    inboxCv_.notify_one();
}

void SessionBase::post(Event event) {
    {
        std::lock_guard lock(inboxMutex_);
        if (!accepting_) {
            return;
        }
        inbox_.push_back(std::move(event));
    }
    inboxCv_.notify_one();
}

// ---------------------------------------------------------------------------------------------------
// Channel events
// ---------------------------------------------------------------------------------------------------

void SessionBase::onChannelFrame(const std::shared_ptr<Channel> &channel, proto::Frame &&frame) {
    Event event;
    event.kind = Event::Kind::Frame;
    event.channel = channel;
    event.frame = std::move(frame);
    post(std::move(event));
}

void SessionBase::onChannelWritable(const std::shared_ptr<Channel> & /*channel*/) {
    wake();
}

void SessionBase::onChannelClosed(const std::shared_ptr<Channel> &channel, TransportError reason,
                                  bool protocolViolation) {
    Event event;
    event.kind = Event::Kind::Closed;
    event.channel = channel;
    event.reason = reason;
    event.protocolViolation = protocolViolation;
    post(std::move(event));
}

void SessionBase::attachChannel(const std::shared_ptr<Channel> &channel) {
    Event event;
    event.kind = Event::Kind::Attached;
    event.channel = channel;
    post(std::move(event));
}

void SessionBase::dispatch(Event &event) {
    switch (event.kind) {
    case Event::Kind::Attached:
        onChannelAttached(event.channel);
        return;
    case Event::Kind::Closed:
        handleClosed(event);
        return;
    case Event::Kind::Frame:
        break;
    }

    const std::size_t payloadBytes = event.frame.payload.size();
    switch (event.frame.type) {
    case proto::FrameType::Pause:
        remotePaused_ = true;
        refreshState();
        break;
    case proto::FrameType::Resume:
        remotePaused_ = false;
        refreshState();
        break;
    case proto::FrameType::RateLimit:
        if (const auto limit = proto::decodeRateLimit(event.frame.payload)) {
            remoteRateLimit_ = *limit;
        } else {
            failProtocol("malformed RateLimit message");
        }
        break;
    case proto::FrameType::Abort:
        handleAbort(event.frame);
        break;
    default:
        onFrame(event.channel, event.frame);
        break;
    }
    // Only now is the frame out of memory: this is what releases the receive backpressure.
    event.frame.payload = {};
    event.channel->consumed(payloadBytes);
}

void SessionBase::handleAbort(const proto::Frame &frame) {
    const auto message = proto::decodeAbort(frame.payload);
    if (!message) {
        failProtocol("malformed Abort message");
        return;
    }
    switch (message->code) {
    case TransferError::CancelledByPeer:
        finish(TransferState::Cancelled, TransferError::CancelledByPeer, message->message, false);
        break;
    case TransferError::Rejected:
        finish(TransferState::Cancelled, TransferError::Rejected, message->message, false);
        break;
    case TransferError::ShuttingDown:
    case TransferError::Disconnected:
        finish(TransferState::Failed, TransferError::Disconnected, "the peer went away: " + message->message,
               false);
        break;
    default:
        finish(TransferState::Failed, TransferError::RemoteError,
               std::string(toString(message->code)) + ": " + message->message, false);
        break;
    }
}

void SessionBase::handleClosed(Event &event) {
    if (event.channel == control_) {
        // Every regular ending is announced by a message on this stream first (OfferReply,
        // Complete, Abort), and messages precede the close: getting here means the peer is gone.
        finish(TransferState::Failed, errorFromTransport(event.reason, event.protocolViolation),
               event.protocolViolation ? "the peer sent an oversized frame"
                                       : "the control stream closed: " + std::string(toString(event.reason)),
               false);
        return;
    }
    const auto found = std::find(data_.begin(), data_.end(), event.channel);
    if (found == data_.end()) {
        return;
    }
    data_.erase(found);
    updateProgress(
        [&](Counters &counters) { counters.activeStreams = static_cast<std::uint32_t>(data_.size()); });
    if (event.protocolViolation) {
        failProtocol("the peer sent an oversized frame");
        return;
    }
    const bool sessionGone = event.reason == TransportError::Disconnected || (peer_ && !peer_->isConnected());
    if (sessionGone) {
        finish(TransferState::Failed, TransferError::Disconnected, "the connection was lost", false);
        return;
    }
    if (event.reason == TransportError::None && direction_ == TransferDirection::Receive) {
        return; // the sender retired a stream it no longer needs
    }
    // The stream was reset but the session is up: the peer is ending the transfer and says why on
    // the control stream. Streams are independent, so that message may arrive after this event.
    if (!dataLost_) {
        dataLost_ = true;
        dataLostDeadline_ = Clock::now() + kDataLossGrace;
    }
}

void SessionBase::onChannelAttached(const std::shared_ptr<Channel> &channel) {
    channel->abort();
}
void SessionBase::onRateLimitChanged(std::uint64_t /*bytesPerSec*/) {}
void SessionBase::onFinishing(TransferState /*state*/, TransferError /*error*/) {}

void SessionBase::sendControl(std::vector<std::uint8_t> frame) {
    if (control_) {
        control_->enqueue(std::move(frame));
    }
}

// ---------------------------------------------------------------------------------------------------
// Requests from the API
// ---------------------------------------------------------------------------------------------------

void SessionBase::pauseRequest() {
    pauseRequested_.store(true, std::memory_order_release);
    wake();
}

void SessionBase::resumeRequest() {
    pauseRequested_.store(false, std::memory_order_release);
    wake();
}

void SessionBase::cancelRequest() {
    cancelRequested_.store(true, std::memory_order_release);
    wake();
}

void SessionBase::setRateLimitRequest(std::uint64_t bytesPerSec) {
    rateLimit_.store(bytesPerSec, std::memory_order_release);
    wake();
}

void SessionBase::applyRequests() {
    const bool wantPause = pauseRequested_.load(std::memory_order_acquire);
    if (wantPause != appliedLocalPause_) {
        appliedLocalPause_ = wantPause;
        refreshState();
    }
    // Sent separately from the state change: a pause asked before the control stream exists is
    // announced as soon as it does.
    if (control_ && sentLocalPause_ != appliedLocalPause_) {
        sentLocalPause_ = appliedLocalPause_;
        control_->enqueue(
            proto::encodeEmpty(sentLocalPause_ ? proto::FrameType::Pause : proto::FrameType::Resume));
    }
    const std::uint64_t limit = rateLimit_.load(std::memory_order_acquire);
    if (limit != appliedRateLimit_) {
        appliedRateLimit_ = limit;
        onRateLimitChanged(limit);
    }
}

// ---------------------------------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------------------------------

void SessionBase::setNaturalState(TransferState state) {
    naturalState_ = state;
    refreshState();
}

void SessionBase::refreshState() {
    if (done_) {
        return;
    }
    const TransferState shown =
        (naturalState_ == TransferState::Transferring && paused()) ? TransferState::Paused : naturalState_;
    {
        std::lock_guard lock(mutex_);
        if (state_ == shown) {
            return;
        }
        state_ = shown;
        const Clock::time_point now = Clock::now();
        const bool nowActive = shown == TransferState::Transferring;
        if (nowActive && !active_) {
            active_ = true;
            activeSince_ = now;
            samples_.clear();
            samples_.emplace_back(now, sessionBytes_);
        } else if (!nowActive && active_) {
            active_ = false;
            activeTime_ += now - activeSince_;
        }
    }
    notifyState(shown, TransferError::None);
}

void SessionBase::finish(TransferState state, TransferError error, std::string message, bool notifyPeer) {
    if (done_) {
        return;
    }
    if (state == TransferState::Failed && error == TransferError::Disconnected &&
        direction_ == TransferDirection::Send && naturalState_ == TransferState::Verifying) {
        // Handing the final block to the transport does not prove that the receiver committed it.
        // Preserve that uncertainty when its Complete message cannot reach us.
        error = TransferError::CompletionUnconfirmed;
        message = "all blocks were sent, but receiver completion was not confirmed: " + message;
    }
    done_ = true;
    onFinishing(state, error);

    if (control_) {
        if (notifyPeer && state != TransferState::Completed) {
            proto::AbortMsg abort;
            // CompletionUnconfirmed describes local knowledge, not a new wire-protocol error.
            const TransferError peerError =
                error == TransferError::CompletionUnconfirmed ? TransferError::Disconnected : error;
            abort.code = state == TransferState::Cancelled
                             ? (error == TransferError::Rejected ? TransferError::Rejected
                                                                 : TransferError::CancelledByPeer)
                             : peerError;
            abort.message = message;
            control_->enqueue(proto::encodeAbort(abort));
        }
        // Graceful: what is queued (the Abort above, or a Complete) is delivered before the close.
        control_->closeWhenDrained();
    }
    for (const std::shared_ptr<Channel> &channel : data_) {
        if (state != TransferState::Completed) {
            channel->abort();
        } else if (direction_ == TransferDirection::Send) {
            channel->closeWhenDrained();
        }
        // A receiver that completed leaves its data streams to the sender, which closes them when
        // it reads Complete: closing them here could reach the sender before that message does.
    }
    control_.reset();
    data_.clear();

    {
        std::lock_guard lock(mutex_);
        if (active_) {
            active_ = false;
            activeTime_ += Clock::now() - activeSince_;
        }
        state_ = state;
        error_ = error;
        errorMessage_ = std::move(message);
        counters_.activeStreams = 0;
    }
    maybeReportProgress(true);
    notifyState(state, error);
    {
        std::lock_guard lock(mutex_);
        finishedPublished_ = true;
    }
    finishedCv_.notify_all();
}

void SessionBase::notifyState(TransferState state, TransferError error) {
    std::function<void(TransferState, TransferError)> callback;
    {
        std::lock_guard lock(mutex_);
        callback = callbacks_.onStateChanged;
    }
    if (callback) {
        callback(state, error);
    }
}

void SessionBase::maybeReportProgress(bool force) {
    if (!force && !progressDirty_) {
        return;
    }
    const Clock::time_point now = Clock::now();
    if (!force && now - lastProgressReport_ < config().progressInterval) {
        return;
    }
    progressDirty_ = false;
    lastProgressReport_ = now;
    std::function<void(const ProgressSnapshot &)> callback;
    ProgressSnapshot snapshot;
    {
        std::lock_guard lock(mutex_);
        callback = callbacks_.onProgress;
        if (!callback) {
            return;
        }
        snapshot = snapshotLocked(now);
    }
    callback(snapshot);
}

void SessionBase::noteTransferred(std::uint64_t bytes) {
    std::lock_guard lock(mutex_);
    sessionBytes_ += bytes;
    const Clock::time_point now = Clock::now();
    if (samples_.empty() || now - samples_.back().first >= kSampleSpacing) {
        samples_.emplace_back(now, sessionBytes_);
    }
    // Keep one sample older than the window: it is the baseline the instant speed is measured from.
    while (samples_.size() > 2 && samples_[1].first <= now - kSpeedWindow) {
        samples_.pop_front();
    }
}

void SessionBase::setOffer(TransferOffer offer) {
    std::lock_guard lock(mutex_);
    offer_ = std::move(offer);
}

void SessionBase::setManifest(std::shared_ptr<const Manifest> manifest) {
    std::lock_guard lock(mutex_);
    manifest_ = std::move(manifest);
}

// ---------------------------------------------------------------------------------------------------
// The TransferSession surface
// ---------------------------------------------------------------------------------------------------

cytransport::PeerId SessionBase::remotePeerIdValue() const {
    return peer_ ? peer_->remotePeerId() : cytransport::PeerId{};
}

TransferOffer SessionBase::offerValue() const {
    std::lock_guard lock(mutex_);
    return offer_;
}

std::shared_ptr<const Manifest> SessionBase::manifestValue() const {
    std::lock_guard lock(mutex_);
    return manifest_;
}

TransferState SessionBase::stateValue() const {
    std::lock_guard lock(mutex_);
    return state_;
}

TransferError SessionBase::errorValue() const {
    std::lock_guard lock(mutex_);
    return error_;
}

std::string SessionBase::errorMessageValue() const {
    std::lock_guard lock(mutex_);
    return errorMessage_;
}

bool SessionBase::isFinishedNow() const {
    std::lock_guard lock(mutex_);
    return isFinished(state_);
}

ProgressSnapshot SessionBase::progressValue() const {
    std::lock_guard lock(mutex_);
    return snapshotLocked(Clock::now());
}

ProgressSnapshot SessionBase::snapshotLocked(Clock::time_point now) const {
    ProgressSnapshot snapshot;
    snapshot.state = state_;
    snapshot.error = error_;
    snapshot.bytesTotal = counters_.bytesTotal;
    snapshot.bytesTransferred = counters_.bytesDone;
    snapshot.bytesResumed = counters_.bytesResumed;
    snapshot.blocksTotal = counters_.blocksTotal;
    snapshot.blocksTransferred = counters_.blocksDone;
    snapshot.blocksResumed = counters_.blocksResumed;
    snapshot.wireBytes = counters_.wireBytes;
    snapshot.bytesHashed = counters_.bytesHashed;
    snapshot.filesTotal = counters_.filesTotal;
    snapshot.filesCompleted = counters_.filesCompleted;
    snapshot.currentFile = counters_.currentFile;
    snapshot.activeStreams = counters_.activeStreams;
    snapshot.bandwidthLimitBytesPerSec = counters_.bandwidthLimit;
    snapshot.linkMode = counters_.linkMode;
    snapshot.elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - created_);

    const Clock::duration activeTime = activeTime_ + (active_ ? now - activeSince_ : Clock::duration::zero());
    const double activeSeconds = toSeconds(activeTime);
    const double averageBytesPerSec =
        activeSeconds > 0.0 ? static_cast<double>(sessionBytes_) / activeSeconds : 0.0;

    double instantBytesPerSec = 0.0;
    if (active_) {
        while (samples_.size() > 1 && samples_[1].first <= now - kSpeedWindow) {
            samples_.pop_front();
        }
        if (!samples_.empty()) {
            const double window = toSeconds(now - samples_.front().first);
            // Too short a window says nothing yet: fall back on the average.
            instantBytesPerSec = window >= 0.05
                                     ? static_cast<double>(sessionBytes_ - samples_.front().second) / window
                                     : averageBytesPerSec;
        }
    }
    snapshot.averageSpeedMBps = averageBytesPerSec / kBytesPerMegabyte;
    snapshot.instantSpeedMBps = instantBytesPerSec / kBytesPerMegabyte;

    if (state_ == TransferState::Transferring && instantBytesPerSec > 0.0 &&
        counters_.bytesTotal >= counters_.bytesDone) {
        const double remaining = static_cast<double>(counters_.bytesTotal - counters_.bytesDone);
        snapshot.estimatedTimeRemaining =
            std::chrono::seconds{static_cast<std::int64_t>(std::ceil(remaining / instantBytesPerSec))};
    }
    return snapshot;
}

void SessionBase::setCallbacksValue(SessionCallbacks callbacks) {
    SessionCallbacks previous;
    {
        std::lock_guard lock(mutex_);
        previous = std::move(callbacks_);
        callbacks_ = std::move(callbacks);
    }
    // `previous` is destroyed here, outside the lock: it may own objects with destructors of their own.
}

bool SessionBase::waitFinished(std::chrono::milliseconds timeout) const {
    std::unique_lock lock(mutex_);
    return finishedCv_.wait_for(lock, timeout, [this] { return finishedPublished_; });
}

} // namespace cypsend::detail
