#include <CyPSend/Zstd/ZstdCompressor.hpp>

#include <zstd.h>

#include <algorithm>
#include <mutex>

namespace cypsend {

namespace {

/// Blocks at least this large are probed with a sample before being compressed whole.
constexpr std::size_t kProbeThreshold = 64 * 1024;
constexpr std::size_t kProbeSize = 4 * 1024;

} // namespace

struct ZstdCompressor::Impl {
    explicit Impl(ZstdOptions configured) : options(configured) {
        options.minimumGain = std::clamp(options.minimumGain, 0.0, 0.9);
    }

    ~Impl() {
        for (ZSTD_CCtx *context : compressors) {
            ZSTD_freeCCtx(context);
        }
        for (ZSTD_DCtx *context : decompressors) {
            ZSTD_freeDCtx(context);
        }
    }

    // Contexts are expensive to create and cheap to reuse, and one context serves one call at a
    // time: each caller borrows one from the pool, so concurrent sessions never share a context.
    [[nodiscard]] ZSTD_CCtx *borrowCompressor() {
        {
            std::lock_guard lock(mutex);
            if (!compressors.empty()) {
                ZSTD_CCtx *context = compressors.back();
                compressors.pop_back();
                return context;
            }
        }
        return ZSTD_createCCtx();
    }

    void giveBack(ZSTD_CCtx *context) {
        std::lock_guard lock(mutex);
        compressors.push_back(context);
    }

    [[nodiscard]] ZSTD_DCtx *borrowDecompressor() {
        {
            std::lock_guard lock(mutex);
            if (!decompressors.empty()) {
                ZSTD_DCtx *context = decompressors.back();
                decompressors.pop_back();
                return context;
            }
        }
        return ZSTD_createDCtx();
    }

    void giveBack(ZSTD_DCtx *context) {
        std::lock_guard lock(mutex);
        decompressors.push_back(context);
    }

    [[nodiscard]] int levelFor(CompressionEffort effort) const noexcept {
        switch (effort) {
        case CompressionEffort::Fast:
            return options.fastLevel;
        case CompressionEffort::Balanced:
            return options.balancedLevel;
        case CompressionEffort::High:
            return options.highLevel;
        }
        return options.balancedLevel;
    }

    ZstdOptions options;
    std::mutex mutex;
    std::vector<ZSTD_CCtx *> compressors;
    std::vector<ZSTD_DCtx *> decompressors;
};

ZstdCompressor::ZstdCompressor(ZstdOptions options) : impl_(std::make_unique<Impl>(options)) {}

ZstdCompressor::~ZstdCompressor() = default;

std::string_view ZstdCompressor::name() const noexcept {
    return "zstd";
}

std::string_view ZstdCompressor::libraryVersion() noexcept {
    return ZSTD_versionString();
}

bool ZstdCompressor::compress(std::span<const std::uint8_t> input, std::vector<std::uint8_t> &output,
                              CompressionEffort effort) {
    if (input.empty()) {
        return false;
    }
    ZSTD_CCtx *context = impl_->borrowCompressor();
    if (context == nullptr) {
        return false;
    }
    const double minimumGain = impl_->options.minimumGain;
    bool worthwhile = true;

    // Cheap test first: data that is already compressed (archives, video, images) shows it on any
    // sample. Compressing 4 KiB costs a few microseconds; compressing 2 MiB for nothing does not.
    if (impl_->options.probeBeforeCompressing && input.size() >= kProbeThreshold) {
        const std::span<const std::uint8_t> sample =
            input.subspan((input.size() - kProbeSize) / 2, kProbeSize);
        output.resize(ZSTD_compressBound(sample.size()));
        const std::size_t probed = ZSTD_compressCCtx(context, output.data(), output.size(), sample.data(),
                                                     sample.size(), impl_->options.fastLevel);
        const auto limit =
            static_cast<std::size_t>(static_cast<double>(sample.size()) * (1.0 - minimumGain / 2.0));
        worthwhile = ZSTD_isError(probed) == 0 && probed <= limit;
    }

    if (worthwhile) {
        output.resize(ZSTD_compressBound(input.size()));
        const std::size_t written = ZSTD_compressCCtx(context, output.data(), output.size(), input.data(),
                                                      input.size(), impl_->levelFor(effort));
        const auto limit = static_cast<std::size_t>(static_cast<double>(input.size()) * (1.0 - minimumGain));
        worthwhile = ZSTD_isError(written) == 0 && written <= limit && written < input.size();
        if (worthwhile) {
            output.resize(written);
        }
    }
    impl_->giveBack(context);
    return worthwhile;
}

bool ZstdCompressor::decompress(std::span<const std::uint8_t> input, std::size_t rawSize,
                                std::vector<std::uint8_t> &output) {
    // The frame header says how large the content is. A frame that announces another size than the
    // manifest is refused before anything is allocated or decoded for it.
    const unsigned long long declared = ZSTD_getFrameContentSize(input.data(), input.size());
    if (declared == ZSTD_CONTENTSIZE_ERROR || (declared != ZSTD_CONTENTSIZE_UNKNOWN && declared != rawSize)) {
        return false;
    }
    ZSTD_DCtx *context = impl_->borrowDecompressor();
    if (context == nullptr) {
        return false;
    }
    output.resize(rawSize);
    // The destination capacity is a hard bound: zstd fails rather than write past it.
    const std::size_t written =
        ZSTD_decompressDCtx(context, output.data(), output.size(), input.data(), input.size());
    impl_->giveBack(context);
    return ZSTD_isError(written) == 0 && written == rawSize;
}

std::shared_ptr<ICompressor> makeZstdCompressor(ZstdOptions options) {
    return std::make_shared<ZstdCompressor>(options);
}

} // namespace cypsend
