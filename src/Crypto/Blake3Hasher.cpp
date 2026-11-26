#include <CyPSend/Blake3/Blake3Hasher.hpp>

#include <blake3.h>

namespace cypsend {

struct Blake3Hasher::Impl {
    blake3_hasher hasher;
};

Blake3Hasher::Blake3Hasher() : impl_(std::make_unique<Impl>()) {
    blake3_hasher_init(&impl_->hasher);
}

Blake3Hasher::~Blake3Hasher() = default;

std::string_view Blake3Hasher::algorithm() const noexcept {
    return "blake3";
}

void Blake3Hasher::reset() {
    blake3_hasher_reset(&impl_->hasher);
}

void Blake3Hasher::update(std::span<const std::uint8_t> data) {
    if (!data.empty()) {
        blake3_hasher_update(&impl_->hasher, data.data(), data.size());
    }
}

Hash256 Blake3Hasher::finalize() {
    Hash256 digest{};
    blake3_hasher_finalize(&impl_->hasher, digest.data(), digest.size());
    return digest;
}

std::string_view Blake3Hasher::libraryVersion() noexcept {
    return blake3_version();
}

HasherFactory makeBlake3HasherFactory() {
    return []() -> std::unique_ptr<IHasher> { return std::make_unique<Blake3Hasher>(); };
}

Hash256 blake3(std::span<const std::uint8_t> data) {
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    if (!data.empty()) {
        blake3_hasher_update(&hasher, data.data(), data.size());
    }
    Hash256 digest{};
    blake3_hasher_finalize(&hasher, digest.data(), digest.size());
    return digest;
}

} // namespace cypsend
