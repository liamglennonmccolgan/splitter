#include "splitter/net/Session.hpp"
#include "scene/Fields.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/net/Components.hpp"
#include "splitter/script/ScriptEngine.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>

namespace splitter {
void registerNetworkComponents(ComponentRegistry& registry) {
    registry.add<Replicated>("Replicated")
        .field("id", &Replicated::id)
        .field("components", &Replicated::components)
        .field("despawn", &Replicated::despawn);
}
namespace net {
namespace {
using json::Value;
constexpr std::size_t kMaxMessage = 4096;

// Bound nesting before mapping network data to the Lua stack.
Value decode(std::string_view text, int maxDepth = 10) {
    auto value = Value::parse(text.begin(), text.end(), nullptr, false);
    if (value.is_discarded())
        return nullptr;
    std::vector<std::pair<const Value*, int>> pending{{&value, 0}};
    while (!pending.empty()) {
        auto [node, depth] = pending.back();
        pending.pop_back();
        if (depth > maxDepth)
            return nullptr;
        if (node->is_number() && std::abs(node->get<double>()) > std::numeric_limits<float>::max())
            return nullptr;
        if (node->is_structured())
            for (const auto& child : *node)
                pending.emplace_back(&child, depth + 1);
    }
    return value;
}

std::string snapshot(World& world) {
    Value state = Value::object();
    bool valid = true;
    world.each<Replicated>([&](Entity e, Replicated& replica) {
        if (replica.id.empty() || state.contains(replica.id)) {
            valid = false;
            return;
        }
        auto& row = state[replica.id] = Value::object();
        for (const auto& name : replica.components) {
            const auto* info = world.registry().find(name);
            if (!info || name == "Replicated") {
                valid = false;
                return;
            }
            void* component = info->get(world, e);
            auto& fields = row[name];
            if (!component)
                continue;
            fields = Value::object();
            for (const auto& field : info->fields)
                fields[field.name] = scene::writeField(field, component);
        }
    });
    return valid ? "S" + state.dump() : std::string{};
}

// Validate the entire batch against local declarations before changing anything.
// Never use a wire name to look up an arbitrary component or spawn a script.
bool applySnapshot(World& world, const Value& state) {
    if (!state.is_object())
        return false;
    struct Update {
        Entity entity;
        const ComponentInfo* info;
        const Value* fields;
    };
    std::vector<Update> updates;
    std::vector<Entity> removed;
    std::set<std::string> ids;
    for (Entity e : world.entities()) {
        const auto* r = world.get<Replicated>(e);
        if (!r)
            continue;
        if (r->id.empty() || !ids.insert(r->id).second)
            return false;
        auto row = state.find(r->id);
        if (row == state.end()) {
            if (r->despawn)
                removed.push_back(e);
            continue;
        }
        if (!row->is_object())
            return false;
        for (const auto& name : r->components) {
            auto it = row->find(name);
            const auto* info = world.registry().find(name);
            if (!info || name == "Replicated" || it == row->end())
                return false;
            if (!it->is_null()) {
                if (!it->is_object())
                    return false;
                auto scratch = info->makeDefault();
                for (const auto& field : info->fields) {
                    auto v = it->find(field.name);
                    if (v == it->end() || !scene::readField(field, *v, scratch.get()))
                        return false;
                }
            }
            updates.push_back({e, info, &*it});
        }
    }
    for (auto [entity, info, fields] : updates) {
        if (fields->is_null()) {
            info->remove(world, entity);
            continue;
        }
        void* component = info->getOrAdd(world, entity);
        for (const auto& field : info->fields)
            scene::readField(field, fields->at(field.name), component);
    }
    for (Entity e : removed)
        if (world.alive(e))
            world.destroy(e);
    return true;
}
} // namespace

bool Session::configure(int argc, char** argv, std::uint16_t defaultPort) {
    std::string_view hostAddress, joinAddress;
    std::uint16_t gamePort = defaultPort;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg != "--host" && arg != "--join" && arg != "--port")
            continue;
        if (++i == argc) {
            log::error("Missing value for {}", arg);
            return false;
        }
        const std::string_view value(argv[i]);
        if (value.empty())
            return false;
        if (arg == "--host")
            hostAddress = value;
        if (arg == "--join")
            joinAddress = value;
        if (arg == "--port") {
            const auto* end = value.data() + value.size();
            const auto result = std::from_chars(value.data(), end, gamePort);
            if (result.ec != std::errc{} || result.ptr != end || gamePort == 0) {
                log::error("Invalid network port");
                return false;
            }
        }
    }
    if ((!hostAddress.empty() && !joinAddress.empty()) ||
        (!hostAddress.empty() && !this->host(hostAddress, gamePort)) ||
        (!joinAddress.empty() && !this->join(joinAddress, gamePort))) {
        return false;
    }
    return true;
}

