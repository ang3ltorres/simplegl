#include <simplegl/network.hpp>

#include <emscripten/websocket.h>

#include <array>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <string>
#include <vector>

namespace simplegl {
namespace {
// The relay only forwards connections between a host and its guests. It
// assigns the peer byte, so a guest cannot impersonate a different seat.
enum Message : unsigned char { connect_peer, drop_peer, packet };
constexpr std::size_t header = 2;
constexpr std::size_t max_pending = 4096;
}

struct NetworkHost::State {
    struct MessageData {
        NetworkEvent event;
        std::vector<std::byte> payload;
    };
    EMSCRIPTEN_WEBSOCKET_T socket;
    std::uint16_t room;
    std::size_t peers;
    bool host;
    bool closed{}, disconnected{};
    std::deque<MessageData> inbox;
    std::vector<std::byte> received;

    State(std::uint16_t number, std::size_t count, bool hosting, std::uint32_t data)
        : room(number), peers(count), host(hosting) {
        if (!number || !count || count > 255) throw std::invalid_argument("invalid room or peer limit");
        if (!emscripten_websocket_is_supported()) throw std::runtime_error("WebSockets unavailable");
        const auto url = "/simplegl/" + std::to_string(room) + (host ? "/host/" : "/join/") +
                         std::to_string(host ? count : data);
        EmscriptenWebSocketCreateAttributes attrs{};
        attrs.url = url.c_str();
        socket = emscripten_websocket_new(&attrs);
        if (socket <= 0) throw std::runtime_error("WebSockets unavailable");
        emscripten_websocket_set_onmessage_callback(socket, this, message);
        emscripten_websocket_set_onclose_callback(socket, this, close);
    }

    ~State() {
        emscripten_websocket_close(socket, 1000, nullptr);
        emscripten_websocket_delete(socket);
    }

    static bool close(int, const EmscriptenWebSocketCloseEvent*, void* user) {
        static_cast<State*>(user)->closed = true;
        return true;
    }

    static bool message(int, const EmscriptenWebSocketMessageEvent* frame, void* user) {
        auto& state = *static_cast<State*>(user);
        const auto* data = frame->data;
        const auto size = frame->numBytes;
        if (frame->isText || size <= header || size > header + max_payload ||
            data[1] >= state.peers || data[0] > packet ||
            (data[0] != packet && size != header + sizeof(std::uint32_t)) ||
            state.inbox.size() >= max_pending) {
            state.closed = true;
            return true;
        }
        auto& item = state.inbox.emplace_back();
        item.event.peer = data[1];
        if (data[0] == packet) {
            item.event.kind = NetworkEvent::Kind::packet;
            const auto* first = reinterpret_cast<const std::byte*>(data);
            item.payload.assign(first + header, first + size);
        } else {
            item.event.kind = data[0] == connect_peer ? NetworkEvent::Kind::connected : NetworkEvent::Kind::disconnected;
            std::memcpy(&item.event.data, data + header, sizeof(item.event.data));
            if (!state.host && data[0] == drop_peer) state.disconnected = true;
        }
        return true;
    }

    bool write(Message type, std::size_t peer, std::span<const std::byte> payload) const {
        if (closed || peer >= peers || payload.empty() || payload.size() > max_payload) return false;
        std::array<std::byte, header + max_payload> frame;
        frame[0] = std::byte(type);
        frame[1] = std::byte(peer);
        std::memcpy(frame.data() + header, payload.data(), payload.size());
        return emscripten_websocket_send_binary(socket, frame.data(), unsigned(header + payload.size())) == EMSCRIPTEN_RESULT_SUCCESS;
    }
};

NetworkHost::NetworkHost(std::uint16_t room, std::size_t peers)
    : state_(std::make_unique<State>(room, peers, true, 0)) {}

NetworkHost::NetworkHost(std::string_view address, std::uint16_t room, std::uint32_t data) {
    if (!address.empty()) throw std::invalid_argument("web rooms use the page's own server");
    state_ = std::make_unique<State>(room, 1, false, data);
}

NetworkHost::~NetworkHost() = default;
std::uint16_t NetworkHost::port() const noexcept { return state_->room; }

bool NetworkHost::poll(NetworkEvent& event) {
    if (state_->inbox.empty()) {
        if (!state_->closed || state_->disconnected) return false;
        if (state_->host) throw std::runtime_error("Cannot host web room. Check relay or try another number");
        // Match ENet's single disconnect event even when the host tab closes
        // without sending one. Deliver earlier packets in their original order.
        state_->disconnected = true;
        event = {NetworkEvent::Kind::disconnected, 0, 0, {}};
        return true;
    }
    auto& next = state_->inbox.front();
    event = next.event;
    state_->received = std::move(next.payload);
    event.payload = state_->received;
    state_->inbox.pop_front();
    return true;
}

bool NetworkHost::send(std::size_t peer, std::span<const std::byte> payload, bool) {
    return state_->write(packet, peer, payload);
}

void NetworkHost::set_timeout(std::size_t, std::uint32_t) noexcept {}

void NetworkHost::disconnect(std::size_t peer, std::uint32_t reason) noexcept {
    state_->write(drop_peer, peer, std::as_bytes(std::span(&reason, 1)));
}

void NetworkHost::flush() noexcept {} // WebSocket.send queues each frame immediately.
}
