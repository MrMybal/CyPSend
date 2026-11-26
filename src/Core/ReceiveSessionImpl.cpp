#include "ReceiveSessionImpl.hpp"

#include "ManifestBuilder.hpp"
#include "ManifestCodec.hpp"
#include "PathUtils.hpp"
#include "ResumeState.hpp"

#include <algorithm>
#include <set>
#include <system_error>

namespace cypsend::detail {

namespace fs = std::filesystem;

namespace {

/// A block that fails its hash this many times ends the transfer.
constexpr std::uint32_t kMaxBlockRejections = 3;

/// Part files kept open at once. Blocks arrive nearly in order, so few files are active together.
constexpr std::size_t kMaxOpenParts = 8;

constexpr std::size_t kHashBufferSize = 1024 * 1024;

constexpr auto kMetricsInterval = std::chrono::seconds{1};

[[nodiscard]] std::uint64_t blockSizeAt(const ManifestEntry &entry, std::uint64_t block) noexcept {
    return std::min<std::uint64_t>(entry.blockSize, entry.size - block * entry.blockSize);
}

/// Key under which two manifest paths that are the same local file compare equal.
[[nodiscard]] std::string localFileKey(const fs::path &path) {
    std::string key = paths::toUtf8(path);
#if defined(_WIN32) || defined(__APPLE__)
    // Case-insensitive file systems: "A.txt" and "a.txt" are one file.
    for (char &c : key) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
#endif
    return key;
}

} // namespace

ReceiveSessionImpl::ReceiveSessionImpl(TransferId id, std::shared_ptr<cytransport::IPeerSession> peer,
                                       std::shared_ptr<ManagerShared> shared,
                                       std::shared_ptr<Channel> control)
    : SessionFacade<ReceiveSession>(TransferDirection::Receive, id, std::move(peer), std::move(shared)) {
    control_ = std::move(control);
}

void ReceiveSessionImpl::onStart() {}

// ---------------------------------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------------------------------

void ReceiveSessionImpl::accept(fs::path destinationDirectory) {
    {
        std::lock_guard lock(decisionMutex_);
        if (decision_ != Decision::None) {
            return;
        }
        decision_ = Decision::Accept;
        decisionDirectory_ = std::move(destinationDirectory);
    }
    wake();
}

void ReceiveSessionImpl::reject(std::string reason) {
    {
        std::lock_guard lock(decisionMutex_);
        if (decision_ != Decision::None) {
            return;
        }
        decision_ = Decision::Reject;
        decisionReason_ = std::move(reason);
    }
    wake();
}

fs::path ReceiveSessionImpl::destinationDirectory() const {
    std::lock_guard lock(decisionMutex_);
    return destination_;
}

std::vector<fs::path> ReceiveSessionImpl::receivedFiles() const {
    std::lock_guard lock(decisionMutex_);
    return receivedFiles_;
}

void ReceiveSessionImpl::attachDataChannel(const std::shared_ptr<Channel> &channel) {
    attachChannel(channel);
}

void ReceiveSessionImpl::onChannelAttached(const std::shared_ptr<Channel> &channel) {
    if (phase_ != Phase::Receiving) {
        channel->abort(); // a data stream has no business here before the bitfield was sent
        return;
    }
    data_.push_back(channel);
    updateProgress(
        [&](Counters &counters) { counters.activeStreams = static_cast<std::uint32_t>(data_.size()); });
}

void ReceiveSessionImpl::onRateLimitChanged(std::uint64_t bytesPerSec) {
    // The sender is the one that can slow down: tell it.
    sendControl(proto::encodeRateLimit(bytesPerSec));
    updateProgress([&](Counters &counters) { counters.bandwidthLimit = bytesPerSec; });
}

// ---------------------------------------------------------------------------------------------------
// Messages from the sender
// ---------------------------------------------------------------------------------------------------

void ReceiveSessionImpl::onFrame(const std::shared_ptr<Channel> & /*channel*/, proto::Frame &frame) {
    switch (frame.type) {
    case proto::FrameType::Offer:
        handleOffer(frame);
        break;
    case proto::FrameType::ManifestPart:
        handleManifestPart(frame);
        break;
    case proto::FrameType::Block:
        handleBlock(frame);
        break;
    case proto::FrameType::Hello:
    case proto::FrameType::OfferReply:
    case proto::FrameType::ResumeBitfield:
    case proto::FrameType::BlockNack:
    case proto::FrameType::Complete:
        failProtocol("the sender sent a message only a receiver may send");
        break;
    default:
        break; // a message of a later protocol revision: skipped
    }
}

void ReceiveSessionImpl::decline(TransferState state, TransferError error, const std::string &message) {
    proto::OfferReplyMsg reply;
    reply.accepted = false;
    reply.reason = error;
    reply.message = message;
    sendControl(proto::encodeOfferReply(reply));
    finish(state, error, message, false);
}

void ReceiveSessionImpl::handleOffer(const proto::Frame &frame) {
    auto message = proto::decodeOffer(frame.payload);
    if (!message || phase_ != Phase::AwaitingOffer) {
        failProtocol("unexpected or malformed Offer");
        return;
    }
    offerMessage_ = std::move(*message);

    TransferOffer offer;
    offer.id = id_;
    offer.name = offerMessage_.name;
    offer.isDirectory = offerMessage_.isDirectory;
    offer.fileCount = offerMessage_.fileCount;
    offer.totalBytes = offerMessage_.totalBytes;
    offer.senderFingerprint = peer_->remotePeerId();
    offer.senderName = offerMessage_.senderName;
    offer.hashAlgorithm = offerMessage_.hashAlgorithm;
    setOffer(offer);
    updateProgress([&](Counters &counters) {
        counters.bytesTotal = offerMessage_.totalBytes;
        counters.blocksTotal = offerMessage_.blockCount;
        counters.filesTotal = offerMessage_.fileCount;
        counters.bandwidthLimit = rateLimitValue();
    });

    if (!(offerMessage_.senderFingerprint == peer_->remotePeerId())) {
        decline(TransferState::Failed, TransferError::ProtocolError,
                "the offer claims another identity than the one the transport authenticated");
        return;
    }
    if (config().hasherFactory) {
        hasher_ = config().hasherFactory();
    }
    if (!hasher_) {
        decline(TransferState::Failed, TransferError::NoHasher, "the receiver has no hasher configured");
        return;
    }
    if (hasher_->algorithm() != offerMessage_.hashAlgorithm) {
        decline(TransferState::Failed, TransferError::HashAlgorithmMismatch,
                "the sender hashes with \"" + offerMessage_.hashAlgorithm + "\", the receiver with \"" +
                    std::string(hasher_->algorithm()) + "\"");
        return;
    }
    if (offerMessage_.manifestBytes > config().maxManifestBytes) {
        decline(TransferState::Failed, TransferError::ProtocolError,
                "the manifest is larger than this side accepts");
        return;
    }

    phase_ = Phase::AwaitingDecision;
    setNaturalState(TransferState::Negotiating);
    if (config().offerTimeout > std::chrono::milliseconds::zero()) {
        offerHasDeadline_ = true;
        offerDeadline_ = Clock::now() + config().offerTimeout;
    }

    IncomingOfferHandler handler;
    {
        std::lock_guard lock(shared_->mutex);
        handler = shared_->offerHandler;
    }
    if (!handler) {
        reject("no application is accepting transfers");
        return;
    }
    handler(offer, std::static_pointer_cast<ReceiveSessionImpl>(shared_from_this()));
}

void ReceiveSessionImpl::processDecision() {
    Decision decision = Decision::None;
    fs::path directory;
    std::string reason;
    bool timedOut = false;
    {
        std::lock_guard lock(decisionMutex_);
        if (decision_ == Decision::None && offerHasDeadline_ && Clock::now() >= offerDeadline_) {
            decision_ = Decision::Reject; // a late accept() must find the door closed
            timedOut = true;
        }
        decision = decision_;
        directory = decisionDirectory_;
        reason = decisionReason_;
    }
    if (timedOut) {
        decline(TransferState::Failed, TransferError::Timeout, "the offer was not answered in time");
        return;
    }
    if (decision == Decision::None) {
        return;
    }
    if (decision == Decision::Reject) {
        decline(TransferState::Cancelled, TransferError::Rejected, reason);
        return;
    }

    if (directory.empty()) {
        directory = config().defaultDownloadDirectory;
    }
    if (directory.empty()) {
        decline(TransferState::Failed, TransferError::InvalidArgument, "no destination directory was given");
        return;
    }
    std::error_code ec;
    fs::create_directories(directory, ec);
    const fs::path canonical = ec ? fs::path{} : fs::weakly_canonical(directory, ec);
    if (ec || !fs::is_directory(canonical, ec)) {
        decline(TransferState::Failed, TransferError::IoError,
                "cannot create the destination directory " + paths::toUtf8(directory));
        return;
    }
    {
        std::lock_guard lock(decisionMutex_);
        destination_ = canonical;
    }

    proto::OfferReplyMsg reply;
    reply.accepted = true;
    if (config().compressor && config().compression != CompressionMode::Off) {
        const std::string name(config().compressor->name());
        if (std::find(offerMessage_.compressors.begin(), offerMessage_.compressors.end(), name) !=
            offerMessage_.compressors.end()) {
            compressor_ = config().compressor;
            reply.compressor = name;
        }
    }
    sendControl(proto::encodeOfferReply(reply));
    if (rateLimitValue() != 0) {
        sendControl(proto::encodeRateLimit(rateLimitValue()));
    }
    manifestBytes_.reserve(static_cast<std::size_t>(offerMessage_.manifestBytes));
    phase_ = Phase::AwaitingManifest;
}

void ReceiveSessionImpl::handleManifestPart(const proto::Frame &frame) {
    const auto part = proto::decodeManifestPart(frame.payload);
    if (!part || phase_ != Phase::AwaitingManifest) {
        failProtocol("unexpected or malformed ManifestPart");
        return;
    }
    if (manifestBytes_.size() + part->data.size() > offerMessage_.manifestBytes) {
        failProtocol("the manifest is larger than the offer announced");
        return;
    }
    manifestBytes_.insert(manifestBytes_.end(), part->data.begin(), part->data.end());
    if (!part->last) {
        return;
    }
    if (manifestBytes_.size() != offerMessage_.manifestBytes ||
        hashBytes(*hasher_, manifestBytes_) != offerMessage_.manifestHash) {
        failProtocol("the manifest does not match the hash announced in the offer");
        return;
    }
    auto parsed = parseManifest(manifestBytes_);
    manifestBytes_ = {};
    if (!parsed) {
        failProtocol("the manifest is malformed or names an unsafe path");
        return;
    }
    if (parsed->hashAlgorithm != offerMessage_.hashAlgorithm || parsed->name != offerMessage_.name ||
        parsed->fileCount != offerMessage_.fileCount || parsed->totalBytes != offerMessage_.totalBytes ||
        parsed->blockCount() != offerMessage_.blockCount) {
        failProtocol("the manifest contradicts the offer");
        return;
    }
    manifest_ = std::make_shared<const Manifest>(std::move(*parsed));
    setManifest(manifest_);
    prepare();
}

// ---------------------------------------------------------------------------------------------------
// Preparing: destination layout and resume
// ---------------------------------------------------------------------------------------------------

std::optional<Hash256> ReceiveSessionImpl::hashWholeFile(const fs::path &path, std::uint64_t expectedSize) {
    File file;
    if (!file.open(path, File::Mode::Read)) {
        return std::nullopt;
    }
    scratch_.resize(kHashBufferSize);
    hasher_->reset();
    std::uint64_t offset = 0;
    while (offset < expectedSize) {
        if (stopRequested()) {
            return std::nullopt;
        }
        const auto want =
            static_cast<std::size_t>(std::min<std::uint64_t>(scratch_.size(), expectedSize - offset));
        std::size_t got = 0;
        if (!file.readAt(offset, std::span<std::uint8_t>(scratch_.data(), want), got) || got != want) {
            return std::nullopt;
        }
        hasher_->update(std::span<const std::uint8_t>(scratch_.data(), want));
        offset += want;
    }
    return hasher_->finalize();
}

bool ReceiveSessionImpl::resumeFromPart(std::size_t entryIndex) {
    FileState &file = files_[entryIndex];
    const ManifestEntry &entry = manifest_->entries[entryIndex];
    std::error_code ec;
    if (!fs::exists(file.partPath, ec)) {
        fs::remove(file.statePath, ec);
        return false;
    }
    const auto state = loadResumeState(file.statePath);
    File part;
    // The content hash ties the part to one exact content: anything else is a leftover of another
    // version of the file and must not be mixed with the blocks of this one.
    if (!state || state->contentHash != entry.contentHash || state->fileSize != entry.size ||
        state->blockSize != entry.blockSize || state->blocks.size() != entry.blockCount ||
        !part.open(file.partPath, File::Mode::Read)) {
        fs::remove(file.partPath, ec);
        fs::remove(file.statePath, ec);
        return false;
    }
    file.hasPart = true;
    scratch_.resize(entry.blockSize);
    for (std::uint64_t block = 0; block < entry.blockCount; ++block) {
        if (!state->blocks.test(static_cast<std::size_t>(block))) {
            continue;
        }
        if (stopRequested()) {
            return true;
        }
        const auto size = static_cast<std::size_t>(blockSizeAt(entry, block));
        if (config().verifyPartialDataOnResume) {
            // The state file may have outlived the data it describes (a crash between the two
            // writes): a block counts only if it still hashes to what the manifest says.
            std::size_t got = 0;
            const bool readOk =
                part.readAt(block * entry.blockSize, std::span<std::uint8_t>(scratch_.data(), size), got) &&
                got == size;
            if (!readOk || hashBytes(*hasher_, std::span<const std::uint8_t>(scratch_.data(), size)) !=
                               manifest_->blockHashes[static_cast<std::size_t>(entry.firstBlock + block)]) {
                if (!file.dirty) {
                    file.dirty = true;
                    dirtyEntries_.push_back(entryIndex);
                }
                continue;
            }
        }
        have_.set(static_cast<std::size_t>(entry.firstBlock + block));
        --file.blocksLeft;
    }
    return true;
}

bool ReceiveSessionImpl::matchesExistingFile(std::size_t entryIndex) {
    if (!config().skipIdenticalExistingFiles) {
        return false;
    }
    const FileState &file = files_[entryIndex];
    const ManifestEntry &entry = manifest_->entries[entryIndex];
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(file.finalPath, ec)) || ec) {
        return false;
    }
    const std::uintmax_t size = fs::file_size(file.finalPath, ec);
    if (ec || size != entry.size) {
        return false;
    }
    if (entry.size == 0) {
        return true;
    }
    const auto hash = hashWholeFile(file.finalPath, entry.size);
    return hash && *hash == entry.contentHash;
}

