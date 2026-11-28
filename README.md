<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html#/en/overview">Offline manual</a><br>
      <a href="https://github.com/MrMybal/CyPSend">Repository</a><br>
      <a href="include/CyPSend/CyPSend.hpp">Public headers</a><br>
      <a href="examples/cypsend_demo.cpp">Example</a><br><br>
      <sub>README</sub><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center" valign="middle"><strong>CyPSend</strong><br><sub>C++20 file transfer</sub></td>
    <td width="300" align="right" valign="top">
      <p><sub>Library license</sub><br><a href="LICENSE"><strong>MIT</strong></a></p>
      <p><sub>Version</sub><br><a href="VERSION.md"><strong>0.1.0</strong></a><br><strong>IN DEVELOPMENT</strong></p>
    </td>
  </tr>
</table>

<h1 align="center">CyPSend</h1>

A C++20 library that sends files and folders from one peer to another, for developers building transfer tools on the CyLink ecosystem. The application supplies a CyTransport backend for LAN, direct WAN or relay connections.

> **IN DEVELOPMENT · 0.1.0**
>
> Available as source. The API and the wire protocol may change between minor versions. Read the [version notes and known limitations](VERSION.md) before integrating it.

## About CyPSend

Offer a file or a folder to a peer, let its user accept or decline, then move the content block by block with every block verified. A transfer that is interrupted resumes where it stopped; a transfer on a relay slows itself down.

CyPSend has no user interface. The transfer engine is written against `cytransport::IPeerSession` and `cytransport::IStream`, so the application chooses the network backend, the GUI and where the files go. The optional mDNS module opens discovery sockets. BLAKE3, Zstandard and mDNS stay behind PIMPL classes: no third-party header reaches the public API.

## Features

- **Consent first:** the sender makes an offer (name, file count, size, authenticated sender identity); the receiver accepts, declines or picks the destination, at once or later from any thread.
- **Blocks and manifest:** files are cut into 64 KiB to 2 MiB blocks according to their size. The manifest holds the BLAKE3 hash of every block and of every file; nothing reaches the disk unverified.
- **Resume by bitfield:** each file is written to `.cypsend.part` next to a `.cypsend.state`. After an interruption the receiver answers with the bitfield of the blocks it holds and the sender sends only the others. Identical files already in place are skipped.
- **Parallel streams:** blocks are spread over N `IStream` of priority `Background`; control messages use their own stream.
- **Backpressure:** `BufferFull` and `onWritable` on the way out, `setReadEnabled` on the way in. Memory use is one block per stream on the sender and a bounded buffer per stream on the receiver, whatever the file size.
- **Link adaptation:** `LinkMetrics` is read twice per second. A `Relayed` link gets one stream and a configurable bandwidth cap; lossy or slow links lose their parallel streams.
- **Control and progress:** `pause()`, `resume()`, `cancel()`, `setMaxBandwidthBytesPerSec()` (token bucket) on either side; thread-safe `ProgressSnapshot` with bytes, instant and average speed, estimated time, current file and state.
- **Optional modules:** adaptive Zstandard compression that bypasses data gaining less than 5 %, and mDNS discovery of peers on the local network.

---

## Installation

Clone or download the source distribution. Open `Documentation/Documentation.html` locally for the complete English/French manual; keep its `DocData/` directory alongside it. The manual needs no server or Node.js to read.