void Session::stop() {
    m_lock = {};
    m_transport = Transport{};
    m_role = Role::Offline;
    m_peers.clear();
    m_messages.clear();
    m_untilSnapshot = 0;
}
bool Session::host(std::string_view address, std::uint16_t port, bool web) {
    stop();
    if (!m_transport.listen(address, port, web))
        return false;
    m_role = Role::Server;
    return true;
}
bool Session::join(std::string_view address, std::uint16_t port) {
    stop();
    if (!m_transport.connect(address, port))
        return false;
    m_role = Role::Client;
    return true;
}
void Session::beginStep(World& world) {
    if (m_role == Role::Offline)
        return;
    std::string latest;
    for (auto& event : m_transport.poll()) {
        if (event.kind == Event::Kind::Joined) {
            if (m_lock.enabled) {
                if (m_lock.peer || !m_lock.error.empty()) {
                    m_transport.send(event.peer, "Lfull", Delivery::Reliable);
                    continue;
                }
                m_lock.peer = event.peer;
            }
            m_peers.insert(event.peer);
            m_untilSnapshot = 0;
        } else if (event.kind == Event::Kind::Left) {
            if (m_lock.enabled && event.peer == m_lock.peer && m_lock.error.empty())
                m_lock.error = "disconnected";
            m_peers.erase(event.peer);
            std::erase_if(m_messages, [&](const Event& item) { return item.peer == event.peer; });
        } else if (!event.data.empty() && m_peers.contains(event.peer)) {
            if (m_lock.enabled) {
                receiveTurn(event);
                continue;
            }
            if (event.data.front() == 'S' && m_role == Role::Client)
                latest = event.data.substr(1);
            if (event.data.front() == 'M' && event.data.size() <= kMaxMessage + 1 &&
                m_messages.size() < 128) {
                event.data.erase(0, 1);
                if (!decode(event.data).is_null())
                    m_messages.push_back(std::move(event));
            }
        }
    }
    if (!latest.empty())
        applySnapshot(world, decode(latest));
}
void Session::endStep(World& world, float dt) {
    if (m_lock.enabled || m_role != Role::Server || m_peers.empty())
        return;
    m_untilSnapshot -= dt;
    if (m_untilSnapshot > 0.000001f)
        return;
    m_untilSnapshot = 1.0f / 20.0f;
    const auto data = snapshot(world);
    for (Peer id : m_peers) {
        if (data.empty() || !m_transport.send(id, data, Delivery::Sequenced))
            log::error("Cannot send snapshot. Check replica IDs, component names and packet size.");
    }
}
bool Session::send(Peer peer, std::string_view data, Delivery delivery) {
    if (m_lock.enabled || data.size() > kMaxMessage || decode(data).is_null())
        return false;
    return m_transport.send(peer, "M" + std::string(data), delivery);
}
std::deque<Event> Session::takeMessages() {
    return std::exchange(m_messages, {});
}
void Session::enableLockstep() {
    if (m_role != Role::Offline && m_peers.empty())
        m_lock.enabled = true;
}

std::string_view Session::turnStatus() const {
    if (!m_lock.enabled)
        return "offline";
    if (!m_lock.error.empty())
        return m_lock.error;
    if (!m_lock.peer)
        return "waiting";
    return m_lock.local ? "submitted" : "open";
}

bool Session::submitTurn(std::string_view input, std::uint32_t checksum) {
    if (turnStatus() != "open" || input.size() > kMaxMessage)
        return false;
    const auto value = decode(input);
    if (value.is_null())
        return false;
    // Canonicalize both local and remote input through the same JSON round trip.
    const auto packet = "L" + Value::array({m_lock.turn, checksum, value}).dump();
    if (packet.size() > kMaxMessage + 64 ||
        !m_transport.send(m_lock.peer, packet, Delivery::Reliable))
        return false;
    m_lock.local = Frame{value.dump(), checksum};
    return true;
}