void ReceiveSessionImpl::prepare() {
    fs::path destination;
    {
        std::lock_guard lock(decisionMutex_);
        destination = destination_;
    }
    const std::size_t entryCount = manifest_->entries.size();
    files_.assign(entryCount, FileState{});
    have_ = Bitfield(static_cast<std::size_t>(manifest_->blockCount()));
    if ((have_.size() + 7) / 8 + 8 > proto::kMaxFramePayload) {
        fail(TransferError::InternalError, "the transfer has too many blocks for one bitfield message");
        return;
    }

    std::set<std::string> localFiles;
    std::error_code ec;
    for (std::size_t index = 0; index < entryCount; ++index) {
        if (stopRequested()) {
            return;
        }
        const ManifestEntry &entry = manifest_->entries[index];
        FileState &file = files_[index];
        const auto finalPath = paths::resolveInside(destination, entry.path);
        if (!finalPath) {
            fail(TransferError::UnsafePath, entry.path + " does not stay inside the destination directory");
            return;
        }
        if (!localFiles.insert(localFileKey(*finalPath)).second) {
            fail(TransferError::UnsafePath, entry.path + " collides with another entry on this file system");
            return;
        }
        file.finalPath = *finalPath;

        if (entry.type == EntryType::Directory) {
            fs::create_directories(file.finalPath, ec);
            if (ec) {
                fail(TransferError::IoError, "cannot create the folder " + entry.path + ": " + ec.message());
                return;
            }
            file.committed = true;
            ++committedCount_;
            continue;
        }

        fs::create_directories(file.finalPath.parent_path(), ec);
        if (ec) {
            fail(TransferError::IoError, "cannot create the folder of " + entry.path + ": " + ec.message());
            return;
        }
        file.partPath = paths::partPathFor(file.finalPath);
        file.statePath = paths::statePathFor(file.finalPath);
        file.blocksLeft = entry.blockCount;

        if (resumeFromPart(index)) {
            continue;
        }
        if (matchesExistingFile(index)) {
            for (std::uint64_t block = 0; block < entry.blockCount; ++block) {
                have_.set(static_cast<std::size_t>(entry.firstBlock + block));
            }
            file.blocksLeft = 0;
            file.committed = true;
            ++committedCount_;
            std::lock_guard lock(decisionMutex_);
            receivedFiles_.push_back(file.finalPath);
        }
    }
    if (stopRequested()) {
        return;
    }

    // What is already here, in bytes and files.
    std::uint64_t heldBytes = 0;
    std::uint64_t completedFiles = 0;
    for (std::size_t index = 0; index < entryCount; ++index) {
        const ManifestEntry &entry = manifest_->entries[index];
        if (entry.type != EntryType::File) {
            continue;
        }
        completedFiles += files_[index].committed ? 1 : 0;
        for (std::uint64_t block = 0; block < entry.blockCount; ++block) {
            if (have_.test(static_cast<std::size_t>(entry.firstBlock + block))) {
                heldBytes += blockSizeAt(entry, block);
            }
        }
    }
    const std::uint64_t missingBytes = manifest_->totalBytes - heldBytes;
    const fs::space_info space = fs::space(destination, ec);
    if (!ec && space.available != static_cast<std::uintmax_t>(-1) && space.available < missingBytes) {
        fail(TransferError::InsufficientSpace, "the destination needs " + std::to_string(missingBytes) +
                                                   " bytes and has " + std::to_string(space.available));
        return;
    }

    updateProgress([&](Counters &counters) {
        counters.bytesTotal = manifest_->totalBytes;
        counters.blocksTotal = manifest_->blockCount();
        counters.filesTotal = manifest_->fileCount;
        counters.bytesResumed = heldBytes;
        counters.bytesDone = heldBytes;
        counters.blocksResumed = have_.count();
        counters.blocksDone = have_.count();
        counters.filesCompleted = completedFiles;
    });

    // The bitfield is the whole resume protocol: the sender sends exactly the blocks whose bit is
    // clear. Data streams may be attached from here on.
    phase_ = Phase::Receiving;
    lastStateSave_ = Clock::now();
    sendControl(proto::encodeResumeBitfield(have_.size(), have_.bytes()));
    setNaturalState(TransferState::Transferring);

    // Files that need no block: empty ones, and parts that were complete but not yet moved in place.
    for (std::size_t index = 0; index < entryCount; ++index) {
        if (!files_[index].committed && files_[index].blocksLeft == 0) {
            if (have_.all()) {
                setNaturalState(TransferState::Verifying);
            }
            if (!commitFile(index)) {
                return;
            }
        }
    }
    completeIfDone();
}

