#pragma once

/// @file Channel.hpp
/// One cytransport::IStream seen as a stream of frames, with backpressure in both directions.
///
/// Sending. Frames wait in a queue and are handed to the stream in slices. When the stream answers
/// BufferFull the channel stops and resumes on onWritable, so the queue of a data channel never
/// holds more than the one block its session put there: memory use does not depend on file size.
///
/// Receiving. Bytes are cut into frames on the backend thread and handed to the sink, which only
/// queues them for its worker. The channel counts the payload bytes that are queued but not yet
/// processed; above the high-water mark it disables reading on the stream, which makes the
/// transport push back on the sender. Reading resumes once the worker caught up.

#include "Messages.hpp"

#include <CyPSend/TokenBucket.hpp>

#include <CyTransport/IStream.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

namespace cypsend::detail {

class Channel;

/// Receives the events of a channel. Every method runs on a backend thread of the transport and
/// must not block.
class IChannelSink {
public:
    virtual ~IChannelSink() = default;

    virtual void onChannelFrame(const std::shared_ptr<Channel> &channel, proto::Frame &&frame) = 0;

    /// The stream accepts data again after a pump() returned Blocked.
    virtual void onChannelWritable(const std::shared_ptr<Channel> &channel) = 0;

    /// The stream is closed; no other event follows. `protocolViolation` is set when the channel
    /// itself reset the stream because the peer sent an oversized frame.
    virtual void onChannelClosed(const std::shared_ptr<Channel> &channel, cytransport::TransportError reason,
                                 bool protocolViolation) = 0;
};

enum class PumpResult {
    Drained,   ///< The queue is empty.
    Blocked,   ///< The stream is full: wait for onChannelWritable.
    Throttled, ///< The token bucket is empty: wait for it to refill.
    Closed,    ///< The stream is closed: nothing more will be sent.
};

class Channel : public std::enable_shared_from_this<Channel> {
public:
    /// Largest piece handed to IStream::send() in one call.
    static constexpr std::size_t kSendSlice = 64 * 1024;

    /// Smallest piece worth sending under a rate limit, unless the frame ends sooner.
    static constexpr std::size_t kMinThrottledSlice = 4 * 1024;

    /// @param receiveHighWater Queued payload bytes above which reading is disabled.
    /// @param autoPump         Send as soon as a frame is queued or the stream becomes writable.
    ///                         Used for control channels; data channels of a sender are pumped by
    ///                         the worker, which applies the rate limit.
    [[nodiscard]] static std::shared_ptr<Channel> create(std::shared_ptr<cytransport::IStream> stream,
                                                         std::size_t receiveHighWater, bool autoPump);

    /// Sets who receives the events. May be changed at any time, also from inside onChannelFrame:
    /// the frames that follow go to the new sink.
    void setSink(std::weak_ptr<IChannelSink> sink);

    /// Installs the callbacks of the stream. Data the stream buffered so far is delivered from here
    /// on, so the sink must be set first.
    void start();

    [[nodiscard]] bool isClosed() const noexcept { return closed_.load(std::memory_order_acquire); }

    // --- Sending ---------------------------------------------------------------------------------

    /// Queues one complete frame.
    void enqueue(std::vector<std::uint8_t> frame);

    /// Bytes queued and not yet accepted by the stream.
    [[nodiscard]] std::size_t queuedBytes() const noexcept {
        return queuedBytes_.load(std::memory_order_acquire);
    }

    /// Hands queued bytes to the stream until the queue is empty, the stream pushes back or the
    /// bucket runs dry. `bucket` may be null for no limit. `bytesSent` is incremented when given.
    PumpResult pump(TokenBucket *bucket, TokenBucket::Clock::time_point now,
                    std::uint64_t *bytesSent = nullptr);

    /// Closes the stream gracefully once everything queued has been accepted by it.
    void closeWhenDrained();

    /// Resets the stream at once, discarding what is queued.
    void abort();

    // --- Receiving -------------------------------------------------------------------------------

    /// Tells the channel that `payloadBytes` of delivered frames have been processed.
    void consumed(std::size_t payloadBytes);

private:
    struct Outgoing {
        std::vector<std::uint8_t> bytes;
        std::size_t offset{0};
    };

    Channel(std::shared_ptr<cytransport::IStream> stream, std::size_t receiveHighWater, bool autoPump);

    void handleData(std::span<const std::uint8_t> data);
    void handleWritable();
    void handleClosed(cytransport::TransportError reason);
    [[nodiscard]] std::shared_ptr<IChannelSink> sink() const;
    PumpResult pumpLocked(TokenBucket *bucket, TokenBucket::Clock::time_point now, std::uint64_t *bytesSent);

    const std::shared_ptr<cytransport::IStream> stream_;
    const std::size_t receiveHighWater_;
    const bool autoPump_;

    mutable std::mutex sinkMutex_;
    std::weak_ptr<IChannelSink> sink_;

    std::mutex txMutex_;
    std::deque<Outgoing> queue_;
    std::atomic<std::size_t> queuedBytes_{0};
    bool closeWhenDrained_{false};
    bool closeIssued_{false};

    std::mutex rxMutex_;
    std::size_t pendingBytes_{0};
    bool readPaused_{false};
    proto::FrameParser parser_;

    std::atomic<bool> closed_{false};
    std::atomic<bool> violation_{false};
};

} // namespace cypsend::detail
