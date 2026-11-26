#include "ManifestBuilder.hpp"

#include "ManifestCodec.hpp"
#include "PathUtils.hpp"
#include "PlatformFile.hpp"

#include <algorithm>
#include <chrono>
#include <set>
#include <system_error>

namespace cypsend {

namespace fs = std::filesystem;

// std::chrono::clock_cast is not available on every supported standard library, so the two clocks
// are bridged through "now": precise to well under the second this function rounds to.
std::int64_t toUnixSeconds(fs::file_time_type time) noexcept {
    const auto fileNow = fs::file_time_type::clock::now();
    const auto systemNow = std::chrono::system_clock::now();
    const auto systemTime =
        systemNow + std::chrono::duration_cast<std::chrono::system_clock::duration>(time - fileNow);
    return std::chrono::duration_cast<std::chrono::seconds>(systemTime.time_since_epoch()).count();
}

fs::file_time_type fromUnixSeconds(std::int64_t seconds) noexcept {
    const auto fileNow = fs::file_time_type::clock::now();
    const auto systemNow = std::chrono::system_clock::now();
    const std::chrono::system_clock::time_point systemTime{
        std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::seconds{seconds})};
    return fileNow + std::chrono::duration_cast<fs::file_time_type::duration>(systemTime - systemNow);
}

namespace {

struct ScannedEntry {
    ManifestEntry entry;
    fs::path localPath;
};

[[nodiscard]] ManifestBuildResult failure(TransferError error, std::string message) {
    ManifestBuildResult result;
    result.error = error;
    result.message = std::move(message);
    return result;
}

[[nodiscard]] ManifestBuildResult stopped() {
    ManifestBuildResult result;
    result.stopped = true;
    return result;
}

void addFile(std::vector<ScannedEntry> &out, const fs::path &localPath, std::string relativePath) {
    std::error_code ec;
    ScannedEntry scanned;
    scanned.localPath = localPath;
    scanned.entry.type = EntryType::File;
    scanned.entry.path = std::move(relativePath);
    scanned.entry.size = fs::file_size(localPath, ec);
    if (ec) {
        scanned.entry.size = 0;
    }
    const fs::file_time_type modified = fs::last_write_time(localPath, ec);
    scanned.entry.modifiedTime = ec ? 0 : toUnixSeconds(modified);
    scanned.entry.blockSize = chooseBlockSize(scanned.entry.size);
    out.push_back(std::move(scanned));
}

void addDirectory(std::vector<ScannedEntry> &out, const fs::path &localPath, std::string relativePath) {
    ScannedEntry scanned;
    scanned.localPath = localPath;
    scanned.entry.type = EntryType::Directory;
    scanned.entry.path = std::move(relativePath);
    out.push_back(std::move(scanned));
}

/// Lists one source: a file, or a folder with everything below it.
[[nodiscard]] ManifestBuildResult scanSource(const fs::path &source, const std::string &topName,
                                             const ManifestBuildOptions &options,
                                             std::vector<ScannedEntry> &out, bool &isDirectory) {
    std::error_code ec;
    // The source itself is followed when it is a link: the user named it explicitly.
    const fs::file_status status = fs::status(source, ec);
    if (ec || !fs::exists(status)) {
        return failure(TransferError::SourceNotFound, "source not found: " + paths::toUtf8(source));
    }
    if (fs::is_regular_file(status)) {
        addFile(out, source, topName);
        return {};
    }
    if (!fs::is_directory(status)) {
        return failure(TransferError::SourceNotFound, "not a file or a folder: " + paths::toUtf8(source));
    }

    isDirectory = true;
    auto iteratorOptions = fs::directory_options::skip_permission_denied;
    if (options.followSymlinks) {
        iteratorOptions |= fs::directory_options::follow_directory_symlink;
    }
    fs::recursive_directory_iterator it(source, iteratorOptions, ec);
    if (ec) {
        return failure(TransferError::IoError, "cannot list " + paths::toUtf8(source) + ": " + ec.message());
    }
    bool empty = true;
    for (const fs::recursive_directory_iterator end; it != end; it.increment(ec)) {
        if (ec) {
            return failure(TransferError::IoError,
                           "cannot list " + paths::toUtf8(source) + ": " + ec.message());
        }
        if (options.shouldStop && options.shouldStop()) {
            return stopped();
        }
        empty = false;
        const fs::directory_entry &item = *it;
        std::error_code itemEc;
        const fs::file_status linkStatus = item.symlink_status(itemEc);
        if (itemEc) {
            continue;
        }
        if (fs::is_symlink(linkStatus) && !options.followSymlinks) {
            continue;
        }
        const fs::file_status itemStatus = options.followSymlinks ? item.status(itemEc) : linkStatus;
        if (itemEc) {
            continue;
        }
        const std::string relative = topName + "/" + paths::toUtf8(item.path().lexically_relative(source));
        if (fs::is_regular_file(itemStatus)) {
            addFile(out, item.path(), relative);
        } else if (fs::is_directory(itemStatus)) {
            if (fs::is_empty(item.path(), itemEc) && !itemEc) {
                addDirectory(out, item.path(), relative);
            }
        }
        // Sockets, devices and the like are not transferable: skipped.
    }
    if (empty) {
        addDirectory(out, source, topName);
    }
    return {};
}

} // namespace

