#include "PathUtils.hpp"

#include <CyPSend/Manifest.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <system_error>

#if defined(_WIN32)
#    if !defined(WIN32_LEAN_AND_MEAN)
#        define WIN32_LEAN_AND_MEAN
#    endif
#    if !defined(NOMINMAX)
#        define NOMINMAX
#    endif
#    include <windows.h>
#endif

namespace cypsend {

bool isSafeRelativePath(std::string_view path) noexcept {
    if (path.empty() || path.size() > 4096) {
        return false;
    }
    if (path.front() == '/' || path.back() == '/') {
        return false;
    }
    std::size_t start = 0;
    bool firstComponent = true;
    while (start <= path.size()) {
        const std::size_t end = std::min(path.find('/', start), path.size());
        const std::string_view component = path.substr(start, end - start);
        if (component.empty() || component == "." || component == "..") {
            return false;
        }
        for (const char c : component) {
            const auto byte = static_cast<unsigned char>(c);
            if (byte < 0x20 || byte == 0x7F || c == '\\') {
                return false;
            }
            // "C:..." would be a drive on Windows, "name:stream" an alternate data stream.
            if (firstComponent && c == ':') {
                return false;
            }
        }
        firstComponent = false;
        start = end + 1;
    }
    return true;
}

namespace paths {

// char8_t is avoided on purpose: the libc++ of the Android NDK releases before r26 has neither
// std::filesystem::path(std::u8string) nor a generic_u8string() that returns one. Windows paths
// are UTF-16 and converted here; everywhere else a path already is its UTF-8 bytes.
#if defined(_WIN32)

std::string toUtf8(const std::filesystem::path &path) {
    const std::wstring wide = path.generic_wstring();
    if (wide.empty()) {
        return {};
    }
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0,
                                           nullptr, nullptr);
    std::string text(static_cast<std::size_t>(std::max(size, 0)), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), text.data(), size, nullptr,
                          nullptr);
    return text;
}

std::optional<std::filesystem::path> fromUtf8(std::string_view text) {
    if (text.empty()) {
        return std::filesystem::path{};
    }
    // MB_ERR_INVALID_CHARS: malformed UTF-8 is refused rather than replaced by U+FFFD, which could
    // make two different manifest paths land on the same file.
    const int size = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) {
        return std::nullopt;
    }
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                          wide.data(), size);
    return std::filesystem::path(wide);
}

#else

std::string toUtf8(const std::filesystem::path &path) {
    return path.generic_string();
}

std::optional<std::filesystem::path> fromUtf8(std::string_view text) {
    return std::filesystem::path(std::string(text));
}

#endif

#if defined(_WIN32)

namespace {

[[nodiscard]] bool isReservedDeviceName(std::string_view component) {
    // The name counts up to its first dot: "NUL.txt" is still the NUL device.
    std::string stem(component.substr(0, component.find('.')));
    std::transform(stem.begin(), stem.end(), stem.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    static constexpr std::array<std::string_view, 22> kReserved = {
        "CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7",
        "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    return std::find(kReserved.begin(), kReserved.end(), stem) != kReserved.end();
}

} // namespace

std::string sanitizeForLocalFileSystem(std::string_view relativePath) {
    std::string out;
    out.reserve(relativePath.size() + 8);
    std::size_t start = 0;
    while (start <= relativePath.size()) {
        const std::size_t end = std::min(relativePath.find('/', start), relativePath.size());
        std::string component(relativePath.substr(start, end - start));
        for (char &c : component) {
            if (c == '<' || c == '>' || c == ':' || c == '"' || c == '|' || c == '?' || c == '*') {
                c = '_';
            }
        }
        // Windows silently drops trailing dots and spaces, which would make two names collide.
        for (std::size_t i = component.size(); i > 0 && (component[i - 1] == '.' || component[i - 1] == ' ');
             --i) {
            component[i - 1] = '_';
        }
        if (isReservedDeviceName(component)) {
            component.insert(component.begin(), '_');
        }
        if (!out.empty()) {
            out.push_back('/');
        }
        out += component;
        start = end + 1;
    }
    return out;
}

#else

std::string sanitizeForLocalFileSystem(std::string_view relativePath) {
    return std::string(relativePath);
}

#endif

std::optional<std::filesystem::path> resolveInside(const std::filesystem::path &destination,
                                                   std::string_view relativePath) {
    const auto relative = fromUtf8(sanitizeForLocalFileSystem(relativePath));
    if (!relative || relative->empty() || relative->is_absolute() || relative->has_root_name()) {
        return std::nullopt;
    }
    std::error_code ec;
    const std::filesystem::path root = std::filesystem::weakly_canonical(destination, ec);
    if (ec) {
        return std::nullopt;
    }
    // weakly_canonical resolves the symbolic links of the part of the path that already exists,
    // so a link planted under the destination cannot lead the transfer elsewhere.
    const std::filesystem::path target = std::filesystem::weakly_canonical(root / *relative, ec);
    if (ec) {
        return std::nullopt;
    }
    const auto mismatch = std::mismatch(root.begin(), root.end(), target.begin(), target.end());
    if (mismatch.first != root.end() || mismatch.second == target.end()) {
        return std::nullopt;
    }
    return target;
}

std::filesystem::path partPathFor(const std::filesystem::path &finalPath) {
    std::filesystem::path path = finalPath;
    path += std::filesystem::path(std::string(kPartSuffix));
    return path;
}

std::filesystem::path statePathFor(const std::filesystem::path &finalPath) {
    std::filesystem::path path = finalPath;
    path += std::filesystem::path(std::string(kStateSuffix));
    return path;
}

std::filesystem::path firstFreePath(const std::filesystem::path &path) {
    std::error_code ec;
    if (!std::filesystem::exists(std::filesystem::symlink_status(path, ec))) {
        return path;
    }
    const std::filesystem::path parent = path.parent_path();
    const std::filesystem::path stem = path.stem();
    const std::filesystem::path extension = path.extension();
    for (int n = 1; n < 100000; ++n) {
        std::filesystem::path candidate = parent / stem;
        candidate += std::filesystem::path(" (" + std::to_string(n) + ")");
        candidate += extension;
        if (!std::filesystem::exists(std::filesystem::symlink_status(candidate, ec))) {
            return candidate;
        }
    }
    return path;
}

} // namespace paths

} // namespace cypsend
