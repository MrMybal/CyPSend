# CyPSend::Blake3: the IHasher of CyPSend on the official C implementation of BLAKE3
# (CC0-1.0 OR Apache-2.0). The sources in third_party/blake3 are compiled into the module's own
# archive, so a consumer links one library and never sees a BLAKE3 header.

add_library(CyPSendBlake3 STATIC src/Crypto/Blake3Hasher.cpp)
add_library(CyPSend::Blake3 ALIAS CyPSendBlake3)
target_sources(CyPSendBlake3 PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES include/CyPSend/Blake3/Blake3Hasher.hpp)
target_compile_definitions(CyPSendBlake3 PUBLIC CYPSEND_HAS_BLAKE3=1)
target_link_libraries(CyPSendBlake3 PUBLIC CyPSend::Core)
cypsend_configure_library(CyPSendBlake3 Blake3)

if(CYPSEND_USE_SYSTEM_BLAKE3)
    find_package(BLAKE3 CONFIG REQUIRED)
    target_link_libraries(CyPSendBlake3 PRIVATE BLAKE3::blake3)
    set(CYPSEND_PACKAGE_BLAKE3 ON)
    return()
endif()

enable_language(C)
set(_blake3_dir "${CMAKE_CURRENT_LIST_DIR}/../third_party/blake3")
cmake_path(NORMAL_PATH _blake3_dir)

add_library(CyPSendBlake3Vendor OBJECT
    "${_blake3_dir}/blake3.c"
    "${_blake3_dir}/blake3_dispatch.c"
    "${_blake3_dir}/blake3_portable.c")
cypsend_configure_vendor_objects(CyPSendBlake3Vendor)

# Which CPU the objects are for. A universal macOS build compiles each source once for several
# architectures, so only the portable kernel is safe there.
set(_blake3_arch "${CMAKE_SYSTEM_PROCESSOR}")
if(CMAKE_OSX_ARCHITECTURES)
    list(LENGTH CMAKE_OSX_ARCHITECTURES _blake3_arch_count)
    if(_blake3_arch_count GREATER 1)
        set(_blake3_arch "universal")
    else()
        set(_blake3_arch "${CMAKE_OSX_ARCHITECTURES}")
    endif()
elseif(ANDROID)
    set(_blake3_arch "${CMAKE_ANDROID_ARCH_ABI}")
elseif(MSVC AND CMAKE_C_COMPILER_ARCHITECTURE_ID)
    set(_blake3_arch "${CMAKE_C_COMPILER_ARCHITECTURE_ID}")
endif()
string(TOLOWER "${_blake3_arch}" _blake3_arch)

set(_blake3_kernels "portable C")
if(CYPSEND_BLAKE3_SIMD AND _blake3_arch MATCHES "^(x86_64|amd64|x64)$")
    # The x86 kernels are selected at run time from CPUID, so each file may be compiled for the
    # instruction set it implements without raising the baseline of the library.
    target_sources(CyPSendBlake3Vendor PRIVATE
        "${_blake3_dir}/blake3_sse2.c"
        "${_blake3_dir}/blake3_sse41.c"
        "${_blake3_dir}/blake3_avx2.c"
        "${_blake3_dir}/blake3_avx512.c")
    if(MSVC AND NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        set_source_files_properties("${_blake3_dir}/blake3_avx2.c" PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
        set_source_files_properties("${_blake3_dir}/blake3_avx512.c" PROPERTIES COMPILE_OPTIONS "/arch:AVX512")
    else()
        # GCC, Clang, AppleClang and clang-cl all take the -m spelling.
        set_source_files_properties("${_blake3_dir}/blake3_sse2.c" PROPERTIES COMPILE_OPTIONS "-msse2")
        set_source_files_properties("${_blake3_dir}/blake3_sse41.c" PROPERTIES COMPILE_OPTIONS "-msse4.1")
        set_source_files_properties("${_blake3_dir}/blake3_avx2.c" PROPERTIES COMPILE_OPTIONS "-mavx2")
        set_source_files_properties("${_blake3_dir}/blake3_avx512.c" PROPERTIES
            COMPILE_OPTIONS "-mavx512f;-mavx512vl")
    endif()
    set(_blake3_kernels "portable C, SSE2, SSE4.1, AVX2, AVX-512")
elseif(CYPSEND_BLAKE3_SIMD AND _blake3_arch MATCHES "^(arm64|aarch64|arm64-v8a)$")
    target_sources(CyPSendBlake3Vendor PRIVATE "${_blake3_dir}/blake3_neon.c")
    target_compile_definitions(CyPSendBlake3Vendor PRIVATE BLAKE3_USE_NEON=1)
    set(_blake3_kernels "portable C, NEON")
else()
    target_compile_definitions(CyPSendBlake3Vendor PRIVATE
        BLAKE3_NO_SSE2 BLAKE3_NO_SSE41 BLAKE3_NO_AVX2 BLAKE3_NO_AVX512 BLAKE3_USE_NEON=0)
endif()
message(STATUS "CyPSend: bundled BLAKE3 for '${_blake3_arch}' with kernels: ${_blake3_kernels}")

target_sources(CyPSendBlake3 PRIVATE $<TARGET_OBJECTS:CyPSendBlake3Vendor>)
target_include_directories(CyPSendBlake3 SYSTEM PRIVATE "${_blake3_dir}")
