// cypsend_demo: sends files and folders from one peer to another inside this process.
//
//     cypsend_demo <file-or-folder>... <destination-directory> [--limit <MiB/s>] [--streams <n>]
//
// The two peers, "alice" and "bob", are connected through CyTransport::Loopback, the in-memory
// backend of CyTransport. Everything else is what a real application does: one TransferManager per
// peer, an IncomingOfferHandler that accepts the offer, a progress display fed by polling.
// Replacing the loopback with a network backend changes the first lines of main() and nothing else.
//
// Run it twice with the same arguments: the second run finds the files already there and sends
// nothing. Interrupt a large transfer (Ctrl+C) and run it again: it resumes from the blocks that
// were written.

#include <CyPSend/CyPSend.hpp>

#include <CyTransport/Loopback/LoopbackBackend.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace cypsend;
namespace ct = cytransport;
namespace fs = std::filesystem;

namespace {

struct Arguments {
    std::vector<fs::path> sources;
    fs::path destination;
    double limitMiBps{0.0};
    std::uint32_t streams{4};
};

[[nodiscard]] bool parse(int argc, char **argv, Arguments &out) {
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--limit" && i + 1 < argc) {
            out.limitMiBps = std::atof(argv[++i]);
        } else if (argument == "--streams" && i + 1 < argc) {
            out.streams = static_cast<std::uint32_t>(std::atoi(argv[++i]));
        } else if (argument.rfind("--", 0) == 0) {
            return false;
        } else {
            positional.push_back(argument);
        }
    }
    if (positional.size() < 2) {
        return false;
    }
    out.destination = fs::path(positional.back());
    positional.pop_back();
    for (const std::string &source : positional) {
        out.sources.emplace_back(source);
    }
    return true;
}

[[nodiscard]] std::string humanSize(std::uint64_t bytes) {
    static const char *const kUnits[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0 && unit < 4) {
        value /= 1024.0;
        ++unit;
    }
    char text[32];
    std::snprintf(text, sizeof(text), unit == 0 ? "%.0f %s" : "%.1f %s", value, kUnits[unit]);
    return text;
}

void printProgress(const ProgressSnapshot &progress) {
    constexpr int kWidth = 30;
    const int filled = static_cast<int>(progress.fraction() * kWidth);
    std::string bar(static_cast<std::size_t>(filled), '#');
    bar.resize(kWidth, '.');
    char eta[32] = "--:--";
    if (progress.estimatedTimeRemaining) {
        const long long seconds = progress.estimatedTimeRemaining->count();
        std::snprintf(eta, sizeof(eta), "%02lld:%02lld", seconds / 60, seconds % 60);
    }
    std::printf("\r[%s] %5.1f %%  %7.1f MiB/s  ETA %s  %-12s %u stream(s)   ", bar.c_str(),
                progress.fraction() * 100.0, progress.instantSpeedMBps, eta,
                std::string(toString(progress.state)).c_str(), progress.activeStreams);
    std::fflush(stdout);
}

/// Connects alice to bob and returns the session, or nullptr.
[[nodiscard]] std::shared_ptr<ct::IPeerSession> connect(ct::ITransportBackend &from, const ct::PeerId &to) {
    auto promise = std::make_shared<std::promise<std::shared_ptr<ct::IPeerSession>>>();
    std::future<std::shared_ptr<ct::IPeerSession>> future = promise->get_future();
    ct::ConnectOptions options;
    options.peer = to;
    const ct::Status started =
        from.connect(options, [promise](ct::Result<std::shared_ptr<ct::IPeerSession>> result) {
            promise->set_value(result ? *result : nullptr);
        });
    if (!started || future.wait_for(std::chrono::seconds{10}) != std::future_status::ready) {
        return nullptr;
    }
    return future.get();
}

} // namespace

