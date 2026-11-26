#pragma once

/// @file CyPSend.hpp
/// Umbrella header: the whole public API of CyPSend::Core, plus the optional modules the consuming
/// target links. Each module target defines its CYPSEND_HAS_* macro, so linking CyPSend::CyPSend
/// is enough for this header to follow the build configuration.

#include <CyPSend/Bitfield.hpp>
#include <CyPSend/ICompressor.hpp>
#include <CyPSend/IHasher.hpp>
#include <CyPSend/IPeerDiscovery.hpp>
#include <CyPSend/Manifest.hpp>
#include <CyPSend/TokenBucket.hpp>
#include <CyPSend/TransferConfig.hpp>
#include <CyPSend/TransferManager.hpp>
#include <CyPSend/TransferSession.hpp>
#include <CyPSend/Types.hpp>
#include <CyPSend/Version.hpp>

#if defined(CYPSEND_HAS_BLAKE3)
#    include <CyPSend/Blake3/Blake3Hasher.hpp>
#endif
#if defined(CYPSEND_HAS_ZSTD)
#    include <CyPSend/Zstd/ZstdCompressor.hpp>
#endif
#if defined(CYPSEND_HAS_MDNS)
#    include <CyPSend/LanDiscovery/MdnsDiscovery.hpp>
#endif

namespace cypsend {

/// A TransferConfig wired with the modules the consuming target links: the BLAKE3 hasher when
/// CyPSend::Blake3 is linked, the Zstandard compressor when CyPSend::Zstd is. Without
/// CyPSend::Blake3 the hasher factory is left empty and must be set by the application.
[[nodiscard]] inline TransferConfig makeDefaultTransferConfig() {
    TransferConfig config;
#if defined(CYPSEND_HAS_BLAKE3)
    config.hasherFactory = makeBlake3HasherFactory();
#endif
#if defined(CYPSEND_HAS_ZSTD)
    config.compressor = makeZstdCompressor();
#endif
    return config;
}

} // namespace cypsend
