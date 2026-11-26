#include "SendSessionImpl.hpp"

#include "ManifestCodec.hpp"

#include <algorithm>

namespace cypsend::detail {

namespace {

/// A block that failed its hash on the receiver this many times is not a transmission accident.
constexpr std::uint32_t kMaxBlockRetries = 3;

constexpr auto kPolicyInterval = std::chrono::milliseconds{500};

/// Manifest bytes kept queued on the control stream at any time.
constexpr std::size_t kManifestQueueTarget = 1024 * 1024;

} // namespace

SendSessionImpl::SendSessionImpl(std::shared_ptr<cytransport::IPeerSession> peer,
                                 std::shared_ptr<ManagerShared> shared, SendRequest request)
    : SessionFacade<SendSession>(TransferDirection::Send, makeTransferId(), std::move(peer),
                                 std::move(shared)),
      request_(std::move(request)) {
    TransferOffer offer;
    offer.id = id_;
    offer.name = request_.name;
    offer.senderName = config().localName;
    if (peer_) {
        offer.senderFingerprint = peer_->localPeerId();
    }
    setOffer(std::move(offer));
}

std::vector<std::filesystem::path> SendSessionImpl::sources() const {
    return request_.paths;
}

// ---------------------------------------------------------------------------------------------------
// Preparing: scan, hash, offer
// ---------------------------------------------------------------------------------------------------

void SendSessionImpl::onStart() {
    const std::unique_ptr<IHasher> blockHasher = config().hasherFactory();
    const std::unique_ptr<IHasher> fileHasher = config().hasherFactory();
    if (!blockHasher || !fileHasher) {
        finish(TransferState::Failed, TransferError::NoHasher, "the hasher factory returned no hasher",
               false);
        return;
    }

    ManifestBuildOptions options;
    options.name = request_.name;
    options.followSymlinks = config().followSymlinks;
    options.shouldStop = [this] { return stopRequested(); };
    options.onScanned = [this](const Manifest &scanned) {
        updateProgress([&](Counters &counters) {
            counters.bytesTotal = scanned.totalBytes;
            counters.filesTotal = scanned.fileCount;
        });
    };
    options.onProgress = [this](std::uint64_t bytesHashed, const std::string &currentPath) {
        updateProgress([&](Counters &counters) {
            counters.bytesHashed = bytesHashed;
            if (counters.currentFile != currentPath) {
                counters.currentFile = currentPath;
            }
        });
    };

    BuiltManifest built;
    const ManifestBuildResult result =
        buildManifest(request_.paths, options, *blockHasher, *fileHasher, built);
    if (result.stopped) {
        return; // the loop sees the cancel or shutdown request and finishes the session
    }
    if (!result.ok()) {
        finish(TransferState::Failed, result.error, result.message, false);
        return;
    }

    manifestBytes_ = serializeManifest(built.manifest);
    const Hash256 manifestHash = hashBytes(*blockHasher, manifestBytes_);
    localPaths_ = std::move(built.localPaths);
    manifest_ = std::make_shared<const Manifest>(std::move(built.manifest));
    setManifest(manifest_);

    TransferOffer offer;
    offer.id = id_;
    offer.name = manifest_->name;
    offer.isDirectory = manifest_->isDirectory;
    offer.fileCount = manifest_->fileCount;
    offer.totalBytes = manifest_->totalBytes;
    offer.senderFingerprint = peer_->localPeerId();
    offer.senderName = config().localName;
    offer.hashAlgorithm = manifest_->hashAlgorithm;
    setOffer(offer);
    updateProgress([&](Counters &counters) {
        counters.bytesTotal = manifest_->totalBytes;
        counters.blocksTotal = manifest_->blockCount();
        counters.filesTotal = manifest_->fileCount;
        counters.currentFile.clear();
    });

    auto opened = peer_->openStream(kProtocolId, cytransport::StreamPriority::Normal);
    if (!opened) {
        finish(TransferState::Failed, TransferError::Disconnected,
               "cannot open the control stream: " + std::string(toString(opened.error())), false);
        return;
    }
    control_ = Channel::create(std::move(opened).value(), config().receiveBufferBytes, true);
    control_->setSink(weak_from_this());
    control_->start();

    proto::HelloMsg hello;
    hello.role = proto::StreamRole::Control;
    hello.transferId = id_;
    control_->enqueue(proto::encodeHello(hello));

    proto::OfferMsg message;
    message.name = offer.name;
    message.isDirectory = offer.isDirectory;
    message.fileCount = offer.fileCount;
    message.totalBytes = offer.totalBytes;
    message.blockCount = manifest_->blockCount();
    message.senderFingerprint = offer.senderFingerprint;
    message.senderName = offer.senderName;
    message.hashAlgorithm = offer.hashAlgorithm;
    message.manifestHash = manifestHash;
    message.manifestBytes = manifestBytes_.size();
    if (config().compressor && config().compression != CompressionMode::Off) {
        message.compressors.emplace_back(config().compressor->name());
    }
    control_->enqueue(proto::encodeOffer(message));

    phase_ = Phase::AwaitingReply;
    setNaturalState(TransferState::Negotiating);
}

// ---------------------------------------------------------------------------------------------------
// Messages from the receiver
// ---------------------------------------------------------------------------------------------------

void SendSessionImpl::onFrame(const std::shared_ptr<Channel> & /*channel*/, proto::Frame &frame) {
    switch (frame.type) {
    case proto::FrameType::OfferReply:
        handleOfferReply(frame);
        break;
    case proto::FrameType::ResumeBitfield:
        handleBitfield(frame);
        break;
    case proto::FrameType::BlockNack:
        handleNack(frame);
        break;
    case proto::FrameType::Complete:
        if (phase_ != Phase::Sending && phase_ != Phase::AwaitingComplete) {
            failProtocol("Complete received before the transfer started");
            break;
        }
        updateProgress([&](Counters &counters) {
            counters.bytesDone = counters.bytesTotal;
            counters.blocksDone = counters.blocksTotal;
            counters.filesCompleted = counters.filesTotal;
        });
        finish(TransferState::Completed, TransferError::None, {}, false);
        break;
    case proto::FrameType::Hello:
    case proto::FrameType::Offer:
    case proto::FrameType::ManifestPart:
    case proto::FrameType::Block:
        failProtocol("the receiver sent a message only a sender may send");
        break;
    default:
        break; // a message of a later protocol revision: skipped
    }
}

void SendSessionImpl::handleOfferReply(const proto::Frame &frame) {
    const auto reply = proto::decodeOfferReply(frame.payload);
    if (!reply || phase_ != Phase::AwaitingReply) {
        failProtocol("unexpected or malformed OfferReply");
        return;
    }
    if (!reply->accepted) {
        if (reply->reason == TransferError::Rejected || reply->reason == TransferError::None) {
            finish(TransferState::Cancelled, TransferError::Rejected, reply->message, false);
        } else {
            finish(TransferState::Failed, reply->reason, reply->message, false);
        }
        return;
    }
    if (!reply->compressor.empty()) {
        if (!config().compressor || config().compressor->name() != reply->compressor) {
            failProtocol("the receiver picked a compressor that was not offered");
            return;
        }
        compressor_ = config().compressor;
    }
    phase_ = Phase::AwaitingBitfield;
    feedManifest();
}

void SendSessionImpl::feedManifest() {
    // The manifest of a very large transfer is tens of megabytes: it is queued piece by piece, as
    // the control stream drains, instead of being copied whole into the queue.
    while (control_ && manifestOffset_ < manifestBytes_.size() &&
           control_->queuedBytes() < kManifestQueueTarget) {
        const std::size_t size = std::min(proto::kManifestPartSize, manifestBytes_.size() - manifestOffset_);
        const bool last = manifestOffset_ + size == manifestBytes_.size();
        control_->enqueue(proto::encodeManifestPart(
            std::span<const std::uint8_t>(manifestBytes_.data() + manifestOffset_, size), last));
        manifestOffset_ += size;
    }
    if (manifestOffset_ == manifestBytes_.size()) {
        manifestBytes_ = {};
        manifestOffset_ = 0;
    }
}

void SendSessionImpl::handleBitfield(const proto::Frame &frame) {
    const auto message = proto::decodeResumeBitfield(frame.payload);
    if (!message || phase_ != Phase::AwaitingBitfield || message->blockCount != manifest_->blockCount()) {
        failProtocol("unexpected or malformed ResumeBitfield");
        return;
    }
    auto held = Bitfield::fromBytes(message->bits, static_cast<std::size_t>(message->blockCount));
    if (!held) {
        failProtocol("malformed ResumeBitfield");
        return;
    }
    sent_ = std::move(*held);

    // What the receiver already holds, in bytes and per file.
    std::uint64_t resumedBytes = 0;
    std::uint64_t completedFiles = 0;
    entryBlocksLeft_.assign(manifest_->entries.size(), 0);
    for (std::size_t index = 0; index < manifest_->entries.size(); ++index) {
        const ManifestEntry &entry = manifest_->entries[index];
        if (entry.type != EntryType::File) {
            continue;
        }
        std::uint64_t left = 0;
        for (std::uint64_t block = 0; block < entry.blockCount; ++block) {
            if (sent_.test(static_cast<std::size_t>(entry.firstBlock + block))) {
                resumedBytes +=
                    std::min<std::uint64_t>(entry.blockSize, entry.size - block * entry.blockSize);
            } else {
                ++left;
            }
        }
        entryBlocksLeft_[index] = left;
        completedFiles += left == 0 ? 1 : 0;
    }
    updateProgress([&](Counters &counters) {
        counters.bytesResumed = resumedBytes;
        counters.bytesDone = resumedBytes;
        counters.blocksResumed = sent_.count();
        counters.blocksDone = sent_.count();
        counters.filesCompleted = completedFiles;
    });

    phase_ = Phase::Sending;
    setNaturalState(TransferState::Transferring);
}

void SendSessionImpl::handleNack(const proto::Frame &frame) {
    const auto index = proto::decodeBlockNack(frame.payload);
    if (!index || (phase_ != Phase::Sending && phase_ != Phase::AwaitingComplete) ||
        *index >= manifest_->blockCount()) {
        failProtocol("unexpected or malformed BlockNack");
        return;
    }
    if (!sent_.test(static_cast<std::size_t>(*index))) {
        return; // not sent yet: nothing to take back
    }
    if (++nacks_[*index] > kMaxBlockRetries) {
        finish(TransferState::Failed, TransferError::IntegrityError,
               "a block keeps failing its verification on the receiver; the source probably changed");
        return;
    }
    const BlockLocation location = locateBlock(*manifest_, *index);
    retries_.push_back(*index);
    ++entryBlocksLeft_[location.entryIndex];
    updateProgress([&](Counters &counters) {
        counters.bytesDone -= std::min<std::uint64_t>(counters.bytesDone, location.size);
        counters.blocksDone -= std::min<std::uint64_t>(counters.blocksDone, 1);
        if (entryBlocksLeft_[location.entryIndex] == 1) {
            counters.filesCompleted -= std::min<std::uint64_t>(counters.filesCompleted, 1);
        }
    });
    if (phase_ == Phase::AwaitingComplete) {
        phase_ = Phase::Sending;
        setNaturalState(TransferState::Transferring);
    }
}

// ---------------------------------------------------------------------------------------------------
// Sending
// ---------------------------------------------------------------------------------------------------

SessionBase::Clock::time_point SendSessionImpl::onStep(Clock::time_point now) {
    switch (phase_) {
    case Phase::AwaitingBitfield:
        feedManifest();
        return idle(now);
    case Phase::Sending:
        return stepSending(now);
    case Phase::Preparing:
    case Phase::AwaitingReply:
    case Phase::AwaitingComplete:
        break;
    }
    return idle(now);
}

std::uint64_t SendSessionImpl::blocksLeft() const noexcept {
    return static_cast<std::uint64_t>(sent_.size() - sent_.count()) + retries_.size();
}

void SendSessionImpl::refreshPolicy(Clock::time_point now) {
    if (policyKnown_ && now - policyRefreshed_ < kPolicyInterval) {
        return;
    }
    policyKnown_ = true;
    policyRefreshed_ = now;

    // The cap is the lower of what the two applications asked for; the link may lower it further.
    const std::uint64_t local = rateLimitValue();
    const std::uint64_t remote = remoteRateLimit();
    const std::uint64_t sessionLimit = local == 0 ? remote : (remote == 0 ? local : std::min(local, remote));

    const cytransport::LinkMetrics metrics = peer_->metrics();
    policy_ = computeLinkPolicy(metrics, config(), sessionLimit);
    if (bucket_.rate() != policy_.bandwidthLimitBytesPerSec) {
        bucket_.setRate(policy_.bandwidthLimitBytesPerSec, 0, now);
    }
    updateProgress([&](Counters &counters) {
        counters.linkMode = metrics.mode;
        counters.bandwidthLimit = policy_.bandwidthLimitBytesPerSec;
        counters.activeStreams =
            static_cast<std::uint32_t>(std::min<std::size_t>(data_.size(), policy_.parallelStreams));
    });
}

bool SendSessionImpl::ensureStreams() {
    // Never more streams than blocks left: a stream that would carry nothing is not opened.
    const auto wanted =
        static_cast<std::size_t>(std::min<std::uint64_t>(policy_.parallelStreams, blocksLeft()));
    while (data_.size() < wanted) {
        auto opened = peer_->openStream(kProtocolId, cytransport::StreamPriority::Background);
        if (!opened) {
            finish(TransferState::Failed, TransferError::Disconnected,
                   "cannot open a data stream: " + std::string(toString(opened.error())));
            return false;
        }
        auto channel = Channel::create(std::move(opened).value(), config().receiveBufferBytes, false);
        channel->setSink(weak_from_this());
        channel->start();
        proto::HelloMsg hello;
        hello.role = proto::StreamRole::Data;
        hello.transferId = id_;
        channel->enqueue(proto::encodeHello(hello));
        data_.push_back(std::move(channel));
        updateProgress([&](Counters &counters) {
            counters.activeStreams =
                static_cast<std::uint32_t>(std::min<std::size_t>(data_.size(), policy_.parallelStreams));
        });
    }
    return true;
}

SessionBase::Clock::time_point SendSessionImpl::stepSending(Clock::time_point now) {
    refreshPolicy(now);
    if (paused()) {
        return idle(now);
    }
    if (!ensureStreams()) {
        return now;
    }

    bool progressed = false;
    bool throttled = false;
    bool queuedLeft = false;
    for (std::size_t index = 0; index < data_.size(); ++index) {
        Channel &channel = *data_[index];
        // Streams beyond what the policy allows (the link turned relayed) only drain what they hold.
        const bool mayLoad = index < policy_.parallelStreams;
        if (channel.queuedBytes() == 0) {
            if (!mayLoad || !loadNextBlock(channel)) {
                if (done()) {
                    return now;
                }
                continue;
            }
            progressed = true;
        }
        const PumpResult result = channel.pump(&bucket_, now);
        if (result == PumpResult::Drained) {
            progressed = true; // room for the next block: come back at once
        } else if (result == PumpResult::Throttled) {
            throttled = true;
        }
        queuedLeft = queuedLeft || channel.queuedBytes() != 0;
    }

    if (blocksLeft() == 0 && !queuedLeft) {
        // Everything is with the transport. The receiver confirms with Complete, or asks again for
        // the blocks that fail their hash.
        phase_ = Phase::AwaitingComplete;
        setNaturalState(TransferState::Verifying);
        return idle(now);
    }
    if (progressed) {
        return now;
    }
    if (throttled) {
        return now + bucket_.timeUntilAvailable(Channel::kMinThrottledSlice, now);
    }
    return idle(now); // every stream is full: onWritable wakes the loop
}

bool SendSessionImpl::loadNextBlock(Channel &channel) {
    std::uint64_t index = 0;
    if (!retries_.empty()) {
        index = retries_.front();
        retries_.pop_front();
    } else {
        scan_ = sent_.firstClear(scan_);
        if (scan_ >= sent_.size()) {
            return false;
        }
        index = scan_;
        sent_.set(scan_);
    }

    const BlockLocation location = locateBlock(*manifest_, index);
    const ManifestEntry &entry = manifest_->entries[location.entryIndex];
    if (sourceEntry_ != location.entryIndex) {
        if (!source_.open(localPaths_[location.entryIndex], File::Mode::Read)) {
            finish(TransferState::Failed, TransferError::SourceChanged, "cannot open " + entry.path);
            return false;
        }
        sourceEntry_ = location.entryIndex;
    }
    readBuffer_.resize(location.size);
    std::size_t got = 0;
    if (!source_.readAt(location.offset, readBuffer_, got)) {
        finish(TransferState::Failed, TransferError::IoError, "cannot read " + entry.path);
        return false;
    }
    if (got != location.size) {
        finish(TransferState::Failed, TransferError::SourceChanged,
               entry.path + " changed during the transfer");
        return false;
    }

    bool compressed = false;
    if (compressor_ && policy_.compress && tryCompression(location.entryIndex)) {
        compressed = compressor_->compress(readBuffer_, compressed_, policy_.effort) &&
                     compressed_.size() < readBuffer_.size();
        noteCompression(compressed);
    }
    const std::vector<std::uint8_t> &payload = compressed ? compressed_ : readBuffer_;
    std::vector<std::uint8_t> frame = proto::beginBlockFrame(
        index, compressed ? proto::kBlockFlagCompressed : std::uint8_t{0}, location.size, payload.size());
    frame.insert(frame.end(), payload.begin(), payload.end());
    proto::finishFrame(frame);
    channel.enqueue(std::move(frame));

    if (entryBlocksLeft_[location.entryIndex] > 0) {
        --entryBlocksLeft_[location.entryIndex];
    }
    const bool fileDone = entryBlocksLeft_[location.entryIndex] == 0;
    updateProgress([&](Counters &counters) {
        counters.bytesDone += location.size;
        counters.blocksDone += 1;
        counters.wireBytes += payload.size();
        counters.filesCompleted += fileDone ? 1 : 0;
        if (counters.currentFile != entry.path) {
            counters.currentFile = entry.path;
        }
    });
    noteTransferred(location.size);
    return true;
}

bool SendSessionImpl::tryCompression(std::size_t entryIndex) {
    // Compressibility is a property of a file: the verdict of one file says nothing about the next.
    if (entryIndex != compressionEntry_) {
        compressionEntry_ = entryIndex;
        compressionSkip_ = 0;
        compressionBackoff_ = 0;
    }
    if (compressionSkip_ > 0) {
        --compressionSkip_;
        return false;
    }
    return true;
}

void SendSessionImpl::noteCompression(bool worthwhile) {
    if (worthwhile) {
        compressionBackoff_ = 0;
        return;
    }
    // Already compressed data: stop trying for a while, then probe again, less and less often.
    compressionBackoff_ = compressionBackoff_ == 0 ? 4 : std::min<std::uint32_t>(compressionBackoff_ * 2, 64);
    compressionSkip_ = compressionBackoff_;
}

void SendSessionImpl::onFinishing(TransferState /*state*/, TransferError /*error*/) {
    source_.close();
}

} // namespace cypsend::detail
