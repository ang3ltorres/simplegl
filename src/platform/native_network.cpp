#include <simplegl/network.hpp>

#include <enet/enet.h>

#include <stdexcept>
#include <string>

namespace simplegl {
namespace {
struct Runtime {
    Runtime() {
        if (enet_initialize() != 0) throw std::runtime_error("initializing ENet failed");
    }
    ~Runtime() { enet_deinitialize(); }
};

ENetHost* create_host(const ENetAddress* address, std::size_t peers) {
    static const Runtime runtime;
    auto* host = enet_host_create(address, peers, 2, 0, 0);
    if (!host) throw std::runtime_error("could not open an ENet UDP host");
    host->maximumPacketSize = NetworkHost::max_payload;
    host->maximumWaitingData = 64 * 1024;
    return host;
}
} // namespace

struct NetworkHost::State {
    ENetHost* host{};
    ENetPacket* received{};

    ~State() {
        release_packet();
        if (!host) return;
        for (std::size_t i = 0; i < host->peerCount; ++i) enet_peer_disconnect_now(&host->peers[i], 0);
        enet_host_destroy(host);
    }

    void release_packet() noexcept {
        if (received) enet_packet_destroy(received);
        received = nullptr;
    }
};

NetworkHost::NetworkHost(std::uint16_t port, std::size_t peer_limit) : state_(std::make_unique<State>()) {
    if (peer_limit == 0 || peer_limit > ENET_PROTOCOL_MAXIMUM_PEER_ID) {
        throw std::invalid_argument("invalid ENet peer limit");
    }
    const ENetAddress address{ENET_HOST_ANY, port};
    state_->host = create_host(&address, peer_limit);
}

NetworkHost::NetworkHost(std::string_view address, std::uint16_t port, std::uint32_t connection_data) :
    state_(std::make_unique<State>()) {
    if (address.empty() || address.find('\0') != std::string_view::npos || port == 0) {
        throw std::invalid_argument("invalid LAN address or port");
    }
    state_->host = create_host(nullptr, 1);
    ENetAddress remote{};
    const std::string hostname(address);
    if (enet_address_set_host(&remote, hostname.c_str()) != 0) throw std::runtime_error("could not resolve LAN host");
    remote.port = port;
    if (!enet_host_connect(state_->host, &remote, 2, connection_data)) {
        throw std::runtime_error("could not start the ENet connection");
    }
}

NetworkHost::~NetworkHost() = default;

std::uint16_t NetworkHost::port() const noexcept { return state_->host->address.port; }

bool NetworkHost::poll(NetworkEvent& event) {
    state_->release_packet();
    event = {};
    ENetEvent received{};
    const int result = enet_host_service(state_->host, &received, 0);
    if (result < 0) throw std::runtime_error("servicing the ENet UDP socket failed");
    if (result == 0 || received.type == ENET_EVENT_TYPE_NONE) return false;
    event.peer = static_cast<std::size_t>(received.peer - state_->host->peers);
    event.data = received.data;
    switch (received.type) {
    case ENET_EVENT_TYPE_CONNECT: event.kind = NetworkEvent::Kind::connected; break;
    case ENET_EVENT_TYPE_DISCONNECT: event.kind = NetworkEvent::Kind::disconnected; break;
    case ENET_EVENT_TYPE_RECEIVE:
        event.kind = NetworkEvent::Kind::packet;
        state_->received = received.packet;
        event.payload = {reinterpret_cast<const std::byte*>(received.packet->data), received.packet->dataLength};
        break;
    case ENET_EVENT_TYPE_NONE: return false;
    }
    return true;
}

bool NetworkHost::send(std::size_t peer, std::span<const std::byte> payload, bool reliable) {
    if (peer >= state_->host->peerCount || payload.empty() || payload.size() > max_payload) return false;
    const auto flags = reliable ? static_cast<enet_uint32>(ENET_PACKET_FLAG_RELIABLE) : 0u;
    auto* packet = enet_packet_create(payload.data(), payload.size(), flags);
    if (!packet) return false;
    const enet_uint8 channel = reliable ? 0 : 1;
    if (enet_peer_send(&state_->host->peers[peer], channel, packet) == 0) return true;
    enet_packet_destroy(packet);
    return false;
}

void NetworkHost::set_timeout(std::size_t peer, std::uint32_t milliseconds) noexcept {
    if (peer < state_->host->peerCount)
        enet_peer_timeout(&state_->host->peers[peer], 0, milliseconds, milliseconds);
}

void NetworkHost::disconnect(std::size_t peer, std::uint32_t reason) noexcept {
    if (peer < state_->host->peerCount) enet_peer_disconnect(&state_->host->peers[peer], reason);
}

void NetworkHost::flush() noexcept { enet_host_flush(state_->host); }
} // namespace simplegl
