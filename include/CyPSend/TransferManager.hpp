#pragma once

/// @file TransferManager.hpp
/// The entry point of CyPSend: sends files and folders over a CyTransport session and accepts the
/// transfers that remote peers offer.

#include <CyPSend/TransferConfig.hpp>
#include <CyPSend/TransferSession.hpp>
#include <CyPSend/Types.hpp>

#include <CyTransport/IPeerSession.hpp>
#include <CyTransport/ITransportBackend.hpp>
#include <CyTransport/Result.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cypsend {

/// What to send.
struct SendRequest {
    /// Files and folders. A folder is sent with everything below it and keeps its name on the
    /// other side. Two sources must not share the same file name.
    std::vector<std::filesystem::path> paths;

    /// Display name of the transfer. Empty selects the name of the single source, or "N items".
    std::string name;
};

/// Decides on an incoming offer.
///
/// Runs on the worker thread of `session`. It answers with session->accept() or session->reject(),
/// either before returning or later from any thread: an application may keep the session and wait
/// for the user. It must not block and must not throw.
using IncomingOfferHandler =
    std::function<void(const TransferOffer &offer, const std::shared_ptr<ReceiveSession> &session)>;

/// Runs the transfers of an application.
///
/// A manager needs nothing but a TransferConfig to send: send() takes any cytransport::IPeerSession.
/// To receive, attach() it to the backend the sessions come from.
///
/// Each session runs on its own worker thread, which does the file I/O, the hashing and the
/// compression; the callbacks of the transport only hand bytes over, so they never block.
///
/// Thread-safety: every method may be called concurrently from any thread.
class TransferManager {
public:
    explicit TransferManager(TransferConfig config);

    /// Shuts the manager down first (see shutdown()).
    ~TransferManager();

    TransferManager(const TransferManager &) = delete;
    TransferManager &operator=(const TransferManager &) = delete;

    [[nodiscard]] const TransferConfig &config() const noexcept;

    // --- Receiving -------------------------------------------------------------------------------

    /// Registers the handler of the protocol "cypsend/1.0" on `backend`: from now on the offers of
    /// its peers reach the IncomingOfferHandler. A manager may be attached to several backends.
    ///
    /// @return what ITransportBackend::registerProtocolHandler returned, for example AlreadyExists
    ///         when another manager is already attached to that backend; InvalidArgument for a null
    ///         backend; ShuttingDown after shutdown().
    cytransport::Status attach(const std::shared_ptr<cytransport::ITransportBackend> &backend);

    /// Removes the handler from `backend`. Transfers in progress are unaffected.
    void detach(const std::shared_ptr<cytransport::ITransportBackend> &backend);

    /// Installs or replaces the handler that decides on incoming offers. While none is installed,
    /// every offer is declined.
    void setOnIncomingOffer(IncomingOfferHandler handler);

    // --- Sending ---------------------------------------------------------------------------------

    /// Offers `request` to the peer of `session` and, once it is accepted, sends it.
    ///
    /// Never returns nullptr and never fails synchronously: a request that cannot even start (null
    /// session, no source, no hasher) yields a session that is already Failed.
    [[nodiscard]] std::shared_ptr<SendSession> send(const std::shared_ptr<cytransport::IPeerSession> &session,
                                                    SendRequest request);

    /// Convenience overload for one file or folder.
    [[nodiscard]] std::shared_ptr<SendSession> send(const std::shared_ptr<cytransport::IPeerSession> &session,
                                                    const std::filesystem::path &path);

    // --- Sessions --------------------------------------------------------------------------------

    /// The sessions that are not finished yet, in creation order.
    [[nodiscard]] std::vector<std::shared_ptr<TransferSession>> activeSessions() const;

    // --- Teardown --------------------------------------------------------------------------------

    /// Detaches from every backend, stops every session with the error ShuttingDown (their partial
    /// files are kept, so they can be resumed) and waits for the worker threads to end. Idempotent.
    ///
    /// Must not be called from a session callback or from the IncomingOfferHandler: it would wait
    /// for the thread it runs on. Call it before shutting the transport backend down.
    void shutdown();

private:
    class Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace cypsend
