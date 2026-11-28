---
id: configuration
title: Configuration and modules
description: Choose integrity, resume, stream, bandwidth, compression and discovery settings.
section: Workflows
order: 60
previous: troubleshooting#choose
next: reference#manager
kind: guide
revision: 2
---

## Manager defaults {#defaults}

`TransferManager` copies its `TransferConfig` when constructed. Changes to the original configuration do not reconfigure existing managers. Set per-session bandwidth using the session API.

| Setting | Default and purpose |
| --- | --- |
| `hasherFactory` | Empty in plain `TransferConfig`; mandatory. The umbrella factory adds BLAKE3 when linked. |
| `compressor`, `compression` | No compressor in plain configuration; mode `Auto`. Both peers must negotiate the same format. |
| `localName` | Empty display label, not an authenticated name. |
| `maxParallelStreams`, `maxParallelStreamsWan` | 4 streams for LAN/Loopback and 2 for WAN; bounded to 1–16 and the LAN limit. |
| `maxBandwidthBytesPerSec` | 0, meaning no requested cap. |
| `relayedMaxBandwidthBytesPerSec` | 1 MiB/s in addition to session limits. |
| `defaultDownloadDirectory` | Empty; set it or pass a directory to `accept()`. |
| `conflictPolicy` | `Rename`, preserving different existing files. |
| `verifyFilesAfterTransfer` | `true`; re-read and verify each finished file. |
| `verifyPartialDataOnResume` | `true`; verify blocks claimed by a saved state. |
| `skipIdenticalExistingFiles` | `true`; reuse finalized content matching the manifest. |
| `keepPartialFilesOnCancel` | `false`; failures still preserve partial files. |
| `offerTimeout` | 0; wait indefinitely for the application to answer. |
| `stateSaveInterval` | 1000 ms, plus a save when the session stops. |
| `receiveBufferBytes` | 4 MiB of queued payload per receiving stream. |
| `maxManifestBytes` | 256 MiB; reject larger announced manifests. |
| `followSymlinks` | `false`; skip symbolic links in sources. |
| `progressInterval` | 100 ms between progress callbacks; 0 reports each block. |

## Link policy and compression {#policy}

The sender refreshes its policy twice per second from `LinkMetrics`. Relayed links use one stream and the lower applicable bandwidth cap. Packet loss above 5%, or estimated bandwidth below 8 Mbit/s, also reduces parallelism to one stream.

In `CompressionMode::Auto`, Loopback bypasses compression, a direct LAN uses fast effort, direct WAN/client-server links use balanced effort and relays use high effort. Explicit modes are `Off`, `Fast`, `Balanced` and `High`. CyPSend Zstd sends a block raw when compression saves less than 5%, and adapts its attempts for content that does not compress well.

`CYPSEND_USE_SYSTEM_BLAKE3` and `CYPSEND_USE_SYSTEM_ZSTD` select installed libraries instead of bundled sources. `CYPSEND_BLAKE3_SIMD=OFF` selects the portable BLAKE3 build. See the [license index](doc:licenses#components) before distributing statically linked archives.

## LAN discovery {#discovery}

Link `CyPSend::LanDiscovery` and include `<CyPSend/LanDiscovery/MdnsDiscovery.hpp>`. Populate `LocalPeerInfo` with the transport's non-null peer ID, a UTF-8 display name and its listening port. `MdnsDiscovery::start(self, callbacks)` returns whether discovery started; inspect `peers()` or handle `onPeerFound` and `onPeerLost`. `refresh()` requests an immediate query and `stop()` withdraws the announcement.

The service is `_cypsend._tcp.local.`. Discovery advertises IPv4 interfaces and owns one thread. Defaults are a 5-second query interval, a 30-second peer timeout and record TTL of 120 seconds. Firewalls must allow mDNS multicast; Android applications also need a `WifiManager.MulticastLock`. Discovery addresses and advertised IDs are untrusted until your transport authenticates the peer.
