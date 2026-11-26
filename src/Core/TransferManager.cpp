#include <CyPSend/TransferManager.hpp>

#include "Channel.hpp"
#include "Messages.hpp"
#include "ReceiveSessionImpl.hpp"
#include "SendSessionImpl.hpp"
#include "SessionBase.hpp"
#include "WorkerThread.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace cypsend {

using detail::Channel;
using detail::ReceiveSessionImpl;
using detail::SendSessionImpl;
using detail::SessionBase;

// ---------------------------------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------------------------------

class TransferManager::Impl : public std::enable_shared_from_this<TransferManager::Impl> {
public:
    explicit Impl(TransferConfig config)
        : shared(std::make_shared<detail::ManagerShared>(std::move(config))) {}

    /// A stream a peer opened with "cypsend/1.0" and that has not said yet, with its Hello, which
    /// transfer it belongs to.
    class PendingStream final : public detail::IChannelSink {
    public:
        PendingStream(std::weak_ptr<Impl> manager, std::shared_ptr<cytransport::IPeerSession> peer)
            : manager_(std::move(manager)), peer_(std::move(peer)) {}

        void onChannelFrame(const std::shared_ptr<Channel> &channel, proto::Frame &&frame) override;
        void onChannelWritable(const std::shared_ptr<Channel> &) override {}
        void onChannelClosed(const std::shared_ptr<Channel> &channel, cytransport::TransportError,
                             bool) override;

    private:
        std::weak_ptr<Impl> manager_;
        std::shared_ptr<cytransport::IPeerSession> peer_;
        bool handled_{false};
    };

    /// A running session: the object, the handle given to applications and the thread driving it.
    struct Slot {
        std::shared_ptr<SessionBase> base;
        std::shared_ptr<TransferSession> handle;
        detail::WorkerThread thread;
    };

    void onIncomingStream(const std::shared_ptr<cytransport::IPeerSession> &peer,
                          const std::shared_ptr<cytransport::IStream> &stream);
    void startReceive(const std::shared_ptr<cytransport::IPeerSession> &peer,
                      const std::shared_ptr<Channel> &channel, const TransferId &id);
    void attachData(const std::shared_ptr<cytransport::IPeerSession> &peer,
                    const std::shared_ptr<Channel> &channel, const TransferId &id);
    void forgetPending(const std::shared_ptr<Channel> &channel);
    void reap();
    void shutdown();

    template <class Session>
    [[nodiscard]] static detail::WorkerThread startWorker(const std::shared_ptr<Session> &session) {
        return detail::WorkerThread([session](detail::StopToken stop) { session->run(std::move(stop)); });
    }

    const std::shared_ptr<detail::ManagerShared> shared;

    std::mutex mutex;
    bool shuttingDown{false};
    std::vector<Slot> slots;
    std::map<TransferId, std::weak_ptr<ReceiveSessionImpl>> receiving;
    std::vector<std::pair<std::shared_ptr<Channel>, std::shared_ptr<PendingStream>>> pending;
    std::vector<std::weak_ptr<cytransport::ITransportBackend>> backends;
};

// ---------------------------------------------------------------------------------------------------
// Incoming streams
// ---------------------------------------------------------------------------------------------------

void TransferManager::Impl::onIncomingStream(const std::shared_ptr<cytransport::IPeerSession> &peer,
                                             const std::shared_ptr<cytransport::IStream> &stream) {
    reap();
    auto channel = Channel::create(stream, shared->config.receiveBufferBytes, true);
    auto sink = std::make_shared<PendingStream>(weak_from_this(), peer);
    {
        std::lock_guard lock(mutex);
        if (shuttingDown) {
            stream->abort();
            return;
        }
        pending.emplace_back(channel, sink);
    }
    channel->setSink(sink);
    // Outside the lock: the stream may deliver what it buffered from inside this call.
    channel->start();
}

void TransferManager::Impl::PendingStream::onChannelFrame(const std::shared_ptr<Channel> &channel,
                                                          proto::Frame &&frame) {
    channel->consumed(frame.payload.size());
    if (handled_) {
        return;
    }
    handled_ = true;
    const auto manager = manager_.lock();
    if (!manager) {
        channel->abort();
        return;
    }
    const auto hello =
        frame.type == proto::FrameType::Hello ? proto::decodeHello(frame.payload) : std::nullopt;
    if (!hello) {
        channel->abort();
    } else if (hello->versionMajor != kProtocolVersionMajor) {
        proto::AbortMsg abort;
        abort.code = TransferError::PeerUnsupported;
        abort.message = "this peer speaks cypsend " + std::to_string(kProtocolVersionMajor) + ".x";
        channel->enqueue(proto::encodeAbort(abort));
        channel->closeWhenDrained();
    } else if (hello->role == proto::StreamRole::Control) {
        manager->startReceive(peer_, channel, hello->transferId);
    } else {
        manager->attachData(peer_, channel, hello->transferId);
    }
    manager->forgetPending(channel);
}

