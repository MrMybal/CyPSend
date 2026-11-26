// 64-bit file offsets on 32-bit POSIX targets. Must precede every system header.
#if !defined(_WIN32)
#    if !defined(_FILE_OFFSET_BITS)
#        define _FILE_OFFSET_BITS 64
#    endif
#    if !defined(_LARGEFILE64_SOURCE)
#        define _LARGEFILE64_SOURCE 1
#    endif
#endif

#include "PlatformFile.hpp"

#include <algorithm>
#include <utility>

#if defined(_WIN32)
#    if !defined(WIN32_LEAN_AND_MEAN)
#        define WIN32_LEAN_AND_MEAN
#    endif
#    if !defined(NOMINMAX)
#        define NOMINMAX
#    endif
#    include <windows.h>
#else
#    include <cerrno>
#    include <fcntl.h>
#    include <sys/stat.h>
#    include <sys/types.h>
#    include <unistd.h>
#endif

namespace cypsend {

#if defined(_WIN32)

namespace {

/// ReadFile and WriteFile take a 32-bit length: larger requests are cut into pieces of this size.
constexpr std::size_t kMaxIoChunk = 64 * 1024 * 1024;

[[nodiscard]] OVERLAPPED overlappedAt(std::uint64_t offset) noexcept {
    OVERLAPPED overlapped{};
    overlapped.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFULL);
    overlapped.OffsetHigh = static_cast<DWORD>(offset >> 32);
    return overlapped;
}

} // namespace

File::File(File &&other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

File &File::operator=(File &&other) noexcept {
    if (this != &other) {
        close();
        handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
}

bool File::open(const std::filesystem::path &path, Mode mode) noexcept {
    close();
    const bool readOnly = mode == Mode::Read;
    // Sources stay shareable: sending a file must not stop another program from using it.
    const HANDLE handle = ::CreateFileW(
        path.c_str(), readOnly ? GENERIC_READ : (GENERIC_READ | GENERIC_WRITE),
        readOnly ? (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE) : FILE_SHARE_READ, nullptr,
        readOnly ? OPEN_EXISTING : OPEN_ALWAYS,
        readOnly ? (FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN) : FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    handle_ = handle;
    return true;
}

void File::close() noexcept {
    if (handle_ != nullptr) {
        ::CloseHandle(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
}

bool File::isOpen() const noexcept {
    return handle_ != nullptr;
}

bool File::readAt(std::uint64_t offset, std::span<std::uint8_t> out, std::size_t &bytesRead) noexcept {
    bytesRead = 0;
    if (handle_ == nullptr) {
        return false;
    }
    while (bytesRead < out.size()) {
        const auto want = static_cast<DWORD>(std::min(out.size() - bytesRead, kMaxIoChunk));
        OVERLAPPED overlapped = overlappedAt(offset + bytesRead);
        DWORD got = 0;
        if (!::ReadFile(static_cast<HANDLE>(handle_), out.data() + bytesRead, want, &got, &overlapped)) {
            // Reading at or past the end of a file reports ERROR_HANDLE_EOF when an offset is given.
            return ::GetLastError() == ERROR_HANDLE_EOF;
        }
        if (got == 0) {
            break;
        }
        bytesRead += got;
    }
    return true;
}

bool File::writeAt(std::uint64_t offset, std::span<const std::uint8_t> data) noexcept {
    if (handle_ == nullptr) {
        return false;
    }
    std::size_t written = 0;
    while (written < data.size()) {
        const auto want = static_cast<DWORD>(std::min(data.size() - written, kMaxIoChunk));
        OVERLAPPED overlapped = overlappedAt(offset + written);
        DWORD put = 0;
        if (!::WriteFile(static_cast<HANDLE>(handle_), data.data() + written, want, &put, &overlapped) ||
            put == 0) {
            return false;
        }
        written += put;
    }
    return true;
}

bool File::size(std::uint64_t &out) const noexcept {
    LARGE_INTEGER value{};
    if (handle_ == nullptr || !::GetFileSizeEx(static_cast<HANDLE>(handle_), &value)) {
        return false;
    }
    out = static_cast<std::uint64_t>(value.QuadPart);
    return true;
}

bool File::resize(std::uint64_t newSize) noexcept {
    if (handle_ == nullptr) {
        return false;
    }
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(newSize);
    return ::SetFilePointerEx(static_cast<HANDLE>(handle_), position, nullptr, FILE_BEGIN) &&
           ::SetEndOfFile(static_cast<HANDLE>(handle_));
}

#else // POSIX

File::File(File &&other) noexcept : fd_(std::exchange(other.fd_, -1)) {}

File &File::operator=(File &&other) noexcept {
    if (this != &other) {
        close();
        fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
}

bool File::open(const std::filesystem::path &path, Mode mode) noexcept {
    close();
    int flags = mode == Mode::Read ? O_RDONLY : (O_RDWR | O_CREAT);
#    if defined(O_CLOEXEC)
    flags |= O_CLOEXEC;
#    endif
    int fd = -1;
    do {
        fd = ::open(path.c_str(), flags, 0644);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return false;
    }
    fd_ = fd;
    return true;
}

void File::close() noexcept {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool File::isOpen() const noexcept {
    return fd_ >= 0;
}

bool File::readAt(std::uint64_t offset, std::span<std::uint8_t> out, std::size_t &bytesRead) noexcept {
    bytesRead = 0;
    if (fd_ < 0) {
        return false;
    }
    while (bytesRead < out.size()) {
        const ssize_t got = ::pread(fd_, out.data() + bytesRead, out.size() - bytesRead,
                                    static_cast<off_t>(offset + bytesRead));
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (got == 0) {
            break;
        }
        bytesRead += static_cast<std::size_t>(got);
    }
    return true;
}

bool File::writeAt(std::uint64_t offset, std::span<const std::uint8_t> data) noexcept {
    if (fd_ < 0) {
        return false;
    }
    std::size_t written = 0;
    while (written < data.size()) {
        const ssize_t put =
            ::pwrite(fd_, data.data() + written, data.size() - written, static_cast<off_t>(offset + written));
        if (put < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (put == 0) {
            return false;
        }
        written += static_cast<std::size_t>(put);
    }
    return true;
}

bool File::size(std::uint64_t &out) const noexcept {
    struct stat info{};
    if (fd_ < 0 || ::fstat(fd_, &info) != 0) {
        return false;
    }
    out = static_cast<std::uint64_t>(info.st_size);
    return true;
}

bool File::resize(std::uint64_t newSize) noexcept {
    if (fd_ < 0) {
        return false;
    }
    int result = 0;
    do {
        result = ::ftruncate(fd_, static_cast<off_t>(newSize));
    } while (result != 0 && errno == EINTR);
    return result == 0;
}

#endif

} // namespace cypsend
