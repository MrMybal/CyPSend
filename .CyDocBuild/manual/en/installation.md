---
id: installation
title: Build and integrate
description: Build CyPSend from source and consume its installed CMake targets.
section: Get started
parent: overview
order: 10
previous: overview#start
next: quickstart#goal
kind: guide
revision: 2
---

## Requirements {#requirements}

Use CMake 3.24 or newer, a C++20 compiler and CyTransport 0.1. Windows builds use Visual Studio 2022; Linux builds can use GCC or Clang. A C compiler is also needed for the bundled BLAKE3 and Zstandard sources. The optional Android preset needs Ninja and `ANDROID_NDK_HOME`; device deployment remains an application responsibility. macOS integration is not yet validated.

BLAKE3 1.8.7, Zstandard 1.5.7 and mdns 1.4.3 are included at pinned revisions. CMake does not download them. CyTransport remains a separate dependency: use a source checkout or an installed package.

## Build from source {#build}

Place the `CyPSend` and `CyTransport` source directories beside each other. From `CyPSend`:

```sh
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release -DCYPSEND_WITH_ZSTD=ON -DCYPSEND_WITH_MDNS=ON
cmake --build build/release --config Release
cmake --install build/release --config Release --prefix build/install
```

The default dependency path is the neighboring `CyTransport` directory. Override it with `-DCYPSEND_CYTRANSPORT_SOURCE_DIR=/path/to/CyTransport` when your layout differs. If that checkout is absent, CMake uses `find_package(CyTransport 0.1 CONFIG REQUIRED)`; provide its installation prefix through `CMAKE_PREFIX_PATH`.

The `dev` preset enables all modules, examples and tests with warnings treated as errors. Libraries are static. Installed files include public headers, CMake packages, notices and this complete manual when it is present in the source distribution.

**Expected result:** configuration identifies the supplied CyTransport source or installed package, and installation creates `include/`, the libraries, CMake package files and `share/doc/CyPSend/Documentation.html` under the chosen prefix. On Windows with Visual Studio, keep `--config Release`; on Linux a single-configuration generator uses `CMAKE_BUILD_TYPE` from configuration.

To see the library move actual files before wiring your own backend, follow the [local transfer tutorial](doc:quickstart#goal). If configuration fails, use the [dependency checklist](doc:troubleshooting#build).

## Consume an installed package {#consume}

```cmake
cmake_minimum_required(VERSION 3.24)
project(MyTransferApp LANGUAGES CXX)
find_package(CyPSend 0.1 CONFIG REQUIRED)
add_executable(MyTransferApp main.cpp)
target_link_libraries(MyTransferApp PRIVATE CyPSend::CyPSend)
```

Configure the consuming project with `CMAKE_PREFIX_PATH` pointing to the installation prefix. CyPSend installs CyTransport alongside it when using the source-checkout integration and installation is enabled.

| Target | Content |
| --- | --- |
| `CyPSend::Core` | Transfer engine and extension interfaces; configure a hasher yourself. |
| `CyPSend::Blake3` | BLAKE3 hasher and factory; enabled by default. |
| `CyPSend::Zstd` | Adaptive block compressor; opt in with `CYPSEND_WITH_ZSTD`. |
| `CyPSend::LanDiscovery` | IPv4 mDNS discovery; opt in with `CYPSEND_WITH_MDNS`. |
| `CyPSend::CyPSend` | Core and every module included in that build. |

Include `<CyPSend/CyPSend.hpp>` for the umbrella API. It exposes optional module headers according to the targets you link. Continue with [sending and receiving](doc:transfers#receive).