void TransferManager::Impl::PendingStream::onChannelClosed(const std::shared_ptr<Channel> &channel,
                                                           cytransport::TransportError, bool) {
    if (const auto manager = manager_.lock()) {
        manager->forgetPending(channel);
    }
}

void TransferManager::Impl::forgetPending(const std::shared_ptr<Channel> &channel) {
    // The entry is destroyed after the lock is released: it may hold the last reference to a sink.
    std::pair<std::shared_ptr<Channel>, std::shared_ptr<PendingStream>> removed;
    std::lock_guard lock(mutex);
    const auto found = std::find_if(pending.begin(), pending.end(),
                                    [&](const auto &entry) { return entry.first == channel; });
    if (found != pending.end()) {
        removed = std::move(*found);
        pending.erase(found);
    }
}

void TransferManager::Impl::startReceive(const std::shared_ptr<cytransport::IPeerSession> &peer,
                                         const std::shared_ptr<Channel> &channel, const TransferId &id) {
    auto session = std::make_shared<ReceiveSessionImpl>(id, peer, shared, channel);
    std::lock_guard lock(mutex);
    const auto existing = receiving.find(id);
    if (shuttingDown || (existing != receiving.end() && !existing->second.expired())) {
        channel->abort();
        return;
    }
    // From here on the frames of the control stream go to the session: the Offer that follows the
    // Hello in the same buffer is already one of them.
    channel->setSink(std::weak_ptr<detail::IChannelSink>(session));
    receiving[id] = session;
    Slot slot;
    slot.base = session;
    slot.handle = session;
    slot.thread = startWorker(session);
    slots.push_back(std::move(slot));
}

void TransferManager::Impl::attachData(const std::shared_ptr<cytransport::IPeerSession> &peer,
                                       const std::shared_ptr<Channel> &channel, const TransferId &id) {
    std::shared_ptr<ReceiveSessionImpl> session;
    {
        std::lock_guard lock(mutex);
        const auto found = receiving.find(id);
        if (found != receiving.end()) {
            session = found->second.lock();
        }
    }
    // A data stream must come from the peer that owns the transfer: ids are not secrets.
    if (!session || !(session->remotePeerId() == peer->remotePeerId())) {
        channel->abort();
        return;
    }
    channel->setSink(std::weak_ptr<detail::IChannelSink>(session));
    session->attachDataChannel(channel);
}

// ---------------------------------------------------------------------------------------------------
// Session bookkeeping
// ---------------------------------------------------------------------------------------------------

