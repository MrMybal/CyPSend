#include "Channel.hpp"

#include <algorithm>
#include <utility>

namespace cypsend::detail {

using cytransport::TransportError;

std::shared_ptr<Channel> Channel::create(std::shared_ptr<cytransport::IStream> stream,
                                         std::size_t receiveHighWater, bool autoPump) {
    return std::shared_ptr<Channel>(new Channel(std::move(stream), receiveHighWater, autoPump));
}

Channel::Channel(std::shared_ptr<cytransport::IStream> stream, std::size_t receiveHighWater, bool autoPump)
    : stream_(std::move(stream)), receiveHighWater_(std::max<std::size_t>(receiveHighWater, 64 * 1024)),
      autoPump_(autoPump) {}

void Channel::setSink(std::weak_ptr<IChannelSink> sink) {
    std::lock_guard lock(sinkMutex_);
    sink_ = std::move(sink);
}

std::shared_ptr<IChannelSink> Channel::sink() const {
    std::lock_guard lock(sinkMutex_);
    return sink_.lock();
}

void Channel::start() {
    // The callbacks own the channel until the stream closes: a transfer that is finishing can drop
    // its handle while a last frame is still waiting for the stream to become writable. The cycle
    // (channel -> stream -> callbacks -> channel) is broken by the transport, which destroys the
    // callbacks after onClosed.
    cytransport::StreamCallbacks callbacks;
    callbacks.onData = [self = shared_from_this()](std::span<const std::uint8_t> data) {
        self->handleData(data);
    };
    callbacks.onWritable = [self = shared_from_this()]() { self->handleWritable(); };
    callbacks.onClosed = [self = shared_from_this()](TransportError reason) { self->handleClosed(reason); };
    stream_->setCallbacks(std::move(callbacks));
}

// --- Receiving -------------------------------------------------------------------------------------

void Channel::handleData(std::span<const std::uint8_t> data) {
    if (violation_.load(std::memory_order_acquire)) {
        return;
    }
    const auto self = shared_from_this();
    std::size_t delivered = 0;
    const bool ok = parser_.feed(data, [&](proto::Frame &&frame) {
        // Looked up per frame: a sink may hand the channel over to another one mid-buffer.
        if (const auto target = sink()) {
            delivered += frame.payload.size();
            {
                std::lock_guard lock(rxMutex_);
                pendingBytes_ += frame.payload.size();
            }
            target->onChannelFrame(self, std::move(frame));
        }
    });
    if (!ok) {
        violation_.store(true, std::memory_order_release);
        stream_->abort();
        return;
    }
    if (delivered != 0) {
        std::lock_guard lock(rxMutex_);
        if (!readPaused_ && pendingBytes_ >= receiveHighWater_) {
            readPaused_ = true;
            stream_->setReadEnabled(false);
        }
    }
}

void Channel::consumed(std::size_t payloadBytes) {
    std::lock_guard lock(rxMutex_);
    pendingBytes_ -= std::min(pendingBytes_, payloadBytes);
    if (readPaused_ && pendingBytes_ <= receiveHighWater_ / 2) {
        readPaused_ = false;
        stream_->setReadEnabled(true);
    }
}

void Channel::handleClosed(TransportError reason) {
    closed_.store(true, std::memory_order_release);
    {
        std::lock_guard lock(txMutex_);
        queue_.clear();
        queuedBytes_.store(0, std::memory_order_release);
    }
    if (const auto target = sink()) {
        target->onChannelClosed(shared_from_this(), reason, violation_.load(std::memory_order_acquire));
    }
}

// --- Sending ---------------------------------------------------------------------------------------

void Channel::enqueue(std::vector<std::uint8_t> frame) {
    if (frame.empty() || isClosed()) {
        return;
    }
    std::lock_guard lock(txMutex_);
    if (closeWhenDrained_) {
        return; // the channel is closing: nothing may follow the last frame
    }
    queuedBytes_.fetch_add(frame.size(), std::memory_order_acq_rel);
    queue_.push_back(Outgoing{std::move(frame), 0});
    if (autoPump_) {
        pumpLocked(nullptr, TokenBucket::Clock::time_point{}, nullptr);
    }
}

PumpResult Channel::pump(TokenBucket *bucket, TokenBucket::Clock::time_point now, std::uint64_t *bytesSent) {
    std::lock_guard lock(txMutex_);
    return pumpLocked(bucket, now, bytesSent);
}

PumpResult Channel::pumpLocked(TokenBucket *bucket, TokenBucket::Clock::time_point now,
                               std::uint64_t *bytesSent) {
    if (isClosed()) {
        return PumpResult::Closed;
    }
    const bool limited = bucket != nullptr && !bucket->unlimited();
    while (!queue_.empty()) {
        Outgoing &front = queue_.front();
        const std::size_t remaining = front.bytes.size() - front.offset;
        std::size_t slice = std::min(remaining, kSendSlice);
        if (limited) {
            // Wait for a reasonable piece rather than trickling a few bytes per wake-up.
            const std::uint64_t minimum =
                std::min<std::uint64_t>(slice, std::min<std::uint64_t>(bucket->burst(), kMinThrottledSlice));
            if (bucket->available(now) < minimum) {
                return PumpResult::Throttled;
            }
            slice = static_cast<std::size_t>(bucket->take(slice, now));
        }
        const cytransport::Status status =
            stream_->send(std::span<const std::uint8_t>(front.bytes.data() + front.offset, slice));
        if (!status) {
            if (limited) {
                bucket->refund(slice);
            }
            if (status.error() == TransportError::BufferFull) {
                return PumpResult::Blocked;
            }
            // StreamClosed or Disconnected: onClosed follows and reports it to the sink.
            return PumpResult::Closed;
        }
        front.offset += slice;
        queuedBytes_.fetch_sub(slice, std::memory_order_acq_rel);
        if (bytesSent != nullptr) {
            *bytesSent += slice;
        }
        if (front.offset == front.bytes.size()) {
            queue_.pop_front();
        }
    }
    if (closeWhenDrained_ && !closeIssued_) {
        closeIssued_ = true;
        stream_->close();
    }
    return PumpResult::Drained;
}

void Channel::handleWritable() {
    {
        // A closing channel drains by itself, whoever pumped it before.
        std::lock_guard lock(txMutex_);
        if (autoPump_ || closeWhenDrained_) {
            pumpLocked(nullptr, TokenBucket::Clock::time_point{}, nullptr);
        }
    }
    if (const auto target = sink()) {
        target->onChannelWritable(shared_from_this());
    }
}

void Channel::closeWhenDrained() {
    std::lock_guard lock(txMutex_);
    if (closeWhenDrained_) {
        return;
    }
    closeWhenDrained_ = true;
    if (queue_.empty() && !closeIssued_) {
        closeIssued_ = true;
        stream_->close();
    }
    // Otherwise the queue empties through pump(): from onWritable for an auto-pumped channel.
}

void Channel::abort() {
    {
        std::lock_guard lock(txMutex_);
        queue_.clear();
        queuedBytes_.store(0, std::memory_order_release);
        closeIssued_ = true;
    }
    stream_->abort();
}

} // namespace cypsend::detail
