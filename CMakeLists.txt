cmake_minimum_required(VERSION 3.24...3.31)

# The version lives in one place, include/CyPSend/Version.hpp.
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/include/CyPSend/Version.hpp" _cypsend_version_lines
     REGEX "^#define CYPSEND_VERSION_(MAJOR|MINOR|PATCH) +[0-9]+")
foreach(_part MAJOR MINOR PATCH)
    if(NOT "${_cypsend_version_lines}" MATCHES "CYPSEND_VERSION_${_part} +([0-9]+)")
        message(FATAL_ERROR "CYPSEND_VERSION_${_part} not found in include/CyPSend/Version.hpp")
    endif()
    set(_cypsend_version_${_part} "${CMAKE_MATCH_1}")
endforeach()

project(CyPSend
    VERSION "${_cypsend_version_MAJOR}.${_cypsend_version_MINOR}.${_cypsend_version_PATCH}"
    DESCRIPTION "Direct file and folder transfer for the CyLink ecosystem, on top of CyTransport"
    LANGUAGES CXX)

# CyPSend does not use C++20 modules. Without this, CMake 3.28+ scans every C++20 source and needs
# clang-scan-deps, which some toolchains ship separately.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# ---------------------------------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------------------------------
option(CYPSEND_WITH_BLAKE3 "Build CyPSend::Blake3, the BLAKE3 block and file hasher" ON)
option(CYPSEND_WITH_ZSTD "Build CyPSend::Zstd, the adaptive Zstandard block compressor" OFF)
option(CYPSEND_WITH_MDNS "Build CyPSend::LanDiscovery, the mDNS peer discovery for local networks" OFF)
option(CYPSEND_BLAKE3_SIMD "Compile the SSE2, SSE4.1, AVX2, AVX-512 and NEON kernels of the bundled BLAKE3" ON)
option(CYPSEND_USE_SYSTEM_BLAKE3 "Link an installed BLAKE3 (find_package) instead of third_party/blake3" OFF)
option(CYPSEND_USE_SYSTEM_ZSTD "Link an installed zstd (find_package) instead of third_party/zstd" OFF)
option(CYPSEND_BUILD_TESTS "Build the unit and integration tests" ${PROJECT_IS_TOP_LEVEL})
option(CYPSEND_BUILD_EXAMPLES "Build the examples" ${PROJECT_IS_TOP_LEVEL})
option(CYPSEND_INSTALL "Generate the install and find_package(CyPSend) rules" ${PROJECT_IS_TOP_LEVEL})
option(CYPSEND_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
set(CYPSEND_CYTRANSPORT_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../CyTransport" CACHE PATH
    "CyTransport source checkout. When it does not exist, an installed CyTransport package is used")

include(GNUInstallDirs)
include(cmake/CyPSendWarnings.cmake)

if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_EXTENSIONS OFF)
    # Executables and libraries side by side, so Windows finds any DLL without PATH changes.
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
endif()

find_package(Threads REQUIRED)

# ---------------------------------------------------------------------------------------------------
# CyTransport: the parent project's target, a source checkout, or an installed package
# ---------------------------------------------------------------------------------------------------
include(cmake/CyPSendCyTransport.cmake)

# ---------------------------------------------------------------------------------------------------
# CyPSend::Core, the transfer engine. Depends on CyTransport::CyTransport and the standard library.
# ---------------------------------------------------------------------------------------------------
add_library(CyPSendCore STATIC
    src/Core/Bitfield.cpp
    src/Core/Channel.cpp
    src/Core/Channel.hpp
    src/Core/LinkPolicy.cpp
    src/Core/Manifest.cpp
    src/Core/ManifestBuilder.cpp
    src/Core/ManifestBuilder.hpp
    src/Core/ManifestCodec.hpp
    src/Core/Messages.cpp
    src/Core/Messages.hpp
    src/Core/PathUtils.cpp
    src/Core/PathUtils.hpp
    src/Core/PlatformFile.cpp
    src/Core/PlatformFile.hpp
    src/Core/ReceiveSessionImpl.cpp
    src/Core/ReceiveSessionImpl.hpp
    src/Core/ResumeState.cpp
    src/Core/ResumeState.hpp
    src/Core/SendSessionImpl.cpp
    src/Core/SendSessionImpl.hpp
    src/Core/SessionBase.cpp
    src/Core/SessionBase.hpp
    src/Core/TokenBucket.cpp
    src/Core/TransferManager.cpp
    src/Core/Wire.hpp
    src/Core/WorkerThread.hpp)
add_library(CyPSend::Core ALIAS CyPSendCore)
target_sources(CyPSendCore PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/CyPSend/Bitfield.hpp
        include/CyPSend/CyPSend.hpp
        include/CyPSend/ICompressor.hpp
        include/CyPSend/IHasher.hpp
        include/CyPSend/IPeerDiscovery.hpp
        include/CyPSend/Manifest.hpp
        include/CyPSend/TokenBucket.hpp
        include/CyPSend/TransferConfig.hpp
        include/CyPSend/TransferManager.hpp
        include/CyPSend/TransferSession.hpp
        include/CyPSend/Types.hpp
        include/CyPSend/Version.hpp)
