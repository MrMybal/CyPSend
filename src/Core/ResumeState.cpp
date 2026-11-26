#include "ResumeState.hpp"

#include "PlatformFile.hpp"
#include "Wire.hpp"

#include <array>
#include <system_error>
#include <vector>

namespace cypsend {

namespace {

constexpr std::array<std::uint8_t, 8> kMagic = {'C', 'Y', 'P', 'S', 'T', 'A', 'T', 'E'};
constexpr std::uint32_t kVersion = 1;
constexpr std::uint64_t kMaxStateBytes = 64ULL * 1024 * 1024;

[[nodiscard]] std::uint64_t fnv1a(std::span<const std::uint8_t> data) noexcept {
    std::uint64_t hash = 0xCBF29CE484222325ULL;
    for (const std::uint8_t byte : data) {
        hash ^= byte;
        hash *= 0x100000001B3ULL;
    }
    return hash;
}

} // namespace

bool saveResumeState(const std::filesystem::path &path, const ResumeState &state) {
    std::vector<std::uint8_t> bytes;
    bytes.reserve(80 + state.blocks.bytes().size());
    wire::ByteWriter writer(bytes);
    writer.array(kMagic);
    writer.u32(kVersion);
    writer.array(state.contentHash);
    writer.u64(state.fileSize);
    writer.u32(state.blockSize);
    writer.u64(state.blocks.size());
    writer.bytes(state.blocks.bytes());
    writer.u64(fnv1a(bytes));

    std::filesystem::path temporary = path;
    temporary += std::filesystem::path(".tmp");
    {
        File file;
        if (!file.open(temporary, File::Mode::ReadWrite) || !file.resize(0) || !file.writeAt(0, bytes)) {
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(temporary, path, ec);
    if (ec) {
        std::filesystem::remove(temporary, ec);
        return false;
    }
    return true;
}

std::optional<ResumeState> loadResumeState(const std::filesystem::path &path) {
    File file;
    std::uint64_t size = 0;
    if (!file.open(path, File::Mode::Read) || !file.size(size) || size < 72 || size > kMaxStateBytes) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    std::size_t got = 0;
    if (!file.readAt(0, bytes, got) || got != bytes.size()) {
        return std::nullopt;
    }

    const std::span<const std::uint8_t> body(bytes.data(), bytes.size() - 8);
    wire::ByteReader trailer(std::span<const std::uint8_t>(bytes).subspan(bytes.size() - 8));
    if (trailer.u64() != fnv1a(body)) {
        return std::nullopt;
    }

    wire::ByteReader reader(body);
    std::array<std::uint8_t, 8> magic{};
    reader.array(magic);
    if (magic != kMagic || reader.u32() != kVersion) {
        return std::nullopt;
    }
    ResumeState state;
    reader.array(state.contentHash);
    state.fileSize = reader.u64();
    state.blockSize = reader.u32();
    const std::uint64_t blockCount = reader.u64();
    if (!reader.ok() || reader.remaining() != (blockCount + 7) / 8) {
        return std::nullopt;
    }
    auto blocks = Bitfield::fromBytes(reader.rest(), static_cast<std::size_t>(blockCount));
    if (!blocks) {
        return std::nullopt;
    }
    state.blocks = std::move(*blocks);
    return state;
}

} // namespace cypsend
