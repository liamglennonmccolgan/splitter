#include <chrono>
#include <doctest/doctest.h>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/net/Components.hpp>
#include <splitter/net/Session.hpp>
#include <thread>
using namespace splitter;
using namespace splitter::net;

TEST_CASE("network sessions are opt-in") {
    Session session;
    World world;
    session.beginStep(world);
    session.endStep(world, 0.016f);
    CHECK(session.role() == Role::Offline);
    CHECK(session.peers().empty());
    CHECK_FALSE(session.send(1, "{}"));
    registerNetworkComponents(world.registry());
    auto e = world.create();
    world.add<Replicated>(e, {"player", {"Transform3D"}});
    CHECK(world.get<Replicated>(e)->id == "player");
}
#ifndef __EMSCRIPTEN__
namespace {
template <typename Predicate> bool waitUntil(Predicate predicate) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    do {
        if (predicate())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}
} // namespace
TEST_CASE("ENet delivers both channels and rejects sends to stale peers") {
    Transport host, client;
    REQUIRE(host.listen("127.0.0.1", 0, false));
    REQUIRE(host.port() != 0);
    REQUIRE(client.connect("127.0.0.1", host.port()));
    Peer local = 0, remote = 0;
    REQUIRE(waitUntil([&] {
        for (auto& e : host.poll())
            if (e.kind == Event::Kind::Joined)
                local = e.peer;
        for (auto& e : client.poll())
            if (e.kind == Event::Kind::Joined)
                remote = e.peer;
        return local && remote;
    }));
    CHECK_FALSE(client.send(remote, std::string(65537, 'x'), Delivery::Reliable));
    REQUIRE(client.send(remote, "order", Delivery::Reliable));
    REQUIRE(client.send(remote, std::string(5000, 'x'), Delivery::Sequenced));
    std::set<std::string> arrived;
    REQUIRE(waitUntil([&] {
        client.poll();
        for (auto& e : host.poll())
            if (e.peer == local)
                arrived.insert(e.data);
        return arrived.size() == 2;
    }));
    CHECK(arrived.contains("order"));
    CHECK(arrived.contains(std::string(5000, 'x')));
    client = Transport{};
    REQUIRE(waitUntil([&] {
        for (auto& e : host.poll())
            if (e.kind == Event::Kind::Left && e.peer == local)
                return true;
        return false;
    }));
    CHECK_FALSE(host.send(local, "order", Delivery::Reliable));
}

TEST_CASE("server snapshots use stable keys and only selected components, including despawn") {
    World server, client;
    Session a, b;
    registerNetworkComponents(server.registry());
    registerNetworkComponents(client.registry());
    client.create("different local order");
    auto x = server.create(), y = client.create();
    for (auto* w : {&server, &client}) {
        auto e = w == &server ? x : y;
        w->add<Replicated>(e, {"ball", {"Transform3D"}, true});
        w->add<Transform3D>(e);
        w->add<Transform2D>(e);
    }
    server.get<Transform3D>(x)->position.x = 17;
    client.get<Transform2D>(y)->position.x = 42;
    REQUIRE(a.host("127.0.0.1", 0));
    REQUIRE(b.join("127.0.0.1", a.port()));
    auto tick = [&] {
        a.beginStep(server);
        a.endStep(server, 0.06f);
        b.beginStep(client);
        b.endStep(client, 0.06f);
    };
    REQUIRE(waitUntil([&] {
        tick();
        return client.get<Transform3D>(y)->position.x == 17;
    }));
    CHECK(client.get<Transform2D>(y)->position.x == 42);
    client.get<Transform3D>(y)->position.x = 99;
    REQUIRE_FALSE(b.peers().empty());
    const auto id = *b.peers().begin();
    CHECK_FALSE(b.send(id, "invalid"));
    CHECK_FALSE(b.send(id, "1e999"));
    REQUIRE(b.send(id, R"({"move":1})"));
    REQUIRE(waitUntil([&] {
        tick();
        return !a.takeMessages().empty();
    }));
    CHECK(server.get<Transform3D>(x)->position.x == 17);
    server.remove<Transform3D>(x);
    REQUIRE(waitUntil([&] {
        tick();
        return !client.get<Transform3D>(y);
    }));
    server.destroy(x);
    CHECK(waitUntil([&] {
        tick();
        return !client.alive(y);
    }));
}

