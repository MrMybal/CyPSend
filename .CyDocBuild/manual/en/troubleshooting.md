---
id: troubleshooting
title: Diagnose a transfer problem
description: Start from a symptom, check its cause and recognize a successful recovery.
section: Workflows
parent: transfers
order: 50
previous: recovery#errors
next: configuration#defaults
kind: guide
revision: 1
---

## Choose the symptom {#choose}

Read the final `state()`, `error()` and `errorMessage()` from the affected session. `waitUntilFinished()` means that the attempt stopped, not that it succeeded. Start with the matching symptom below.

| Symptom | Start here |
| --- | --- |
| Configuration or package discovery fails | [Find the dependency](doc:troubleshooting#build). |
| No incoming offer is shown | [Check the receiver](doc:troubleshooting#offer). |
| Sender and receiver disagree on completion | [Reconcile confirmation](doc:troubleshooting#confirmation). |
| A retry sends the whole file again | [Check the resumable content](doc:troubleshooting#resume). |
| A peer is missing from discovery | [Check mDNS separately](doc:troubleshooting#discovery). |
| The manual is blank or a help link fails | [Check the exported folder and route](doc:troubleshooting#manual). |

## CMake cannot find CyTransport or CyPSend {#build}

Check whether you are building the library or consuming an installed package. For a source build, put CyTransport next to CyPSend or set `CYPSEND_CYTRANSPORT_SOURCE_DIR` to its actual checkout. For an installed package, set `CMAKE_PREFIX_PATH` to the installation prefix, not to an `include` directory. Build and install the same configuration that your consuming project links.

**Success:** CMake finds `CyPSend::Core` or the umbrella target and the consumer links. Continue with [installation](doc:installation#consume) if a dependency component is still unavailable.

## No offer reaches the receiver {#offer}

```steps
{"items":[{"title":"Check the transport session","body":"Confirm that your backend has established an authenticated `IPeerSession` to the intended peer. The supplied demo connects only within its own process.","result":"The session is connected to the expected transport peer ID.","troubleshooting":"A discovered address alone is insufficient. Establish the session using your backend before calling `send()`."},{"title":"Register reception and answer offers","body":"Check the `Status` returned by `manager.attach(backend)` and install `setOnIncomingOffer`. Call `accept()` or `reject()` when the application decides.","result":"The decision handler receives an offer and the session leaves negotiation after acceptance.","troubleshooting":"`AlreadyExists` can mean another manager owns that protocol handler. No offer handler means automatic rejection; `offerTimeout` may end an unanswered offer."},{"title":"Check integrity configuration","body":"Use `makeDefaultTransferConfig()` with the BLAKE3 target linked, or provide a valid `hasherFactory` on both peers.","result":"The session no longer fails with `NoHasher` or `HashAlgorithmMismatch`.","troubleshooting":"Linking Core alone does not install a hasher. Both sides must agree on the algorithm name."}]}
```

## Receiver completed, sender did not {#confirmation}

`Failed / CompletionUnconfirmed` means that the sender handed off every block but did not receive final confirmation before connectivity was lost. The destination may already be complete. Do not delete it or declare success from the sender's 100% progress.

Reconnect and offer the same content to the same destination. Leave `skipIdenticalExistingFiles` enabled. **Success:** the new attempt reaches `Completed`; identical verified files are reused. If content was missing, only the missing blocks need sending. See [the precise completion rules](doc:recovery#confirmation).

## A retry retransmits content or leaves partial files {#resume}

Confirm that source contents and destination are unchanged. Keep the matching `.cypsend.part` and `.cypsend.state` together. A changed source, a missing state file or failed verification prevents reuse. Cancellation removes partial data by default; an ordinary failure preserves it.

`ConflictPolicy::Rename` can create a different final path when a distinct destination file already exists. Use `receivedFiles()` to find the actual paths. **Success:** resumed byte counts reflect the verified reusable content and completed files no longer have temporary names.

For `IoError`, check destination permissions and available storage. For `IntegrityError`, retain the exact message and check whether source or destination files changed while the transfer was running. Do not disable verification just to hide the error.

## mDNS finds no peer {#discovery}

Check the Boolean return from `start()`, a non-null peer ID and the advertised listening port. Both peers must be on a network that carries IPv4 mDNS multicast, with suitable firewall rules. Android additionally needs the application's multicast lock. Discovery does not create a network file-transfer backend.

**Success:** `onPeerFound` or `peers()` contains the expected advertised ID and endpoint. Authenticate that ID through your transport before accepting content. See [discovery settings](doc:configuration#discovery).

## A local manual or help link fails {#manual}

Open the extracted `Documentation/Documentation.html` with its entire `DocData/` folder beside it. Copying the entry HTML alone is insufficient. Use the language selector and page tree to find the topic; Ctrl+K opens search, and clearing filters broadens results.

An existing route such as `Documentation.html#/en/recovery/confirmation` should open the same section after an update. **Success:** the topic opens, its selected language is complete and the section is reachable. Report a failing application help link with its exact route; CyPSend itself has no GUI or F1 binding.

## Prepare a useful problem report {#report}

Record the library version, direction, final state/error/message, chosen backend and whether the problem occurs with the local demo. For resume issues, note whether the source or destination changed. Review paths and screenshots before sharing them; file contents, credentials and personal filenames are not needed to explain an error code.
