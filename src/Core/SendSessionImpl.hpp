#pragma once

/// @file SendSessionImpl.hpp
/// The sending side of a transfer.
///
///   Preparing         scan the sources, hash every block               state Pending
///   AwaitingReply     Hello + Offer sent on the control stream         state Negotiating
///   AwaitingBitfield  manifest sent, waiting for the resume bitfield   state Negotiating
///   Sending           missing blocks spread over the data streams      state Transferring / Paused
///   AwaitingComplete  every block handed to the transport              state Verifying

#include "ManifestBuilder.hpp"
#include "PlatformFile.hpp"
#include "SessionBase.hpp"

#include <CyPSend/Bitfield.hpp>
#include <CyPSend/TokenBucket.hpp>

#include <deque>
#include <filesystem>
#include <limits>
#include <map>
#include <mutex>
#include <vector>

namespace cypsend::detail {

class SendSessionImpl final : public SessionFacade<SendSession> {
public:
    SendSessionImpl(std::shared_ptr<cytransport::IPeerSession> peer, std::shared_ptr<ManagerShared> shared,
                    SendRequest request);

    [[nodiscard]] std::vector<std::filesystem::path> sources() const override;

protected:
    void onStart() override;
    void onFrame(const std::shared_ptr<Channel> &channel, proto::Frame &frame) override;
    [[nodiscard]] Clock::time_point onStep(Clock::time_point now) override;
    void onFinishing(TransferState state, TransferError error) override;

private:
    enum class Phase { Preparing, AwaitingReply, AwaitingBitfield, Sending, AwaitingComplete };

    void handleOfferReply(const proto::Frame &frame);
    void handleBitfield(const proto::Frame &frame);
    void handleNack(const proto::Frame &frame);

    void feedManifest();
    [[nodiscard]] Clock::time_point stepSending(Clock::time_point now);
    void refreshPolicy(Clock::time_point now);
    [[nodiscard]] bool ensureStreams();
    /// Reads the next block to send and queues its frame on `channel`. Returns false when there is
    /// no block left, or when reading failed (the session is then finished).
    [[nodiscard]] bool loadNextBlock(Channel &channel);
    [[nodiscard]] bool tryCompression(std::size_t entryIndex);
    void noteCompression(bool worthwhile);
    [[nodiscard]] std::uint64_t blocksLeft() const noexcept;

    const SendRequest request_;

    Phase phase_{Phase::Preparing};
    std::shared_ptr<const Manifest> manifest_;
    std::vector<std::filesystem::path> localPaths_;
    std::vector<std::uint8_t> manifestBytes_;
    std::size_t manifestOffset_{0};

    /// Blocks the receiver holds or that were handed to a stream. A clear bit is a block to send.
    Bitfield sent_;
    std::size_t scan_{0};
    std::deque<std::uint64_t> retries_;
    std::map<std::uint64_t, std::uint32_t> nacks_;
    std::vector<std::uint64_t> entryBlocksLeft_;

    File source_;
    std::size_t sourceEntry_{std::numeric_limits<std::size_t>::max()};
    std::vector<std::uint8_t> readBuffer_;
    std::vector<std::uint8_t> compressed_;

    std::shared_ptr<ICompressor> compressor_;
    std::size_t compressionEntry_{std::numeric_limits<std::size_t>::max()};
    std::uint32_t compressionSkip_{0};
    std::uint32_t compressionBackoff_{0};

    LinkPolicy policy_;
    Clock::time_point policyRefreshed_{};
    bool policyKnown_{false};
    TokenBucket bucket_;
};

} // namespace cypsend::detail