// ---------------------------------------------------------------------------------------------------
// Receiving
// ---------------------------------------------------------------------------------------------------

File *ReceiveSessionImpl::openPart(std::size_t entryIndex) {
    for (auto &open : openParts_) {
        if (open.first == entryIndex) {
            return &open.second;
        }
    }
    if (openParts_.size() >= kMaxOpenParts) {
        openParts_.erase(openParts_.begin());
    }
    File file;
    if (!file.open(files_[entryIndex].partPath, File::Mode::ReadWrite)) {
        return nullptr;
    }
    files_[entryIndex].hasPart = true;
    openParts_.emplace_back(entryIndex, std::move(file));
    return &openParts_.back().second;
}

void ReceiveSessionImpl::closePart(std::size_t entryIndex) {
    openParts_.erase(std::remove_if(openParts_.begin(), openParts_.end(),
                                    [entryIndex](const auto &open) { return open.first == entryIndex; }),
                     openParts_.end());
}

void ReceiveSessionImpl::rejectBlock(std::uint64_t index) {
    if (++rejections_[index] > kMaxBlockRejections) {
        fail(TransferError::IntegrityError,
             "block " + std::to_string(index) + " keeps failing its verification");
        return;
    }
    sendControl(proto::encodeBlockNack(index));
}

