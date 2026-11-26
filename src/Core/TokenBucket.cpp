#include <CyPSend/TokenBucket.hpp>

#include <algorithm>
#include <cmath>

namespace cypsend {

std::uint64_t TokenBucket::defaultBurst(std::uint64_t rateBytesPerSec) noexcept {
    return std::max<std::uint64_t>(rateBytesPerSec / 4, 16 * 1024);
}

TokenBucket::TokenBucket(std::uint64_t rateBytesPerSec, std::uint64_t burstBytes, Clock::time_point now)
    : rate_(rateBytesPerSec), burst_(burstBytes != 0 ? burstBytes : defaultBurst(rateBytesPerSec)),
      tokens_(static_cast<double>(burst_)), last_(now) {}

void TokenBucket::setRate(std::uint64_t rateBytesPerSec, std::uint64_t burstBytes, Clock::time_point now) {
    const bool wasUnlimited = rate_ == 0;
    refill(now);
    rate_ = rateBytesPerSec;
    burst_ = burstBytes != 0 ? burstBytes : defaultBurst(rateBytesPerSec);
    // Coming from "unlimited" there is no history to keep: start with a full bucket.
    tokens_ = wasUnlimited ? static_cast<double>(burst_) : std::min(tokens_, static_cast<double>(burst_));
    last_ = now;
}

void TokenBucket::refill(Clock::time_point now) noexcept {
    if (rate_ == 0) {
        last_ = now;
        return;
    }
    if (now <= last_) {
        return;
    }
    const std::chrono::duration<double> elapsed = now - last_;
    tokens_ = std::min(static_cast<double>(burst_), tokens_ + elapsed.count() * static_cast<double>(rate_));
    last_ = now;
}

std::uint64_t TokenBucket::available(Clock::time_point now) {
    if (rate_ == 0) {
        return UINT64_MAX;
    }
    refill(now);
    return tokens_ <= 0.0 ? 0 : static_cast<std::uint64_t>(tokens_);
}

std::uint64_t TokenBucket::take(std::uint64_t wanted, Clock::time_point now) {
    if (rate_ == 0) {
        return wanted;
    }
    const std::uint64_t granted = std::min(wanted, available(now));
    tokens_ -= static_cast<double>(granted);
    return granted;
}

void TokenBucket::refund(std::uint64_t bytes) noexcept {
    if (rate_ == 0) {
        return;
    }
    tokens_ = std::min(static_cast<double>(burst_), tokens_ + static_cast<double>(bytes));
}

TokenBucket::Clock::duration TokenBucket::timeUntilAvailable(std::uint64_t bytes, Clock::time_point now) {
    if (rate_ == 0) {
        return Clock::duration::zero();
    }
    refill(now);
    const double needed = static_cast<double>(std::min(bytes, burst_)) - tokens_;
    if (needed <= 0.0) {
        return Clock::duration::zero();
    }
    const double seconds = needed / static_cast<double>(rate_);
    // Round up, so that waking at the returned time finds the tokens there.
    const auto wait = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
    return wait + Clock::duration{1};
}

} // namespace cypsend
