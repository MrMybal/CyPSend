#pragma once

/// @file IPeerDiscovery.hpp
/// Finding peers without a server. Core only declares the interface; CyPSend::LanDiscovery
/// implements it with mDNS / DNS-SD for the local network.
///
/// Discovery tells an application *where* a peer is. It proves nothing about *who* it is: the
/// identity is checked by the transport backend when the session is established, against the PeerId
/// passed in cytransport::ConnectOptions.

#include <CyTransport/Types.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace cypsend {

/// What the local endpoint announces about itself.
struct LocalPeerInfo {
    /// Identity of the local transport backend (ITransportBackend::localPeerId()).
    cytransport::PeerId peerId;

    /// Name shown to the users of the other devices, for example the host name. UTF-8.
    std::string displayName;

    /// Port the local transport backend listens on.
    std::uint16_t port{0};
};

/// A peer seen on the network.
struct DiscoveredPeer {
    /// Identity the peer announces. Unverified until a transport session is established with it.
    cytransport::PeerId peerId;

    std::string displayName;

    /// Host name of the peer, when the discovery mechanism has one (mDNS: "host.local.").
    std::string hostName;

    /// Addresses in textual form, IPv4 first. IPv6 addresses are not bracketed.
    std::vector<std::string> addresses;

    std::uint16_t port{0};

    /// When the peer was last heard of.
    std::chrono::steady_clock::time_point lastSeen{};

    /// "address:port" (or "[v6]:port") of the first address, ready for
    /// cytransport::ConnectOptions::address. Empty when no address is known yet.
    [[nodiscard]] std::string endpoint() const {
        if (addresses.empty()) {
            return {};
        }
        const std::string &address = addresses.front();
        const bool isV6 = address.find(':') != std::string::npos;
        return (isV6 ? "[" + address + "]" : address) + ":" + std::to_string(port);
    }
};

/// Event handlers of a discovery. Both run on a thread owned by the discovery, never re-entrantly
/// from start() or stop(). They must not block and must not throw.
struct DiscoveryCallbacks {
    /// A peer appeared, or what is known about it changed (new address, new name).
    std::function<void(const DiscoveredPeer &peer)> onPeerFound;

    /// A peer said goodbye or was not heard of for too long.
    std::function<void(const cytransport::PeerId &peerId)> onPeerLost;
};

/// Announces the local peer and collects the peers that announce themselves.
///
/// Thread-safety: every method may be called from any thread.
class IPeerDiscovery {
public:
    virtual ~IPeerDiscovery() = default;

    IPeerDiscovery(const IPeerDiscovery &) = delete;
    IPeerDiscovery &operator=(const IPeerDiscovery &) = delete;

    /// Starts announcing `self` and browsing for other peers.
    /// @return false when the discovery could not start (no usable network interface, sockets
    ///         refused, `self.peerId` null) or is already running.
    [[nodiscard]] virtual bool start(const LocalPeerInfo &self, DiscoveryCallbacks callbacks = {}) = 0;

    /// Withdraws the announcement and stops browsing. Returns once no callback runs any more,
    /// unless it is called from inside a callback. Idempotent.
    virtual void stop() = 0;

    [[nodiscard]] virtual bool isRunning() const = 0;

    /// The peers currently known, the local one excluded.
    [[nodiscard]] virtual std::vector<DiscoveredPeer> peers() const = 0;

    /// Asks the network again right now instead of waiting for the next periodic query.
    virtual void refresh() = 0;

protected:
    IPeerDiscovery() = default;
};

} // namespace cypsend
