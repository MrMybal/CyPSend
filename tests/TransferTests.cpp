// Integration tests: two TransferManagers, connected through CyTransport::Loopback, move real
// files between two directories. They use the public API only, plus the internal resume-state
// reader to look at what an interrupted transfer left on disk.

#include "TestSupport.hpp"

#include <CyPSend/CyPSend.hpp>

#include <CyTransport/Bytes.hpp>
#include <CyTransport/Loopback/LoopbackBackend.hpp>

#include "PathUtils.hpp"
#include "ResumeState.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace cypsend;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace ct = cytransport;

namespace {

constexpr auto kFinishTimeout = 60s;

[[nodiscard]] TransferConfig testConfig(const std::string &name) {
    TransferConfig config = makeDefaultTransferConfig();
    config.localName = name;
    config.compression = CompressionMode::Off;
    config.progressInterval = 0ms; // every block is reported: the tests cut and pause on exact figures
    return config;
}

/// The sessions a manager was offered, in arrival order.
struct Inbox {
    cypstest::Monitor monitor;
    std::vector<std::shared_ptr<ReceiveSession>> sessions;

    [[nodiscard]] std::shared_ptr<ReceiveSession> wait(std::size_t index) {
        const bool arrived = monitor.waitFor([&] { return sessions.size() > index; });
        CYPS_REQUIRE(arrived);
        return monitor.read([&] { return sessions[index]; });
    }
};

/// Two peers on one in-memory network. Bob listens and receives, Alice connects and sends.
struct Network {
    explicit Network(TransferConfig aliceConfig = testConfig("alice"),
                     TransferConfig bobConfig = testConfig("bob"))
        : aliceId(ct::loopback::makeLoopbackPeerId("alice")), bobId(ct::loopback::makeLoopbackPeerId("bob")),
          aliceBackend(ct::loopback::createLoopbackBackend(hub, aliceId)),
          bobBackend(ct::loopback::createLoopbackBackend(hub, bobId)), alice(std::move(aliceConfig)),
          bob(std::move(bobConfig)) {
        CYPS_REQUIRE(bob.attach(bobBackend));
        CYPS_REQUIRE(bobBackend->listen());
    }

    ~Network() {
        // Managers first: their workers use the sessions of the backends.
        alice.shutdown();
        bob.shutdown();
        aliceBackend->shutdown();
        bobBackend->shutdown();
    }

    /// A transport session from Alice to Bob. After a session was closed, this makes a new one.
    [[nodiscard]] std::shared_ptr<ct::IPeerSession> connect() {
        cypstest::Monitor monitor;
        std::shared_ptr<ct::IPeerSession> session;
        bool done = false;
        ct::ConnectOptions options;
        options.peer = bobId;
        const ct::Status started =
            aliceBackend->connect(options, [&](ct::Result<std::shared_ptr<ct::IPeerSession>> result) {
                monitor.update([&] {
                    if (result) {
                        session = *result;
                    }
                    done = true;
                });
            });
        CYPS_REQUIRE(started);
        CYPS_REQUIRE(monitor.waitFor([&] { return done; }));
        CYPS_REQUIRE(session != nullptr);
        return session;
    }

    /// Makes Bob accept every offer into `destination`, after installing `callbacks` on the session.
    void bobAccepts(Inbox &inbox, const fs::path &destination, SessionCallbacks callbacks = {}) {
        bob.setOnIncomingOffer([&inbox, destination, callbacks](
                                   const TransferOffer &, const std::shared_ptr<ReceiveSession> &session) {
            session->setCallbacks(callbacks);
            inbox.monitor.update([&] { inbox.sessions.push_back(session); });
            session->accept(destination);
        });
    }

