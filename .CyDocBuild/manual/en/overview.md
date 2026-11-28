---
id: overview
title: CyPSend
description: Transfer files and folders over an application-owned CyTransport session.
section: Get started
order: 0
previous: ""
next: installation#build
kind: guide
revision: 2
---

## What CyPSend provides {#purpose}

CyPSend 0.1.0 is a C++20 library for applications that offer files and folders to another peer. The receiver accepts or declines the offer. Accepted content travels in independently hashed blocks, with resumable partial files and progress notifications.

The public namespace is `cypsend`. The transfer engine uses `cytransport::IPeerSession` and `cytransport::IStream`; the application supplies the transport backend, authenticated peer identity and user interface. CyPSend does not establish network connections or provide a GUI. Its optional mDNS discovery module opens discovery sockets but does not transport files.

## Start integrating {#start}

Choose the path that matches your goal:

- **Try a complete local transfer:** [build the library](doc:installation#build), then follow the [first-transfer tutorial](doc:quickstart#goal).
- **Integrate it into an application:** [handle incoming offers](doc:transfers#receive), then [send and observe progress](doc:transfers#send).
- **Recover or diagnose a problem:** read [completion and resume rules](doc:recovery#confirmation), or start from [your symptom](doc:troubleshooting#choose).
- **Look up a setting or interface:** use [configuration](doc:configuration#defaults) or the [public API](doc:reference#manager).

Use the [configuration guide](doc:configuration#defaults) to choose stream limits, bandwidth, compression and destination policies. The [public API reference](doc:reference#manager) explains the main interfaces.

## Understand the layers {#layers}

CyPSend decides when files are verified and complete. CyTransport reports stream and connection events; a backend implements the actual networking. A final confirmation can be lost even after the receiver has finalized its files.

```diagram
{"type":"flow","title":"From application to network","description":"The application asks CyPSend to transfer files. CyPSend uses the CyTransport stream contract. A separate backend implements that contract over the selected network. File completion and resume decisions remain in CyPSend.","nodes":[{"id":"application","label":"Application: consent and interface","x":20,"y":10,"width":300},{"id":"cypsend","label":"CyPSend: files, integrity and resume","x":20,"y":140,"width":300},{"id":"cytransport","label":"CyTransport: sessions and streams","x":20,"y":270,"width":300},{"id":"backend","label":"Backend: network and authentication","x":20,"y":400,"width":300}],"edges":[{"from":"application","to":"cypsend","label":"Offers content"},{"from":"cypsend","to":"cytransport","label":"Uses IStream"},{"from":"cytransport","to":"backend","label":"Implemented by"}]}
```

The optional mDNS module supplies discovery hints, independently of the file-transfer backend. It does not establish the transport session or prove the advertised peer's identity.

## Development status and boundaries {#limits}

This version is in development. Public APIs and the wire protocol may change between minor versions. The supplied example uses CyTransport Loopback, an in-memory backend. An application needs a separate real network backend for LAN, WAN or relay transfers.

Each transfer session has one worker for file I/O, hashing and compression. The sender reads sources once to build the manifest and again to transmit blocks. Receiver memory is bounded per stream, while the manifest and block bitfields grow with the content inventory.

Modification times are restored. File permissions, extended attributes and symbolic links are not transferred. Discovery is IPv4 only. Read the [recovery guide](doc:recovery#partials) before exposing resume and cancellation in your application.
