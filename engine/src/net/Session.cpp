#include "splitter/net/Session.hpp"
#include "scene/Fields.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/net/Components.hpp"
#include "splitter/script/ScriptEngine.hpp"
#include <algorithm>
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
Value decode(std::string_view text) {
    auto value = Value::parse(text.begin(), text.end(), nullptr, false);
    if (value.is_discarded())
        return nullptr;
    std::vector<std::pair<const Value*, int>> pending{{&value, 0}};
    while (!pending.empty()) {
        auto [node, depth] = pending.back();
        pending.pop_back();
        if (depth > 10)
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

void Session::stop() {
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
            m_peers.insert(event.peer);
            m_untilSnapshot = 0;
        } else if (event.kind == Event::Kind::Left) {
            m_peers.erase(event.peer);
            std::erase_if(m_messages, [&](const Event& item) { return item.peer == event.peer; });
        } else if (!event.data.empty() && m_peers.contains(event.peer)) {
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
    if (m_role != Role::Server || m_peers.empty())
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
    if (data.size() > kMaxMessage || decode(data).is_null())
        return false;
    return m_transport.send(peer, "M" + std::string(data), delivery);
}
std::deque<Event> Session::takeMessages() {
    return std::exchange(m_messages, {});
}
void Session::bind(ScriptEngine& scripts) {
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
