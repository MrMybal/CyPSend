# CyPSend::Zstd: the ICompressor of CyPSend on Zstandard (BSD-3-Clause). The library sources in
# third_party/zstd are compiled into the module's own archive, so a consumer links one library and
# never sees a zstd header.

add_library(CyPSendZstd STATIC src/Compression/ZstdCompressor.cpp)
add_library(CyPSend::Zstd ALIAS CyPSendZstd)
target_sources(CyPSendZstd PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES include/CyPSend/Zstd/ZstdCompressor.hpp)
target_compile_definitions(CyPSendZstd PUBLIC CYPSEND_HAS_ZSTD=1)
target_link_libraries(CyPSendZstd PUBLIC CyPSend::Core)
cypsend_configure_library(CyPSendZstd Zstd)

if(CYPSEND_USE_SYSTEM_ZSTD)
    find_package(zstd CONFIG REQUIRED)
    if(TARGET zstd::libzstd_static)
        target_link_libraries(CyPSendZstd PRIVATE zstd::libzstd_static)
    elseif(TARGET zstd::libzstd)
        target_link_libraries(CyPSendZstd PRIVATE zstd::libzstd)
    else()
        target_link_libraries(CyPSendZstd PRIVATE zstd::libzstd_shared)
    endif()
    set(CYPSEND_PACKAGE_ZSTD ON)
    return()
endif()

enable_language(C)
set(_zstd_dir "${CMAKE_CURRENT_LIST_DIR}/../third_party/zstd/lib")
cmake_path(NORMAL_PATH _zstd_dir)

file(GLOB _zstd_sources CONFIGURE_DEPENDS
    "${_zstd_dir}/common/*.c"
    "${_zstd_dir}/compress/*.c"
    "${_zstd_dir}/decompress/*.c")

add_library(CyPSendZstdVendor OBJECT ${_zstd_sources})
cypsend_configure_vendor_objects(CyPSendZstdVendor)
target_compile_definitions(CyPSendZstdVendor PRIVATE
    # The portable C decoder: no assembly file to route through each toolchain's assembler.
    ZSTD_DISABLE_ASM=1
    # Frames written by zstd before 1.0 are not a concern of a block protocol.
    ZSTD_LEGACY_SUPPORT=0
    # Keep the zstd symbols inside the archive.
    ZSTDLIB_VISIBLE=
    ZSTDERRORLIB_VISIBLE=)
# ZSTD_MULTITHREAD stays undefined: single-threaded contexts, the sessions parallelise themselves.

target_sources(CyPSendZstd PRIVATE $<TARGET_OBJECTS:CyPSendZstdVendor>)
target_include_directories(CyPSendZstd SYSTEM PRIVATE "${_zstd_dir}")
