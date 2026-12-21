#include "splitter/net/Transport.hpp"
#include <utility>
#ifdef __EMSCRIPTEN__
#include <emscripten/websocket.h>
#else
#include <civetweb.h>
#include <enet/enet.h>
#include <map>
#include <mutex>
#endif

namespace splitter::net {
namespace {
constexpr std::size_t kMaxBytes = 64 * 1024;
constexpr std::size_t kBatch = 128;
} // namespace
#ifdef __EMSCRIPTEN__
struct Transport::Impl {
    EMSCRIPTEN_WEBSOCKET_T socket = 0;
    std::vector<Event> events;
    bool open = false;
    ~Impl() {
        if (socket > 0) {
            emscripten_websocket_close(socket, 1000, nullptr);
            emscripten_websocket_delete(socket);
        }
    }
};
bool Transport::listen(std::string_view, std::uint16_t, bool) {
    return false;
}
std::uint16_t Transport::port() const {
    return 0;
}
bool Transport::connect(std::string_view address, std::uint16_t port) {
    if (!emscripten_websocket_is_supported())
        return false;
    auto state = std::make_unique<Impl>();
    std::string url(address);
    if (!url.starts_with("ws://") && !url.starts_with("wss://"))
        url = "ws://" + url + ":" + std::to_string(port) + "/splitter";
    EmscriptenWebSocketCreateAttributes attr{};
    attr.url = url.c_str();
    attr.createOnMainThread = true;
    const auto socket = emscripten_websocket_new(&attr);
    if (socket <= 0)
        return false;
    state->socket = socket;
    emscripten_websocket_set_onopen_callback(
        socket, state.get(), [](int, const EmscriptenWebSocketOpenEvent*, void* p) -> bool {
            auto& s = *static_cast<Impl*>(p);
            s.open = true;
            s.events.push_back({Event::Kind::Joined, 1, {}});
            return true;
        });
    emscripten_websocket_set_onclose_callback(
        socket, state.get(), [](int, const EmscriptenWebSocketCloseEvent*, void* p) -> bool {
            auto& s = *static_cast<Impl*>(p);
            s.open = false;
            s.events.push_back({Event::Kind::Left, 1, {}});
            return true;
        });
    emscripten_websocket_set_onmessage_callback(
        socket, state.get(), [](int, const EmscriptenWebSocketMessageEvent* e, void* p) -> bool {
            auto& s = *static_cast<Impl*>(p);
            if (!e->isText && e->numBytes <= kMaxBytes && s.events.size() < kBatch)
                s.events.push_back({Event::Kind::Message,
                                    1,
                                    {reinterpret_cast<const char*>(e->data), e->numBytes}});
            return true;
        });
    m_impl = std::move(state);
    return true;
}
std::vector<Event> Transport::poll() {
    return std::exchange(m_impl->events, {});
}
bool Transport::send(Peer peer, std::string_view data, Delivery) {
    return peer == 1 && m_impl->open && !data.empty() && data.size() <= kMaxBytes &&
           emscripten_websocket_send_binary(m_impl->socket, const_cast<char*>(data.data()),
                                            static_cast<std::uint32_t>(data.size())) ==
               EMSCRIPTEN_RESULT_SUCCESS;
}
#else
namespace {
struct Libraries {
    bool ready = enet_initialize() == 0;
    Libraries() { mg_init_library(MG_FEATURES_WEBSOCKET); }
    ~Libraries() {
        mg_exit_library();
        if (ready)
            enet_deinitialize();
    }
};
bool initialized() {
    static Libraries libraries;
    return libraries.ready;
}
} // namespace
struct Transport::Impl {
    ENetHost* host = nullptr;
    std::map<Peer, ENetPeer*> udp;
    Peer next = 1;
    mg_context* server = nullptr;
    // CivetWeb callbacks run on workers. Only poll touches the game.
    std::mutex mutex;
    std::map<Peer, mg_connection*> sockets;
    Peer nextSocket = 0x80000000U;
    std::vector<Event> pending;
    ~Impl() {
        if (server)
            mg_stop(server);
        if (host) {
            for (auto& entry : udp)
                enet_peer_disconnect_now(entry.second, 0);
            enet_host_destroy(host);
        }
    }
    Peer lookup(const mg_connection* connection) const {
        for (auto [id, c] : sockets)
            if (c == connection)
                return id;
        return 0;
    }
    static void joined(mg_connection* c, void* p) {
        auto& s = *static_cast<Impl*>(p);
        std::lock_guard lock(s.mutex);
        if (s.pending.size() >= kBatch)
            return;
        Peer id = s.nextSocket++;
        s.sockets.emplace(id, c);
        s.pending.push_back({Event::Kind::Joined, id, {}});
    }
    static void left(const mg_connection* c, void* p) {
        auto& s = *static_cast<Impl*>(p);
        std::lock_guard lock(s.mutex);
        if (auto id = s.lookup(c)) {
            s.sockets.erase(id);
            s.pending.push_back({Event::Kind::Left, id, {}});
        }
    }
    static int received(mg_connection* c, int bits, char* data, std::size_t size, void* p) {
        auto& s = *static_cast<Impl*>(p);
        std::lock_guard lock(s.mutex);
        auto id = s.lookup(c);
        if (!id || size > kMaxBytes || s.pending.size() >= kBatch)
            return 0;
        if (bits == 0x82 && size > 0)
            s.pending.push_back({Event::Kind::Message, id, {data, size}});
        return 1;
    }
};

bool Transport::listen(std::string_view address, std::uint16_t port, bool web) {
    ENetAddress local{ENET_HOST_ANY, port};
    if (!initialized() || enet_address_set_host_ip(&local, std::string(address).c_str()) != 0)
        return false;
    auto state = std::make_unique<Impl>();
    state->host = enet_host_create(&local, 32, 2, 0, 0);
    if (!state->host)
        return false;
    state->host->maximumPacketSize = kMaxBytes;
    if (web) {
        const auto endpoint =
            std::string(address) + ":" + std::to_string(state->host->address.port);
        const char* options[] = {"listening_ports",
                                 endpoint.c_str(),
                                 "num_threads",
                                 "8",
                                 "request_timeout_ms",
                                 "1000",
                                 "websocket_timeout_ms",
                                 "10000",
                                 nullptr};
        state->server = mg_start(nullptr, nullptr, options);
        if (!state->server)
            return false;
        mg_set_websocket_handler(state->server, "/splitter", nullptr, Impl::joined, Impl::received,
                                 Impl::left, state.get());
    }
    m_impl = std::move(state);
    return true;
}
bool Transport::connect(std::string_view address, std::uint16_t port) {
    ENetAddress remote{ENET_HOST_ANY, port};
    if (!initialized() || enet_address_set_host(&remote, std::string(address).c_str()) != 0)
        return false;
    auto state = std::make_unique<Impl>();
    state->host = enet_host_create(nullptr, 1, 2, 0, 0);
    if (!state->host || !enet_host_connect(state->host, &remote, 2, 0))
        return false;
    state->host->maximumPacketSize = kMaxBytes;
    m_impl = std::move(state);
    return true;
}
std::uint16_t Transport::port() const {
    return m_impl->host ? m_impl->host->address.port : 0;
}
std::vector<Event> Transport::poll() {
    auto& s = *m_impl;
    std::vector<Event> result;
    if (!s.host)
        return result;
    {
        std::lock_guard lock(s.mutex);
        result.swap(s.pending);
    }
    ENetEvent event{};
    for (std::size_t i = 0; i < kBatch && enet_host_service(s.host, &event, 0) > 0; ++i) {
        Peer id = 0;
        for (auto [key, peer] : s.udp)
            if (peer == event.peer)
                id = key;
        switch (event.type) {
        case ENET_EVENT_TYPE_CONNECT:
            id = s.next++;
            s.udp.emplace(id, event.peer);
            result.push_back({Event::Kind::Joined, id, {}});
            break;
        case ENET_EVENT_TYPE_DISCONNECT:
            s.udp.erase(id);
            result.push_back({Event::Kind::Left, id, {}});
            break;
        case ENET_EVENT_TYPE_RECEIVE:
            if (id && event.packet->dataLength > 0)
                result.push_back({Event::Kind::Message,
                                  id,
                                  {reinterpret_cast<const char*>(event.packet->data),
                                   event.packet->dataLength}});
            enet_packet_destroy(event.packet);
            break;
        default:
            break;
        }
    }
    return result;
}
bool Transport::send(Peer peer, std::string_view data, Delivery delivery) {
    if (data.empty() || data.size() > kMaxBytes)
        return false;
    auto& s = *m_impl;
    if (auto it = s.udp.find(peer); it != s.udp.end()) {
        const bool reliable = delivery == Delivery::Reliable;
        auto* packet = enet_packet_create(data.data(), data.size(),
                                          reliable ? ENET_PACKET_FLAG_RELIABLE
                                                   : ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);
        if (!packet)
            return false;
        if (enet_peer_send(it->second, reliable ? 0 : 1, packet) != 0) {
            enet_packet_destroy(packet);
            return false;
        }
        return true;
    }
    std::lock_guard lock(s.mutex);
    auto it = s.sockets.find(peer);
    return it != s.sockets.end() &&
           mg_websocket_write(it->second, MG_WEBSOCKET_OPCODE_BINARY, data.data(), data.size()) > 0;
}
#endif
Transport::Transport() : m_impl(std::make_unique<Impl>()) {}
Transport::~Transport() = default;
Transport& Transport::operator=(Transport&&) noexcept = default;
} // namespace splitter::net