void ReceiveSessionImpl::handleBlock(const proto::Frame &frame) {
    const auto block = proto::decodeBlock(frame.payload);
    if (!block || phase_ != Phase::Receiving || block->index >= manifest_->blockCount()) {
        failProtocol("unexpected or malformed Block");
        return;
    }
    const auto index = static_cast<std::size_t>(block->index);
    if (have_.test(index)) {
        return; // a retry that crossed the original on another stream
    }
    const BlockLocation location = locateBlock(*manifest_, block->index);
    if (block->rawSize != location.size) {
        failProtocol("a block has not the size the manifest gives it");
        return;
    }

    std::span<const std::uint8_t> data = block->data;
    if ((block->flags & proto::kBlockFlagCompressed) != 0) {
        if (!compressor_) {
            failProtocol("a compressed block arrived although no compressor was negotiated");
            return;
        }
        if (!compressor_->decompress(block->data, location.size, scratch_) ||
            scratch_.size() != location.size) {
            rejectBlock(block->index);
            return;
        }
        data = scratch_;
    }
    // Nothing reaches the disk before it matches the hash the manifest holds for it.
    if (hashBytes(*hasher_, data) != manifest_->blockHashes[index]) {
        rejectBlock(block->index);
        return;
    }

    const ManifestEntry &entry = manifest_->entries[location.entryIndex];
    FileState &file = files_[location.entryIndex];
    File *part = openPart(location.entryIndex);
    if (part == nullptr || !part->writeAt(location.offset, data)) {
        fail(TransferError::IoError, "cannot write " + entry.path);
        return;
    }
    have_.set(index);
    --file.blocksLeft;
    if (!file.dirty) {
        file.dirty = true;
        dirtyEntries_.push_back(location.entryIndex);
    }
    updateProgress([&](Counters &counters) {
        counters.bytesDone += location.size;
        counters.blocksDone += 1;
        counters.wireBytes += block->data.size();
        if (counters.currentFile != entry.path) {
            counters.currentFile = entry.path;
        }
    });
    noteTransferred(location.size);

    if (file.blocksLeft == 0) {
        if (have_.all()) {
            setNaturalState(TransferState::Verifying);
        }
        if (!commitFile(location.entryIndex)) {
            return;
        }
    }
    completeIfDone();
}

