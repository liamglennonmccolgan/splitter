#pragma once
#include "splitter/net/Transport.hpp"
#include <deque>
#include <set>

namespace splitter {
class World;
class ScriptEngine;
namespace net {
enum class Role { Offline, Server, Client };
class Session {
public:
    bool host(std::string_view address, std::uint16_t port, bool web = true);
    bool join(std::string_view address, std::uint16_t port);
    void stop();
    Role role() const { return m_role; }
    std::uint16_t port() const { return m_transport.port(); }
    const std::set<Peer>& peers() const { return m_peers; }
    void bind(ScriptEngine& scripts);
    void beginStep(World& world);
    void endStep(World& world, float dt);
    bool send(Peer peer, std::string_view json, Delivery delivery = Delivery::Reliable);
    std::deque<Event> takeMessages();

private:
    Role m_role = Role::Offline;
    Transport m_transport;
    std::set<Peer> m_peers;
    std::deque<Event> m_messages;
    float m_untilSnapshot = 0;
};
} // namespace net
} // namespace splitter
