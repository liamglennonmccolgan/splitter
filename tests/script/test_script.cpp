#include "TestUtil.hpp"

#include <splitter/assets/AssetManager.hpp>
#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/platform/Input.hpp>
#include <splitter/script/ScriptEngine.hpp>

#include <doctest/doctest.h>

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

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

        local function near(a, b) return math.abs(a - b) < 0.001 end
        local half = math3d.axisAngle({x = 0, y = 2, z = 0}, math.pi / 4)
        local whole = math3d.multiply(half, half)
        assert(near(math3d.forward(whole).x, f.x) and near(math3d.forward(whole).z, f.z))
        local none = math3d.multiply(whole, math3d.inverse(whole))
        assert(near(math.abs(none.w), 1))
        local mid = math3d.slerp({x = 0, y = 0, z = 0, w = 1}, whole, 0.5)
        assert(near(math3d.forward(mid).x, math3d.forward(half).x))
        for _, to in ipairs({{x = 1, y = 0, z = 0}, {x = 0, y = -3, z = 0}, {x = 0.1, y = 1, z = 0}}) do
          local v = math3d.rotate(math3d.between({x = 0, y = 1, z = 0}, to), {x = 0, y = 1, z = 0})
          local size = math.sqrt(to.x * to.x + to.y * to.y + to.z * to.z)
          assert(near(v.x, to.x / size) and near(v.y, to.y / size) and near(v.z, to.z / size))
        end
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