int main(int argc, char **argv) {
    Arguments arguments;
    if (!parse(argc, argv, arguments)) {
        std::fprintf(stderr, "usage: cypsend_demo <file-or-folder>... <destination-directory> "
                             "[--limit <MiB/s>] [--streams <n>]\n");
        return 2;
    }

    // --- The transport: two peers on an in-memory network ------------------------------------------
    const auto hub = ct::loopback::createLoopbackHub();
    const ct::PeerId aliceId = ct::loopback::makeLoopbackPeerId("alice");
    const ct::PeerId bobId = ct::loopback::makeLoopbackPeerId("bob");
    const auto aliceBackend = ct::loopback::createLoopbackBackend(hub, aliceId);
    const auto bobBackend = ct::loopback::createLoopbackBackend(hub, bobId);

    // --- CyPSend: one manager per peer ---------------------------------------------------------------
    TransferConfig aliceConfig = makeDefaultTransferConfig(); // BLAKE3, and zstd when it was built
    aliceConfig.localName = "alice";
    aliceConfig.maxParallelStreams = arguments.streams;
    aliceConfig.maxBandwidthBytesPerSec =
        static_cast<std::uint64_t>(arguments.limitMiBps * kBytesPerMegabyte);
    TransferConfig bobConfig = makeDefaultTransferConfig();
    bobConfig.localName = "bob";
    bobConfig.defaultDownloadDirectory = arguments.destination;

    int exitCode = 1;
    {
        TransferManager alice(aliceConfig);
        TransferManager bob(bobConfig);

        // The receiving side: show the offer, then accept it. A GUI would keep `session` and call
        // accept() or reject() when the user has clicked.
        bob.setOnIncomingOffer([](const TransferOffer &offer,
                                  const std::shared_ptr<ReceiveSession> &session) {
            std::printf("bob: \"%s\" offers \"%s\": %llu file(s), %s (sender %s)\n", offer.senderName.c_str(),
                        offer.name.c_str(), static_cast<unsigned long long>(offer.fileCount),
                        humanSize(offer.totalBytes).c_str(), offer.senderFingerprint.toShortHex().c_str());
            session->accept(); // into TransferConfig::defaultDownloadDirectory
        });
        if (!bob.attach(bobBackend) || !bobBackend->listen()) {
            std::fprintf(stderr, "cannot start the receiving side\n");
            return 1;
        }

        // The sending side.
        const std::shared_ptr<ct::IPeerSession> link = connect(*aliceBackend, bobId);
        if (!link) {
            std::fprintf(stderr, "cannot connect to bob\n");
            return 1;
        }
        SendRequest request;
        request.paths = arguments.sources;
        const std::shared_ptr<SendSession> sending = alice.send(link, std::move(request));

        std::printf("alice: hashing the sources...\n");
        while (!sending->waitUntilFinished(std::chrono::milliseconds{100})) {
            const ProgressSnapshot progress = sending->progress();
            if (progress.state != TransferState::Pending) {
                printProgress(progress);
            }
        }

        const ProgressSnapshot done = sending->progress();
        printProgress(done);
        std::printf("\n");
        if (done.state == TransferState::Completed) {
            std::printf("done: %s in %.1f s, %.1f MiB/s on average; %s already there, %s on the wire\n",
                        humanSize(done.bytesTotal).c_str(),
                        static_cast<double>(done.elapsed.count()) / 1000.0, done.averageSpeedMBps,
                        humanSize(done.bytesResumed).c_str(), humanSize(done.wireBytes).c_str());
            exitCode = 0;
        } else {
            std::printf("%s: %s (%s)\n", std::string(toString(done.state)).c_str(),
                        std::string(toString(done.error)).c_str(), sending->errorMessage().c_str());
        }

        // Managers before backends: the sessions must be over before their transport goes away.
        alice.shutdown();
        bob.shutdown();
    }
    aliceBackend->shutdown();
    bobBackend->shutdown();
    return exitCode;
}
