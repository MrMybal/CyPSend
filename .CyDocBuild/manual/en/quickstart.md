---
id: quickstart
title: Complete a first transfer
description: Copy a small folder with the supplied example, then confirm that a second attempt reuses it.
section: Get started
parent: overview
order: 20
previous: installation#build
next: transfers#receive
kind: guide
revision: 1
---

## Goal and prerequisites {#goal}

Use the supplied `cypsend_demo` to copy a small folder between two peers in one process. You will find the received file, then repeat the offer without retransmitting identical content. This is a local Loopback example; it does not connect two computers or demonstrate a network backend.

Start from a CyPSend checkout with CyTransport available as described in [Build and integrate](doc:installation#requirements). Use a new scratch directory and disposable files. Run the commands below from the CyPSend source directory.

## Prepare and build {#prepare}

```steps
{"items":[{"title":"Build the example","body":"Run `cmake --preset dev`, then `cmake --build --preset dev --target cypsend_demo`.","result":"The `cypsend_demo` executable is created under `build/dev/bin/` (under `Debug/` with Visual Studio).","troubleshooting":"If configuration cannot find CyTransport, follow [dependency setup](doc:installation#build). If no example target is available, enable `CYPSEND_BUILD_EXAMPLES` and BLAKE3, and provide CyTransport Loopback."},{"title":"Create a small source folder","body":"Use one of the preparation commands below to put a disposable text file in `build/tutorial/source`.","result":"The source folder contains `message.txt`. The destination is outside that source folder.","troubleshooting":"Do not put the receiving directory inside the folder being offered: use the separate `build/tutorial/received` directory shown below."}]}
```

```tabs
{"items":[{"label":"Windows / PowerShell","description":"Prepare a small disposable input file.","lang":"powershell","code":"New-Item -ItemType Directory -Path build/tutorial/source -Force | Out-Null\nSet-Content -Path build/tutorial/source/message.txt -Value 'Hello from CyPSend'"},{"label":"Linux / shell","description":"Prepare the same folder using a shell.","lang":"bash","code":"mkdir -p build/tutorial/source\nprintf 'Hello from CyPSend\\n' > build/tutorial/source/message.txt"}]}
```

## Send and inspect the result {#send}

```tabs
{"items":[{"label":"Windows / PowerShell","description":"Run the Visual Studio Debug executable.","lang":"powershell","code":"./build/dev/bin/Debug/cypsend_demo.exe build/tutorial/source build/tutorial/received --limit 4 --streams 2"},{"label":"Linux / shell","description":"Run the single-configuration executable.","lang":"bash","code":"./build/dev/bin/cypsend_demo build/tutorial/source build/tutorial/received --limit 4 --streams 2"}]}
```

```steps
{"items":[{"title":"Read the offer","body":"The example prints an offer from Alice and automatically accepts it as Bob. A real application should ask its user before accepting an untrusted offer.","result":"The output names the offered source and then displays transfer progress.","troubleshooting":"If the session reports an error, keep its exact code and use [the symptom checklist](doc:troubleshooting#choose)."},{"title":"Check the received file","body":"Open `build/tutorial/received/source/message.txt` and compare it with the original file.","result":"The text is identical, the example prints `done:`, and no `.cypsend.part` or `.cypsend.state` remains for this completed file.","troubleshooting":"A folder keeps its own name at the destination. Look under `received/source`, not directly under `received`."}]}
```

`--limit 4` requests a 4 MiB/s cap; `--streams 2` permits up to two data streams. A file smaller than one block may use fewer streams. Completion matters more than the displayed instantaneous speed for this small input.

## Repeat without sending identical data {#reuse}

Run the same send command again without changing either file or destination.

**Expected result:** the example reports the content as already present and zero bytes of file payload on the wire. The receiver still verifies the existing content and confirms the new attempt; a new transfer ID is normal.

If data is resent, compare the source and destination, confirm that the destination path is unchanged and keep `skipIdenticalExistingFiles` enabled. Reuse of an identical finished file is different from recovery of an interrupted partial file; [Resume and handle errors](doc:recovery#partials) explains the latter.

## Continue in your application {#next}

Follow [Send and receive](doc:transfers#receive) to replace the example's automatic acceptance with your application's decision handler. Supply your own CyTransport backend for actual network transfers; mDNS can find a peer but does not transfer the files or authenticate it.
