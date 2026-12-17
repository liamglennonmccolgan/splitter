#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/kits/platformer/Platformer.hpp>
#include <splitter/platform/Input.hpp>
#include <splitter/render/Components.hpp>

#include <doctest/doctest.h>

using namespace splitter;
using namespace splitter::platformer;

namespace {
constexpr float kDt = 1.0f / 60.0f;

/// A 10x5 room: floor on the bottom row, a wall at column 6.
Entity makeRoom(World& world) {
    const Entity room = world.create("room");
    Transform2D t;
    t.position = {0.0f, 5.0f}; // top-left corner; the floor's top is at y = 1
    world.add<Transform2D>(room, t);
    Tilemap map;
    map.palette = "#";
    map.solid = "#";
    map.rows = {"..........", "......#...", "......#...", "......#...", "##########"};
    world.add<Tilemap>(room, map);
    return room;
}

Entity makePlayer(World& world, Vec2 position) {
    const Entity e = world.create("player");
    Transform2D t;
    t.position = position;
    world.add<Transform2D>(e, t);
    world.add<TileCollider>(e, {{0.8f, 0.8f}});
    world.add<TileBody>(e);
    world.add<PlatformerController>(e);
    return e;
}

void step(World& world, Input& input, int steps) {
    for (int i = 0; i < steps; ++i) {
        updateControllers(world, input, kDt);
        moveBodies(world, kDt);
        input.endStep();
    }
}

Input platformerInput() {
    Input input;
    input.setActionMap(*ActionMap::fromJson(
        R"({"actions": {"left": ["Key:A"], "right": ["Key:D"], "jump": ["Key:Space"]}})"));
    return input;
}
} // namespace

TEST_CASE("bodies fall onto solid tiles and stand on them") {
    World world;
    makeRoom(world);
    Input input = platformerInput();
    const Entity p = makePlayer(world, {2.0f, 3.0f});

    step(world, input, 120);
    const auto& t = *world.get<Transform2D>(p);
    CHECK(t.position.y == doctest::Approx(1.4f).epsilon(0.01)); // floor top + half height
    CHECK(world.get<TileBody>(p)->grounded);
}

TEST_CASE("walls stop horizontal movement") {
    World world;
    makeRoom(world);
    Input input = platformerInput();
    const Entity p = makePlayer(world, {2.0f, 1.5f});
    input.setKey(Key::D, true);
    step(world, input, 120);
    const float x = world.get<Transform2D>(p)->position.x;
    CHECK(x == doctest::Approx(6.0f - 0.4f).epsilon(0.01)); // wall's left edge minus half width
    CHECK(world.get<TileBody>(p)->onWall);
}

TEST_CASE("a buffered jump fires on landing and reaches the expected height") {
    World world;
    makeRoom(world);
    Input input = platformerInput();
    const Entity p = makePlayer(world, {2.0f, 1.5f});
    step(world, input, 30); // settle

    input.setKey(Key::Space, true);
    step(world, input, 1);
    CHECK(world.get<PlatformerController>(p)->jumped);
    float peak = 0.0f;
    for (int i = 0; i < 90; ++i) {
        step(world, input, 1);
        peak = std::max(peak, world.get<Transform2D>(p)->position.y);
    }
    // v^2 / 2g with the default tuning, about 2.2 units above the standing height.
    CHECK(peak - 1.4f == doctest::Approx(13.0f * 13.0f / (2.0f * 38.0f)).epsilon(0.05));
    CHECK(world.get<TileBody>(p)->grounded);
}

TEST_CASE("collider boxes overlap only when they touch") {
    CHECK(overlaps({0, 0, 1, 1}, {0.5f, 0.5f, 1, 1}));
    CHECK_FALSE(overlaps({0, 0, 1, 1}, {1.0f, 0.0f, 1, 1}));
    CHECK_FALSE(overlaps({}, {0, 0, 1, 1}));
}
