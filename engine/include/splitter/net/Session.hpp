#pragma once
#include "splitter/net/Transport.hpp"
#include <array>
#include <deque>
#include <optional>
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
    /// Common sample flags. Without --host or --join the game stays offline.
    bool configure(int argc, char** argv, std::uint16_t defaultPort);
    void stop();
    /// Switch an established host or joining client to a two-player command barrier
    /// before the first poll. Gameplay advances only when takeTurn succeeds.
    void enableLockstep();
    bool submitTurn(std::string_view input, std::uint32_t checksum);
    std::optional<std::array<std::string, 2>> takeTurn();
    std::uint64_t turn() const { return m_lock.turn; }
    std::string_view turnStatus() const;
    Role role() const { return m_role; }
    std::uint16_t port() const { return m_transport.port(); }
    const std::set<Peer>& peers() const { return m_peers; }
    void bind(ScriptEngine& scripts);
    void beginStep(World& world);
    void endStep(World& world, float dt);
    bool send(Peer peer, std::string_view json, Delivery delivery = Delivery::Reliable);
    std::deque<Event> takeMessages();

private:
    struct Frame {
        std::string input;
        std::uint32_t checksum;
    };
    struct Barrier {
        bool enabled = false;
        Peer peer = 0;
        std::uint64_t turn = 0;
        std::optional<Frame> local;
        std::deque<Frame> remote;
        std::string error;
    } m_lock;
    void receiveTurn(const Event& event);
    Role m_role = Role::Offline;
    Transport m_transport;
    std::set<Peer> m_peers;
    std::deque<Event> m_messages;
    float m_untilSnapshot = 0;
};
} // namespace net
} // namespace splitter