void Session::receiveTurn(const Event& event) {
    if (!m_lock.error.empty() || event.peer != m_lock.peer)
        return;
    if (event.data == "Lfull" && m_role == Role::Client) {
        m_lock.error = "full";
        return;
    }
    // The other player can finish our current turn before we consume it,
    // but cannot finish the next one without another submission from us.
    if (event.data.front() != 'L' || event.data.size() > kMaxMessage + 64 ||
        m_lock.remote.size() >= 2) {
        m_lock.error = "protocol error";
        return;
    }
    auto packet = decode(std::string_view(event.data).substr(1), 11);
    if (!packet.is_array() || packet.size() != 3 || !packet[0].is_number_unsigned() ||
        packet[0].get<std::uint64_t>() != m_lock.turn + m_lock.remote.size() ||
        !packet[1].is_number_unsigned() ||
        packet[1].get<std::uint64_t>() > std::numeric_limits<std::uint32_t>::max() ||
        packet[2].is_null() || (m_lock.remote.size() == 1 && !m_lock.local)) {
        m_lock.error = "protocol error";
        return;
    }
    m_lock.remote.push_back({packet[2].dump(), packet[1].get<std::uint32_t>()});
}

std::optional<std::array<std::string, 2>> Session::takeTurn() {
    if (!m_lock.error.empty() || !m_lock.local || m_lock.remote.empty())
        return std::nullopt;
    if (m_lock.local->checksum != m_lock.remote.front().checksum) {
        m_lock.error = "desync";
        log::error("Lockstep state mismatch before turn {}", m_lock.turn);
        return std::nullopt;
    }
    std::array<std::string, 2> inputs{std::move(m_lock.local->input),
                                      std::move(m_lock.remote.front().input)};
    if (m_role == Role::Client)
        std::swap(inputs[0], inputs[1]);
    ++m_lock.turn;
    m_lock.local.reset();
    m_lock.remote.pop_front();
    return inputs;
}

void Session::bind(ScriptEngine& scripts) {
    scripts.bind("net", "turn", [this](ScriptCall& call) {
        call.push(static_cast<double>(turn()));
        call.push(turnStatus());
    });
    scripts.bind("net", "submitTurn", [this](ScriptCall& call) {
        auto input = call.json(1);
        const auto checksum = call.number(2);
        call.push(!call.failed() && checksum >= 0 &&
                  checksum <= std::numeric_limits<std::uint32_t>::max() &&
                  std::floor(checksum) == checksum &&
                  submitTurn(input, static_cast<std::uint32_t>(checksum)));
    });
    scripts.bind("net", "takeTurn", [this](ScriptCall& call) {
        if (auto inputs = takeTurn()) {
            call.pushJson((*inputs)[0]);
            call.pushJson((*inputs)[1]);
        } else
            call.pushNil();
    });
    scripts.bind("net", "role", [this](ScriptCall& call) {
        call.push(std::string_view(m_role == Role::Server   ? "server"
                                   : m_role == Role::Client ? "client"
                                                            : "offline"));
    });
    scripts.bind("net", "peers",
                 [this](ScriptCall& call) { call.pushJson(Value(m_peers).dump()); });
    scripts.bind("net", "receive", [this](ScriptCall& call) {
        if (m_messages.empty()) {
            call.pushNil();
            return;
        }
        const auto& event = m_messages.front();
        call.push(static_cast<double>(event.peer));
        call.pushJson(event.data);
        m_messages.pop_front();
    });
    scripts.bind("net", "send", [this](ScriptCall& call) {
        const double id = call.number(1);
        const auto data = call.json(2);
        const bool reliable = call.argCount() < 3 || call.boolean(3);
        call.push(
            id >= 1 && id <= std::numeric_limits<Peer>::max() && std::floor(id) == id &&
            send(static_cast<Peer>(id), data, reliable ? Delivery::Reliable : Delivery::Sequenced));
    });
}
} // namespace net
} // namespace splitter