bool ReceiveSessionImpl::commitFile(std::size_t entryIndex) {
    FileState &file = files_[entryIndex];
    const ManifestEntry &entry = manifest_->entries[entryIndex];
    closePart(entryIndex);
    {
        // Opening creates the part of an empty file, which never received a block.
        File part;
        std::uint64_t size = 0;
        if (!part.open(file.partPath, File::Mode::ReadWrite) || !part.size(size)) {
            fail(TransferError::IoError, "cannot open " + entry.path);
            return false;
        }
        file.hasPart = true;
        if (size < entry.size || (size > entry.size && !part.resize(entry.size))) {
            fail(TransferError::IntegrityError, entry.path + " has not the expected size");
            return false;
        }
    }

    std::error_code ec;
    if (config().verifyFilesAfterTransfer && entry.size != 0) {
        const auto hash = hashWholeFile(file.partPath, entry.size);
        if (stopRequested()) {
            return false;
        }
        if (!hash || *hash != entry.contentHash) {
            // Every block was verified before it was written, so the file changed on disk behind
            // the transfer. Its part is dropped: the next attempt starts this file again.
            fs::remove(file.partPath, ec);
            fs::remove(file.statePath, ec);
            file.hasPart = false;
            file.dirty = false;
            fail(TransferError::IntegrityError, entry.path + " failed its final verification");
            return false;
        }
    }

    fs::path target = file.finalPath;
    if (fs::exists(fs::symlink_status(target, ec))) {
        if (config().conflictPolicy == ConflictPolicy::Rename) {
            target = paths::firstFreePath(target);
        } else {
            fs::remove(target, ec);
        }
    }
    fs::rename(file.partPath, target, ec);
    if (ec) {
        fail(TransferError::IoError, "cannot move " + entry.path + " in place: " + ec.message());
        return false;
    }
    fs::remove(file.statePath, ec);
    if (entry.modifiedTime != 0) {
        fs::last_write_time(target, fromUnixSeconds(entry.modifiedTime), ec);
    }
    file.hasPart = false;
    file.dirty = false;
    file.committed = true;
    ++committedCount_;
    {
        std::lock_guard lock(decisionMutex_);
        receivedFiles_.push_back(target);
    }
    updateProgress([&](Counters &counters) { counters.filesCompleted += 1; });
    return true;
}

