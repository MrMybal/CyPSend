---
id: recovery
title: Resume and handle errors
description: Interpret final states, recover partial files and reconcile a missing confirmation.
section: Workflows
parent: transfers
order: 40
previous: transfers#progress
next: troubleshooting#choose
kind: guide
revision: 2
---

## Final confirmation {#confirmation}

The receiver verifies blocks before writing them, performs the optional final file verification, then moves finished files into place. Once every file is finalized it sends `Complete` and publishes `Completed`. The sender publishes `Completed` only after receiving that message.

| Result | Meaning for the application |
| --- | --- |
| `Completed` on a receiver | All destination files have been finalized. |
| `Completed` on a sender | The receiver confirmed finalization. |
| `Failed / CompletionUnconfirmed` on a sender | Every block was handed to the transport, then the connection or a stream was lost before confirmation. The receiver may already be complete, or may still have missing data. |
| `Failed / Disconnected` | Connectivity was lost before the sender reached the confirmation phase, or reception was interrupted. |
| `Cancelled / Rejected` | The receiver declined the offer. |
| `Cancelled / CancelledByPeer` | The other application cancelled the transfer. |

Never convert `CompletionUnconfirmed` into success based on the byte counter alone. Offer a new attempt with the same source content and destination. With `skipIdenticalExistingFiles` enabled, identical finished files are verified and reused; only missing blocks need transmission. An already complete destination can therefore confirm the retry with zero file payload sent. A retry has a new transfer ID.

## Partial files and cancellation {#partials}

An unfinished file uses `.cypsend.part` and `.cypsend.state` beside its intended destination. The state records which verified blocks are present and identifies the exact file content. Keep both files if the user wants to resume. `verifyPartialDataOnResume` rechecks claimed blocks; leave it enabled when recovering after crashes or storage changes.

Failures preserve partial files. Local or remote cancellation removes them by default; enable `keepPartialFilesOnCancel` to retain them. Source changes invalidate reuse when hashes no longer match. With `skipIdenticalExistingFiles`, already finalized identical files also count as received.

`ConflictPolicy::Rename` preserves a different existing file and chooses a free name. `Overwrite` replaces it. Decide which behavior the user expects before accepting an offer.

## Report useful errors {#errors}

Read `error()` and `errorMessage()` once the session is final. `NoHasher` is a configuration issue; `SourceNotFound` and `SourceChanged` concern sender inputs. `IoError` and `InsufficientSpace` concern storage. `IntegrityError` means repeated block verification or final file verification failed. `ProtocolError` indicates malformed peer messages; `RemoteError` contains the peer's failure detail.

`offerTimeout` limits how long an unanswered offer waits; zero waits indefinitely. `ShuttingDown` indicates manager shutdown. Cancellation, rejection, integrity failures and remote errors retain their own meaning even when the sender has already transmitted all bytes.

For a symptom-led sequence of checks and a recognizable recovery result, use [Diagnose a transfer problem](doc:troubleshooting#choose).

## Trust and destination safety {#safety}

The receiver rejects absolute paths, traversal components and manifest layouts escaping the destination. Keep destination directories under application control and do not treat discovery records or display names as authenticated credentials. Authentication and encryption are responsibilities of the chosen transport backend.