TEST_CASE("a client cannot submit a state packet as server authority") {
    Session server;
    Transport peer;
    World world;
    registerNetworkComponents(world.registry());
    auto e = world.create();
    world.add<Replicated>(e, {"ball", {"Transform3D"}, true});
    REQUIRE(server.host("127.0.0.1", 0, false));
    REQUIRE(peer.connect("127.0.0.1", server.port()));
    REQUIRE(waitUntil([&] {
        server.beginStep(world);
        for (auto& event : peer.poll()) {
            if (event.kind == Event::Kind::Joined) {
                peer.send(event.peer, "S{}", Delivery::Reliable);
                peer.send(event.peer, "M{}", Delivery::Reliable);
            }
        }
        return !server.takeMessages().empty();
    }));
    CHECK(world.alive(e));
}
TEST_CASE("lockstep waits for both players and returns host first even when the guest runs ahead") {
    Session host, guest;
    World a, b;
    REQUIRE(host.host("127.0.0.1", 0, false));
    REQUIRE(guest.join("127.0.0.1", host.port()));
    host.enableLockstep();
    guest.enableLockstep();
    auto tick = [&] {
        host.beginStep(a);
        guest.beginStep(b);
    };
    REQUIRE(waitUntil([&] {
        tick();
        return host.turnStatus() == "open" && guest.turnStatus() == "open";
    }));
    CHECK_FALSE(host.submitTurn("null", 0));
    CHECK_FALSE(host.submitTurn(std::string(4097, '1'), 0));
    REQUIRE(host.submitTurn("[1]", 42));
    CHECK_FALSE(host.submitTurn("[2]", 42));
    for (int i = 0; i < 5; ++i)
        tick();
    CHECK_FALSE(guest.takeTurn());
    CHECK_FALSE(host.takeTurn());
    REQUIRE(guest.submitTurn("[3]", 42));
    std::optional<std::array<std::string, 2>> inputs;
    REQUIRE(waitUntil([&] {
        tick();
        inputs = guest.takeTurn();
        return inputs.has_value();
    }));
    CHECK((*inputs)[0] == "[1]");
    CHECK((*inputs)[1] == "[3]");
    REQUIRE(guest.submitTurn("{}", 99));
    for (int i = 0; i < 5; ++i)
        tick();
    REQUIRE(waitUntil([&] {
        tick();
        auto result = host.takeTurn();
        return result == inputs;
    }));
    CHECK(host.turn() == 1);
    CHECK_FALSE(host.takeTurn());
    REQUIRE(host.submitTurn("{}", 100));
    REQUIRE(waitUntil([&] {
        tick();
        host.takeTurn();
        guest.takeTurn();
        return host.turnStatus() == "desync" && guest.turnStatus() == "desync";
    }));
    CHECK(guest.turn() == 1);
    CHECK(host.turn() == 1);
    CHECK_FALSE(guest.submitTurn("{}", 100));
}

TEST_CASE("lockstep rejects extra players and freezes a disconnected match") {
    Session host, guest, extra;
    World world;
    REQUIRE(host.host("127.0.0.1", 0, false));
    host.enableLockstep();
    REQUIRE(guest.join("127.0.0.1", host.port()));
    guest.enableLockstep();
    REQUIRE(waitUntil([&] {
        host.beginStep(world);
        guest.beginStep(world);
        return host.turnStatus() == "open";
    }));
    REQUIRE(extra.join("127.0.0.1", host.port()));
    extra.enableLockstep();
    REQUIRE(waitUntil([&] {
        host.beginStep(world);
        extra.beginStep(world);
        return extra.turnStatus() == "full";
    }));
    CHECK(host.peers().size() == 1);
    guest.stop();
    REQUIRE(waitUntil([&] {
        host.beginStep(world);
        return host.turnStatus() == "disconnected";
    }));
    CHECK_FALSE(host.submitTurn("{}", 0));
    host.stop();
    CHECK(host.turnStatus() == "offline");
}
#endif
