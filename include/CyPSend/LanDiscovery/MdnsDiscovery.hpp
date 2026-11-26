#pragma once

/// @file MdnsDiscovery.hpp
/// CyPSend::LanDiscovery: the IPeerDiscovery of CyPSend for the local network, built on mDNS and
/// DNS-SD (RFC 6762, RFC 6763). No server, no configuration. Sockets and the mdns headers stay
/// private to the library.

#include <CyPSend/IPeerDiscovery.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cypsend {

/// DNS-SD service type the peers are announced under.
inline constexpr std::string_view kMdnsServiceType = "_cypsend._tcp.local.";

/// Tunables of a MdnsDiscovery.
struct MdnsOptions {
    /// Time between two queries for other peers.
    std::chrono::milliseconds queryInterval{std::chrono::seconds{5}};

    /// A peer that was not heard of for this long is reported lost.
    std::chrono::milliseconds peerTimeout{std::chrono::seconds{30}};

    /// Time to live, in seconds, of the records announced for the local peer.
    std::uint32_t recordTtlSeconds{120};
};

/// Announces the local peer as a "_cypsend._tcp" DNS-SD service and collects the other instances
/// of that service.
///
/// A service instance is named after the first 16 hexadecimal digits of the PeerId. Its TXT record
/// carries `id` (the whole PeerId in hexadecimal), `name` (LocalPeerInfo::displayName) and `v`
/// (the protocol version); its SRV record carries LocalPeerInfo::port.
///
/// One socket is opened per IPv4 interface that is up, so a host with several networks (Wi-Fi and
/// Ethernet, a VPN, virtual adapters) announces itself on each of them with the address of that
/// network. 0.1.0 is IPv4 only.
///
/// The discovery owns one thread. On Android the application must hold a
/// WifiManager.MulticastLock while it runs, or the system drops multicast packets.
class MdnsDiscovery final : public IPeerDiscovery {
public:
    explicit MdnsDiscovery(MdnsOptions options = {});

    /// Stops the discovery first (see stop()).
    ~MdnsDiscovery() override;

    [[nodiscard]] bool start(const LocalPeerInfo &self, DiscoveryCallbacks callbacks = {}) override;
    void stop() override;
    [[nodiscard]] bool isRunning() const override;
    [[nodiscard]] std::vector<DiscoveredPeer> peers() const override;
    void refresh() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Builds the TXT key/value strings announced for `self` ("id=...", "name=...", "v=1.0").
/// Exposed for tests and for applications that announce through another DNS-SD stack.
[[nodiscard]] std::vector<std::string> makeMdnsTxtRecords(const LocalPeerInfo &self);

/// The DNS-SD instance label of a peer: the first 16 hexadecimal digits of its id.
[[nodiscard]] std::string makeMdnsInstanceLabel(const cytransport::PeerId &peerId);

} // namespace cypsend