void TransferManager::Impl::reap() {
    // Slots whose worker has returned are joined and released here, on a thread that is never the
    // worker itself: a worker only reaches this code from a callback, while it is still running.
    std::vector<Slot> finished;
    {
        std::lock_guard lock(mutex);
        for (auto it = slots.begin(); it != slots.end();) {
            if (it->base->workerExited()) {
                finished.push_back(std::move(*it));
                it = slots.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = receiving.begin(); it != receiving.end();) {
            const auto session = it->second.lock();
            it = (!session || session->workerExited()) ? receiving.erase(it) : std::next(it);
        }
    }
    finished.clear();
}

void TransferManager::Impl::shutdown() {
    std::vector<Slot> running;
    std::vector<std::pair<std::shared_ptr<Channel>, std::shared_ptr<PendingStream>>> waiting;
    std::vector<std::weak_ptr<cytransport::ITransportBackend>> attached;
    {
        std::lock_guard lock(mutex);
        shuttingDown = true;
        running.swap(slots);
        waiting.swap(pending);
        attached.swap(backends);
        receiving.clear();
    }
    for (const auto &weak : attached) {
        if (const auto backend = weak.lock()) {
            backend->unregisterProtocolHandler(kProtocolId);
        }
    }
    for (const auto &entry : waiting) {
        entry.first->abort();
    }
    for (Slot &slot : running) {
        slot.base->requestShutdown();
        slot.thread.request_stop();
    }
    for (Slot &slot : running) {
        if (!slot.thread.joinable()) {
            continue;
        }
        if (slot.thread.get_id() == std::this_thread::get_id()) {
            slot.thread.detach(); // called from a session callback: cannot wait for itself
        } else {
            slot.thread.join();
        }
    }
}

// ---------------------------------------------------------------------------------------------------
// TransferManager
// ---------------------------------------------------------------------------------------------------

TransferManager::TransferManager(TransferConfig config) : impl_(std::make_shared<Impl>(std::move(config))) {}

TransferManager::~TransferManager() {
    impl_->shutdown();
}

const TransferConfig &TransferManager::config() const noexcept {
    return impl_->shared->config;
}

cytransport::Status TransferManager::attach(const std::shared_ptr<cytransport::ITransportBackend> &backend) {
    if (!backend) {
        return cytransport::TransportError::InvalidArgument;
    }
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->shuttingDown) {
            return cytransport::TransportError::ShuttingDown;
        }
    }
    const cytransport::Status status = backend->registerProtocolHandler(
        kProtocolId,
        [weak = std::weak_ptr<Impl>(impl_)](const std::shared_ptr<cytransport::IPeerSession> &peer,
                                            const std::shared_ptr<cytransport::IStream> &stream) {
            if (const auto impl = weak.lock()) {
                impl->onIncomingStream(peer, stream);
            } else {
                stream->abort();
            }
        });
    if (status) {
        std::lock_guard lock(impl_->mutex);
        impl_->backends.emplace_back(backend);
    }
    return status;
}

void TransferManager::detach(const std::shared_ptr<cytransport::ITransportBackend> &backend) {
    if (!backend) {
        return;
    }
    bool wasAttached = false;
    {
        std::lock_guard lock(impl_->mutex);
        auto &backends = impl_->backends;
        const auto found = std::find_if(backends.begin(), backends.end(),
                                        [&](const auto &weak) { return weak.lock() == backend; });
        if (found != backends.end()) {
            backends.erase(found);
            wasAttached = true;
        }
    }
    if (wasAttached) {
        backend->unregisterProtocolHandler(kProtocolId);
    }
}

void TransferManager::setOnIncomingOffer(IncomingOfferHandler handler) {
    IncomingOfferHandler previous;
    {
        std::lock_guard lock(impl_->shared->mutex);
        previous = std::move(impl_->shared->offerHandler);
        impl_->shared->offerHandler = std::move(handler);
    }
}

std::shared_ptr<SendSession> TransferManager::send(const std::shared_ptr<cytransport::IPeerSession> &session,
                                                   SendRequest request) {
    impl_->reap();
    const bool noSources = request.paths.empty();
    auto sender = std::make_shared<SendSessionImpl>(session, impl_->shared, std::move(request));
    if (!session) {
        sender->failBeforeStart(TransferError::InvalidArgument, "no transport session was given");
        return sender;
    }
    if (noSources) {
        sender->failBeforeStart(TransferError::InvalidArgument, "nothing to send");
        return sender;
    }
    if (!impl_->shared->config.hasherFactory) {
        sender->failBeforeStart(TransferError::NoHasher, "TransferConfig::hasherFactory is empty");
        return sender;
    }
    std::lock_guard lock(impl_->mutex);
    if (impl_->shuttingDown) {
        sender->failBeforeStart(TransferError::ShuttingDown, "the transfer manager was shut down");
        return sender;
    }
    Impl::Slot slot;
    slot.base = sender;
    slot.handle = sender;
    slot.thread = Impl::startWorker(sender);
    impl_->slots.push_back(std::move(slot));
    return sender;
}

std::shared_ptr<SendSession> TransferManager::send(const std::shared_ptr<cytransport::IPeerSession> &session,
                                                   const std::filesystem::path &path) {
    SendRequest request;
    request.paths.push_back(path);
    return send(session, std::move(request));
}

std::vector<std::shared_ptr<TransferSession>> TransferManager::activeSessions() const {
    impl_->reap();
    std::vector<std::shared_ptr<TransferSession>> sessions;
    std::lock_guard lock(impl_->mutex);
    for (const Impl::Slot &slot : impl_->slots) {
        if (!slot.base->isFinishedNow()) {
            sessions.push_back(slot.handle);
        }
    }
    return sessions;
}

void TransferManager::shutdown() {
    impl_->shutdown();
}

} // namespace cypsend
