---
id: overview
title: CyPSend
description: Transfer files and folders over an application-owned CyTransport session.
section: CyPSend
order: 0
revision: 1
---

## What CyPSend provides {#purpose}

CyPSend 0.1.0 is a C++20 library for applications that offer files and folders to another peer. The receiver accepts or declines the offer. Accepted content travels in independently hashed blocks, with resumable partial files and progress notifications.

The public namespace is `cypsend`. The transfer engine uses `cytransport::IPeerSession` and `cytransport::IStream`; the application supplies the transport backend, authenticated peer identity and user interface. CyPSend does not establish network connections or provide a GUI. Its optional mDNS discovery module opens discovery sockets but does not transport files.

## Start integrating {#start}

1. [Build and link the library](doc:installation#build).
2. [Create a manager and handle offers](doc:transfers#receive).
3. [Send content and observe progress](doc:transfers#send).
4. [Handle interruptions and uncertain completion](doc:recovery#confirmation).

Use the [configuration guide](doc:configuration#defaults) to choose stream limits, bandwidth, compression and destination policies. The [public API reference](doc:reference#manager) explains the main interfaces.

## Development status and boundaries {#limits}

This version is in development. Public APIs and the wire protocol may change between minor versions. The supplied example uses CyTransport Loopback, an in-memory backend. An application needs a separate real network backend for LAN, WAN or relay transfers.

Each transfer session has one worker for file I/O, hashing and compression. The sender reads sources once to build the manifest and again to transmit blocks. Receiver memory is bounded per stream, while the manifest and block bitfields grow with the content inventory.

Modification times are restored. File permissions, extended attributes and symbolic links are not transferred. Discovery is IPv4 only. Read the [recovery guide](doc:recovery#partials) before exposing resume and cancellation in your application.