TEST_CASE("number lists pass straight between Lua and native functions") {
    Fixture f("script-numbers");
    std::vector<double> any;
    std::array<double, 4> four{};
    std::array<float, 2> two{};
    std::optional<std::vector<double>> weights;
    f.scripts.bind("test", "any", [&](ScriptCall& call) {
        any = call.numbers(1);
        call.push(any);
    });
    f.scripts.bind("test", "four", [&](ScriptCall& call) {
        if (call.numbers(1, four) && call.numbers(2, two)) {
            call.push(four);
            call.push(two);
        }
    });
    f.scripts.bind("test", "options", [&](ScriptCall& call) {
        weights = call.optNumbers(1, "weights");
        call.push(weights.has_value());
    });
    CHECK(f.scripts.run(R"(
        local back = test.any({0.1, -2, 3e300, 1/0})
        assert(#back == 4 and back[1] == 0.1 and back[2] == -2)
        assert(back[3] == 3e300 and back[4] == 1/0)
        assert(#test.any({}) == 0)
        local nan = test.any({0/0})[1]
        assert(nan ~= nan)
        local a, b = test.four({1, 2, 3, 4}, {0.5, 0.25})
        assert(#a == 4 and a[4] == 4 and #b == 2 and b[2] == 0.25)
        assert(test.options({weights = {1, 2}}))
        assert(not test.options({}) and not test.options())

        local function refuses(message, fn, ...)
          local ok, err = pcall(fn, ...)
          assert(not ok and err:find(message, 1, true), tostring(err))
        end
        refuses("argument 1 must be a list of numbers", test.any, "1, 2")
        refuses("item 2 is a string", test.any, {1, "2"})
        refuses("item 2 is a nil", test.any, {1, nil, 3})
        refuses("argument 1 must be a list of 4 numbers, but has 3", test.four, {1, 2, 3}, {1, 2})
        refuses("argument 2 must be a list of 2 numbers", test.four, {1, 2, 3, 4})
        refuses("option 'weights' must be a list of numbers", test.options, {weights = 1})
        -- Lists are read raw, so a script's metamethods cannot raise an error through C++.
        refuses("must be a list of 4 numbers", test.four,
                setmetatable({}, {__index = error, __len = error}), {1, 2})
    )"));
    CHECK(four == std::array<double, 4>{1.0, 2.0, 3.0, 4.0});
    CHECK(two == std::array<float, 2>{0.5f, 0.25f});
    CHECK(f.scripts.errorCount() == 0);
}

TEST_CASE("native functions build tables and lists without JSON") {
    Fixture f("script-tables");
    const Entity hero = f.world.create("hero");
    f.scripts.bind("test", "table", [&](ScriptCall& call) {
        call.push("first");
        ScriptTable out = call.pushTable();
        out.set("entity", hero).set("nobody", kNullEntity).set("count", 3).set("half", 0.5f);
        out.set("on", true).set("name", "text").set("point", Vec3{1.0f, 2.0f, 3.0f});
        out.set("numbers", std::vector<double>{1.0, 2.5});
        out.set("rows", [&] {
            call.pushList(3, [&](std::size_t row) {
                call.pushList(row, [&](std::size_t i) { call.push(row * 10 + i); });
            });
        });
        out.set("nested", [&] { call.pushTable().set("deep", "yes"); });
        out.set("nothing", [] {});
        out.set("last", [&] {
            call.push(1);
            call.push(2);
        });
        call.push(7);
    });
    f.scripts.bind("test", "words", [](ScriptCall& call) { call.push(call.strings(1)); });
    f.scripts.bind("test", "fails", [](ScriptCall& call) {
        call.pushTable().set(
            "list", [&] { call.pushList(2, [&](std::size_t) { call.fail("no such thing"); }); });
    });
    // As deep as Lua's stack has to grow for.
    f.scripts.bind("test", "deep", [](ScriptCall& call) {
        const std::function<void(int)> nest = [&](int left) {
            call.pushList(1, [&](std::size_t) { left > 0 ? nest(left - 1) : call.push(1); });
        };
        nest(200);
    });
    CHECK(f.scripts.run(R"(
        local first, t, seven = test.table()
        assert(first == "first" and seven == 7)
        assert(t.entity == world.find("hero") and t.nobody == nil)
        assert(math.type(t.count) == "integer" and t.count == 3 and t.half == 0.5)
        assert(t.on == true and t.name == "text" and t.point.z == 3)
        assert(#t.numbers == 2 and t.numbers[2] == 2.5)
        assert(#t.rows == 3 and #t.rows[1] == 0 and t.rows[3][2] == 21)
        assert(t.nested.deep == "yes" and t.nothing == nil and t.last == 1)
        local words = test.words({"a", "", "c"})
        assert(#words == 3 and words[2] == "" and words[3] == "c")
        assert(not pcall(test.words, {"a", 1}) and not pcall(test.words, "a"))
        local ok, err = pcall(test.fails)
        assert(not ok and err:find("no such thing", 1, true))
        local deep, levels = test.deep(), 0
        while type(deep) == "table" do deep, levels = deep[1], levels + 1 end
        assert(levels == 201 and deep == 1)
    )"));
    CHECK(f.scripts.errorCount() == 0);
}

TEST_CASE("scripts that spawn many others while they run stay intact") {
    Fixture f("script-spawns");
    f.dir.write("scripts/leaf.lua", R"(
        local L = {}
        function L:start() leaves = (leaves or 0) + 1 end
        function L:onLoad(state) loaded = state.n end
        return L
    )");
    f.dir.write("scripts/tree.lua", R"(
        local T = {}
        function T:start()
          for i = 1, 500 do world.set(world.spawn(), "Script", {path = "scripts/leaf.lua"}) end
          self.ok = true
        end
        function T:onLoad(state) assert(self.ok) loaded = state.n end
        function T:update() assert(self.ok) end
        return T
    )");
    const Entity tree = f.world.create("tree");
    f.world.add<Script>(tree).path = "scripts/tree.lua";
    f.scripts.restoreState(tree, R"({"n": 7})");
    for (int i = 0; i < 3; ++i) {
        f.scripts.update(0.1f);
    }
    CHECK(f.scripts.run("assert(leaves == 500 and loaded == 7)"));
    CHECK(f.scripts.errorCount() == 0);
}

TEST_CASE("components registered after a script looked for them are found") {
    struct Late {
        float value = 3.0f;
    };
    Fixture f("script-late");
    f.world.create("e");
    CHECK(f.scripts.run("assert(not world.has(world.find('e'), 'Late'))"));
    f.world.registry().add<Late>("Late").field("value", &Late::value);
    CHECK(f.scripts.run(R"(
        local e = world.find("e")
        world.set(e, "Late", {})
        assert(world.get(e, "Late").value == 3 and world.has(e, "Late"))
    )"));
    CHECK(f.scripts.errorCount() == 0);
}
