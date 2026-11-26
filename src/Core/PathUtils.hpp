#pragma once

/// @file PathUtils.hpp
/// Conversions between the UTF-8, '/' separated paths of a manifest and the native paths of the
/// local file system, and the names of the temporary files of a transfer in progress.

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace cypsend::paths {

inline constexpr std::string_view kPartSuffix = ".cypsend.part";
inline constexpr std::string_view kStateSuffix = ".cypsend.state";

/// UTF-8 form of a path, with '/' separators.
[[nodiscard]] std::string toUtf8(const std::filesystem::path &path);

/// Native path of UTF-8 text. Returns nullopt when the text is not valid for the platform (for
/// example malformed UTF-8 on Windows).
[[nodiscard]] std::optional<std::filesystem::path> fromUtf8(std::string_view text);

/// Makes a manifest path storable on the local file system. On Windows this replaces the
/// characters the system refuses (< > : " | ? *), trailing dots and spaces, and prefixes reserved
/// device names (CON, NUL, COM1...) with an underscore. Elsewhere the path is returned unchanged.
/// @pre isSafeRelativePath(relativePath)
[[nodiscard]] std::string sanitizeForLocalFileSystem(std::string_view relativePath);

/// Final location of a manifest entry under `destination`. Returns nullopt when the result would
/// not stay inside `destination`, for instance through a symbolic link that already exists there.
[[nodiscard]] std::optional<std::filesystem::path> resolveInside(const std::filesystem::path &destination,
                                                                 std::string_view relativePath);

/// "<final>.cypsend.part" and "<final>.cypsend.state".
[[nodiscard]] std::filesystem::path partPathFor(const std::filesystem::path &finalPath);
[[nodiscard]] std::filesystem::path statePathFor(const std::filesystem::path &finalPath);

/// `path` when nothing exists there, otherwise the first free "stem (n).ext" next to it.
[[nodiscard]] std::filesystem::path firstFreePath(const std::filesystem::path &path);

} // namespace cypsend::paths
