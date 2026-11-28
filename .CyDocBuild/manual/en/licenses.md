---
id: licenses
title: Licenses and distribution
description: Find the library license, dependency notices and documentation reader terms.
section: Reference
order: 80
previous: reference#extensions
next: ""
kind: guide
revision: 2
---

## CyPSend license {#license}

CyPSend is distributed under the MIT license. Retain its copyright and permission notice when redistributing copies or substantial portions of the library. Read the complete [CyPSend MIT text](assets/notices/CyPSend-MIT.txt).

## Components {#components}

| Component | License and scope |
| --- | --- |
| CyTransport 0.1 | [MIT](assets/notices/CyTransport-MIT.txt); separate transport contract and optional Loopback backend. |
| BLAKE3 1.8.7 | [CC0-1.0 OR Apache-2.0 OR Apache-2.0 WITH LLVM-exception](assets/notices/blake3.txt); bundled hash implementation, used under CC0-1.0. |
| Zstandard 1.5.7 | [BSD-3-Clause](assets/notices/zstd.txt); optional bundled block compressor, using the BSD alternative. |
| mdns 1.4.3 | [Unlicense](assets/notices/mdns.txt); optional LAN discovery implementation. |
| CyDoc 0.2.0 | [MIT](assets/notices/CyDoc-MIT.txt); this documentation reader, separate from the C++ transfer runtime. |

The source distribution's `third_party/manifest.json` records upstream repositories, revisions and per-file SHA-256 values for the bundled C/C++ sources. The table is an index; the complete notices remain authoritative. Keep the applicable notices with linked distributions, including static archives that contain dependency objects.

## Distribute the manual {#manual}

Keep `Documentation.html`, `DocAI.md` and the entire `DocData` directory together. The reader opens from local files without Node.js, an account or a server. The same directory can be served as static files. Its themes, search and language data are local.

The separate documentation build workspace is not needed by readers. Markdown compilation and code highlighting use build-time packages whose [marked](assets/notices/marked-MIT.txt), [PrismJS](assets/notices/PrismJS-MIT.txt) and [esbuild](assets/notices/esbuild-MIT.txt) notices are included for reference.
