#pragma once

/// @file Version.hpp
/// Library version. This header is the single source of truth: CMakeLists.txt parses the three
/// numeric macros below to set the project version.

#include <string_view>

#define CYPSEND_VERSION_MAJOR 0
#define CYPSEND_VERSION_MINOR 1
#define CYPSEND_VERSION_PATCH 0

#define CYPSEND_DETAIL_STRINGIFY_IMPL(x) #x
#define CYPSEND_DETAIL_STRINGIFY(x) CYPSEND_DETAIL_STRINGIFY_IMPL(x)

/// "MAJOR.MINOR.PATCH" as a string literal.
#define CYPSEND_VERSION_STRING                                                                               \
    CYPSEND_DETAIL_STRINGIFY(CYPSEND_VERSION_MAJOR)                                                          \
    "." CYPSEND_DETAIL_STRINGIFY(CYPSEND_VERSION_MINOR) "." CYPSEND_DETAIL_STRINGIFY(CYPSEND_VERSION_PATCH)

namespace cypsend {

inline constexpr unsigned kVersionMajor = CYPSEND_VERSION_MAJOR;
inline constexpr unsigned kVersionMinor = CYPSEND_VERSION_MINOR;
inline constexpr unsigned kVersionPatch = CYPSEND_VERSION_PATCH;
inline constexpr std::string_view kVersionString = CYPSEND_VERSION_STRING;

} // namespace cypsend
