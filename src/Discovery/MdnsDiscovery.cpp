#include <CyPSend/LanDiscovery/MdnsDiscovery.hpp>

#include <CyPSend/Types.hpp>

#include "Core/WorkerThread.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

#if defined(_WIN32)
#    if !defined(WIN32_LEAN_AND_MEAN)
#        define WIN32_LEAN_AND_MEAN
#    endif
#    if !defined(NOMINMAX)
#        define NOMINMAX
#    endif
#    include <winsock2.h>
#    include <ws2tcpip.h>
#    include <iphlpapi.h>
#else
#    include <arpa/inet.h>
#    include <net/if.h>
#    include <netinet/in.h>
#    include <poll.h>
#    include <sys/socket.h>
#    include <unistd.h>
// getifaddrs() reached the Android C library with API level 24.
#    if !defined(__ANDROID__) || (defined(__ANDROID_API__) && __ANDROID_API__ >= 24)
#        include <ifaddrs.h>
#        define CYPSEND_HAVE_IFADDRS 1
#    endif
#endif

// mdns.h is a C header written for C compilers: keep its warnings out of this build.
#if defined(_MSC_VER)
#    pragma warning(push, 0)
#endif
#include <mdns.h>
#if defined(_MSC_VER)
#    pragma warning(pop)
#endif

namespace cypsend {

namespace {

constexpr std::string_view kDnsSdServices = "_services._dns-sd._udp.local.";
constexpr std::size_t kMaxAddressesPerPeer = 8;
constexpr int kPollIntervalMs = 200;

[[nodiscard]] std::string toLower(std::string_view text) {
    std::string out(text);
    for (char &c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

[[nodiscard]] bool endsWith(std::string_view text, std::string_view suffix) noexcept {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

[[nodiscard]] mdns_string_t view(const std::string &text) noexcept {
    return mdns_string_t{text.data(), text.size()};
}

[[nodiscard]] std::string addressText(const in_addr &address) {
    char text[INET_ADDRSTRLEN] = {};
    return inet_ntop(AF_INET, &address, text, sizeof(text)) != nullptr ? std::string(text) : std::string();
}

/// IPv4 addresses of the interfaces that are up and can carry multicast, loopback excluded.
[[nodiscard]] std::vector<in_addr> localIpv4Addresses() {
    std::vector<in_addr> addresses;
#if defined(_WIN32)
    ULONG size = 16 * 1024;
    std::vector<std::uint8_t> buffer;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 4 && result == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.resize(size);
        result = ::GetAdaptersAddresses(
            AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
            reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()), &size);
    }
    if (result != NO_ERROR) {
        return addresses;
    }
    for (const IP_ADAPTER_ADDRESSES *adapter = reinterpret_cast<const IP_ADAPTER_ADDRESSES *>(buffer.data());
         adapter != nullptr; adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK ||
            adapter->TunnelType == TUNNEL_TYPE_TEREDO) {
            continue;
        }
        for (const IP_ADAPTER_UNICAST_ADDRESS *unicast = adapter->FirstUnicastAddress; unicast != nullptr;
             unicast = unicast->Next) {
            if (unicast->Address.lpSockaddr == nullptr || unicast->Address.lpSockaddr->sa_family != AF_INET) {
                continue;
            }
            const auto *address = reinterpret_cast<const sockaddr_in *>(unicast->Address.lpSockaddr);
            if (address->sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
                addresses.push_back(address->sin_addr);
            }
        }
    }
#elif defined(CYPSEND_HAVE_IFADDRS)
    ifaddrs *list = nullptr;
    if (::getifaddrs(&list) != 0) {
        return addresses;
    }
    for (const ifaddrs *item = list; item != nullptr; item = item->ifa_next) {
        if (item->ifa_addr == nullptr || item->ifa_addr->sa_family != AF_INET) {
            continue;
        }
        if ((item->ifa_flags & IFF_UP) == 0 || (item->ifa_flags & IFF_LOOPBACK) != 0 ||
            (item->ifa_flags & IFF_MULTICAST) == 0) {
            continue;
        }
        addresses.push_back(reinterpret_cast<const sockaddr_in *>(item->ifa_addr)->sin_addr);
    }
    ::freeifaddrs(list);
#endif
    return addresses;
}

} // namespace

std::string makeMdnsInstanceLabel(const cytransport::PeerId &peerId) {
    return peerId.toHex().substr(0, 16);
}

std::vector<std::string> makeMdnsTxtRecords(const LocalPeerInfo &self) {
    // One DNS-SD TXT string holds at most 255 bytes, "name=" included.
    std::string name = self.displayName.substr(0, 200);
    return {"id=" + self.peerId.toHex(), "name=" + name,
            "v=" + std::to_string(kProtocolVersionMajor) + "." + std::to_string(kProtocolVersionMinor)};
}

// ---------------------------------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------------------------------

struct MdnsDiscovery::Impl {
    struct Socket {
        int fd{-1};
        in_addr address{};
        bool hasAddress{false};
    };

