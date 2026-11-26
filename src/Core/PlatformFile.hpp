#pragma once

/// @file PlatformFile.hpp
/// Positional file I/O on the native API of each platform (CreateFileW / ReadFile / WriteFile on
/// Windows, open / pread / pwrite elsewhere). Blocks of a transfer arrive out of order across
/// several streams, so every read and write names its offset; there is no shared file pointer, and
/// offsets are 64-bit on every target, 32-bit Android included.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>

namespace cypsend {

class File {
public:
    enum class Mode {
        Read,      ///< Existing file, read-only, opened for sequential access.
        ReadWrite, ///< Created when missing, never truncated.
    };

    File() noexcept = default;
    ~File() { close(); }

    File(File &&other) noexcept;
    File &operator=(File &&other) noexcept;
    File(const File &) = delete;
    File &operator=(const File &) = delete;

    /// Opens `path`, closing any file this object held. Returns false on failure.
    [[nodiscard]] bool open(const std::filesystem::path &path, Mode mode) noexcept;

    void close() noexcept;

    [[nodiscard]] bool isOpen() const noexcept;

    /// Reads up to out.size() bytes at `offset`, stopping early only at the end of the file.
    /// @param bytesRead Receives the number of bytes read.
    /// @return false on an I/O error; a short read at the end of the file is a success.
    [[nodiscard]] bool readAt(std::uint64_t offset, std::span<std::uint8_t> out,
                              std::size_t &bytesRead) noexcept;

    /// Writes all of `data` at `offset`, extending the file when needed.
    [[nodiscard]] bool writeAt(std::uint64_t offset, std::span<const std::uint8_t> data) noexcept;

    [[nodiscard]] bool size(std::uint64_t &out) const noexcept;

    /// Sets the size of the file, cutting it or extending it with zeroes.
    [[nodiscard]] bool resize(std::uint64_t newSize) noexcept;

private:
#if defined(_WIN32)
    void *handle_{nullptr}; // HANDLE; nullptr when closed
#else
    int fd_{-1};
#endif
};

} // namespace cypsend
