---
id: transfers
title: Send and receive
description: Accept offers, send content, display progress and shut down safely.
section: Workflows
order: 30
previous: quickstart#next
next: recovery#confirmation
kind: guide
revision: 2
---

## Prepare reception {#receive}

This guide assumes that the library is linked and your transport backend is available. For a complete runnable example first, use the [local transfer tutorial](doc:quickstart#goal).

Create a manager from a configuration. `makeDefaultTransferConfig()` installs the BLAKE3 factory when its module is linked, and the Zstandard compressor when available. Core alone requires your own `hasherFactory`.

```cpp
#include <CyPSend/CyPSend.hpp>

cypsend::TransferConfig config = cypsend::makeDefaultTransferConfig();
config.localName = "Receiving device";
config.defaultDownloadDirectory = "downloads";
cypsend::TransferManager manager(config);

manager.setOnIncomingOffer([](const cypsend::TransferOffer& offer,
                             const std::shared_ptr<cypsend::ReceiveSession>& session) {
    session->accept();
});
```

Call `manager.attach(backend)` with your application's `ITransportBackend` and check its returned `cytransport::Status`. This registers `cypsend/1.0`. Configure the backend to listen using its own API. The snippet assumes automatic acceptance; an interactive application should show the offer, retain the session, then call `accept(destination)` or `reject(reason)` after the user decides. Without an offer handler, incoming offers are declined.

**Expected result:** the handler receives the offer and accepting it moves the session out of negotiation. If no offer appears, follow [the receiver checks](doc:troubleshooting#offer).

`localName` is a display label, not an authenticated identity. Treat the transport-authenticated `senderFingerprint` as the peer identity, and apply your application's trust policy before acceptance.

## Send a file or folder {#send}

Obtain a connected `std::shared_ptr<cytransport::IPeerSession>` from your backend. Then:

```cpp
auto sending = manager.send(peerSession, std::filesystem::path("photos"));
sending->setMaxBandwidthBytesPerSec(8 * 1024 * 1024);
```

A folder retains its name at the destination. For several sources, populate `SendRequest::paths` and optionally `SendRequest::name`; source base names must be distinct. `send()` always returns a session handle, including requests that fail immediately. Read its state and error rather than checking for null.

**Expected result:** after acceptance, verified blocks progress toward a final state. `Completed` on the sender means the receiver confirmed its finalized files; [a missing final confirmation](doc:recovery#confirmation) is a distinct outcome.

## Progress and controls {#progress}

Poll `session->progress()` for a consistent `ProgressSnapshot`, or install `SessionCallbacks`. The snapshot includes state, error, byte and block totals, resumed amounts, wire payload, file counts, speed and estimated remaining time. Speed fields named `MBps` use mebibytes per second.

Sender progress counts blocks handed to the transport; receiver progress counts verified blocks written to disk. Reaching 100% on the sender is not final confirmation. See [completion states](doc:recovery#confirmation).

`pause()`, `resume()`, `cancel()` and `setMaxBandwidthBytesPerSec()` work on both sides. Already queued blocks may still be processed after pausing. A zero bandwidth limit removes that requested cap; the relay policy may still impose its own limit.

## Threads and lifetime {#lifetime}

Callbacks run on the session worker: keep them short, nonblocking and nonthrowing, and marshal UI updates to the UI thread. Installing callbacks does not replay an already finished state; read `state()` after installing them. `waitUntilFinished(timeout)` waits for termination, not necessarily success, and must not run inside that session's callbacks.

Call `manager.shutdown()` from application code before shutting down its transport backends. Shutdown waits for workers and preserves resumable partial files. Do not call it from an offer or session callback. Session handles remain readable after their manager is gone.