Start with [your first local transfer](Documentation/Documentation.html#/en/quickstart/goal), then [integrate sending and receiving](Documentation/Documentation.html#/en/transfers/receive). Each tutorial step explains the expected result and what to check if it fails. For an existing problem, use the [symptom-based troubleshooting guide](Documentation/Documentation.html#/en/troubleshooting/choose).

CyPSend requires CMake 3.24+, a C++20 compiler and CyTransport 0.1. With both installed in the same prefix, add this to your application's `CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.24)
project(MyTransferApp LANGUAGES CXX)

find_package(CyPSend 0.1 CONFIG REQUIRED)
add_executable(MyTransferApp main.cpp)
target_link_libraries(MyTransferApp PRIVATE CyPSend::CyPSend)
```

Pass the installation prefix through `CMAKE_PREFIX_PATH`. `CyPSend::CyPSend` links every module that was built; you can also link only what you need:

| CMake target | Content | Depends on |
| --- | --- | --- |
| `CyPSend::Core` | Engine: manifest, block protocol, resume, rate limit, multi-stream; `IHasher`, `ICompressor`, `IPeerDiscovery` | `CyTransport::CyTransport`, threads |
| `CyPSend::Blake3` | `Blake3Hasher`, the `IHasher` of the protocol | `CyPSend::Core`, bundled BLAKE3 |
| `CyPSend::Zstd` | `ZstdCompressor`, adaptive block compression | `CyPSend::Core`, bundled zstd |
| `CyPSend::LanDiscovery` | `MdnsDiscovery`, peers of the local network | `CyPSend::Core`, bundled mdns |
| `CyPSend::CyPSend` | All of the above that were built | |

## Use it

```cpp
#include <CyPSend/CyPSend.hpp>

using namespace cypsend;

TransferConfig config = makeDefaultTransferConfig();   // BLAKE3, and zstd when it is linked
config.localName = "Living room laptop";
config.defaultDownloadDirectory = "downloads";
TransferManager manager(config);

// Receive: the application decides on each offer.
manager.setOnIncomingOffer([](const TransferOffer &offer, const std::shared_ptr<ReceiveSession> &session) {
    // offer.name, offer.fileCount, offer.totalBytes, offer.senderFingerprint ...
    session->accept();                                  // or accept(directory), or reject("reason")
});
manager.attach(backend);                                // registers "cypsend/1.0" on an ITransportBackend

// Send: any cytransport::IPeerSession will do.
std::shared_ptr<SendSession> sending = manager.send(peerSession, "photos");
sending->setMaxBandwidthBytesPerSec(8 * 1024 * 1024);

const ProgressSnapshot progress = sending->progress();  // any thread, any time
// progress.fraction(), progress.instantSpeedMBps, progress.estimatedTimeRemaining, progress.state
```

`sending->pause()`, `resume()` and `cancel()` work the same on a `ReceiveSession`. To resume after a lost connection, send the same sources again into the same destination: the receiver finds its part files. [`examples/cypsend_demo.cpp`](examples/cypsend_demo.cpp) is a complete program built on these calls.

## Source, build and required libraries

Supply a CyTransport checkout, or install it first. This example uses neighboring folders:

```sh
git clone https://github.com/MrMybal/CyTransport.git
git clone https://github.com/MrMybal/CyPSend.git
cd CyPSend
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release -DCYPSEND_WITH_ZSTD=ON -DCYPSEND_WITH_MDNS=ON
cmake --build build/release --config Release
cmake --install build/release --config Release --prefix build/install
```

Configuration never downloads anything: BLAKE3, zstd and mdns are bundled in `third_party/` at pinned revisions. Libraries are static. `cmake --preset dev` builds every module with the tests and `ctest --preset dev` runs them; the `android-arm64` preset expects `ANDROID_NDK_HOME` and Ninja.

| CMake option | Default | Purpose |
| --- | --- | --- |
| `CYPSEND_CYTRANSPORT_SOURCE_DIR` | `../CyTransport` beside the source directory | CyTransport checkout; when it does not exist, an installed package is used |
| `CYPSEND_WITH_BLAKE3` | ON | Builds `CyPSend::Blake3` |
| `CYPSEND_WITH_ZSTD` | OFF | Builds `CyPSend::Zstd` |
| `CYPSEND_WITH_MDNS` | OFF | Builds `CyPSend::LanDiscovery` |
| `CYPSEND_BLAKE3_SIMD` | ON | Compiles the SSE2, SSE4.1, AVX2, AVX-512 and NEON kernels, selected at run time |
| `CYPSEND_USE_SYSTEM_BLAKE3`, `CYPSEND_USE_SYSTEM_ZSTD` | OFF | Links an installed library instead of the bundled sources |
| `CYPSEND_BUILD_TESTS`, `CYPSEND_BUILD_EXAMPLES`, `CYPSEND_INSTALL` | ON when top-level | Tests, `cypsend_demo`, install and package rules |
| `CYPSEND_WARNINGS_AS_ERRORS` | OFF | Fails the build on a warning |

| Platform | Build requirements and availability |
| --- | --- |
| Windows x64 | Visual Studio 2022 / MSVC, CMake 3.24+; build from source. |
| Linux x64 | GCC 13 or Clang 18, CMake 3.24+ and a build tool such as Ninja; build from source. |
| Android | NDK, Ninja and the `android-arm64` preset; device deployment remains to be validated. |
| macOS | Intended target; integration remains to be validated. |

## Protocol `cypsend/1.0`

Every stream carries frames: one type byte, a 32-bit little-endian length, the payload. A transfer uses one control stream and N data streams; each starts with a `Hello` naming the transfer.

```
sender                                           receiver
  Hello, Offer ───────────────── control ──────────►  IncomingOfferHandler
  ◄──────────────────────────────────────────────── OfferReply   accept / decline, compressor
  ManifestPart ... ──────────────────────────────►  verified against the hash of the offer
  ◄──────────────────────────────────────────────── ResumeBitfield   blocks already held
  Hello, Block ... ───────────── data × N ───────►  hash, write, save state
  ◄──────────────────────────────────────────────── BlockNack   a block to send again
  ◄──────────────────────────────────────────────── Complete   every file verified, in place
```

`Pause`, `Resume`, `RateLimit` and `Abort` travel on the control stream at any time. The manifest hash identifies the content, so a resumed transfer is recognised even though its transfer id is new; a state file is tied to the hash of its file, so a part left by another version of a file is discarded. A receiver refuses a manifest holding an absolute path, a `..` component or a path that leaves the destination directory. [`src/Core/Messages.hpp`](src/Core/Messages.hpp) documents each message.

## Limits of 0.1.0

- No network backend ships here: the tests and the example run on `CyTransport::Loopback`.
- One worker thread per session does the file I/O, hashing and compression of that session.
- A sender reads its sources once to hash them before the offer, then once more to send them. A source that changes in between fails the transfer with `SourceChanged` or `IntegrityError`.
- Sender progress counts blocks handed to the transport; receiver progress counts blocks verified on disk.
- If the connection is lost after all blocks were sent but before `Complete` arrives, the sender ends in `Failed` with `CompletionUnconfirmed`: the receiver may already be `Completed`. Retrying the same content reconciles with the destination and, with identical-file reuse enabled, does not resend files already verified there.
- Modification times are restored. Permissions, extended attributes and symbolic links are not transferred.
- `MdnsDiscovery` is IPv4 only. It tells where a peer is; the transport backend proves who it is.
- The bundled BLAKE3 and zstd objects are part of the archives. An application that links its own copy should build CyPSend with `CYPSEND_USE_SYSTEM_BLAKE3` or `CYPSEND_USE_SYSTEM_ZSTD`.

---

## License

CyPSend uses the [MIT license](LICENSE). Every dependency is under a permissive license and retains its own terms; keep the full notices when distributing linked code. The [provenance manifest](third_party/manifest.json) lists each bundled file with its upstream revision and SHA-256.

| Library · source | License · terms | Use / scope |
| --- | --- | --- |
| CyTransport | MIT | Separate transport contract; required by every module. |
| [BLAKE3](https://github.com/BLAKE3-team/BLAKE3) 1.8.7 | [CC0-1.0 OR Apache-2.0](third_party/licenses/blake3.txt) | Private block and file hashing of `CyPSend::Blake3`; used under CC0-1.0. |
| [zstd](https://github.com/facebook/zstd) 1.5.7 | [BSD-3-Clause](third_party/licenses/zstd.txt) | Private block compression of `CyPSend::Zstd`; the BSD alternative of the dual license. |
| [mdns](https://github.com/mjansson/mdns) 1.4.3 | [Unlicense](third_party/licenses/mdns.txt) | Private mDNS/DNS-SD packet handling of `CyPSend::LanDiscovery`. |
| [CyDoc](https://github.com/MrMybal/CyDoc) 0.2.0 | [MIT](Documentation/DocData/assets/notices/CyDoc-MIT.txt) | Offline documentation reader; separate from the C++ transfer runtime. |
| [marked](https://github.com/markedjs/marked), [PrismJS](https://github.com/PrismJS/prism), [esbuild](https://github.com/evanw/esbuild) | [MIT](Documentation/DocData/assets/notices/marked-MIT.txt), [MIT](Documentation/DocData/assets/notices/PrismJS-MIT.txt), [MIT](Documentation/DocData/assets/notices/esbuild-MIT.txt) | Documentation generation only; exact versions are pinned in the documentation toolchain lockfile. |

## References and links

- [Offline manual](Documentation/Documentation.html#/en/overview) — open the downloaded reader locally
- [First-transfer tutorial](Documentation/Documentation.html#/en/quickstart/goal) and [troubleshooting](Documentation/Documentation.html#/en/troubleshooting/choose)
- [Version notes](VERSION.md) and [issue tracker](https://github.com/MrMybal/CyPSend/issues)
- [Source repository](https://github.com/MrMybal/CyPSend)
- [Public headers](include/CyPSend) — every class and method is documented in place
- [Wire protocol](src/Core/Messages.hpp) and [manifest format](src/Core/ManifestCodec.hpp)
- [Example](examples/cypsend_demo.cpp) and [tests](tests)
- [Third-party provenance](third_party/manifest.json)