    struct PeerEntry {
        DiscoveredPeer peer;
        std::string instance;
    };

    /// What one packet says about one service instance.
    struct PacketService {
        std::string host;
        std::uint16_t port{0};
        bool hasSrv{false};
        bool hasTxt{false};
        bool goodbye{false};
        std::map<std::string, std::string> txt;
    };

    /// The resource records announced for the local peer on one socket.
    struct Records {
        mdns_record_t ptr{};
        mdns_record_t srv{};
        mdns_record_t a{};
        mdns_record_t txt[3]{};
        mdns_record_t additional[5]{};
        std::size_t additionalCount{0};
    };

    explicit Impl(MdnsOptions configured) : options(configured) {}

    ~Impl() {
#if defined(_WIN32)
        if (winsockStarted) {
            ::WSACleanup();
        }
#endif
    }

    [[nodiscard]] bool openSockets();
    void closeSockets();
    void run(detail::StopToken stop);
    void announce(bool goodbye);
    void query();
    void receive(Socket &socket);
    void processPacket();
    void expirePeers();
    [[nodiscard]] Records makeRecords(const Socket &socket);
    void answerQuestion(int sock, const sockaddr *from, std::size_t addressLength, std::uint16_t queryId,
                        std::uint16_t recordType, std::uint16_t recordClass, std::string_view name);
    void onRecord(int sock, const sockaddr *from, std::size_t addressLength, mdns_entry_type_t entry,
                  std::uint16_t queryId, std::uint16_t recordType, std::uint16_t recordClass,
                  std::uint32_t ttl, const void *data, std::size_t size, std::size_t nameOffset,
                  std::size_t recordOffset, std::size_t recordLength);

    static int recordCallback(int sock, const sockaddr *from, size_t addressLength, mdns_entry_type_t entry,
                              uint16_t queryId, uint16_t recordType, uint16_t recordClass, uint32_t ttl,
                              const void *data, size_t size, size_t nameOffset, size_t /*nameLength*/,
                              size_t recordOffset, size_t recordLength, void *userData) {
        static_cast<Impl *>(userData)->onRecord(sock, from, addressLength, entry, queryId, recordType,
                                                recordClass, ttl, data, size, nameOffset, recordOffset,
                                                recordLength);
        return 0;
    }

    const MdnsOptions options;

    // Guards peers, self and callbacks.
    mutable std::mutex mutex;
    std::map<cytransport::PeerId, PeerEntry> peers;
    LocalPeerInfo self;
    DiscoveryCallbacks callbacks;

    std::mutex lifecycleMutex; // serializes start() and stop()
    std::atomic<bool> running{false};
    std::atomic<bool> refreshRequested{false};
    detail::WorkerThread thread;
#if defined(_WIN32)
    bool winsockStarted{false};
#endif

    // Everything below belongs to the discovery thread once it runs.
    std::vector<Socket> sockets;
    std::string serviceType;
    std::string instanceName;
    std::string hostName;
    std::string txtId;
    std::string txtName;
    std::string txtVersion;

