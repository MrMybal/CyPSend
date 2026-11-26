#pragma once

/// @file TokenBucket.hpp
/// The rate limiter behind setMaxBandwidthBytesPerSec(): a token bucket counted in bytes.

#include <chrono>
#include <cstdint>

namespace cypsend {

/// A token bucket: tokens (bytes) accrue at `rate` per second up to `burst`, and sending consumes
/// them. A rate of 0 means unlimited: take() then grants everything.
///
/// The clock is passed in by the caller, which keeps the class deterministic and testable. It is
/// not thread-safe; each session drives its own bucket from its worker thread.
class TokenBucket {
public:
    using Clock = std::chrono::steady_clock;

    /// Burst used when none is given: a quarter of a second of traffic, at least 16 KiB.
    [[nodiscard]] static std::uint64_t defaultBurst(std::uint64_t rateBytesPerSec) noexcept;

    /// An unlimited bucket.
    TokenBucket() = default;

    /// @param rateBytesPerSec Refill rate. 0 means unlimited.
    /// @param burstBytes      Capacity. 0 selects defaultBurst(rate).
    /// @param now             Start of the accounting. The bucket starts full.
    TokenBucket(std::uint64_t rateBytesPerSec, std::uint64_t burstBytes, Clock::time_point now);

    /// Changes the rate, keeping the tokens already earned (capped to the new burst).
    void setRate(std::uint64_t rateBytesPerSec, std::uint64_t burstBytes, Clock::time_point now);

    [[nodiscard]] std::uint64_t rate() const noexcept { return rate_; }
    [[nodiscard]] std::uint64_t burst() const noexcept { return burst_; }
    [[nodiscard]] bool unlimited() const noexcept { return rate_ == 0; }

    /// Tokens available at `now`, in whole bytes.
    [[nodiscard]] std::uint64_t available(Clock::time_point now);

    /// Consumes up to `wanted` bytes and returns how many were granted, possibly 0.
    [[nodiscard]] std::uint64_t take(std::uint64_t wanted, Clock::time_point now);

    /// Gives back tokens that were taken but not used (the transport pushed back).
    void refund(std::uint64_t bytes) noexcept;

    /// How long until `bytes` tokens are available. Zero when they already are; `bytes` larger than
    /// the burst is treated as the burst.
    [[nodiscard]] Clock::duration timeUntilAvailable(std::uint64_t bytes, Clock::time_point now);

private:
    void refill(Clock::time_point now) noexcept;

    std::uint64_t rate_{0};
    std::uint64_t burst_{0};
    double tokens_{0.0};
    Clock::time_point last_{};
};

} // namespace cypsend
