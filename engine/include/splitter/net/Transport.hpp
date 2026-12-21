#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace splitter::net {
using Peer = std::uint32_t;
enum class Delivery { Reliable, Sequenced };
struct Event {
    enum class Kind { Joined, Left, Message };
    Kind kind;
    Peer peer;
    std::string data;
};

/// Pump once per tick. Peer handles are local to one connection, never supplied by the sender.
/// Native hosts accept ENet and optionally WebSockets on the same port (UDP and TCP).
class Transport {
public:
    Transport();
    ~Transport();
    Transport& operator=(Transport&&) noexcept;
    bool listen(std::string_view address, std::uint16_t port, bool web = true);
    bool connect(std::string_view address, std::uint16_t port);
    std::uint16_t port() const;
    std::vector<Event> poll();
    bool send(Peer peer, std::string_view data, Delivery delivery);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace splitter::net