target_compile_features(CyPSendCore PUBLIC cxx_std_20)
target_include_directories(CyPSendCore PRIVATE src/Core)
target_link_libraries(CyPSendCore
    PUBLIC CyTransport::CyTransport
    PRIVATE Threads::Threads)
cypsend_configure_library(CyPSendCore Core)

# ---------------------------------------------------------------------------------------------------
# Optional modules. Each hides its third-party library behind a PIMPL: no foreign header is
# installed, and the third-party objects are part of the module's own archive.
# ---------------------------------------------------------------------------------------------------
set(_cypsend_modules "")
set(CYPSEND_PACKAGE_BLAKE3 OFF)
set(CYPSEND_PACKAGE_ZSTD OFF)

if(CYPSEND_WITH_BLAKE3)
    include(cmake/CyPSendBlake3.cmake)
    list(APPEND _cypsend_modules CyPSendBlake3)
endif()

if(CYPSEND_WITH_ZSTD)
    include(cmake/CyPSendZstd.cmake)
    list(APPEND _cypsend_modules CyPSendZstd)
endif()

if(CYPSEND_WITH_MDNS)
    add_library(CyPSendLanDiscovery STATIC src/Discovery/MdnsDiscovery.cpp)
    add_library(CyPSend::LanDiscovery ALIAS CyPSendLanDiscovery)
    target_sources(CyPSendLanDiscovery PUBLIC
        FILE_SET HEADERS
        BASE_DIRS include
        FILES include/CyPSend/LanDiscovery/MdnsDiscovery.hpp)
    target_include_directories(CyPSendLanDiscovery PRIVATE src)
    # mjansson/mdns is one C header (public domain); SYSTEM keeps its warnings out of the build.
    target_include_directories(CyPSendLanDiscovery SYSTEM PRIVATE third_party/mdns)
    target_compile_definitions(CyPSendLanDiscovery PUBLIC CYPSEND_HAS_MDNS=1)
    target_link_libraries(CyPSendLanDiscovery
        PUBLIC CyPSend::Core
        PRIVATE Threads::Threads)
    if(WIN32)
        target_link_libraries(CyPSendLanDiscovery PRIVATE ws2_32 iphlpapi)
    endif()
    cypsend_configure_library(CyPSendLanDiscovery LanDiscovery)
    list(APPEND _cypsend_modules CyPSendLanDiscovery)
endif()

# ---------------------------------------------------------------------------------------------------
# CyPSend::CyPSend, the umbrella target: Core plus every module that was built.
# ---------------------------------------------------------------------------------------------------
add_library(CyPSend INTERFACE)
add_library(CyPSend::CyPSend ALIAS CyPSend)
target_link_libraries(CyPSend INTERFACE CyPSend::Core)
foreach(_module IN LISTS _cypsend_modules)
    target_link_libraries(CyPSend INTERFACE ${_module})
endforeach()

# ---------------------------------------------------------------------------------------------------
# Tests and examples. Both run on CyTransport::Loopback.
# ---------------------------------------------------------------------------------------------------
if(CYPSEND_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(CYPSEND_BUILD_EXAMPLES)
    if(TARGET CyTransport::Loopback AND TARGET CyPSendBlake3)
        add_subdirectory(examples)
    else()
        message(STATUS "CyPSend: examples skipped, they need CyTransport::Loopback and CYPSEND_WITH_BLAKE3")
    endif()
endif()

# ---------------------------------------------------------------------------------------------------
# Install and package: find_package(CyPSend CONFIG REQUIRED [COMPONENTS Blake3 Zstd LanDiscovery])
# ---------------------------------------------------------------------------------------------------
if(CYPSEND_INSTALL)
    include(CMakePackageConfigHelpers)
    set(_cypsend_cmake_dir "${CMAKE_INSTALL_LIBDIR}/cmake/CyPSend")

    install(TARGETS CyPSend CyPSendCore ${_cypsend_modules}
        EXPORT CyPSendTargets
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        FILE_SET HEADERS DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    install(EXPORT CyPSendTargets
        NAMESPACE CyPSend::
        DESTINATION "${_cypsend_cmake_dir}")

    configure_package_config_file(cmake/CyPSendConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/CyPSendConfig.cmake"
        INSTALL_DESTINATION "${_cypsend_cmake_dir}")
    # 0.x: a minor version may break the API or the wire protocol, so only the same minor matches.
    write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/CyPSendConfigVersion.cmake"
        VERSION "${PROJECT_VERSION}"
        COMPATIBILITY SameMinorVersion)
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/CyPSendConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/CyPSendConfigVersion.cmake"
        DESTINATION "${_cypsend_cmake_dir}")

    # The notices of the bundled libraries travel with the archives that contain them.
    install(FILES LICENSE third_party/manifest.json DESTINATION "${CMAKE_INSTALL_DATADIR}/CyPSend")
    install(DIRECTORY third_party/licenses/ DESTINATION "${CMAKE_INSTALL_DATADIR}/CyPSend/licenses")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Documentation/Documentation.html")
        install(DIRECTORY Documentation/ DESTINATION "${CMAKE_INSTALL_DOCDIR}")
    endif()
endif()
