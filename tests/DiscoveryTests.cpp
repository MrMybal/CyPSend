// Tests of CyPSend::LanDiscovery.
//
// Mdns_records_* test what does not touch the network. Mdns_live_* start two discoveries in this
// process and expect them to find each other through real multicast: they need a network interface
// that is up and a firewall that lets UDP 5353 in, so ctest runs them under the label "network".

#include "TestSupport.hpp"

#include <CyPSend/LanDiscovery/MdnsDiscovery.hpp>

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

using namespace cypsend;
using namespace std::chrono_literals;

namespace {

[[nodiscard]] cytransport::PeerId makeId(std::uint8_t seed) {
    cytransport::PeerId::Bytes bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<std::uint8_t>(seed * 17 + i * 3 + 1);
    }
    return cytransport::PeerId(bytes);
}

} // namespace

CYPS_TEST(Mdns_records_describeThePeer) {
    LocalPeerInfo self;
    self.peerId = makeId(1);
    self.displayName = "Salon — portable";
    self.port = 4433;

    const std::vector<std::string> txt = makeMdnsTxtRecords(self);
    CYPS_REQUIRE(txt.size() == 3);
    CYPS_CHECK(txt[0] == "id=" + self.peerId.toHex());
    CYPS_CHECK(txt[1] == "name=Salon — portable");
    CYPS_CHECK(txt[2] == "v=1.0");

    const std::string label = makeMdnsInstanceLabel(self.peerId);
    CYPS_CHECK(label.size() == 16 && self.peerId.toHex().rfind(label, 0) == 0);
    CYPS_CHECK(kMdnsServiceType == "_cypsend._tcp.local.");

    // A name longer than one TXT string can hold is cut, not rejected.
    self.displayName = std::string(400, 'x');
    CYPS_CHECK(makeMdnsTxtRecords(self)[1].size() <= 255);
}

CYPS_TEST(Mdns_records_endpointFormatting) {
    DiscoveredPeer peer;
    CYPS_CHECK(peer.endpoint().empty());
    peer.port = 4433;
    peer.addresses = {"192.168.1.20", "fe80::1"};
    CYPS_CHECK(peer.endpoint() == "192.168.1.20:4433");
    peer.addresses = {"2001:db8::7"};
    CYPS_CHECK(peer.endpoint() == "[2001:db8::7]:4433");
}

CYPS_TEST(Mdns_records_startValidatesItsInput) {
    MdnsDiscovery discovery;
    CYPS_CHECK(!discovery.isRunning());
    CYPS_CHECK(!discovery.start(LocalPeerInfo{})); // the null id announces nobody
    CYPS_CHECK(!discovery.isRunning());
    discovery.stop(); // stopping what never started is fine
    CYPS_CHECK(discovery.peers().empty());
}

CYPS_TEST(Mdns_live_twoPeersFindEachOther) {
    MdnsOptions options;
    options.queryInterval = 500ms;

    LocalPeerInfo alice;
    alice.peerId = makeId(10);
    alice.displayName = "alice";
    alice.port = 40001;
    LocalPeerInfo bob;
    bob.peerId = makeId(20);
    bob.displayName = "bob";
    bob.port = 40002;

    cypstest::Monitor monitor;
    std::vector<DiscoveredPeer> seenByAlice;
    std::vector<cytransport::PeerId> lostByAlice;
    DiscoveryCallbacks callbacks;
    callbacks.onPeerFound = [&](const DiscoveredPeer &peer) {
        monitor.update([&] { seenByAlice.push_back(peer); });
    };
    callbacks.onPeerLost = [&](const cytransport::PeerId &id) {
        monitor.update([&] { lostByAlice.push_back(id); });
    };

    MdnsDiscovery aliceDiscovery(options);
    MdnsDiscovery bobDiscovery(options);
    if (!aliceDiscovery.start(alice, callbacks) || !bobDiscovery.start(bob)) {
        std::printf("    SKIPPED: no usable multicast socket on this machine\n");
        return;
    }
    CYPS_CHECK(aliceDiscovery.isRunning() && bobDiscovery.isRunning());
    CYPS_CHECK(!aliceDiscovery.start(alice)); // already running

    const bool found = monitor.waitFor(
        [&] {
            for (const DiscoveredPeer &peer : seenByAlice) {
                if (peer.peerId == bob.peerId) {
                    return true;
                }
            }
            return false;
        },
        10s);
    CYPS_REQUIRE(found);

    const DiscoveredPeer bobSeen = monitor.read([&] {
        for (const DiscoveredPeer &peer : seenByAlice) {
            if (peer.peerId == bob.peerId) {
                return peer;
            }
        }
        return DiscoveredPeer{};
    });
    CYPS_CHECK(bobSeen.displayName == "bob" && bobSeen.port == 40002);
    CYPS_CHECK(!bobSeen.addresses.empty() && !bobSeen.endpoint().empty());
    std::printf("    alice found bob at %s\n", bobSeen.endpoint().c_str());

    // Each side lists the other and never itself.
    const std::vector<DiscoveredPeer> alicePeers = aliceDiscovery.peers();
    bool listsBob = false;
    for (const DiscoveredPeer &peer : alicePeers) {
        CYPS_CHECK(!(peer.peerId == alice.peerId));
        listsBob = listsBob || peer.peerId == bob.peerId;
    }
    CYPS_CHECK(listsBob);

    // Bob leaves: his goodbye removes him at once, well before the timeout.
    bobDiscovery.stop();
    CYPS_CHECK(!bobDiscovery.isRunning());
    const bool lost = monitor.waitFor(
        [&] {
            for (const cytransport::PeerId &id : lostByAlice) {
                if (id == bob.peerId) {
                    return true;
                }
            }
            return false;
        },
        10s);
    CYPS_CHECK(lost);
    aliceDiscovery.stop();
}