void ReceiveSessionImpl::completeIfDone() {
    if (done() || phase_ != Phase::Receiving || !have_.all() || committedCount_ != files_.size()) {
        return;
    }
    // The sender waits for this message; it travels before the close that finish() issues.
    sendControl(proto::encodeEmpty(proto::FrameType::Complete));
    finish(TransferState::Completed, TransferError::None, {}, false);
}

void ReceiveSessionImpl::saveStates(bool /*all*/) {
    for (const std::size_t entryIndex : dirtyEntries_) {
        FileState &file = files_[entryIndex];
        if (!file.dirty || file.committed || !file.hasPart) {
            file.dirty = false;
            continue;
        }
        const ManifestEntry &entry = manifest_->entries[entryIndex];
        ResumeState state;
        state.contentHash = entry.contentHash;
        state.fileSize = entry.size;
        state.blockSize = entry.blockSize;
        state.blocks = Bitfield(static_cast<std::size_t>(entry.blockCount));
        for (std::uint64_t block = 0; block < entry.blockCount; ++block) {
            if (have_.test(static_cast<std::size_t>(entry.firstBlock + block))) {
                state.blocks.set(static_cast<std::size_t>(block));
            }
        }
        // A failed save is not fatal: the worst case is re-sending blocks after an interruption.
        if (saveResumeState(file.statePath, state)) {
            file.dirty = false;
        }
    }
    dirtyEntries_.erase(std::remove_if(dirtyEntries_.begin(), dirtyEntries_.end(),
                                       [this](std::size_t entryIndex) { return !files_[entryIndex].dirty; }),
                        dirtyEntries_.end());
}

