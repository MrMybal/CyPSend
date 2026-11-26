// Unit tests of CyPSend::Core: everything that needs neither a transport nor a third-party library.
// The internal headers (wire format, manifest codec, resume state) are tested directly.

#include "TestSupport.hpp"

#include <CyPSend/Bitfield.hpp>
#include <CyPSend/IHasher.hpp>
#include <CyPSend/Manifest.hpp>
#include <CyPSend/TokenBucket.hpp>
#include <CyPSend/TransferConfig.hpp>

#include "ManifestBuilder.hpp"
#include "ManifestCodec.hpp"
#include "Messages.hpp"
#include "PathUtils.hpp"
#include "PlatformFile.hpp"
#include "ResumeState.hpp"
#include "Wire.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace cypsend;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

/// A stand-in for BLAKE3 so that Core is tested on its own: four chained FNV-1a lanes. Not a
/// cryptographic hash, only deterministic and sensitive to every input byte.
class TestHasher final : public IHasher {
public:
    [[nodiscard]] std::string_view algorithm() const noexcept override { return "test-fnv"; }

    void reset() override {
        for (std::size_t i = 0; i < 4; ++i) {
            lanes_[i] = 0xCBF29CE484222325ULL + i * 0x9E3779B97F4A7C15ULL;
        }
        length_ = 0;
    }

    void update(std::span<const std::uint8_t> data) override {
        for (const std::uint8_t byte : data) {
            std::uint64_t &lane = lanes_[length_ % 4];
            lane = (lane ^ byte) * 0x100000001B3ULL;
            ++length_;
        }
    }

    [[nodiscard]] Hash256 finalize() override {
        Hash256 digest{};
        std::uint64_t mix = length_;
        for (std::size_t i = 0; i < 4; ++i) {
            mix = (mix ^ lanes_[i]) * 0x100000001B3ULL;
            for (std::size_t j = 0; j < 8; ++j) {
                digest[i * 8 + j] = static_cast<std::uint8_t>((mix >> (8 * j)) & 0xFF);
            }
        }
        return digest;
    }

private:
    std::uint64_t lanes_[4]{};
    std::uint64_t length_{0};
};