    // mdns.h wants 32-bit aligned buffers.
    std::vector<std::uint32_t> receiveBuffer = std::vector<std::uint32_t>(1024);
    std::vector<std::uint32_t> sendBuffer = std::vector<std::uint32_t>(1024);
    [[nodiscard]] std::size_t bufferBytes() const noexcept {
        return receiveBuffer.size() * sizeof(std::uint32_t);
    }

    // Records of the packet being parsed.
    Socket *currentSocket{nullptr};
    std::string packetSource;
    std::map<std::string, PacketService> packetServices;
    std::map<std::string, std::vector<std::string>> packetHosts;
};

bool MdnsDiscovery::Impl::openSockets() {
    for (const in_addr &address : localIpv4Addresses()) {
        sockaddr_in endpoint{};
        endpoint.sin_family = AF_INET;
        endpoint.sin_addr = address;
        endpoint.sin_port = htons(MDNS_PORT);
#if defined(__APPLE__)
        endpoint.sin_len = sizeof(endpoint);
#endif
        const int fd = mdns_socket_open_ipv4(&endpoint);
        if (fd >= 0) {
            sockets.push_back(Socket{fd, address, true});
        }
    }
    if (sockets.empty()) {
        // No interface could be listed (or joined): one socket on the default interface. Without
        // an address of its own no A record is announced; peers use the source of the packets.
        sockaddr_in endpoint{};
        endpoint.sin_family = AF_INET;
        endpoint.sin_addr.s_addr = htonl(INADDR_ANY);
        endpoint.sin_port = htons(MDNS_PORT);
#if defined(__APPLE__)
        endpoint.sin_len = sizeof(endpoint);
#endif
        const int fd = mdns_socket_open_ipv4(&endpoint);
        if (fd >= 0) {
            sockets.push_back(Socket{fd, in_addr{}, false});
        }
    }
    return !sockets.empty();
}

void MdnsDiscovery::Impl::closeSockets() {
    for (const Socket &socket : sockets) {
        mdns_socket_close(socket.fd);
    }
    sockets.clear();
}

MdnsDiscovery::Impl::Records MdnsDiscovery::Impl::makeRecords(const Socket &socket) {
    Records records;
    const std::uint32_t ttl = options.recordTtlSeconds;

    records.ptr.name = view(serviceType);
    records.ptr.type = MDNS_RECORDTYPE_PTR;
    records.ptr.data.ptr.name = view(instanceName);
    records.ptr.ttl = ttl;

    records.srv.name = view(instanceName);
    records.srv.type = MDNS_RECORDTYPE_SRV;
    records.srv.data.srv.name = view(hostName);
    records.srv.data.srv.port = self.port;
    records.srv.ttl = ttl;

    if (socket.hasAddress) {
        records.a.name = view(hostName);
        records.a.type = MDNS_RECORDTYPE_A;
        records.a.data.a.addr.sin_family = AF_INET;
        records.a.data.a.addr.sin_addr = socket.address;
        records.a.ttl = ttl;
    }

    static const std::string kId = "id";
    static const std::string kName = "name";
    static const std::string kVersion = "v";
    const std::pair<const std::string *, const std::string *> entries[3] = {
        {&kId, &txtId}, {&kName, &txtName}, {&kVersion, &txtVersion}};
    for (std::size_t i = 0; i < 3; ++i) {
        records.txt[i].name = view(instanceName);
        records.txt[i].type = MDNS_RECORDTYPE_TXT;
        records.txt[i].data.txt.key = view(*entries[i].first);
        records.txt[i].data.txt.value = view(*entries[i].second);
        records.txt[i].ttl = ttl;
    }

    records.additional[records.additionalCount++] = records.srv;
    if (socket.hasAddress) {
        records.additional[records.additionalCount++] = records.a;
    }
    for (const mdns_record_t &txt : records.txt) {
        records.additional[records.additionalCount++] = txt;
    }
    return records;
}

void MdnsDiscovery::Impl::announce(bool goodbye) {
    for (const Socket &socket : sockets) {
        const Records records = makeRecords(socket);
        if (goodbye) {
            mdns_goodbye_multicast(socket.fd, sendBuffer.data(), bufferBytes(), records.ptr, nullptr, 0,
                                   records.additional, records.additionalCount);
        } else {
            mdns_announce_multicast(socket.fd, sendBuffer.data(), bufferBytes(), records.ptr, nullptr, 0,
                                    records.additional, records.additionalCount);
        }
    }
}

void MdnsDiscovery::Impl::query() {
    // The sockets are bound to the mDNS port, so the answers come back as multicast and reach
    // every listener of the link at once, this one included.
    for (const Socket &socket : sockets) {
        mdns_query_send(socket.fd, MDNS_RECORDTYPE_PTR, serviceType.data(), serviceType.size(),
                        sendBuffer.data(), bufferBytes(), 0);
    }
}

void MdnsDiscovery::Impl::answerQuestion(int sock, const sockaddr *from, std::size_t addressLength,
                                         std::uint16_t queryId, std::uint16_t recordType,
                                         std::uint16_t recordClass, std::string_view name) {
    if (currentSocket == nullptr) {
        return;
    }
    const Records records = makeRecords(*currentSocket);
    const std::string lowered = toLower(name);
    const bool any = recordType == MDNS_RECORDTYPE_ANY;

    mdns_record_t answer{};
    const mdns_record_t *additional = nullptr;
    std::size_t additionalCount = 0;

    if (lowered == kDnsSdServices && (recordType == MDNS_RECORDTYPE_PTR || any)) {
        // "Which service types exist here?": this one.
        answer.name = mdns_string_t{kDnsSdServices.data(), kDnsSdServices.size()};
        answer.type = MDNS_RECORDTYPE_PTR;
        answer.data.ptr.name = view(serviceType);
        answer.ttl = options.recordTtlSeconds;
    } else if (lowered == serviceType && (recordType == MDNS_RECORDTYPE_PTR || any)) {
        // "Who offers CyPSend?": the instance, with everything needed to reach it.
        answer = records.ptr;
        additional = records.additional;
        additionalCount = records.additionalCount;
    } else if (lowered == instanceName && (recordType == MDNS_RECORDTYPE_SRV || any)) {
        answer = records.srv;
        additional = records.additional + 1; // everything but the SRV itself
        additionalCount = records.additionalCount - 1;
    } else if (lowered == hostName && (recordType == MDNS_RECORDTYPE_A || any) && currentSocket->hasAddress) {
        answer = records.a;
    } else {
        return;
    }

    if ((recordClass & MDNS_UNICAST_RESPONSE) != 0) {
        mdns_query_answer_unicast(sock, from, addressLength, sendBuffer.data(), bufferBytes(), queryId,
                                  static_cast<mdns_record_type_t>(recordType), name.data(), name.size(),
                                  answer, nullptr, 0, additional, additionalCount);
    } else {
        mdns_query_answer_multicast(sock, sendBuffer.data(), bufferBytes(), answer, nullptr, 0, additional,
                                    additionalCount);
    }
}

void MdnsDiscovery::Impl::onRecord(int sock, const sockaddr *from, std::size_t addressLength,
                                   mdns_entry_type_t entry, std::uint16_t queryId, std::uint16_t recordType,
                                   std::uint16_t recordClass, std::uint32_t ttl, const void *data,
                                   std::size_t size, std::size_t nameOffset, std::size_t recordOffset,
                                   std::size_t recordLength) {
    char nameBuffer[256];
    std::size_t offset = nameOffset;
    const mdns_string_t extracted = mdns_string_extract(data, size, &offset, nameBuffer, sizeof(nameBuffer));
    const std::string_view name(extracted.str, extracted.length);

    if (entry == MDNS_ENTRYTYPE_QUESTION) {
        answerQuestion(sock, from, addressLength, queryId, recordType, recordClass, name);
        return;
    }

    if (packetSource.empty() && from != nullptr && from->sa_family == AF_INET) {
        packetSource = addressText(reinterpret_cast<const sockaddr_in *>(from)->sin_addr);
    }
    const std::string lowered = toLower(name);
    char textBuffer[256];

    switch (recordType) {
    case MDNS_RECORDTYPE_PTR: {
        if (lowered != serviceType) {
            break;
        }
        const mdns_string_t target =
            mdns_record_parse_ptr(data, size, recordOffset, recordLength, textBuffer, sizeof(textBuffer));
        PacketService &service = packetServices[toLower(std::string_view(target.str, target.length))];
        service.goodbye = service.goodbye || ttl == 0;
        break;
    }
    case MDNS_RECORDTYPE_SRV: {
        if (!endsWith(lowered, serviceType)) {
            break;
        }
        const mdns_record_srv_t srv =
            mdns_record_parse_srv(data, size, recordOffset, recordLength, textBuffer, sizeof(textBuffer));
        PacketService &service = packetServices[lowered];
        service.host = toLower(std::string_view(srv.name.str, srv.name.length));
        service.port = srv.port;
        service.hasSrv = true;
        service.goodbye = service.goodbye || ttl == 0;
        break;
    }
    case MDNS_RECORDTYPE_TXT: {
        if (!endsWith(lowered, serviceType)) {
            break;
        }
        mdns_record_txt_t entries[16];
        const std::size_t count = mdns_record_parse_txt(data, size, recordOffset, recordLength, entries, 16);
        PacketService &service = packetServices[lowered];
        for (std::size_t i = 0; i < count; ++i) {
            service.txt[std::string(entries[i].key.str, entries[i].key.length)] =
                std::string(entries[i].value.str, entries[i].value.length);
        }
        service.hasTxt = true;
        break;
    }
    case MDNS_RECORDTYPE_A: {
        sockaddr_in address{};
        mdns_record_parse_a(data, size, recordOffset, recordLength, &address);
        const std::string text = addressText(address.sin_addr);
        if (!text.empty() && address.sin_addr.s_addr != 0) {
            packetHosts[lowered].push_back(text);
        }
        break;
    }
    default:
        break;
    }
}

void MdnsDiscovery::Impl::processPacket() {
    std::vector<DiscoveredPeer> found;
    std::vector<cytransport::PeerId> lost;
    DiscoveryCallbacks handlers;
    {
        std::lock_guard lock(mutex);
        handlers = callbacks;
        for (auto &item : packetServices) {
            // Named references rather than a structured binding: Clang before 16 cannot capture
            // one in the lambda below.
            const std::string &instance = item.first;
            PacketService &service = item.second;
            if (service.goodbye) {
                const auto gone = std::find_if(peers.begin(), peers.end(), [&](const auto &known) {
                    return known.second.instance == instance;
                });
                if (gone != peers.end()) {
                    lost.push_back(gone->first);
                    peers.erase(gone);
                }
                continue;
            }
            const auto idText = service.txt.find("id");
            if (!service.hasTxt || idText == service.txt.end()) {
                continue;
            }
            const auto id = cytransport::PeerId::fromHex(idText->second);
            if (!id || id->isNull() || *id == self.peerId) {
                continue; // malformed, or the echo of the local announcement
            }
            const auto existing = peers.find(*id);
            if (existing == peers.end() && !service.hasSrv) {
                continue; // no port yet: the next answer carries it
            }
            PeerEntry entry = existing != peers.end() ? existing->second : PeerEntry{};
            const DiscoveredPeer before = entry.peer;
            entry.instance = instance;
            entry.peer.peerId = *id;
            if (const auto name = service.txt.find("name"); name != service.txt.end()) {
                entry.peer.displayName = name->second;
            }
            if (service.hasSrv) {
                entry.peer.port = service.port;
                entry.peer.hostName = service.host;
            }
            // The source of the packet is an address the peer is known to answer from; the A
            // records add the ones it announces.
            std::vector<std::string> candidates;
            if (!packetSource.empty()) {
                candidates.push_back(packetSource);
            }
            if (const auto hosts = packetHosts.find(service.host); hosts != packetHosts.end()) {
                candidates.insert(candidates.end(), hosts->second.begin(), hosts->second.end());
            }
            for (const std::string &candidate : candidates) {
                auto &known = entry.peer.addresses;
                if (known.size() < kMaxAddressesPerPeer &&
                    std::find(known.begin(), known.end(), candidate) == known.end()) {
                    known.push_back(candidate);
                }
            }
            entry.peer.lastSeen = std::chrono::steady_clock::now();
            const bool changed = existing == peers.end() || before.displayName != entry.peer.displayName ||
                                 before.port != entry.peer.port || before.hostName != entry.peer.hostName ||
                                 before.addresses != entry.peer.addresses;
            peers[*id] = entry;
            if (changed) {
                found.push_back(entry.peer);
            }
        }
    }
    packetServices.clear();
    packetHosts.clear();
    packetSource.clear();

    for (const cytransport::PeerId &id : lost) {
        if (handlers.onPeerLost) {
            handlers.onPeerLost(id);
        }
    }
    for (const DiscoveredPeer &peer : found) {
        if (handlers.onPeerFound) {
            handlers.onPeerFound(peer);
        }
    }
}

void MdnsDiscovery::Impl::expirePeers() {
    std::vector<cytransport::PeerId> lost;
    DiscoveryCallbacks handlers;
    {
        std::lock_guard lock(mutex);
        handlers = callbacks;
        const auto now = std::chrono::steady_clock::now();
        for (auto it = peers.begin(); it != peers.end();) {
            if (now - it->second.peer.lastSeen > options.peerTimeout) {
                lost.push_back(it->first);
                it = peers.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (const cytransport::PeerId &id : lost) {
        if (handlers.onPeerLost) {
            handlers.onPeerLost(id);
        }
    }
}

void MdnsDiscovery::Impl::receive(Socket &socket) {
    currentSocket = &socket;
    // One datagram per call. The sockets are non-blocking: stop at the first empty read.
    for (int i = 0; i < 32; ++i) {
        const std::size_t parsed =
            mdns_socket_listen(socket.fd, receiveBuffer.data(), bufferBytes(), &Impl::recordCallback, this);
        processPacket();
        if (parsed == 0) {
            break;
        }
    }
    currentSocket = nullptr;
}

void MdnsDiscovery::Impl::run(detail::StopToken stop) {
    using Clock = std::chrono::steady_clock;
    announce(false);
    query();
    // A second round shortly after the first: one lost datagram must not cost a whole interval.
    Clock::time_point nextQuery = Clock::now() + std::chrono::seconds{1};
    Clock::time_point nextAnnounce = Clock::now() + std::chrono::seconds{1};
    Clock::time_point nextExpiry = Clock::now() + std::chrono::seconds{1};
    bool announcedTwice = false;

    while (!stop.stop_requested() && running.load(std::memory_order_acquire)) {
#if defined(_WIN32)
        fd_set readable;
        FD_ZERO(&readable);
        for (const Socket &socket : sockets) {
            FD_SET(static_cast<SOCKET>(socket.fd), &readable);
        }
        timeval timeout{0, kPollIntervalMs * 1000};
        const int ready = ::select(0, &readable, nullptr, nullptr, &timeout);
        if (ready > 0) {
            for (Socket &socket : sockets) {
                if (FD_ISSET(static_cast<SOCKET>(socket.fd), &readable)) {
                    receive(socket);
                }
            }
        } else if (ready < 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds{kPollIntervalMs});
        }
#else
        std::vector<pollfd> descriptors;
        descriptors.reserve(sockets.size());
        for (const Socket &socket : sockets) {
            descriptors.push_back(pollfd{socket.fd, POLLIN, 0});
        }
        const int ready =
            ::poll(descriptors.data(), static_cast<nfds_t>(descriptors.size()), kPollIntervalMs);
        if (ready > 0) {
            for (std::size_t i = 0; i < descriptors.size(); ++i) {
                if ((descriptors[i].revents & POLLIN) != 0) {
                    receive(sockets[i]);
                }
            }
        }
#endif
        const Clock::time_point now = Clock::now();
        if (!announcedTwice && now >= nextAnnounce) {
            announcedTwice = true;
            announce(false);
        }
        if (refreshRequested.exchange(false) || now >= nextQuery) {
            query();
            nextQuery = now + options.queryInterval;
        }
        if (now >= nextExpiry) {
            nextExpiry = now + std::chrono::seconds{1};
            expirePeers();
        }
    }

    announce(true);
    closeSockets();
    running.store(false, std::memory_order_release);
}

// ---------------------------------------------------------------------------------------------------
// MdnsDiscovery
// ---------------------------------------------------------------------------------------------------

MdnsDiscovery::MdnsDiscovery(MdnsOptions options) : impl_(std::make_unique<Impl>(options)) {}

MdnsDiscovery::~MdnsDiscovery() {
    stop();
}

bool MdnsDiscovery::start(const LocalPeerInfo &self, DiscoveryCallbacks callbacks) {
    std::lock_guard lifecycle(impl_->lifecycleMutex);
    if (impl_->running.load(std::memory_order_acquire) || self.peerId.isNull()) {
        return false;
    }
    // A previous run that ended by itself (stop() called from a callback) still has to be joined.
    if (impl_->thread.joinable()) {
        impl_->thread.join();
    }
#if defined(_WIN32)
    if (!impl_->winsockStarted) {
        WSADATA data;
        if (::WSAStartup(MAKEWORD(2, 2), &data) != 0) {
            return false;
        }
        impl_->winsockStarted = true;
    }
#endif
    if (!impl_->openSockets()) {
        return false;
    }
    const std::vector<std::string> txt = makeMdnsTxtRecords(self);
    const std::string label = makeMdnsInstanceLabel(self.peerId);
    impl_->serviceType = std::string(kMdnsServiceType);
    impl_->instanceName = label + "." + impl_->serviceType;
    impl_->hostName = "cypsend-" + label + ".local.";
    impl_->txtId = txt[0].substr(3);
    impl_->txtName = txt[1].substr(5);
    impl_->txtVersion = txt[2].substr(2);
    {
        std::lock_guard lock(impl_->mutex);
        impl_->self = self;
        impl_->callbacks = std::move(callbacks);
        impl_->peers.clear();
    }
    impl_->running.store(true, std::memory_order_release);
    impl_->thread =
        detail::WorkerThread([impl = impl_.get()](detail::StopToken stop) { impl->run(std::move(stop)); });
    return true;
}

void MdnsDiscovery::stop() {
    std::lock_guard lifecycle(impl_->lifecycleMutex);
    impl_->running.store(false, std::memory_order_release);
    if (!impl_->thread.joinable()) {
        return;
    }
    impl_->thread.request_stop();
    if (impl_->thread.get_id() != std::this_thread::get_id()) {
        impl_->thread.join();
        std::lock_guard lock(impl_->mutex);
        impl_->callbacks = {};
        impl_->peers.clear();
    }
    // Called from a callback: the thread ends by itself after the callback returns.
}

bool MdnsDiscovery::isRunning() const {
    return impl_->running.load(std::memory_order_acquire);
}

std::vector<DiscoveredPeer> MdnsDiscovery::peers() const {
    std::lock_guard lock(impl_->mutex);
    std::vector<DiscoveredPeer> result;
    result.reserve(impl_->peers.size());
    for (const auto &item : impl_->peers) {
        result.push_back(item.second.peer);
    }
    return result;
}

void MdnsDiscovery::refresh() {
    impl_->refreshRequested.store(true, std::memory_order_release);
}

} // namespace cypsend
