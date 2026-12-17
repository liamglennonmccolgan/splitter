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