[[nodiscard]] Manifest sampleManifest() {
    Manifest manifest;
    manifest.name = "album";
    manifest.isDirectory = true;
    manifest.hashAlgorithm = "test-fnv";
    const auto add = [&](const std::string &path, std::uint64_t size, EntryType type = EntryType::File) {
        ManifestEntry entry;
        entry.type = type;
        entry.path = path;
        entry.size = size;
        entry.modifiedTime = 1'700'000'000;
        entry.blockSize = type == EntryType::File ? chooseBlockSize(size) : 0;
        entry.contentHash.fill(static_cast<std::uint8_t>(manifest.entries.size() + 1));
        manifest.entries.push_back(entry);
    };
    add("album/a.bin", 200'000); // 4 blocks of 64 KiB
    add("album/empty", 0);       // no block
    add("album/keep", 0, EntryType::Directory);
    add("album/z.bin", 64 * 1024 + 1); // 2 blocks
    CYPS_REQUIRE(assignBlockRanges(manifest));
    manifest.blockHashes.resize(6);
    for (std::size_t i = 0; i < manifest.blockHashes.size(); ++i) {
        manifest.blockHashes[i].fill(static_cast<std::uint8_t>(0xA0 + i));
    }
    return manifest;
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// Bitfield
// ---------------------------------------------------------------------------------------------------

CYPS_TEST(Bitfield_setTestCount) {
    Bitfield field(21);
    CYPS_CHECK(field.size() == 21);
    CYPS_CHECK(field.none());
    CYPS_CHECK(field.bytes().size() == 3);

    field.set(0);
    field.set(7);
    field.set(8);
    field.set(20);
    field.set(20); // setting twice counts once
    CYPS_CHECK(field.count() == 4);
    CYPS_CHECK(field.test(0) && field.test(7) && field.test(8) && field.test(20));
    CYPS_CHECK(!field.test(1) && !field.test(19));
    CYPS_CHECK(field.bytes()[0] == 0x81 && field.bytes()[1] == 0x01 && field.bytes()[2] == 0x10);

    field.set(7, false);
    CYPS_CHECK(field.count() == 3 && !field.test(7));

    field.setAll();
    CYPS_CHECK(field.all() && field.count() == 21);
    CYPS_CHECK(field.bytes()[2] == 0x1F); // padding bits stay clear
    field.clearAll();
    CYPS_CHECK(field.none());
}

CYPS_TEST(Bitfield_firstClear) {
    Bitfield field(40);
    CYPS_CHECK(field.firstClear() == 0);
    for (std::size_t i = 0; i < 19; ++i) {
        field.set(i);
    }
    CYPS_CHECK(field.firstClear() == 19);
    CYPS_CHECK(field.firstClear(19) == 19);
    CYPS_CHECK(field.firstClear(20) == 20);
    field.set(19);
    field.set(20);
    CYPS_CHECK(field.firstClear(3) == 21);
    field.setAll();
    CYPS_CHECK(field.firstClear() == 40);
    CYPS_CHECK(field.firstClear(40) == 40);
    CYPS_CHECK(Bitfield().firstClear() == 0);
}

CYPS_TEST(Bitfield_bytesRoundTrip) {
    Bitfield field(13);
    field.set(1);
    field.set(12);
    const auto copy = Bitfield::fromBytes(field.bytes(), 13);
    CYPS_REQUIRE(copy.has_value());
    CYPS_CHECK(*copy == field);
    CYPS_CHECK(copy->count() == 2);

    const std::vector<std::uint8_t> wrongLength = {0x00};
    CYPS_CHECK(!Bitfield::fromBytes(wrongLength, 13));
    const std::vector<std::uint8_t> paddingSet = {0x00, 0x20}; // bit 13 does not exist
    CYPS_CHECK(!Bitfield::fromBytes(paddingSet, 13));
    CYPS_CHECK(Bitfield::fromBytes({}, 0).has_value());
}

// ---------------------------------------------------------------------------------------------------
// TokenBucket
// ---------------------------------------------------------------------------------------------------

CYPS_TEST(TokenBucket_grantsRefillsAndWaits) {
    const TokenBucket::Clock::time_point start{};
    TokenBucket bucket(1000, 500, start);
    CYPS_CHECK(!bucket.unlimited());
    CYPS_CHECK(bucket.take(800, start) == 500); // the burst, no more
    CYPS_CHECK(bucket.take(1, start) == 0);

    CYPS_CHECK(bucket.available(start + 100ms) == 100);
    const auto wait = bucket.timeUntilAvailable(300, start + 100ms);
    CYPS_CHECK(wait >= 200ms && wait <= 201ms);

    CYPS_CHECK(bucket.take(300, start + 300ms) == 300);
    bucket.refund(300);
    CYPS_CHECK(bucket.available(start + 300ms) == 300);

    // Idle time never accrues beyond the burst.
    CYPS_CHECK(bucket.available(start + 60s) == 500);
}

CYPS_TEST(TokenBucket_unlimitedAndRateChange) {
    const TokenBucket::Clock::time_point start{};
    TokenBucket bucket;
    CYPS_CHECK(bucket.unlimited());
    CYPS_CHECK(bucket.take(1'000'000'000, start) == 1'000'000'000);
    CYPS_CHECK(bucket.timeUntilAvailable(1'000'000, start) == TokenBucket::Clock::duration::zero());

    bucket.setRate(4096, 0, start);
    CYPS_CHECK(bucket.rate() == 4096);
    CYPS_CHECK(bucket.burst() == TokenBucket::defaultBurst(4096));
    CYPS_CHECK(bucket.take(1'000'000, start) == bucket.burst());

    // Over ten seconds the grants add up to the burst plus rate * time.
    TokenBucket steady(10'000, 1'000, start);
    std::uint64_t granted = 0;
    for (int ms = 0; ms <= 10'000; ms += 10) {
        granted += steady.take(100'000, start + std::chrono::milliseconds{ms});
    }
    CYPS_CHECK(granted >= 100'900 && granted <= 101'100);
}

// ---------------------------------------------------------------------------------------------------
// Block sizing and link policy
// ---------------------------------------------------------------------------------------------------

CYPS_TEST(Manifest_adaptiveBlockSize) {
    constexpr std::uint64_t kMiB = 1024 * 1024;
    CYPS_CHECK(chooseBlockSize(0) == 64 * 1024);
    CYPS_CHECK(chooseBlockSize(8 * kMiB - 1) == 64 * 1024);
    CYPS_CHECK(chooseBlockSize(8 * kMiB) == 512 * 1024);
    CYPS_CHECK(chooseBlockSize(256 * kMiB - 1) == 512 * 1024);
    CYPS_CHECK(chooseBlockSize(256 * kMiB) == 1024 * 1024);
    CYPS_CHECK(chooseBlockSize(2048 * kMiB) == 2 * 1024 * 1024);
    CYPS_CHECK(chooseBlockSize(60ULL * 1024 * kMiB) == kMaxBlockSize);

    CYPS_CHECK(blockCountFor(0, 65536) == 0);
    CYPS_CHECK(blockCountFor(1, 65536) == 1);
    CYPS_CHECK(blockCountFor(65536, 65536) == 1);
    CYPS_CHECK(blockCountFor(65537, 65536) == 2);
}

CYPS_TEST(LinkPolicy_adaptsToTheLink) {
    using cytransport::ConnectionMode;
    TransferConfig config;
    config.maxParallelStreams = 6;
    config.maxParallelStreamsWan = 2;
    config.relayedMaxBandwidthBytesPerSec = 500'000;

    cytransport::LinkMetrics metrics;
    metrics.mode = ConnectionMode::DirectLAN;
    LinkPolicy policy = computeLinkPolicy(metrics, config, 0);
    CYPS_CHECK(policy.parallelStreams == 6);
    CYPS_CHECK(policy.bandwidthLimitBytesPerSec == 0);
    CYPS_CHECK(!policy.compress); // no compressor configured

    metrics.mode = ConnectionMode::DirectWAN_P2P;
    CYPS_CHECK(computeLinkPolicy(metrics, config, 0).parallelStreams == 2);

    // A relay: one stream, and the lower of the session cap and the relay cap.
    metrics.mode = ConnectionMode::Relayed;
    policy = computeLinkPolicy(metrics, config, 0);
    CYPS_CHECK(policy.parallelStreams == 1);
    CYPS_CHECK(policy.bandwidthLimitBytesPerSec == 500'000);
    CYPS_CHECK(computeLinkPolicy(metrics, config, 100'000).bandwidthLimitBytesPerSec == 100'000);
    CYPS_CHECK(computeLinkPolicy(metrics, config, 900'000).bandwidthLimitBytesPerSec == 500'000);
    config.relayedMaxBandwidthBytesPerSec = 0;
    CYPS_CHECK(computeLinkPolicy(metrics, config, 0).bandwidthLimitBytesPerSec == 0);
    CYPS_CHECK(computeLinkPolicy(metrics, config, 0).parallelStreams == 1);

    // Lossy or slow links do not get parallel streams either.
    metrics.mode = ConnectionMode::DirectLAN;
    metrics.packetLossRatio = 0.2;
    CYPS_CHECK(computeLinkPolicy(metrics, config, 0).parallelStreams == 1);
    metrics.packetLossRatio = 0.0;
    metrics.estimatedBandwidthBps = 2'000'000;
    CYPS_CHECK(computeLinkPolicy(metrics, config, 0).parallelStreams == 1);

    // The stream counts are clamped to sane bounds.
    metrics = {};
    metrics.mode = ConnectionMode::Loopback;
    config.maxParallelStreams = 1000;
    CYPS_CHECK(computeLinkPolicy(metrics, config, 0).parallelStreams == 16);
    config.maxParallelStreams = 0;
    CYPS_CHECK(computeLinkPolicy(metrics, config, 0).parallelStreams == 1);
}

// ---------------------------------------------------------------------------------------------------
// Wire format and messages
// ---------------------------------------------------------------------------------------------------

CYPS_TEST(Wire_readerNeverOverruns) {
    std::vector<std::uint8_t> bytes;
    wire::ByteWriter writer(bytes);
    writer.u8(0xAB);
    writer.u16(0x1234);
    writer.u32(0xDEADBEEF);
    writer.u64(0x0102030405060708ULL);
    writer.i64(-5);
    writer.boolean(true);
    writer.string("héllo");
    CYPS_CHECK(bytes[1] == 0x34 && bytes[2] == 0x12); // little-endian

    wire::ByteReader reader(bytes);
    CYPS_CHECK(reader.u8() == 0xAB);
    CYPS_CHECK(reader.u16() == 0x1234);
    CYPS_CHECK(reader.u32() == 0xDEADBEEF);
    CYPS_CHECK(reader.u64() == 0x0102030405060708ULL);
    CYPS_CHECK(reader.i64() == -5);
    CYPS_CHECK(reader.boolean());
    CYPS_CHECK(reader.string(64) == "héllo");
    CYPS_CHECK(reader.finished());
    CYPS_CHECK(reader.u32() == 0); // past the end: zero, and the failure sticks
    CYPS_CHECK(!reader.ok());

    wire::ByteReader tooLong(bytes);
    (void)tooLong.bytes(24);               // everything before the string
    CYPS_CHECK(tooLong.string(2).empty()); // a length above the limit is refused
    CYPS_CHECK(!tooLong.ok());

    const std::vector<std::uint8_t> notABool = {2};
    wire::ByteReader strict(notABool);
    (void)strict.boolean();
    CYPS_CHECK(!strict.ok());
}

CYPS_TEST(Messages_roundTrip) {
    using namespace cypsend::proto;
    const auto payloadOf = [](const std::vector<std::uint8_t> &frame) {
        return std::span<const std::uint8_t>(frame).subspan(kFrameHeaderSize);
    };

    HelloMsg hello;
    hello.role = StreamRole::Data;
    hello.transferId.bytes.fill(0x5A);
    const auto helloFrame = encodeHello(hello);
    CYPS_CHECK(helloFrame[0] == static_cast<std::uint8_t>(FrameType::Hello));
    const auto helloBack = decodeHello(payloadOf(helloFrame));
    CYPS_REQUIRE(helloBack.has_value());
    CYPS_CHECK(helloBack->role == StreamRole::Data && helloBack->transferId == hello.transferId);
    CYPS_CHECK(helloBack->versionMajor == kProtocolVersionMajor);

    OfferMsg offer;
    offer.name = "Vacances été";
    offer.isDirectory = true;
    offer.fileCount = 12;
    offer.totalBytes = 34'000'000'000ULL;
    offer.blockCount = 16'300;
    cytransport::PeerId::Bytes idBytes{};
    idBytes.fill(0x42);
    offer.senderFingerprint = cytransport::PeerId(idBytes);
    offer.senderName = "alice";
    offer.hashAlgorithm = "blake3";
    offer.manifestHash.fill(0x17);
    offer.manifestBytes = 524'000;
    offer.compressors = {"zstd"};
    const auto offerFrame = encodeOffer(offer);
    const auto offerBack = decodeOffer(payloadOf(offerFrame));
    CYPS_REQUIRE(offerBack.has_value());
    CYPS_CHECK(offerBack->name == offer.name && offerBack->isDirectory);
    CYPS_CHECK(offerBack->fileCount == 12 && offerBack->totalBytes == offer.totalBytes);
    CYPS_CHECK(offerBack->blockCount == 16'300 && offerBack->manifestBytes == 524'000);
    CYPS_CHECK(offerBack->senderFingerprint == offer.senderFingerprint);
    CYPS_CHECK(offerBack->manifestHash == offer.manifestHash);
    CYPS_CHECK(offerBack->compressors == offer.compressors);

    // Truncated at every length, and with one byte too many: never accepted.
    const auto offerPayload = payloadOf(offerFrame);
    for (std::size_t length = 0; length < offerPayload.size(); ++length) {
        CYPS_CHECK(!decodeOffer(offerPayload.first(length)));
    }
    std::vector<std::uint8_t> padded(offerPayload.begin(), offerPayload.end());
    padded.push_back(0);
    CYPS_CHECK(!decodeOffer(padded));

    OfferReplyMsg reply;
    reply.accepted = false;
    reply.reason = TransferError::Rejected;
    reply.message = "not now";
    const auto replyBack = decodeOfferReply(payloadOf(encodeOfferReply(reply)));
    CYPS_REQUIRE(replyBack.has_value());
    CYPS_CHECK(!replyBack->accepted && replyBack->reason == TransferError::Rejected &&
               replyBack->message == "not now");

    const std::vector<std::uint8_t> chunk = {1, 2, 3, 4, 5};
    const auto partFrame = encodeManifestPart(chunk, true);
    const auto partBack = decodeManifestPart(payloadOf(partFrame));
    CYPS_REQUIRE(partBack.has_value());
    CYPS_CHECK(partBack->last &&
               std::equal(chunk.begin(), chunk.end(), partBack->data.begin(), partBack->data.end()));

    Bitfield held(19);
    held.set(3);
    held.set(18);
    const auto bitsFrame = encodeResumeBitfield(held.size(), held.bytes());
    const auto bitsBack = decodeResumeBitfield(payloadOf(bitsFrame));
    CYPS_REQUIRE(bitsBack.has_value());
    const auto heldBack = Bitfield::fromBytes(bitsBack->bits, static_cast<std::size_t>(bitsBack->blockCount));
    CYPS_REQUIRE(heldBack.has_value());
    CYPS_CHECK(*heldBack == held);
    CYPS_CHECK(!decodeResumeBitfield(payloadOf(encodeResumeBitfield(64, held.bytes())))); // size mismatch

    CYPS_CHECK(decodeBlockNack(payloadOf(encodeBlockNack(77))) == std::optional<std::uint64_t>(77));
    CYPS_CHECK(decodeRateLimit(payloadOf(encodeRateLimit(1'048'576))) ==
               std::optional<std::uint64_t>(1'048'576));
    CYPS_CHECK(encodeEmpty(FrameType::Complete).size() == kFrameHeaderSize);

    AbortMsg abort;
    abort.code = TransferError::CancelledByPeer;
    abort.message = "user";
    const auto abortBack = decodeAbort(payloadOf(encodeAbort(abort)));
    CYPS_REQUIRE(abortBack.has_value());
    CYPS_CHECK(abortBack->code == TransferError::CancelledByPeer && abortBack->message == "user");
}

CYPS_TEST(Messages_blockFrame) {
    using namespace cypsend::proto;
    const std::vector<std::uint8_t> data = cypstest::randomBytes(1000, 7);

    std::vector<std::uint8_t> frame = beginBlockFrame(42, 0, 1000, data.size());
    frame.insert(frame.end(), data.begin(), data.end());
    finishFrame(frame);
    CYPS_CHECK(frame.size() == kFrameHeaderSize + kBlockHeaderSize + 1000);

    const auto block = decodeBlock(std::span<const std::uint8_t>(frame).subspan(kFrameHeaderSize));
    CYPS_REQUIRE(block.has_value());
    CYPS_CHECK(block->index == 42 && block->flags == 0 && block->rawSize == 1000);
    CYPS_CHECK(std::equal(data.begin(), data.end(), block->data.begin(), block->data.end()));

    // A raw block must carry exactly its size; a compressed one must be smaller than it.
    std::vector<std::uint8_t> shortRaw = beginBlockFrame(1, 0, 2000, 0);
    shortRaw.insert(shortRaw.end(), data.begin(), data.end());
    finishFrame(shortRaw);
    CYPS_CHECK(!decodeBlock(std::span<const std::uint8_t>(shortRaw).subspan(kFrameHeaderSize)));

    std::vector<std::uint8_t> compressed = beginBlockFrame(1, kBlockFlagCompressed, 2000, 0);
    compressed.insert(compressed.end(), data.begin(), data.end());
    finishFrame(compressed);
    CYPS_CHECK(decodeBlock(std::span<const std::uint8_t>(compressed).subspan(kFrameHeaderSize)).has_value());

    std::vector<std::uint8_t> inflated = beginBlockFrame(1, kBlockFlagCompressed, 1000, 0);
    inflated.insert(inflated.end(), data.begin(), data.end());
    finishFrame(inflated);
    CYPS_CHECK(!decodeBlock(std::span<const std::uint8_t>(inflated).subspan(kFrameHeaderSize)));

    std::vector<std::uint8_t> unknownFlag = beginBlockFrame(1, 0x80, 1000, 0);
    unknownFlag.insert(unknownFlag.end(), data.begin(), data.end());
    finishFrame(unknownFlag);
    CYPS_CHECK(!decodeBlock(std::span<const std::uint8_t>(unknownFlag).subspan(kFrameHeaderSize)));
}

CYPS_TEST(FrameParser_reassemblesAnySplit) {
    using namespace cypsend::proto;
    std::vector<std::uint8_t> stream;
    const auto append = [&](const std::vector<std::uint8_t> &frame) {
        stream.insert(stream.end(), frame.begin(), frame.end());
    };
    append(encodeBlockNack(1));
    append(encodeEmpty(FrameType::Pause));
    append(encodeManifestPart(cypstest::randomBytes(5000, 3), false));
    append(encodeRateLimit(99));

    for (const std::size_t step :
         {std::size_t{1}, std::size_t{2}, std::size_t{7}, std::size_t{4096}, stream.size()}) {
        FrameParser parser;
        std::vector<Frame> frames;
        bool ok = true;
        for (std::size_t offset = 0; offset < stream.size() && ok; offset += step) {
            const std::size_t size = std::min(step, stream.size() - offset);
            ok = parser.feed(std::span<const std::uint8_t>(stream.data() + offset, size),
                             [&](Frame &&frame) { frames.push_back(std::move(frame)); });
        }
        CYPS_CHECK(ok);
        CYPS_REQUIRE(frames.size() == 4);
        CYPS_CHECK(frames[0].type == FrameType::BlockNack && frames[0].payload.size() == 8);
        CYPS_CHECK(frames[1].type == FrameType::Pause && frames[1].payload.empty());
        CYPS_CHECK(frames[2].type == FrameType::ManifestPart && frames[2].payload.size() == 5001);
        CYPS_CHECK(decodeRateLimit(frames[3].payload) == std::optional<std::uint64_t>(99));
    }

    // A frame larger than the limit cannot be skipped: the stream is condemned.
    FrameParser small(16);
    const auto large = encodeManifestPart(cypstest::randomBytes(64, 1), true);
    CYPS_CHECK(!small.feed(large, [](Frame &&) {}));
}

// ---------------------------------------------------------------------------------------------------
// Manifest
// ---------------------------------------------------------------------------------------------------

CYPS_TEST(Manifest_locateBlock) {
    const Manifest manifest = sampleManifest();
    CYPS_CHECK(manifest.blockCount() == 6);
    CYPS_CHECK(manifest.fileCount == 3 && manifest.totalBytes == 200'000 + 64 * 1024 + 1);

    BlockLocation location = locateBlock(manifest, 0);
    CYPS_CHECK(location.entryIndex == 0 && location.offset == 0 && location.size == 65536);
    location = locateBlock(manifest, 3); // last, short block of a.bin
    CYPS_CHECK(location.entryIndex == 0 && location.offset == 3 * 65536 &&
               location.size == 200'000 - 3 * 65536);
    location = locateBlock(manifest, 4); // skips the empty file and the directory
    CYPS_CHECK(location.entryIndex == 3 && location.offset == 0 && location.size == 65536);
    location = locateBlock(manifest, 5);
    CYPS_CHECK(location.entryIndex == 3 && location.offset == 65536 && location.size == 1);
}

CYPS_TEST(Manifest_codecRoundTrip) {
    const Manifest manifest = sampleManifest();
    const std::vector<std::uint8_t> bytes = serializeManifest(manifest);
    const auto parsed = parseManifest(bytes);
    CYPS_REQUIRE(parsed.has_value());
    CYPS_CHECK(parsed->name == manifest.name && parsed->isDirectory && parsed->hashAlgorithm == "test-fnv");
    CYPS_CHECK(parsed->totalBytes == manifest.totalBytes && parsed->fileCount == manifest.fileCount);
    CYPS_CHECK(parsed->blockHashes == manifest.blockHashes);
    CYPS_REQUIRE(parsed->entries.size() == manifest.entries.size());
    for (std::size_t i = 0; i < manifest.entries.size(); ++i) {
        const ManifestEntry &a = manifest.entries[i];
        const ManifestEntry &b = parsed->entries[i];
        CYPS_CHECK(a.type == b.type && a.path == b.path && a.size == b.size && a.blockSize == b.blockSize);
        CYPS_CHECK(a.firstBlock == b.firstBlock && a.blockCount == b.blockCount);
        CYPS_CHECK(a.modifiedTime == b.modifiedTime && a.contentHash == b.contentHash);
    }
    CYPS_CHECK(serializeManifest(*parsed) == bytes); // one manifest, one encoding

    // Truncation anywhere, and trailing bytes, are refused.
    for (std::size_t length = 0; length < bytes.size(); length += 3) {
        CYPS_CHECK(!parseManifest(std::span<const std::uint8_t>(bytes.data(), length)));
    }
    std::vector<std::uint8_t> padded = bytes;
    padded.push_back(0);
    CYPS_CHECK(!parseManifest(padded));
}

CYPS_TEST(Manifest_parserRefusesHostileContent) {
    const auto encoded = [](Manifest manifest) { return serializeManifest(manifest); };

    Manifest escape = sampleManifest();
    escape.entries[0].path = "../outside.bin";
    CYPS_CHECK(!parseManifest(encoded(escape)));

    Manifest absolute = sampleManifest();
    absolute.entries[0].path = "/etc/passwd";
    CYPS_CHECK(!parseManifest(encoded(absolute)));

    Manifest unsorted = sampleManifest();
    std::swap(unsorted.entries[0].path, unsorted.entries[3].path);
    CYPS_CHECK(!parseManifest(encoded(unsorted)));

    Manifest duplicate = sampleManifest();
    duplicate.entries[1].path = duplicate.entries[0].path;
    CYPS_CHECK(!parseManifest(encoded(duplicate)));

    Manifest tinyBlocks = sampleManifest();
    tinyBlocks.entries[0].blockSize = 16; // would make millions of blocks out of a small file
    CYPS_CHECK(!parseManifest(encoded(tinyBlocks)));

    Manifest missingHash = sampleManifest();
    missingHash.blockHashes.pop_back();
    CYPS_CHECK(!parseManifest(encoded(missingHash)));

    Manifest sizedDirectory = sampleManifest();
    sizedDirectory.entries[2].size = 10;
    CYPS_CHECK(!parseManifest(encoded(sizedDirectory)));
}

CYPS_TEST(Manifest_safeRelativePaths) {
    CYPS_CHECK(isSafeRelativePath("a.txt"));
    CYPS_CHECK(isSafeRelativePath("dir/sub dir/été.txt"));
    CYPS_CHECK(isSafeRelativePath("dir/..hidden"));
    CYPS_CHECK(isSafeRelativePath("dir/a:b")); // a colon is only dangerous in the first component

    CYPS_CHECK(!isSafeRelativePath(""));
    CYPS_CHECK(!isSafeRelativePath("/abs"));
    CYPS_CHECK(!isSafeRelativePath("trailing/"));
    CYPS_CHECK(!isSafeRelativePath("a//b"));
    CYPS_CHECK(!isSafeRelativePath(".."));
    CYPS_CHECK(!isSafeRelativePath("a/../b"));
    CYPS_CHECK(!isSafeRelativePath("a/./b"));
    CYPS_CHECK(!isSafeRelativePath("a\\b"));
    CYPS_CHECK(!isSafeRelativePath("C:/Windows"));
    CYPS_CHECK(!isSafeRelativePath("C:evil"));
    CYPS_CHECK(!isSafeRelativePath(std::string("nul\0byte", 8)));
    CYPS_CHECK(!isSafeRelativePath("line\nbreak"));
    CYPS_CHECK(!isSafeRelativePath(std::string(5000, 'a')));
}

CYPS_TEST(ManifestBuilder_scansSortsAndHashes) {
    const cypstest::TempDir temp("builder");
    const fs::path root = temp.path() / "album";
    const auto big = cypstest::randomBytes(150'000, 1);
    cypstest::writeFile(root / "b.bin", big);
    cypstest::writeFile(root / "a" / "inner.txt", cypstest::textBytes(10, 2));
    cypstest::writeFile(root / "empty.dat", {});
    fs::create_directories(root / "hollow");

    TestHasher blockHasher;
    TestHasher fileHasher;
    BuiltManifest built;
    ManifestBuildOptions options;
    std::uint64_t reported = 0;
    options.onProgress = [&](std::uint64_t bytes, const std::string &) { reported = bytes; };
    const ManifestBuildResult result = buildManifest({root}, options, blockHasher, fileHasher, built);
    CYPS_REQUIRE(result.ok());

    const Manifest &manifest = built.manifest;
    CYPS_CHECK(manifest.name == "album" && manifest.isDirectory && manifest.hashAlgorithm == "test-fnv");
    CYPS_REQUIRE(manifest.entries.size() == 4);
    CYPS_CHECK(manifest.entries[0].path == "album/a/inner.txt");
    CYPS_CHECK(manifest.entries[1].path == "album/b.bin");
    CYPS_CHECK(manifest.entries[2].path == "album/empty.dat");
    CYPS_CHECK(manifest.entries[3].path == "album/hollow" &&
               manifest.entries[3].type == EntryType::Directory);
    CYPS_CHECK(manifest.fileCount == 3 && manifest.totalBytes == 150'010 && reported == 150'010);
    CYPS_CHECK(manifest.entries[1].blockCount == 3 && manifest.entries[1].firstBlock == 1);
    CYPS_CHECK(manifest.entries[2].blockCount == 0);
    CYPS_CHECK(manifest.blockCount() == 4);
    CYPS_CHECK(built.localPaths.size() == 4 && fs::equivalent(built.localPaths[1], root / "b.bin"));

    // Block hashes and the whole-file hash are those of the bytes on disk.
    TestHasher check;
    CYPS_CHECK(manifest.blockHashes[1] == hashBytes(check, std::span<const std::uint8_t>(big.data(), 65536)));
    CYPS_CHECK(manifest.blockHashes[3] ==
               hashBytes(check, std::span<const std::uint8_t>(big.data() + 131072, 150'000 - 131072)));
    CYPS_CHECK(manifest.entries[1].contentHash == hashBytes(check, big));
    CYPS_CHECK(manifest.entries[1].modifiedTime > 1'600'000'000);

    // What the builder produces is what the parser accepts.
    CYPS_CHECK(parseManifest(serializeManifest(manifest)).has_value());

    // Errors: nothing to send, a missing source, two sources of the same name.
    BuiltManifest unused;
    CYPS_CHECK(buildManifest({}, options, blockHasher, fileHasher, unused).error ==
               TransferError::InvalidArgument);
    CYPS_CHECK(buildManifest({temp.path() / "missing"}, options, blockHasher, fileHasher, unused).error ==
               TransferError::SourceNotFound);
    cypstest::writeFile(temp.path() / "other" / "b.bin", big);
    CYPS_CHECK(buildManifest({root / "b.bin", temp.path() / "other" / "b.bin"}, options, blockHasher,
                             fileHasher, unused)
                   .error == TransferError::InvalidArgument);

    // Several sources make one transfer named after their number.
    const ManifestBuildResult several =
        buildManifest({root / "b.bin", root / "a"}, options, blockHasher, fileHasher, unused);
    CYPS_REQUIRE(several.ok());
    CYPS_CHECK(unused.manifest.name == "2 items" && unused.manifest.isDirectory);
    CYPS_CHECK(unused.manifest.entries[0].path == "a/inner.txt" &&
               unused.manifest.entries[1].path == "b.bin");

    // A build can be abandoned between two blocks.
    options.shouldStop = [] { return true; };
    CYPS_CHECK(buildManifest({root}, options, blockHasher, fileHasher, unused).stopped);
}

// ---------------------------------------------------------------------------------------------------
// Files, paths, resume state
// ---------------------------------------------------------------------------------------------------

CYPS_TEST(File_positionalReadWrite) {
    const cypstest::TempDir temp("file");
    const fs::path path = temp.path() / "data.bin";
    const auto first = cypstest::randomBytes(1000, 1);
    const auto second = cypstest::randomBytes(500, 2);

    File file;
    CYPS_CHECK(!file.open(temp.path() / "missing.bin", File::Mode::Read));
    CYPS_REQUIRE(file.open(path, File::Mode::ReadWrite));
    // Written out of order, as blocks arriving on several streams are.
    CYPS_CHECK(file.writeAt(4000, second));
    CYPS_CHECK(file.writeAt(0, first));
    std::uint64_t size = 0;
    CYPS_CHECK(file.size(size) && size == 4500);

    std::vector<std::uint8_t> buffer(1000);
    std::size_t got = 0;
    CYPS_CHECK(file.readAt(0, buffer, got) && got == 1000 && buffer == first);
    CYPS_CHECK(file.readAt(4000, buffer, got) && got == 500); // short read at the end of the file
    CYPS_CHECK(std::equal(second.begin(), second.end(), buffer.begin()));
    CYPS_CHECK(file.readAt(9000, buffer, got) && got == 0);
    CYPS_CHECK(file.readAt(2000, std::span<std::uint8_t>(buffer.data(), 10), got) && got == 10 &&
               buffer[0] == 0);

    CYPS_CHECK(file.resize(100) && file.size(size) && size == 100);
    file.close();
    CYPS_CHECK(!file.isOpen() && fs::file_size(path) == 100);

    // Reopening for writing keeps the content.
    CYPS_REQUIRE(file.open(path, File::Mode::ReadWrite));
    CYPS_CHECK(file.size(size) && size == 100);
}

CYPS_TEST(Paths_stayInsideTheDestination) {
    const cypstest::TempDir temp("paths");
    const fs::path destination = temp.path() / "inbox";
    fs::create_directories(destination);

    const auto inside = paths::resolveInside(destination, "album/photo.jpg");
    CYPS_REQUIRE(inside.has_value());
    CYPS_CHECK(inside->filename() == "photo.jpg");
    CYPS_CHECK(fs::weakly_canonical(destination / "album" / "photo.jpg") == *inside);

    CYPS_CHECK(paths::partPathFor(*inside).filename() == "photo.jpg.cypsend.part");
    CYPS_CHECK(paths::statePathFor(*inside).filename() == "photo.jpg.cypsend.state");

    // firstFreePath keeps the extension and counts up.
    const fs::path taken = destination / "report.pdf";
    CYPS_CHECK(paths::firstFreePath(taken) == taken);
    cypstest::writeFile(taken, {1});
    CYPS_CHECK(paths::firstFreePath(taken) == destination / "report (1).pdf");
    cypstest::writeFile(destination / "report (1).pdf", {1});
    CYPS_CHECK(paths::firstFreePath(taken) == destination / "report (2).pdf");

    CYPS_CHECK(paths::toUtf8(fs::path("a") / "b") == "a/b");
    const auto unicode = paths::fromUtf8("été/ünï.txt");
    CYPS_REQUIRE(unicode.has_value());
    CYPS_CHECK(paths::toUtf8(*unicode) == "été/ünï.txt");

#if defined(_WIN32)
    CYPS_CHECK(paths::sanitizeForLocalFileSystem("dir/what?.txt") == "dir/what_.txt");
    CYPS_CHECK(paths::sanitizeForLocalFileSystem("dir/a:b") == "dir/a_b");
    CYPS_CHECK(paths::sanitizeForLocalFileSystem("NUL.txt") == "_NUL.txt");
    CYPS_CHECK(paths::sanitizeForLocalFileSystem("dir/trailing. ") == "dir/trailing__");
#else
    CYPS_CHECK(paths::sanitizeForLocalFileSystem("dir/what?.txt") == "dir/what?.txt");
#endif
}

CYPS_TEST(ResumeState_roundTripAndCorruption) {
    const cypstest::TempDir temp("state");
    const fs::path path = temp.path() / "movie.mkv.cypsend.state";

    ResumeState state;
    state.contentHash.fill(0x33);
    state.fileSize = 5'000'000'000ULL;
    state.blockSize = 2 * 1024 * 1024;
    state.blocks = Bitfield(2385);
    for (std::size_t i = 0; i < 1200; ++i) {
        state.blocks.set(i);
    }
    state.blocks.set(2384);
    CYPS_REQUIRE(saveResumeState(path, state));
    CYPS_CHECK(!fs::exists(path.string() + ".tmp"));

    const auto loaded = loadResumeState(path);
    CYPS_REQUIRE(loaded.has_value());
    CYPS_CHECK(loaded->contentHash == state.contentHash && loaded->fileSize == state.fileSize);
    CYPS_CHECK(loaded->blockSize == state.blockSize && loaded->blocks == state.blocks);
    CYPS_CHECK(loaded->blocks.count() == 1201);

    // Saving again replaces the previous state.
    state.blocks.set(1200);
    CYPS_REQUIRE(saveResumeState(path, state));
    CYPS_CHECK(loadResumeState(path)->blocks.count() == 1202);

    // A flipped bit or a truncated file is detected: the state is ignored, never half-trusted.
    std::vector<std::uint8_t> bytes = cypstest::readFile(path);
    bytes[60] ^= 0x01;
    cypstest::writeFile(path, bytes);
    CYPS_CHECK(!loadResumeState(path));
    bytes[60] ^= 0x01;
    bytes.resize(bytes.size() - 5);
    cypstest::writeFile(path, bytes);
    CYPS_CHECK(!loadResumeState(path));
    CYPS_CHECK(!loadResumeState(temp.path() / "absent.state"));
}
