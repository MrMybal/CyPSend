# CyPSend 0.1.0

**IN DEVELOPMENT — source distribution.** The API and `cypsend/1.0` protocol may change between minor versions.

## Available functionality

- File and folder offers with receiver consent, block and file hashing, resumable partial files and progress notifications.
- Parallel streams, pause/resume, cancellation and adaptive bandwidth limits over a CyTransport session.
- Optional BLAKE3, Zstandard compression and IPv4 mDNS discovery modules.
- A distinct sender error, `CompletionUnconfirmed`, when all blocks were sent but the final receiver confirmation is unavailable after a connection loss. A new attempt can reconcile with already verified files.
- An English/French offline manual in `Documentation/Documentation.html`.

## Known limitations

- File transfer examples use CyTransport Loopback. A real network backend must be supplied by the integrating application.
- One worker per session performs file I/O, hashing and compression. Sources are read for the manifest and then again for transmission.
- Sender progress counts bytes handed to the transport; final success requires receiver confirmation.
- mDNS is IPv4 only. Permissions, extended attributes and symbolic links are not transferred.
- Android device deployment and macOS integration remain to be validated. No prebuilt application binary is provided.

The [manual](Documentation/Documentation.html#/en/overview) explains integration and recovery. Use the [issue tracker](https://github.com/MrMybal/CyPSend/issues) to report problems; this version does not publish a separate bug-by-bug list.