SessionBase::Clock::time_point ReceiveSessionImpl::onStep(Clock::time_point now) {
    switch (phase_) {
    case Phase::AwaitingDecision:
        processDecision();
        return (offerHasDeadline_ && !done()) ? offerDeadline_ : idle(now);
    case Phase::Receiving:
        if (now - lastStateSave_ >= config().stateSaveInterval) {
            lastStateSave_ = now;
            saveStates(false);
        }
        if (now - lastMetrics_ >= kMetricsInterval) {
            lastMetrics_ = now;
            const cytransport::LinkMetrics metrics = peer_->metrics();
            updateProgress([&](Counters &counters) {
                counters.linkMode = metrics.mode;
                counters.bandwidthLimit = rateLimitValue();
            });
        }
        return now + config().stateSaveInterval;
    case Phase::AwaitingOffer:
    case Phase::AwaitingManifest:
        break;
    }
    return idle(now);
}

void ReceiveSessionImpl::onFinishing(TransferState state, TransferError /*error*/) {
    openParts_.clear(); // closes the part files
    if (state == TransferState::Completed || !manifest_) {
        return;
    }
    if (state == TransferState::Cancelled && !config().keepPartialFilesOnCancel) {
        std::error_code ec;
        for (const FileState &file : files_) {
            if (file.hasPart && !file.committed) {
                fs::remove(file.partPath, ec);
                fs::remove(file.statePath, ec);
            }
        }
        return;
    }
    // Failed, or cancelled with the partial files kept: leave everything a later transfer of the
    // same content needs to pick up where this one stopped.
    saveStates(true);
}

} // namespace cypsend::detail
