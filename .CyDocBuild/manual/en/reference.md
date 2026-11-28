---
id: reference
title: Public API and protocol
description: Find the public entry points, extension contracts and transfer message sequence.
section: Reference
order: 70
previous: configuration#defaults
next: licenses#license
kind: api
revision: 2
---

## Transfer manager {#manager}

Include `<CyPSend/TransferManager.hpp>` or the umbrella `<CyPSend/CyPSend.hpp>`. All CyPSend declarations use `cypsend`; transport declarations use `cytransport`.

| Operation | Parameters and result |
| --- | --- |
| `TransferManager(config)` | Copies the configuration; owns workers for its sessions. |
| `attach(backend)` | Registers the transfer protocol and returns `cytransport::Status`. |
| `detach(backend)` | Stops accepting offers from that backend; running transfers continue. |
| `setOnIncomingOffer(handler)` | Replaces the incoming offer decision handler. |
| `send(session, path)` | Offers one file or folder; returns `shared_ptr<SendSession>`. |
| `send(session, SendRequest)` | Offers a list of paths with an optional display name. |
| `activeSessions()` | Returns non-final session handles in creation order. |
| `config()` | Returns the manager's configuration by const reference. |
| `shutdown()` | Detaches backends, stops workers and waits for them. |

## Session handles {#sessions}

`<CyPSend/TransferSession.hpp>` declares `TransferSession`, `SendSession`, `ReceiveSession` and `SessionCallbacks`. Common accessors are `id()`, `direction()`, `remotePeerId()`, `offer()`, `manifest()`, `state()`, `error()`, `errorMessage()` and `progress()`. The manifest may be null before negotiation has supplied it.

Use `setCallbacks(callbacks)`, `pause()`, `resume()`, `cancel()`, `setMaxBandwidthBytesPerSec(bytesPerSecond)` and `maxBandwidthBytesPerSec()` for controls. `waitUntilFinished(timeout)` returns true when the session has reached a final state. `SendSession::sources()` returns the requested source paths. A receive session adds `accept(destination = {})`, `reject(reason = {})`, `destinationDirectory()` and `receivedFiles()`.

`<CyPSend/Types.hpp>` provides `TransferOffer`, `ProgressSnapshot`, `TransferId`, `Hash256`, `TransferDirection`, `TransferState` and `TransferError`. `isFinished(state)` identifies `Completed`, `Cancelled` and `Failed`; `toString(state)` and `toString(error)` provide stable diagnostic labels. See [final-state semantics](doc:recovery#confirmation).

## Integrity, inventory and extensions {#extensions}

`<CyPSend/Manifest.hpp>` describes `Manifest`, `ManifestEntry` and `BlockLocation`. `chooseBlockSize(fileSize)` selects 64 KiB below 8 MiB, 512 KiB below 256 MiB, 1 MiB below 2 GiB and 2 MiB thereafter. `blockCountFor(fileSize, blockSize)` rounds up; empty files have no blocks. `locateBlock(manifest, blockIndex)` requires a valid global block index. Paths are relative UTF-8 with `/` separators.

`<CyPSend/IHasher.hpp>` defines `algorithm()`, `reset()`, `update(bytes)` and `finalize()`. The factory must support concurrent calls; each hasher instance is used by one worker at a time. `hashBytes(hasher, bytes)` resets and hashes a complete buffer. Peers must use the same algorithm name.

`<CyPSend/ICompressor.hpp>` defines `name()`, `compress(input, output, effort)` and `decompress(input, rawSize, output)`. A compressor is shared between sessions and must support concurrent calls. A false compression result requests raw transmission; decompression must reject malformed input and return exactly `rawSize` bytes without exceeding it.

`<CyPSend/Bitfield.hpp>` exposes the block-presence bitmap. `<CyPSend/TokenBucket.hpp>` provides byte-rate accounting through `setRate`, `available`, `take`, `refund` and `timeUntilAvailable`; pass monotonic timestamps and use a bucket from one thread. `<CyPSend/TransferConfig.hpp>` exposes `computeLinkPolicy(metrics, config, sessionLimit)` and the configuration types.

Optional headers are `<CyPSend/Blake3/Blake3Hasher.hpp>`, `<CyPSend/Zstd/ZstdCompressor.hpp>` and `<CyPSend/LanDiscovery/MdnsDiscovery.hpp>`. Discovery implements `<CyPSend/IPeerDiscovery.hpp>` with `start`, `stop`, `isRunning`, `peers` and `refresh`.

## Wire sequence {#protocol}

Protocol ID `cypsend/1.0` uses one control stream and multiple background data streams. Each stream starts with `Hello` carrying its role and transfer ID. Frames contain a type byte, a 32-bit little-endian payload length and the payload.

1. The sender sends `Hello` and `Offer`.
2. The receiver returns `OfferReply` with consent and the negotiated compressor.
3. The sender transmits `ManifestPart` frames; the receiver verifies the offered manifest hash.
4. The receiver returns `ResumeBitfield` identifying verified content it already holds.
5. Data streams carry `Hello` and `Block`; `BlockNack` requests a failed block again.
6. The receiver sends `Complete` once files are finalized.

```diagram
{"type":"sequence","title":"Successful transfer: offer to final confirmation","description":"This path shows an accepted offer; declining ends negotiation before any content is sent. Consent precedes the manifest and data blocks. The receiver sends Complete only after finalizing all files. The sender needs that message before reporting success; a broken connection can prevent its delivery.","actors":[{"id":"sender","label":"Sender / CyPSend"},{"id":"receiver","label":"Receiver / CyPSend"}],"messages":[{"from":"sender","to":"receiver","label":"Hello + Offer"},{"from":"receiver","to":"sender","label":"OfferReply: accept","reply":true},{"from":"sender","to":"receiver","label":"ManifestPart"},{"from":"receiver","to":"sender","label":"ResumeBitfield","reply":true},{"from":"sender","to":"receiver","label":"Block: missing content"},{"from":"receiver","to":"sender","label":"Complete: files finalized","reply":true}]}
```

`Pause`, `Resume`, `RateLimit` and `Abort` travel on the control stream. A major protocol mismatch is refused. `CompletionUnconfirmed` is a local result; the existing disconnection code remains on the wire. Transport reliability cannot guarantee that a final confirmation arrives after a connection failure.
