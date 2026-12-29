#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace simplegl {

struct NetworkEvent {
    enum class Kind { connected, disconnected, packet };
    Kind kind{};
    std::size_t peer{};
    std::uint32_t data{}; // Application code supplied on connection or disconnection.
    std::span<const std::byte> payload{}; // Valid only until the next poll on this host.
};

// Poll regularly on the application thread. Linux and Android use ENet over IPv4 UDP.
// Browsers use reliable WebSockets on the page's origin. Pass an empty
// address and use the port as the room number for both host and guests.
class NetworkHost final {
public:
    static constexpr std::size_t max_payload = 1200;

    NetworkHost(std::uint16_t port, std::size_t peer_limit);
    NetworkHost(std::string_view address, std::uint16_t port, std::uint32_t connection_data = 0);
    ~NetworkHost();
    NetworkHost(const NetworkHost&) = delete;
    NetworkHost& operator=(const NetworkHost&) = delete;

    [[nodiscard]] std::uint16_t port() const noexcept;
    bool poll(NetworkEvent& event);
    bool send(std::size_t peer, std::span<const std::byte> payload, bool reliable = false);
    // Native peers may need extra time while both sides load a level.
    // Pass zero to restore ENet defaults. Browser timeouts belong to the browser.
    void set_timeout(std::size_t peer, std::uint32_t milliseconds = 0) noexcept;
    void disconnect(std::size_t peer, std::uint32_t reason = 0) noexcept;
    void flush() noexcept;

private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace simplegl