ManifestBuildResult buildManifest(const std::vector<fs::path> &sources, const ManifestBuildOptions &options,
                                  IHasher &blockHasher, IHasher &fileHasher, BuiltManifest &out) {
    if (sources.empty()) {
        return failure(TransferError::InvalidArgument, "nothing to send");
    }

    // --- Scan --------------------------------------------------------------------------------------
    std::vector<ScannedEntry> scanned;
    std::set<std::string> topNames;
    bool anyDirectory = false;
    std::string firstName;
    for (const fs::path &source : sources) {
        std::error_code ec;
        fs::path absolute = fs::absolute(source, ec).lexically_normal();
        if (ec) {
            return failure(TransferError::SourceNotFound, "invalid source path: " + paths::toUtf8(source));
        }
        // "folder/" normalizes to a path with an empty last component.
        if (!absolute.has_filename()) {
            absolute = absolute.parent_path();
        }
        const std::string topName = paths::toUtf8(absolute.filename());
        if (topName.empty() || !isSafeRelativePath(topName)) {
            return failure(TransferError::InvalidArgument,
                           "source has no usable name: " + paths::toUtf8(source));
        }
        if (!topNames.insert(topName).second) {
            return failure(TransferError::InvalidArgument, "two sources are named \"" + topName + "\"");
        }
        if (firstName.empty()) {
            firstName = topName;
        }
        ManifestBuildResult result = scanSource(absolute, topName, options, scanned, anyDirectory);
        if (!result.ok()) {
            return result;
        }
    }

    for (const ScannedEntry &item : scanned) {
        if (!isSafeRelativePath(item.entry.path)) {
            return failure(TransferError::UnsafePath, "this name cannot be transferred: " + item.entry.path);
        }
    }
    std::sort(scanned.begin(), scanned.end(),
              [](const ScannedEntry &a, const ScannedEntry &b) { return a.entry.path < b.entry.path; });

    BuiltManifest built;
    built.manifest.name = !options.name.empty()
                              ? options.name
                              : (sources.size() == 1 ? firstName : std::to_string(sources.size()) + " items");
    built.manifest.isDirectory = anyDirectory || sources.size() > 1;
    built.manifest.hashAlgorithm = std::string(blockHasher.algorithm());
    built.manifest.entries.reserve(scanned.size());
    built.localPaths.reserve(scanned.size());
    for (ScannedEntry &item : scanned) {
        built.manifest.entries.push_back(std::move(item.entry));
        built.localPaths.push_back(std::move(item.localPath));
    }
    if (!assignBlockRanges(built.manifest)) {
        return failure(TransferError::InvalidArgument, "the sources are too large to describe");
    }
    if (options.onScanned) {
        options.onScanned(built.manifest);
    }

    // --- Hash --------------------------------------------------------------------------------------
    const std::uint64_t totalBlocks =
        built.manifest.entries.empty()
            ? 0
            : built.manifest.entries.back().firstBlock + built.manifest.entries.back().blockCount;
    built.manifest.blockHashes.reserve(static_cast<std::size_t>(totalBlocks));

    std::vector<std::uint8_t> buffer(kMaxBlockSize);
    std::uint64_t bytesHashed = 0;
    for (std::size_t index = 0; index < built.manifest.entries.size(); ++index) {
        ManifestEntry &entry = built.manifest.entries[index];
        if (entry.type != EntryType::File) {
            continue;
        }
        File file;
        if (!file.open(built.localPaths[index], File::Mode::Read)) {
            return failure(TransferError::SourceNotFound, "cannot open " + entry.path);
        }
        fileHasher.reset();
        std::uint64_t offset = 0;
        for (std::uint64_t block = 0; block < entry.blockCount; ++block) {
            if (options.shouldStop && options.shouldStop()) {
                return stopped();
            }
            const auto want =
                static_cast<std::size_t>(std::min<std::uint64_t>(entry.blockSize, entry.size - offset));
            std::size_t got = 0;
            if (!file.readAt(offset, std::span<std::uint8_t>(buffer.data(), want), got)) {
                return failure(TransferError::IoError, "cannot read " + entry.path);
            }
            if (got != want) {
                return failure(TransferError::SourceChanged, entry.path + " changed while it was being read");
            }
            const std::span<const std::uint8_t> data(buffer.data(), want);
            built.manifest.blockHashes.push_back(hashBytes(blockHasher, data));
            fileHasher.update(data);
            offset += want;
            bytesHashed += want;
            if (options.onProgress) {
                options.onProgress(bytesHashed, entry.path);
            }
        }
        // The file must end where the scan saw it end.
        std::size_t extra = 0;
        std::uint8_t probe = 0;
        if (file.readAt(offset, std::span<std::uint8_t>(&probe, 1), extra) && extra != 0) {
            return failure(TransferError::SourceChanged, entry.path + " grew while it was being read");
        }
        entry.contentHash = fileHasher.finalize();
    }

    out = std::move(built);
    return {};
}

} // namespace cypsend
