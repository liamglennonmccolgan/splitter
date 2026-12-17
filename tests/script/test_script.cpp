#include "TestUtil.hpp"

#include <splitter/assets/AssetManager.hpp>
#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/platform/Input.hpp>
#include <splitter/script/ScriptEngine.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {
struct Fixture {
    explicit Fixture(const std::string& name)
        : dir(name), assets(dir.path()), scripts(world, input, assets) {
        registerScriptComponents(world.registry());
    }
    test::TempDir dir;
    World world;
    Input input;
    AssetManager assets;
    ScriptEngine scripts;
};
} // namespace

TEST_CASE("scripts read and write components through the registry") {
    Fixture f("script-world");
    const Entity hero = f.world.create("hero");
    Transform2D t;
    t.position = {1.0f, 2.0f};
    f.world.add<Transform2D>(hero, t);

    CHECK(f.scripts.run(R"(
        local e = world.find("hero")
        local t = world.get(e, "Transform2D")
        assert(t.position.x == 1 and t.position.y == 2)
        world.set(e, "Transform2D", {position = {x = 5}})  -- partial update keeps y
        local other = world.spawn("other")
        world.set(other, "Transform2D", {rotation = math.pi})
        assert(world.name(other) == "other")
        assert(#world.each("Transform2D") == 2)
    )"));
    CHECK(f.world.get<Transform2D>(hero)->position == Vec2{5.0f, 2.0f});
    const Entity other = f.world.findByName("other");
    REQUIRE(f.world.has<Transform2D>(other));
    CHECK(f.world.get<Transform2D>(other)->rotation == doctest::Approx(kPi));
    CHECK(f.scripts.errorCount() == 0);
}

TEST_CASE("script errors are reported, not fatal") {
    Fixture f("script-errors");
    CHECK_FALSE(f.scripts.run("world.set(1, 'Nope', {})"));
    CHECK_FALSE(f.scripts.run("this is not lua"));
    const Entity e = f.world.create();
    f.world.add<Transform2D>(e);
    CHECK_FALSE(f.scripts.run("world.set(" + std::to_string(e.toBits()) +
                              ", 'Transform2D', {position = 'up'})"));
    CHECK(f.scripts.errorCount() == 3);
}

TEST_CASE("the sandbox has no file or OS access") {
    Fixture f("script-sandbox");
    CHECK(f.scripts.run("assert(io == nil and os == nil and dofile == nil and loadfile == nil)"));
}

TEST_CASE("native functions bound from C++ are callable from Lua") {
    Fixture f("script-bind");
    double received = 0;
    f.scripts.bind("game", "double", [&](ScriptCall& call) {
        received = call.number(1);
        call.push(received * 2);
    });
    CHECK(f.scripts.run("assert(game.double(21) == 42)"));
    CHECK(received == 21);
    CHECK_FALSE(f.scripts.run("game.double('x')"));
}

TEST_CASE("script components run start then update, and reload keeping state") {
    Fixture f("script-component");
    f.dir.write("scripts/counter.lua", R"(
        local Counter = {}
        function Counter:start() self.count = 0 end
        function Counter:update(dt) self.count = self.count + 1
            world.set(self.entity, "Transform2D", {position = {x = self.count}}) end
        return Counter)");
    const Entity e = f.world.create();
    f.world.add<Transform2D>(e);
    f.world.add<Script>(e, {"scripts/counter.lua"});

    f.scripts.update(0.1f); // start
    f.scripts.update(0.1f);
    f.scripts.update(0.1f);
    CHECK(f.world.get<Transform2D>(e)->position.x == 2.0f);

    // New code, same instance: the count carries on and now goes up by 10.
    f.dir.write("scripts/counter.lua", R"(
        local Counter = {}
        function Counter:update(dt) self.count = self.count + 10
            world.set(self.entity, "Transform2D", {position = {x = self.count}}) end
        return Counter)");
    f.dir.touchLater("scripts/counter.lua");
    CHECK(f.assets.pollChanges() == 1);
    f.scripts.update(0.1f);
    CHECK(f.world.get<Transform2D>(e)->position.x == 12.0f);
    CHECK(f.scripts.errorCount() == 0);
}

TEST_CASE("require loads shared modules from the assets folder") {
    Fixture f("script-require");
    f.dir.write("scripts/util.lua", "return { add = function(a, b) return a + b end }");
    CHECK(f.scripts.run(R"(
        local util = require("scripts/util.lua")
        assert(util.add(2, 3) == 5)
        assert(require("scripts/util.lua") == util))"));
}

TEST_CASE("scripts read and write 3D transforms and use math3d") {
    Fixture f("script-3d");
    const Entity box = f.world.create("box");
    f.world.add<Transform3D>(box);

    CHECK(f.scripts.run(R"(
        local e = world.find("box")
        local t = world.get(e, "Transform3D")
        assert(t.position.z == 0 and t.rotation.w == 1 and t.scale.y == 1)
        local q = math3d.euler(0, math.pi / 2)        -- turn left
        local f = math3d.forward(q)
        assert(math.abs(f.x + 1) < 1e-5 and math.abs(f.z) < 1e-5)
        local pitch, yaw = math3d.toEuler(q)
        assert(math.abs(yaw - math.pi / 2) < 1e-5 and math.abs(pitch) < 1e-5)
        local look = math3d.lookAt({x = 0, y = 0, z = 0}, {x = 0, y = 0, z = 5})
        assert(math3d.forward(look).z > 0.99)
        world.set(e, "Transform3D", {position = {y = 3}, rotation = q})
    )"));
    const auto* t = f.world.get<Transform3D>(box);
    CHECK(t->position.y == doctest::Approx(3.0f));
    CHECK(t->forward().x == doctest::Approx(-1.0f));
    CHECK_FALSE(f.scripts.run("math3d.rotate(1, 2)"));
}

TEST_CASE("send calls an event method such as onContact on a started script") {
    Fixture f("script-send");
    f.dir.write("scripts/touchy.lua", R"(
        local Touchy = {}
        function Touchy:onContact(other)
            world.set(self.entity, "Transform2D", {position = {x = world.name(other) == "rock" and 1 or -1}})
        end
        return Touchy)");
    const Entity e = f.world.create();
    f.world.add<Transform2D>(e);
    f.world.add<Script>(e, {"scripts/touchy.lua"});
    const Entity rock = f.world.create("rock");

    f.scripts.send(e, "onContact", rock); // not started yet: ignored
    CHECK(f.world.get<Transform2D>(e)->position.x == 0.0f);
    f.scripts.update(0.1f);
    f.scripts.send(e, "onContact", rock);
    CHECK(f.world.get<Transform2D>(e)->position.x == 1.0f);
    f.scripts.send(e, "onMissing", rock); // no such method: ignored
    f.scripts.send(rock, "onContact", e); // no script: ignored
    CHECK(f.scripts.errorCount() == 0);
}

TEST_CASE("native functions can return lists of entities and read colors") {
    Fixture f("script-lists");
    const Entity a = f.world.create("a");
    const Entity b = f.world.create("b");
    f.scripts.bind("test", "pair", [&](ScriptCall& call) { call.push(std::vector<Entity>{a, b}); });
    Color seen;
    f.scripts.bind("test", "color", [&](ScriptCall& call) { seen = call.color(1); });
    CHECK(f.scripts.run(R"(
        local list = test.pair()
        assert(#list == 2 and world.name(list[1]) == "a" and world.name(list[2]) == "b")
        test.color({r = 0.5, g = 0.25})
    )"));
    CHECK(seen.r == 0.5f);
    CHECK(seen.g == 0.25f);
    CHECK(seen.b == 1.0f);
    CHECK(seen.a == 1.0f);
}
