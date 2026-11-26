#include <CyPSend/TransferConfig.hpp>

#include <algorithm>

namespace cypsend {

namespace {

constexpr std::uint32_t kMaxStreams = 16;
constexpr double kLossyLinkRatio = 0.05;
constexpr std::uint64_t kSlowLinkBps = 8'000'000;

/// The lower of two caps, where 0 means "no cap".
[[nodiscard]] constexpr std::uint64_t lowerCap(std::uint64_t a, std::uint64_t b) noexcept {
    if (a == 0) {
        return b;
    }
    if (b == 0) {
        return a;
    }
    return std::min(a, b);
}

} // namespace

LinkPolicy computeLinkPolicy(const cytransport::LinkMetrics &metrics, const TransferConfig &config,
                             std::uint64_t sessionLimit) noexcept {
    using cytransport::ConnectionMode;

    const std::uint32_t lanStreams = std::clamp<std::uint32_t>(config.maxParallelStreams, 1, kMaxStreams);
    const std::uint32_t wanStreams = std::clamp<std::uint32_t>(config.maxParallelStreamsWan, 1, lanStreams);

    LinkPolicy policy;
    policy.bandwidthLimitBytesPerSec = sessionLimit;

    bool autoCompress = false;
    CompressionEffort autoEffort = CompressionEffort::Fast;

    switch (metrics.mode) {
    case ConnectionMode::Loopback:
        // Nothing to save on a link that is a memory copy.
        policy.parallelStreams = lanStreams;
        break;
    case ConnectionMode::DirectLAN:
        policy.parallelStreams = lanStreams;
        autoCompress = true;
        autoEffort = CompressionEffort::Fast;
        break;
    case ConnectionMode::DirectWAN_P2P:
    case ConnectionMode::ClientServer:
        policy.parallelStreams = wanStreams;
        autoCompress = true;
        autoEffort = CompressionEffort::Balanced;
        break;
    case ConnectionMode::Relayed:
        // A relay is a shared, often donated resource: one stream, a cap, and as few bytes as the
        // CPU can make them.
        policy.parallelStreams = 1;
        policy.bandwidthLimitBytesPerSec = lowerCap(sessionLimit, config.relayedMaxBandwidthBytesPerSec);
        autoCompress = true;
        autoEffort = CompressionEffort::High;
        break;
    case ConnectionMode::Unknown:
    default:
        policy.parallelStreams = wanStreams;
        autoCompress = true;
        autoEffort = CompressionEffort::Fast;
        break;
    }

    const bool lossy = metrics.packetLossRatio > kLossyLinkRatio;
    const bool slow = metrics.estimatedBandwidthBps != 0 && metrics.estimatedBandwidthBps < kSlowLinkBps;
    if (lossy || slow) {
        policy.parallelStreams = 1;
    }

    switch (config.compression) {
    case CompressionMode::Auto:
        policy.compress = autoCompress;
        policy.effort = autoEffort;
        break;
    case CompressionMode::Off:
        policy.compress = false;
        break;
    case CompressionMode::Fast:
        policy.compress = true;
        policy.effort = CompressionEffort::Fast;
        break;
    case CompressionMode::Balanced:
        policy.compress = true;
        policy.effort = CompressionEffort::Balanced;
        break;
    case CompressionMode::High:
        policy.compress = true;
        policy.effort = CompressionEffort::High;
        break;
    }
    if (config.compressor == nullptr) {
        policy.compress = false;
    }
    return policy;
}

} // namespace cypsend
