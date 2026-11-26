#pragma once

/// @file ReceiveSessionImpl.hpp
/// The receiving side of a transfer.
///
///   AwaitingOffer     control stream accepted, Hello read              state Pending
///   AwaitingDecision  offer handed to the application                  state Negotiating
///   AwaitingManifest  offer accepted, manifest arriving in pieces      state Negotiating
///   Receiving         bitfield sent; blocks verified, written, saved   state Transferring / Paused
///                     last file being re-read and moved in place       state Verifying
///
/// Every file is written to "<name>.cypsend.part" with a "<name>.cypsend.state" next to it, and
/// takes its final name only once it is complete and verified.

#include "PlatformFile.hpp"
#include "SessionBase.hpp"

#include <CyPSend/Bitfield.hpp>

#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace cypsend::detail {

class ReceiveSessionImpl final : public SessionFacade<ReceiveSession> {
public:
    ReceiveSessionImpl(TransferId id, std::shared_ptr<cytransport::IPeerSession> peer,
                       std::shared_ptr<ManagerShared> shared, std::shared_ptr<Channel> control);

    void accept(std::filesystem::path destinationDirectory) override;
    void reject(std::string reason) override;
    [[nodiscard]] std::filesystem::path destinationDirectory() const override;
    [[nodiscard]] std::vector<std::filesystem::path> receivedFiles() const override;

    /// Hands a data stream of this transfer to the session. Called by the manager on a backend
    /// thread; the channel is adopted on the worker thread.
    void attachDataChannel(const std::shared_ptr<Channel> &channel);

protected:
    void onStart() override;
    void onFrame(const std::shared_ptr<Channel> &channel, proto::Frame &frame) override;
    void onChannelAttached(const std::shared_ptr<Channel> &channel) override;
    [[nodiscard]] Clock::time_point onStep(Clock::time_point now) override;
    void onRateLimitChanged(std::uint64_t bytesPerSec) override;
    void onFinishing(TransferState state, TransferError error) override;

private:
    enum class Phase { AwaitingOffer, AwaitingDecision, AwaitingManifest, Receiving };
    enum class Decision { None, Accept, Reject };

    struct FileState {
        std::filesystem::path finalPath;
        std::filesystem::path partPath;
        std::filesystem::path statePath;
        std::uint64_t blocksLeft{0};
        bool committed{false}; ///< In place under its final name (or a directory that exists).
        bool hasPart{false};   ///< A part file exists on disk for this entry.
        bool dirty{false};     ///< Blocks were written since the state file was last saved.
    };

    void handleOffer(const proto::Frame &frame);
    void handleManifestPart(const proto::Frame &frame);
    void handleBlock(const proto::Frame &frame);

    void processDecision();
    void decline(TransferState state, TransferError error, const std::string &message);

    /// Maps the manifest onto the destination, finds what is already there and answers with the
    /// resume bitfield.
    void prepare();
    [[nodiscard]] bool resumeFromPart(std::size_t entryIndex);
    [[nodiscard]] bool matchesExistingFile(std::size_t entryIndex);
    [[nodiscard]] std::optional<Hash256> hashWholeFile(const std::filesystem::path &path,
                                                       std::uint64_t expectedSize);

    [[nodiscard]] File *openPart(std::size_t entryIndex);
    void closePart(std::size_t entryIndex);
    void rejectBlock(std::uint64_t index);
    [[nodiscard]] bool commitFile(std::size_t entryIndex);
    void completeIfDone();
    void saveStates(bool all);
    void fail(TransferError error, std::string message) {
        finish(TransferState::Failed, error, std::move(message));
    }

    Phase phase_{Phase::AwaitingOffer};

    // Decision of the application. Guarded by decisionMutex_.
    mutable std::mutex decisionMutex_;
    Decision decision_{Decision::None};
    std::filesystem::path decisionDirectory_;
    std::string decisionReason_;
    std::filesystem::path destination_;
    std::vector<std::filesystem::path> receivedFiles_;

    proto::OfferMsg offerMessage_;
    Clock::time_point offerDeadline_{};
    bool offerHasDeadline_{false};

    std::unique_ptr<IHasher> hasher_;
    std::shared_ptr<ICompressor> compressor_;
    std::vector<std::uint8_t> manifestBytes_;
    std::shared_ptr<const Manifest> manifest_;

    Bitfield have_;
    std::vector<FileState> files_;
    std::uint64_t committedCount_{0};
    std::vector<std::size_t> dirtyEntries_;
    std::map<std::uint64_t, std::uint32_t> rejections_;
    std::vector<std::pair<std::size_t, File>> openParts_;
    std::vector<std::uint8_t> scratch_;
    Clock::time_point lastStateSave_{};
    Clock::time_point lastMetrics_{};
};

} // namespace cypsend::detail