    std::shared_ptr<ct::loopback::LoopbackHub> hub = ct::loopback::createLoopbackHub();
    ct::PeerId aliceId;
    ct::PeerId bobId;
    std::shared_ptr<ct::ITransportBackend> aliceBackend;
    std::shared_ptr<ct::ITransportBackend> bobBackend;
    TransferManager alice;
    TransferManager bob;
};

[[nodiscard]] fs::path utf8Path(const std::string &text) {
    return paths::fromUtf8(text).value();
}

/// A folder with what a real one has: a large file among small ones, sub-folders, an empty file,
/// an empty folder and a name outside ASCII. Sorted by path, the large file sits in the middle, so
/// that half of the transfer is "some files done, one in progress, some not started".
void makeAlbum(const fs::path &root) {
    cypstest::writeFile(root / "a-first.bin", cypstest::randomBytes(300'000, 1));
    cypstest::writeFile(root / "b-notes.txt", cypstest::textBytes(200'000, 2));
    cypstest::writeFile(root / "c-empty.dat", {});
    cypstest::writeFile(root / "m-big.bin",
                        cypstest::randomBytes(9 * 1024 * 1024 + 4321, 3)); // 512 KiB blocks
    cypstest::writeFile(root / "sub" / "deep" / "c.bin", cypstest::randomBytes(70'000, 4));
    cypstest::writeFile(root / "sub" / "one-block.bin", cypstest::randomBytes(65'536, 5));
    cypstest::writeFile(root / "sub" / "z-last.bin", cypstest::randomBytes(1024 * 1024 + 17, 6));
    cypstest::writeFile(root / utf8Path("sub/été-ünï.txt"), cypstest::textBytes(10'000, 7));
    fs::create_directories(root / "zz-hollow");
}

/// Relative path of every file and folder below `root`, with the BLAKE3 hash of each file.
[[nodiscard]] std::map<std::string, Hash256> hashTree(const fs::path &root) {
    std::map<std::string, Hash256> tree;
    for (const fs::directory_entry &entry : fs::recursive_directory_iterator(root)) {
        const std::string key = paths::toUtf8(entry.path().lexically_relative(root));
        if (entry.is_directory()) {
            tree[key + "/"] = Hash256{};
        } else {
            tree[key] = blake3(cypstest::readFile(entry.path()));
        }
    }
    return tree;
}

/// Names below `root` that belong to a transfer in progress.
[[nodiscard]] std::vector<fs::path> leftovers(const fs::path &root) {
    std::vector<fs::path> found;
    if (!fs::exists(root)) {
        return found;
    }
    for (const fs::directory_entry &entry : fs::recursive_directory_iterator(root)) {
        if (entry.path().filename().string().find(".cypsend.") != std::string::npos) {
            found.push_back(entry.path());
        }
    }
    return found;
}

void expectSameTree(const fs::path &source, const fs::path &received) {
    const auto expected = hashTree(source);
    const auto actual = hashTree(received);
    CYPS_CHECK(expected.size() == actual.size());
    for (const auto &[path, hash] : expected) {
        const auto found = actual.find(path);
        if (found == actual.end()) {
            std::fprintf(stderr, "    missing on the receiver: %s\n", path.c_str());
            CYPS_CHECK(found != actual.end());
        } else if (found->second != hash) {
            std::fprintf(stderr, "    content differs: %s\n", path.c_str());
            CYPS_CHECK(found->second == hash);
        }
    }
    CYPS_CHECK(leftovers(received).empty());
}

/// Polls until `predicate` holds; false on timeout.
template <class Predicate>
[[nodiscard]] bool eventually(Predicate &&predicate, std::chrono::milliseconds timeout = 20s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!predicate()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(5ms);
    }
    return true;
}

/// A session whose link reports itself as relayed, as a Syncthing relay would be. Everything else
/// is the wrapped session.
class RelayedSession final : public ct::IPeerSession {
public:
    explicit RelayedSession(std::shared_ptr<ct::IPeerSession> inner) : inner_(std::move(inner)) {}

    [[nodiscard]] ct::PeerId localPeerId() const noexcept override { return inner_->localPeerId(); }
    [[nodiscard]] ct::PeerId remotePeerId() const noexcept override { return inner_->remotePeerId(); }
    [[nodiscard]] bool isConnected() const noexcept override { return inner_->isConnected(); }
    [[nodiscard]] ct::LinkMetrics metrics() const override {
        ct::LinkMetrics metrics = inner_->metrics();
        metrics.mode = ct::ConnectionMode::Relayed;
        return metrics;
    }
    ct::Result<std::shared_ptr<ct::IStream>> openStream(std::string_view protocolId,
                                                        ct::StreamPriority priority) override {
        return inner_->openStream(protocolId, priority);
    }
    ct::Status sendDatagram(std::uint8_t channelId, std::span<const std::uint8_t> payload) override {
        return inner_->sendDatagram(channelId, payload);
    }
    [[nodiscard]] std::size_t maxDatagramSize() const noexcept override { return inner_->maxDatagramSize(); }
    void setDatagramHandler(std::uint8_t channelId, ct::DatagramHandler handler) override {
        inner_->setDatagramHandler(channelId, std::move(handler));
    }
    void close() override { inner_->close(); }

private:
    std::shared_ptr<ct::IPeerSession> inner_;
};

} // namespace

// ---------------------------------------------------------------------------------------------------
// BLAKE3
// ---------------------------------------------------------------------------------------------------

CYPS_TEST(Blake3_knownVectors) {
    // Official test vectors of BLAKE3: the empty input and "abc".
    CYPS_CHECK(toHex(blake3({})) == "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262");
    const std::string abc = "abc";
    CYPS_CHECK(toHex(blake3(ct::asBytes(abc))) ==
               "6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85");

    // Incremental hashing, in pieces of any size, gives the digest of the whole.
    const std::vector<std::uint8_t> data = cypstest::randomBytes(300'000, 9);
    Blake3Hasher hasher;
    CYPS_CHECK(hasher.algorithm() == "blake3");
    for (std::size_t offset = 0; offset < data.size(); offset += 7919) {
        hasher.update(std::span<const std::uint8_t>(data.data() + offset,
                                                    std::min<std::size_t>(7919, data.size() - offset)));
    }
    CYPS_CHECK(hasher.finalize() == blake3(data));
    hasher.reset();
    CYPS_CHECK(toHex(hasher.finalize()) ==
               "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262");
    CYPS_CHECK(!Blake3Hasher::libraryVersion().empty());
    CYPS_CHECK(makeBlake3HasherFactory()()->algorithm() == "blake3");
}

// ---------------------------------------------------------------------------------------------------
// Whole transfers
// ---------------------------------------------------------------------------------------------------

CYPS_TEST(Transfer_folderArrivesIntact) {
    const cypstest::TempDir temp("folder");
    const fs::path source = temp.path() / "out" / "album";
    const fs::path destination = temp.path() / "in";
    makeAlbum(source);

    Inbox inbox;
    Network network;
    network.bobAccepts(inbox, destination);

    const auto sending = network.alice.send(network.connect(), source);
    CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
    const auto receiving = inbox.wait(0);
    CYPS_REQUIRE(receiving->waitUntilFinished(kFinishTimeout));

    CYPS_CHECK(sending->state() == TransferState::Completed && sending->error() == TransferError::None);
    CYPS_CHECK(receiving->state() == TransferState::Completed && receiving->error() == TransferError::None);
    expectSameTree(source, destination / "album");

    // The offer the receiver saw, and who it came from.
    const TransferOffer offer = receiving->offer();
    CYPS_CHECK(offer.name == "album" && offer.isDirectory && offer.fileCount == 8);
    CYPS_CHECK(offer.senderName == "alice" && offer.hashAlgorithm == "blake3");
    CYPS_CHECK(offer.senderFingerprint == network.aliceId);
    CYPS_CHECK(offer.id == sending->id());
    CYPS_CHECK(receiving->remotePeerId() == network.aliceId && sending->remotePeerId() == network.bobId);
    CYPS_CHECK(sending->direction() == TransferDirection::Send &&
               receiving->direction() == TransferDirection::Receive);

    // Both sides agree on what moved.
    const ProgressSnapshot sent = sending->progress();
    const ProgressSnapshot received = receiving->progress();
    CYPS_CHECK(sent.bytesTotal == offer.totalBytes && received.bytesTotal == offer.totalBytes);
    CYPS_CHECK(sent.bytesTransferred == sent.bytesTotal && received.bytesTransferred == received.bytesTotal);
    CYPS_CHECK(sent.blocksTransferred == sent.blocksTotal &&
               received.blocksTransferred == received.blocksTotal);
    CYPS_CHECK(sent.blocksResumed == 0 && received.blocksResumed == 0);
    CYPS_CHECK(sent.wireBytes == sent.bytesTotal &&
               received.wireBytes == received.bytesTotal); // no compression
    CYPS_CHECK(sent.filesTotal == 8 && sent.filesCompleted == 8 && received.filesCompleted == 8);
    CYPS_CHECK(sent.fraction() == 1.0 && received.fraction() == 1.0);
    CYPS_CHECK(received.averageSpeedMBps > 0.0);
    CYPS_CHECK(received.linkMode == ct::ConnectionMode::Loopback);

    // The manifest is available on both sides and cuts the large file into 512 KiB blocks.
    const auto manifest = receiving->manifest();
    CYPS_REQUIRE(manifest != nullptr && sending->manifest() != nullptr);
    const auto big = std::find_if(manifest->entries.begin(), manifest->entries.end(),
                                  [](const ManifestEntry &entry) { return entry.path == "album/m-big.bin"; });
    CYPS_REQUIRE(big != manifest->entries.end());
    CYPS_CHECK(big->blockSize == 512 * 1024 && big->blockCount == 19);
    CYPS_CHECK(receiving->receivedFiles().size() == 8);
    CYPS_CHECK(fs::equivalent(receiving->destinationDirectory(), destination));

    // Modification times travel with the files.
    const auto sourceTime = fs::last_write_time(source / "a-first.bin");
    const auto receivedTime = fs::last_write_time(destination / "album" / "a-first.bin");
    CYPS_CHECK(std::chrono::abs(sourceTime - receivedTime) < 2s);

    CYPS_CHECK(network.alice.activeSessions().empty() && network.bob.activeSessions().empty());
}

CYPS_TEST(Transfer_lostCompletionCanBeConfirmedWithoutResending) {
    const cypstest::TempDir temp("lost-completion");
    const fs::path source = temp.path() / "out" / "payload.bin";
    const fs::path destination = temp.path() / "in";
    const auto bytes = cypstest::randomBytes(300'000, 91);
    cypstest::writeFile(source, bytes);

    cypstest::Monitor gate;
    bool verifying = false;
    bool continueVerification = false;
    Inbox inbox;
    Network network;
    const auto link = network.connect();
    SessionCallbacks receiverCallbacks;
    receiverCallbacks.onStateChanged = [&](TransferState state, TransferError) {
        if (state == TransferState::Verifying) {
            // Every block is already on disk. Hold final verification until the sender has
            // handed all its bytes to the transport, then cut the link before Complete is sent.
            gate.update([&] { verifying = true; });
            CYPS_CHECK(gate.waitFor([&] { return continueVerification; }));
        }
    };
    network.bobAccepts(inbox, destination, receiverCallbacks);
    const auto sending = network.alice.send(link, source);
    const bool receiverReady = gate.waitFor([&] { return verifying; });
    const bool senderReady = eventually([&] { return sending->state() == TransferState::Verifying; });
    link->close();
    gate.update([&] { continueVerification = true; });
    CYPS_REQUIRE(receiverReady && senderReady);
    CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
    const auto receiving = inbox.wait(0);
    CYPS_REQUIRE(receiving->waitUntilFinished(kFinishTimeout));

    CYPS_CHECK(sending->state() == TransferState::Failed);
    CYPS_CHECK(sending->error() == TransferError::CompletionUnconfirmed);
    CYPS_CHECK(toString(sending->error()) == "CompletionUnconfirmed");
    CYPS_CHECK(receiving->state() == TransferState::Completed);
    CYPS_CHECK(receiving->error() == TransferError::None);
    CYPS_CHECK(cypstest::readFile(destination / source.filename()) == bytes);
    CYPS_CHECK(leftovers(destination).empty());

    // A new attempt reconciles with the verified destination and obtains the missing confirmation.
    network.bobAccepts(inbox, destination);
    const auto retry = network.alice.send(network.connect(), source);
    CYPS_REQUIRE(retry->waitUntilFinished(kFinishTimeout));
    const auto retriedReceive = inbox.wait(1);
    CYPS_REQUIRE(retriedReceive->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(retry->state() == TransferState::Completed);
    CYPS_CHECK(retriedReceive->state() == TransferState::Completed);
    CYPS_CHECK(retry->progress().wireBytes == 0);
    CYPS_CHECK(retry->progress().bytesResumed == bytes.size());
    CYPS_CHECK(retriedReceive->progress().wireBytes == 0);
    CYPS_CHECK(cypstest::readFile(destination / source.filename()) == bytes);
    CYPS_CHECK(leftovers(destination).empty());
}

CYPS_TEST(Transfer_resumesExactlyAfterACutAtHalf) {
    const cypstest::TempDir temp("resume");
    const fs::path source = temp.path() / "out" / "album";
    const fs::path destination = temp.path() / "in";
    makeAlbum(source);

    // A small receive buffer: at most one block per stream waits in memory, so that closing the
    // link really stops the transfer instead of letting the receiver finish from its buffer.
    TransferConfig bobConfig = testConfig("bob");
    bobConfig.receiveBufferBytes = 64 * 1024;
    Inbox inbox;
    Network network(testConfig("alice"), bobConfig);

    // --- First attempt: the link dies when the receiver holds half of the bytes ---------------------
    const std::shared_ptr<ct::IPeerSession> firstLink = network.connect();
    std::atomic<bool> cut{false};
    SessionCallbacks cutter;
    cutter.onProgress = [&](const ProgressSnapshot &progress) {
        if (progress.bytesTotal != 0 && progress.bytesTransferred * 2 >= progress.bytesTotal &&
            !cut.exchange(true)) {
            firstLink->close(); // every stream of both sides ends with Disconnected
        }
    };
    network.bobAccepts(inbox, destination, cutter);

    const auto firstSend = network.alice.send(firstLink, source);
    CYPS_REQUIRE(firstSend->waitUntilFinished(kFinishTimeout));
    const auto firstReceive = inbox.wait(0);
    CYPS_REQUIRE(firstReceive->waitUntilFinished(kFinishTimeout));

    CYPS_CHECK(cut.load());
    CYPS_CHECK(firstSend->state() == TransferState::Failed &&
               firstSend->error() == TransferError::Disconnected);
    CYPS_CHECK(firstReceive->state() == TransferState::Failed &&
               firstReceive->error() == TransferError::Disconnected);

    const ProgressSnapshot atCut = firstReceive->progress();
    const double fractionAtCut = atCut.fraction();
    std::printf("    cut at %.1f %%: %llu of %llu blocks held\n", fractionAtCut * 100.0,
                static_cast<unsigned long long>(atCut.blocksTransferred),
                static_cast<unsigned long long>(atCut.blocksTotal));
    CYPS_CHECK(fractionAtCut >= 0.5 && fractionAtCut < 0.9);
    CYPS_CHECK(atCut.blocksTransferred > 0 && atCut.blocksTransferred < atCut.blocksTotal);

    // What the cut left behind: the files that were complete are in place, the large one is a
    // part file with its state, the rest was not started.
    const fs::path album = destination / "album";
    CYPS_CHECK(fs::exists(album / "a-first.bin") && fs::exists(album / "b-notes.txt"));
    CYPS_CHECK(!fs::exists(album / "m-big.bin"));
    CYPS_REQUIRE(fs::exists(album / "m-big.bin.cypsend.part"));
    CYPS_REQUIRE(fs::exists(album / "m-big.bin.cypsend.state"));
    CYPS_CHECK(!fs::exists(album / "sub" / "z-last.bin"));

    // The state file is the bitfield of the large file. Together with the files already in place
    // it accounts for every block the receiver counted: nothing more, nothing less.
    const auto manifest = firstReceive->manifest();
    CYPS_REQUIRE(manifest != nullptr);
    const auto state = loadResumeState(album / "m-big.bin.cypsend.state");
    CYPS_REQUIRE(state.has_value());
    CYPS_CHECK(state->blocks.size() == 19 && state->blockSize == 512 * 1024);
    std::uint64_t blocksOnDisk = state->blocks.count();
    std::uint64_t bytesOnDisk = 0;
    for (std::size_t block = 0; block < state->blocks.size(); ++block) {
        if (state->blocks.test(block)) {
            bytesOnDisk +=
                std::min<std::uint64_t>(state->blockSize, state->fileSize - block * state->blockSize);
        }
    }
    for (const ManifestEntry &entry : manifest->entries) {
        if (entry.type == EntryType::File && entry.path != "album/m-big.bin" &&
            fs::exists(destination / utf8Path(entry.path))) {
            blocksOnDisk += entry.blockCount;
            bytesOnDisk += entry.size;
        }
    }
    CYPS_CHECK(blocksOnDisk == atCut.blocksTransferred);
    CYPS_CHECK(bytesOnDisk == atCut.bytesTransferred);

    // --- Second attempt: a new connection, the same folder, the same destination --------------------
    network.bobAccepts(inbox, destination);
    const auto secondSend = network.alice.send(network.connect(), source);
    CYPS_REQUIRE(secondSend->waitUntilFinished(kFinishTimeout));
    const auto secondReceive = inbox.wait(1);
    CYPS_REQUIRE(secondReceive->waitUntilFinished(kFinishTimeout));

    CYPS_CHECK(secondSend->state() == TransferState::Completed);
    CYPS_CHECK(secondReceive->state() == TransferState::Completed);
    CYPS_CHECK(!(secondSend->id() == firstSend->id())); // a new attempt, recognised by its content

    // The resume bitfield carried exactly the blocks held at the cut...
    const ProgressSnapshot resent = secondSend->progress();
    const ProgressSnapshot refilled = secondReceive->progress();
    CYPS_CHECK(refilled.blocksResumed == atCut.blocksTransferred);
    CYPS_CHECK(refilled.bytesResumed == atCut.bytesTransferred);
    CYPS_CHECK(resent.blocksResumed == atCut.blocksTransferred);
    CYPS_CHECK(resent.bytesResumed == atCut.bytesTransferred);

    // ...and the sender sent exactly the others: not one block twice.
    CYPS_CHECK(resent.blocksTransferred == resent.blocksTotal);
    CYPS_CHECK(resent.blocksTransferred - resent.blocksResumed ==
               atCut.blocksTotal - atCut.blocksTransferred);
    CYPS_CHECK(resent.wireBytes == resent.bytesTotal - atCut.bytesTransferred);
    CYPS_CHECK(refilled.wireBytes == refilled.bytesTotal - atCut.bytesTransferred);
    std::printf("    resumed with %llu blocks, sent the %llu missing ones (%llu bytes on the wire)\n",
                static_cast<unsigned long long>(resent.blocksResumed),
                static_cast<unsigned long long>(resent.blocksTransferred - resent.blocksResumed),
                static_cast<unsigned long long>(resent.wireBytes));

    // Final integrity: every file has the BLAKE3 hash of its source, and nothing temporary is left.
    expectSameTree(source, album);
    for (const ManifestEntry &entry : manifest->entries) {
        if (entry.type == EntryType::File) {
            CYPS_CHECK(blake3(cypstest::readFile(destination / utf8Path(entry.path))) == entry.contentHash);
        }
    }
}

CYPS_TEST(Transfer_changedSourceDiscardsTheStalePart) {
    const cypstest::TempDir temp("stale");
    const fs::path source = temp.path() / "out" / "album";
    const fs::path destination = temp.path() / "in";
    makeAlbum(source);

    TransferConfig bobConfig = testConfig("bob");
    bobConfig.receiveBufferBytes = 64 * 1024; // see Transfer_resumesExactlyAfterACutAtHalf
    Inbox inbox;
    Network network(testConfig("alice"), bobConfig);
    const std::shared_ptr<ct::IPeerSession> firstLink = network.connect();
    std::atomic<bool> cut{false};
    SessionCallbacks cutter;
    cutter.onProgress = [&](const ProgressSnapshot &progress) {
        if (progress.bytesTotal != 0 && progress.bytesTransferred * 2 >= progress.bytesTotal &&
            !cut.exchange(true)) {
            firstLink->close();
        }
    };
    network.bobAccepts(inbox, destination, cutter);
    const auto firstSend = network.alice.send(firstLink, source);
    CYPS_REQUIRE(firstSend->waitUntilFinished(kFinishTimeout));
    CYPS_REQUIRE(inbox.wait(0)->waitUntilFinished(kFinishTimeout));
    CYPS_REQUIRE(fs::exists(destination / "album" / "m-big.bin.cypsend.part"));

    // The large file changes before the second attempt: same size, other content.
    cypstest::writeFile(source / "m-big.bin", cypstest::randomBytes(9 * 1024 * 1024 + 4321, 99));

    network.bobAccepts(inbox, destination);
    const auto secondSend = network.alice.send(network.connect(), source);
    CYPS_REQUIRE(secondSend->waitUntilFinished(kFinishTimeout));
    const auto secondReceive = inbox.wait(1);
    CYPS_REQUIRE(secondReceive->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(secondSend->state() == TransferState::Completed &&
               secondReceive->state() == TransferState::Completed);

    // Not one block of the old part was reused: only the two small files that were complete count.
    const ProgressSnapshot refilled = secondReceive->progress();
    CYPS_CHECK(refilled.bytesResumed == 500'000);
    expectSameTree(source, destination / "album");
}

CYPS_TEST(Transfer_sameFolderTwiceSendsNothing) {
    const cypstest::TempDir temp("twice");
    const fs::path source = temp.path() / "out" / "album";
    const fs::path destination = temp.path() / "in";
    makeAlbum(source);

    Inbox inbox;
    Network network;
    network.bobAccepts(inbox, destination);
    const auto link = network.connect();
    CYPS_REQUIRE(network.alice.send(link, source)->waitUntilFinished(kFinishTimeout));
    CYPS_REQUIRE(inbox.wait(0)->waitUntilFinished(kFinishTimeout));

    // The destination already holds identical files: the bitfield comes back full.
    const auto again = network.alice.send(link, source);
    CYPS_REQUIRE(again->waitUntilFinished(kFinishTimeout));
    CYPS_REQUIRE(inbox.wait(1)->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(again->state() == TransferState::Completed);
    const ProgressSnapshot progress = again->progress();
    CYPS_CHECK(progress.blocksResumed == progress.blocksTotal && progress.wireBytes == 0);
    expectSameTree(source, destination / "album"); // and no "name (1)" copy appeared
}

CYPS_TEST(Transfer_singleFileAndNameConflict) {
    const cypstest::TempDir temp("single");
    const fs::path source = temp.path() / "out" / "report.pdf";
    const fs::path destination = temp.path() / "in";
    cypstest::writeFile(source, cypstest::randomBytes(123'456, 1));

    Inbox inbox;
    Network network;
    network.bobAccepts(inbox, destination);
    const auto link = network.connect();

    const auto first = network.alice.send(link, source);
    CYPS_REQUIRE(first->waitUntilFinished(kFinishTimeout));
    CYPS_REQUIRE(inbox.wait(0)->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(first->state() == TransferState::Completed);
    CYPS_CHECK(!inbox.wait(0)->offer().isDirectory && inbox.wait(0)->offer().fileCount == 1);
    CYPS_CHECK(cypstest::readFile(destination / "report.pdf") == cypstest::readFile(source));

    // Another file of the same name: the default policy keeps both.
    const auto changed = cypstest::randomBytes(100'000, 2);
    cypstest::writeFile(source, changed);
    const auto second = network.alice.send(link, source);
    CYPS_REQUIRE(second->waitUntilFinished(kFinishTimeout));
    const auto received = inbox.wait(1);
    CYPS_REQUIRE(received->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(second->state() == TransferState::Completed);
    CYPS_CHECK(cypstest::readFile(destination / "report (1).pdf") == changed);
    CYPS_CHECK(fs::file_size(destination / "report.pdf") == 123'456);
    CYPS_REQUIRE(received->receivedFiles().size() == 1);
    CYPS_CHECK(received->receivedFiles().front().filename() == "report (1).pdf");
}

// ---------------------------------------------------------------------------------------------------
// Consent
// ---------------------------------------------------------------------------------------------------

CYPS_TEST(Transfer_offerCanBeDeclined) {
    const cypstest::TempDir temp("decline");
    const fs::path source = temp.path() / "out" / "secret.bin";
    cypstest::writeFile(source, cypstest::randomBytes(200'000, 1));

    Inbox inbox;
    Network network;
    network.bob.setOnIncomingOffer(
        [&](const TransferOffer &offer, const std::shared_ptr<ReceiveSession> &session) {
            CYPS_CHECK(offer.totalBytes == 200'000 && offer.name == "secret.bin");
            inbox.monitor.update([&] { inbox.sessions.push_back(session); });
            session->reject("no thanks");
            session->accept(temp.path() / "in"); // too late: only the first answer counts
        });

    const auto sending = network.alice.send(network.connect(), source);
    CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
    const auto receiving = inbox.wait(0);
    CYPS_REQUIRE(receiving->waitUntilFinished(kFinishTimeout));

    CYPS_CHECK(sending->state() == TransferState::Cancelled && sending->error() == TransferError::Rejected);
    CYPS_CHECK(sending->errorMessage() == "no thanks");
    CYPS_CHECK(receiving->state() == TransferState::Cancelled &&
               receiving->error() == TransferError::Rejected);
    CYPS_CHECK(!fs::exists(temp.path() / "in"));
    CYPS_CHECK(sending->progress().bytesTransferred == 0);
}

CYPS_TEST(Transfer_withoutHandlerOrAnswerIsDeclined) {
    const cypstest::TempDir temp("nohandler");
    const fs::path source = temp.path() / "file.bin";
    cypstest::writeFile(source, cypstest::randomBytes(1000, 1));

    {
        // Nobody listens for offers.
        Network network;
        const auto sending = network.alice.send(network.connect(), source);
        CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
        CYPS_CHECK(sending->state() == TransferState::Cancelled &&
                   sending->error() == TransferError::Rejected);
    }
    {
        // The application takes the offer and never answers: the timeout declines for it.
        TransferConfig bobConfig = testConfig("bob");
        bobConfig.offerTimeout = 300ms;
        Inbox inbox;
        Network network(testConfig("alice"), bobConfig);
        network.bob.setOnIncomingOffer(
            [&](const TransferOffer &, const std::shared_ptr<ReceiveSession> &session) {
                inbox.monitor.update([&] { inbox.sessions.push_back(session); });
            });
        const auto sending = network.alice.send(network.connect(), source);
        CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
        const auto receiving = inbox.wait(0);
        CYPS_REQUIRE(receiving->waitUntilFinished(kFinishTimeout));
        CYPS_CHECK(sending->state() == TransferState::Failed && sending->error() == TransferError::Timeout);
        CYPS_CHECK(receiving->state() == TransferState::Failed &&
                   receiving->error() == TransferError::Timeout);
        receiving->accept(temp.path() / "late"); // no effect
        CYPS_CHECK(!fs::exists(temp.path() / "late"));
    }
}

CYPS_TEST(Transfer_requestsThatCannotStartFailAtOnce) {
    const cypstest::TempDir temp("invalid");
    Network network;
    const auto link = network.connect();

    const auto noSession = network.alice.send(nullptr, temp.path() / "x");
    CYPS_CHECK(noSession->state() == TransferState::Failed &&
               noSession->error() == TransferError::InvalidArgument);
    CYPS_CHECK(noSession->waitUntilFinished(0ms));

    const auto nothing = network.alice.send(link, SendRequest{});
    CYPS_CHECK(nothing->state() == TransferState::Failed &&
               nothing->error() == TransferError::InvalidArgument);

    const auto missing = network.alice.send(link, temp.path() / "does-not-exist");
    CYPS_REQUIRE(missing->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(missing->state() == TransferState::Failed &&
               missing->error() == TransferError::SourceNotFound);

    TransferManager bare{TransferConfig{}}; // no hasher
    const auto unhashed = bare.send(link, temp.path() / "x");
    CYPS_CHECK(unhashed->state() == TransferState::Failed && unhashed->error() == TransferError::NoHasher);

    // A peer that does not speak cypsend: the control stream is refused by the transport.
    const auto strangerBackend =
        ct::loopback::createLoopbackBackend(network.hub, ct::loopback::makeLoopbackPeerId("stranger"));
    CYPS_REQUIRE(strangerBackend->listen());
    cypstest::Monitor monitor;
    std::shared_ptr<ct::IPeerSession> strangerLink;
    ct::ConnectOptions options;
    options.peer = ct::loopback::makeLoopbackPeerId("stranger");
    CYPS_REQUIRE(
        network.aliceBackend->connect(options, [&](ct::Result<std::shared_ptr<ct::IPeerSession>> result) {
            monitor.update([&] { strangerLink = result ? *result : nullptr; });
        }));
    CYPS_REQUIRE(monitor.waitFor([&] { return strangerLink != nullptr; }));
    cypstest::writeFile(temp.path() / "file.bin", cypstest::randomBytes(1000, 1));
    const auto unsupported = network.alice.send(strangerLink, temp.path() / "file.bin");
    CYPS_REQUIRE(unsupported->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(unsupported->state() == TransferState::Failed &&
               unsupported->error() == TransferError::PeerUnsupported);
    strangerBackend->shutdown();
}

// ---------------------------------------------------------------------------------------------------
// Control: bandwidth, pause, cancel, shutdown
// ---------------------------------------------------------------------------------------------------

CYPS_TEST(Transfer_bandwidthLimitIsEnforced) {
    const cypstest::TempDir temp("limit");
    const fs::path source = temp.path() / "out" / "slow.bin";
    cypstest::writeFile(source, cypstest::randomBytes(512 * 1024, 1));

    TransferConfig aliceConfig = testConfig("alice");
    aliceConfig.maxBandwidthBytesPerSec = 256 * 1024;
    Inbox inbox;
    Network network(aliceConfig, testConfig("bob"));
    network.bobAccepts(inbox, temp.path() / "in");

    const auto started = std::chrono::steady_clock::now();
    const auto sending = network.alice.send(network.connect(), source);
    CYPS_CHECK(sending->maxBandwidthBytesPerSec() == 256 * 1024);
    CYPS_REQUIRE(eventually([&] { return sending->progress().state == TransferState::Transferring; }));
    CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
    const auto elapsed = std::chrono::steady_clock::now() - started;

    CYPS_CHECK(sending->state() == TransferState::Completed);
    CYPS_CHECK(sending->progress().bandwidthLimitBytesPerSec == 256 * 1024);
    // 512 KiB at 256 KiB/s with a 64 KiB burst: 1.75 s in theory.
    CYPS_CHECK(elapsed >= 1300ms);
    CYPS_CHECK(elapsed < 15s);
    CYPS_CHECK(sending->progress().averageSpeedMBps < 0.45);
    CYPS_CHECK(cypstest::readFile(temp.path() / "in" / "slow.bin") == cypstest::readFile(source));
}

CYPS_TEST(Transfer_receiverCanCapTheSender) {
    const cypstest::TempDir temp("rxlimit");
    const fs::path source = temp.path() / "out" / "slow.bin";
    cypstest::writeFile(source, cypstest::randomBytes(512 * 1024, 1));

    TransferConfig bobConfig = testConfig("bob");
    bobConfig.maxBandwidthBytesPerSec = 256 * 1024; // the receiver's wish travels to the sender
    Inbox inbox;
    Network network(testConfig("alice"), bobConfig);
    network.bobAccepts(inbox, temp.path() / "in");

    const auto started = std::chrono::steady_clock::now();
    const auto sending = network.alice.send(network.connect(), source);
    CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
    const auto elapsed = std::chrono::steady_clock::now() - started;
    CYPS_CHECK(sending->state() == TransferState::Completed);
    CYPS_CHECK(sending->maxBandwidthBytesPerSec() == 0); // nothing was asked on this side
    CYPS_CHECK(sending->progress().bandwidthLimitBytesPerSec == 256 * 1024);
    CYPS_CHECK(elapsed >= 1300ms);
}

CYPS_TEST(Transfer_relayedLinkGetsOneStreamAndACap) {
    const cypstest::TempDir temp("relay");
    const fs::path source = temp.path() / "out" / "via-relay.bin";
    cypstest::writeFile(source, cypstest::randomBytes(512 * 1024, 1));

    TransferConfig aliceConfig = testConfig("alice");
    aliceConfig.maxParallelStreams = 4;
    aliceConfig.relayedMaxBandwidthBytesPerSec = 256 * 1024;
    Inbox inbox;
    Network network(aliceConfig, testConfig("bob"));
    network.bobAccepts(inbox, temp.path() / "in");

    // The same file over the direct link first: four streams, no cap.
    const auto direct = network.alice.send(network.connect(), source);
    std::uint32_t directStreams = 0;
    while (!direct->waitUntilFinished(1ms)) {
        directStreams = std::max(directStreams, direct->progress().activeStreams);
    }
    CYPS_CHECK(direct->state() == TransferState::Completed);
    CYPS_CHECK(direct->progress().bandwidthLimitBytesPerSec == 0);
    fs::remove(temp.path() / "in" / "via-relay.bin");

    // Then over a link that reports ConnectionMode::Relayed.
    const auto relayedLink = std::make_shared<RelayedSession>(network.connect());
    const auto started = std::chrono::steady_clock::now();
    const auto relayed = network.alice.send(relayedLink, source);
    std::uint32_t relayedStreams = 0;
    while (!relayed->waitUntilFinished(1ms)) {
        relayedStreams = std::max(relayedStreams, relayed->progress().activeStreams);
    }
    const auto elapsed = std::chrono::steady_clock::now() - started;
    const ProgressSnapshot progress = relayed->progress();

    CYPS_CHECK(relayed->state() == TransferState::Completed);
    CYPS_CHECK(progress.linkMode == ct::ConnectionMode::Relayed);
    CYPS_CHECK(progress.bandwidthLimitBytesPerSec == 256 * 1024);
    CYPS_CHECK(relayedStreams == 1);
    CYPS_CHECK(directStreams <= 4);
    CYPS_CHECK(elapsed >= 1300ms); // the relay cap slowed it down
    std::printf("    direct: up to %u streams; relayed: %u stream, %.2f s\n", directStreams, relayedStreams,
                std::chrono::duration<double>(elapsed).count());
    CYPS_CHECK(cypstest::readFile(temp.path() / "in" / "via-relay.bin") == cypstest::readFile(source));
}

CYPS_TEST(Transfer_pauseAndResume) {
    const cypstest::TempDir temp("pause");
    const fs::path source = temp.path() / "out" / "paused.bin";
    cypstest::writeFile(source, cypstest::randomBytes(1024 * 1024, 1));

    TransferConfig aliceConfig = testConfig("alice");
    aliceConfig.maxBandwidthBytesPerSec = 512 * 1024; // slow enough to pause in the middle
    Inbox inbox;
    Network network(aliceConfig, testConfig("bob"));
    network.bobAccepts(inbox, temp.path() / "in");

    const auto sending = network.alice.send(network.connect(), source);
    const auto receiving = inbox.wait(0);
    CYPS_REQUIRE(eventually([&] { return receiving->progress().bytesTransferred >= 128 * 1024; }));

    // Paused by the receiver: both sides show it, and the bytes stop.
    receiving->pause();
    CYPS_REQUIRE(eventually([&] {
        return sending->state() == TransferState::Paused && receiving->state() == TransferState::Paused;
    }));
    std::this_thread::sleep_for(300ms); // blocks already on their way are still written
    const std::uint64_t frozen = receiving->progress().bytesTransferred;
    std::this_thread::sleep_for(500ms);
    CYPS_CHECK(receiving->progress().bytesTransferred == frozen);
    CYPS_CHECK(frozen < 1024 * 1024);
    CYPS_CHECK(!sending->waitUntilFinished(0ms));

    // The sender cannot lift a pause the receiver asked for.
    sending->resume();
    std::this_thread::sleep_for(200ms);
    CYPS_CHECK(sending->state() == TransferState::Paused);

    receiving->resume();
    sending->setMaxBandwidthBytesPerSec(0);
    CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
    CYPS_REQUIRE(receiving->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(sending->state() == TransferState::Completed &&
               receiving->state() == TransferState::Completed);
    CYPS_CHECK(cypstest::readFile(temp.path() / "in" / "paused.bin") == cypstest::readFile(source));
}

CYPS_TEST(Transfer_cancelBySenderRemovesPartialFiles) {
    const cypstest::TempDir temp("cancel-tx");
    const fs::path source = temp.path() / "out" / "cancelled.bin";
    cypstest::writeFile(source, cypstest::randomBytes(2 * 1024 * 1024, 1));

    TransferConfig aliceConfig = testConfig("alice");
    aliceConfig.maxBandwidthBytesPerSec = 512 * 1024;
    Inbox inbox;
    Network network(aliceConfig, testConfig("bob"));
    network.bobAccepts(inbox, temp.path() / "in");

    const auto sending = network.alice.send(network.connect(), source);
    const auto receiving = inbox.wait(0);
    CYPS_REQUIRE(eventually([&] { return receiving->progress().bytesTransferred >= 128 * 1024; }));
    CYPS_CHECK(fs::exists(temp.path() / "in" / "cancelled.bin.cypsend.part"));

    sending->cancel();
    CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
    CYPS_REQUIRE(receiving->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(sending->state() == TransferState::Cancelled && sending->error() == TransferError::None);
    CYPS_CHECK(receiving->state() == TransferState::Cancelled &&
               receiving->error() == TransferError::CancelledByPeer);
    CYPS_CHECK(leftovers(temp.path() / "in").empty());
    CYPS_CHECK(!fs::exists(temp.path() / "in" / "cancelled.bin"));
}

CYPS_TEST(Transfer_cancelByReceiverReachesTheSender) {
    const cypstest::TempDir temp("cancel-rx");
    const fs::path source = temp.path() / "out" / "cancelled.bin";
    cypstest::writeFile(source, cypstest::randomBytes(2 * 1024 * 1024, 1));

    TransferConfig aliceConfig = testConfig("alice");
    aliceConfig.maxBandwidthBytesPerSec = 512 * 1024;
    TransferConfig bobConfig = testConfig("bob");
    bobConfig.keepPartialFilesOnCancel = true;
    Inbox inbox;
    Network network(aliceConfig, bobConfig);
    network.bobAccepts(inbox, temp.path() / "in");

    const auto sending = network.alice.send(network.connect(), source);
    const auto receiving = inbox.wait(0);
    CYPS_REQUIRE(eventually([&] { return receiving->progress().bytesTransferred >= 128 * 1024; }));

    receiving->cancel();
    CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
    CYPS_REQUIRE(receiving->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(receiving->state() == TransferState::Cancelled && receiving->error() == TransferError::None);
    // The data streams are reset before the reason arrives on the control stream: the sender must
    // still report the reason, not a mere disconnection.
    CYPS_CHECK(sending->state() == TransferState::Cancelled &&
               sending->error() == TransferError::CancelledByPeer);
    // keepPartialFilesOnCancel: the part and its state stay, ready for a later attempt.
    CYPS_CHECK(fs::exists(temp.path() / "in" / "cancelled.bin.cypsend.part"));
    CYPS_CHECK(fs::exists(temp.path() / "in" / "cancelled.bin.cypsend.state"));
}

CYPS_TEST(Transfer_managerShutdownKeepsWhatCanBeResumed) {
    const cypstest::TempDir temp("shutdown");
    const fs::path source = temp.path() / "out" / "interrupted.bin";
    cypstest::writeFile(source, cypstest::randomBytes(2 * 1024 * 1024, 1));

    TransferConfig aliceConfig = testConfig("alice");
    aliceConfig.maxBandwidthBytesPerSec = 512 * 1024;
    Inbox inbox;
    Network network(aliceConfig, testConfig("bob"));
    network.bobAccepts(inbox, temp.path() / "in");

    const auto sending = network.alice.send(network.connect(), source);
    const auto receiving = inbox.wait(0);
    CYPS_REQUIRE(eventually([&] { return receiving->progress().bytesTransferred >= 128 * 1024; }));
    CYPS_CHECK(network.bob.activeSessions().size() == 1 && network.alice.activeSessions().size() == 1);

    network.bob.shutdown(); // returns once the worker has stopped
    CYPS_CHECK(receiving->state() == TransferState::Failed &&
               receiving->error() == TransferError::ShuttingDown);
    CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(sending->state() == TransferState::Failed && sending->error() == TransferError::Disconnected);
    CYPS_CHECK(fs::exists(temp.path() / "in" / "interrupted.bin.cypsend.part"));
    CYPS_CHECK(loadResumeState(temp.path() / "in" / "interrupted.bin.cypsend.state").has_value());
    CYPS_CHECK(network.bob.activeSessions().empty());

    // After shutdown the manager refuses new work instead of hanging.
    const auto refused = network.bob.send(network.connect(), source);
    CYPS_CHECK(refused->state() == TransferState::Failed && refused->error() == TransferError::ShuttingDown);
}

// ---------------------------------------------------------------------------------------------------
// Zstandard
// ---------------------------------------------------------------------------------------------------

#if defined(CYPSEND_HAS_ZSTD)

CYPS_TEST(Zstd_compressesTextAndBypassesNoise) {
    ZstdCompressor compressor;
    CYPS_CHECK(compressor.name() == "zstd" && !ZstdCompressor::libraryVersion().empty());
    std::vector<std::uint8_t> packed;
    std::vector<std::uint8_t> unpacked;

    const auto text = cypstest::textBytes(512 * 1024, 1);
    for (const CompressionEffort effort :
         {CompressionEffort::Fast, CompressionEffort::Balanced, CompressionEffort::High}) {
        CYPS_REQUIRE(compressor.compress(text, packed, effort));
        CYPS_CHECK(packed.size() < text.size() / 2);
        CYPS_REQUIRE(compressor.decompress(packed, text.size(), unpacked));
        CYPS_CHECK(unpacked == text);
    }

    // Data that does not compress is reported as such: the block then travels raw.
    const auto noise = cypstest::randomBytes(512 * 1024, 2);
    CYPS_CHECK(!compressor.compress(noise, packed, CompressionEffort::Balanced));
    CYPS_CHECK(!compressor.compress({}, packed, CompressionEffort::Fast));

    // Decompression never trusts its input.
    CYPS_REQUIRE(compressor.compress(text, packed, CompressionEffort::Fast));
    CYPS_CHECK(!compressor.decompress(packed, text.size() - 1, unpacked)); // not the size the manifest gives
    CYPS_CHECK(!compressor.decompress(packed, text.size() + 1, unpacked));
    std::vector<std::uint8_t> corrupt = packed;
    corrupt[corrupt.size() / 2] ^= 0xFF;
    // A corrupt frame must not crash or overrun; whether zstd notices is its business, the block
    // hash catches whatever it lets through.
    (void)compressor.decompress(corrupt, text.size(), unpacked);
    CYPS_CHECK(unpacked.size() <= text.size());
    CYPS_CHECK(!compressor.decompress(noise, noise.size(), unpacked));
}

CYPS_TEST(Transfer_compressedBlocksArriveIntact) {
    const cypstest::TempDir temp("zstd");
    const fs::path source = temp.path() / "out" / "mixed";
    cypstest::writeFile(source / "log.txt", cypstest::textBytes(3 * 1024 * 1024, 1));
    cypstest::writeFile(source / "video.bin", cypstest::randomBytes(2 * 1024 * 1024, 2));

    TransferConfig aliceConfig = testConfig("alice");
    TransferConfig bobConfig = testConfig("bob");
    aliceConfig.compression = CompressionMode::Balanced;
    bobConfig.compression = CompressionMode::Balanced;
    Inbox inbox;
    Network network(aliceConfig, bobConfig);
    network.bobAccepts(inbox, temp.path() / "in");

    const auto sending = network.alice.send(network.connect(), source);
    CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
    CYPS_REQUIRE(inbox.wait(0)->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(sending->state() == TransferState::Completed);
    expectSameTree(source, temp.path() / "in" / "mixed");

    // The text shrank a lot; the noise went through raw, at no more than its own size.
    const ProgressSnapshot progress = sending->progress();
    std::printf("    %llu payload bytes travelled as %llu\n",
                static_cast<unsigned long long>(progress.bytesTotal),
                static_cast<unsigned long long>(progress.wireBytes));
    CYPS_CHECK(progress.wireBytes < progress.bytesTotal - 2 * 1024 * 1024);
    CYPS_CHECK(progress.wireBytes >= 2 * 1024 * 1024);
    CYPS_CHECK(inbox.wait(0)->progress().wireBytes == progress.wireBytes);
}

CYPS_TEST(Transfer_compressionNeedsBothSides) {
    const cypstest::TempDir temp("zstd-one-side");
    const fs::path source = temp.path() / "out" / "log.txt";
    cypstest::writeFile(source, cypstest::textBytes(1024 * 1024, 1));

    TransferConfig aliceConfig = testConfig("alice");
    aliceConfig.compression = CompressionMode::High;
    TransferConfig bobConfig = testConfig("bob");
    bobConfig.compressor = nullptr; // a receiver built without CyPSend::Zstd
    Inbox inbox;
    Network network(aliceConfig, bobConfig);
    network.bobAccepts(inbox, temp.path() / "in");

    const auto sending = network.alice.send(network.connect(), source);
    CYPS_REQUIRE(sending->waitUntilFinished(kFinishTimeout));
    CYPS_CHECK(sending->state() == TransferState::Completed);
    CYPS_CHECK(sending->progress().wireBytes == 1024 * 1024); // negotiated down to raw blocks
    CYPS_CHECK(cypstest::readFile(temp.path() / "in" / "log.txt") == cypstest::readFile(source));
}

#endif // CYPSEND_HAS_ZSTD
