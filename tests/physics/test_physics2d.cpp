#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/physics/Physics2D.hpp>
#include <splitter/render/Components.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace splitter;

namespace {

constexpr float kDt = 1.0f / 60.0f;

Entity ground(World& world, float y = 0.0f) {
    const Entity e = world.create("ground");
    Transform2D t;
    t.position = {0.0f, y - 0.5f};
    world.add<Transform2D>(e, t);
    Collider2D c;
    c.size = {40.0f, 1.0f};
    world.add<Collider2D>(e, c);
    return e;
}

Entity boxAt(World& world, Vec2 position) {
    const Entity e = world.create("box");
    Transform2D t;
    t.position = position;
    world.add<Transform2D>(e, t);
    world.add<Collider2D>(e);
    world.add<RigidBody2D>(e);
    return e;
}

void run(PhysicsWorld2D& physics, World& world, int steps) {
    for (int i = 0; i < steps; ++i) {
        physics.step(world, kDt);
    }
}

} // namespace

TEST_CASE("2D physics components are registered for scene files and scripts") {
    World world;
    registerPhysics2DComponents(world.registry());
    CHECK(world.registry().find("Collider2D") != nullptr);
    CHECK(world.registry().find("RigidBody2D") != nullptr);
}

TEST_CASE("a 2D box falls, lands, and reports the contact") {
    World world;
    PhysicsWorld2D physics;
    const Entity floor = ground(world);
    const Entity box = boxAt(world, {0.0f, 4.0f});
    bool touched = false;
    for (int i = 0; i < 180; ++i) {
        physics.step(world, kDt);
        for (const ContactEvent& c : physics.contacts()) {
            touched = touched || (c.a == floor && c.b == box) || (c.a == box && c.b == floor);
        }
    }
    CHECK(touched);
    CHECK(physics.bodyCount() == 2);
    CHECK(world.get<Transform2D>(box)->position.y == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(std::abs(world.get<RigidBody2D>(box)->velocity.y) < 0.05f);
}

TEST_CASE("2D bodies rotate unless locked, and can be teleported and given velocity") {
    World world;
    PhysicsWorld2D physics;
    physics.setGravity({});
    const Entity spinner = boxAt(world, {0.0f, 0.0f});
    const Entity locked = boxAt(world, {5.0f, 0.0f});
    world.get<RigidBody2D>(locked)->lockRotation = true;
    physics.step(world, kDt);
    physics.addImpulse(spinner, {0.0f, 1.0f}, Vec2{0.5f, 0.0f}); // off-center: spins
    physics.addImpulse(locked, {0.0f, 1.0f}, Vec2{5.5f, 0.0f});
    run(physics, world, 30);
    CHECK(std::abs(world.get<Transform2D>(spinner)->rotation) > 0.1f);
    CHECK(world.get<Transform2D>(locked)->rotation == 0.0f);

    world.get<Transform2D>(locked)->position = {-10.0f, 0.0f};
    world.get<RigidBody2D>(locked)->velocity = {2.0f, 0.0f};
    run(physics, world, 60);
    CHECK(world.get<Transform2D>(locked)->position.x == doctest::Approx(-8.0f).epsilon(0.02));
}

TEST_CASE("tilemap colliders make every solid tile solid") {
    World world;
    PhysicsWorld2D physics;
    const Entity level = world.create("level");
    Transform2D lt;
    lt.position = {0.0f, 4.0f}; // top-left corner
    world.add<Transform2D>(level, lt);
    Tilemap map;
    map.palette = "#";
    map.solid = "#";
    map.rows = {"#......#", "#......#", "#..##..#", "########"};
    world.add<Tilemap>(level, map);
    Collider2D tiles;
    tiles.shape = "tilemap";
    world.add<Collider2D>(level, tiles);

    // A ball dropped over the bump lands on it; one dropped beside it lands on the floor.
    auto ballAt = [&](Vec2 p) {
        const Entity e = world.create("ball");
        Transform2D t;
        t.position = p;
        world.add<Transform2D>(e, t);
        Collider2D c;
        c.shape = "circle";
        c.radius = 0.25f;
        world.add<Collider2D>(e, c);
        world.add<RigidBody2D>(e);
        return e;
    };
    const Entity onBump = ballAt({4.0f, 5.0f});
    const Entity onFloor = ballAt({1.5f, 5.0f});
    run(physics, world, 180);
    CHECK(world.get<Transform2D>(onBump)->position.y == doctest::Approx(2.25f).epsilon(0.02));
    CHECK(world.get<Transform2D>(onFloor)->position.y == doctest::Approx(1.25f).epsilon(0.02));

    // Editing the map rebuilds its collision.
    world.get<Tilemap>(level)->rows[2] = "#......#";
    run(physics, world, 120);
    CHECK(world.get<Transform2D>(onBump)->position.y < 1.5f);
}

TEST_CASE("2D ray casts skip triggers and the ignored entity; triggers see bodies") {
    World world;
    PhysicsWorld2D physics;
    const Entity floor = ground(world);
    const Entity wall = world.create("wall");
    Transform2D wt;
    wt.position = {5.0f, 1.0f};
    world.add<Transform2D>(wall, wt);
    Collider2D wc;
    wc.size = {1.0f, 2.0f};
    world.add<Collider2D>(wall, wc);
    const Entity zone = world.create("zone");
    Transform2D zt;
    zt.position = {2.0f, 1.0f};
    world.add<Transform2D>(zone, zt);
    Collider2D trigger;
    trigger.trigger = true;
    trigger.size = {1.0f, 2.0f};
    world.add<Collider2D>(zone, trigger);
    physics.step(world, kDt);

    auto hit = physics.raycast({0.0f, 1.0f}, {1.0f, 0.0f}, 50.0f);
    REQUIRE(hit);
    CHECK(hit->entity == wall);
    CHECK(hit->distance == doctest::Approx(4.5f).epsilon(0.01));
    CHECK(hit->normal.x == doctest::Approx(-1.0f));
    auto down = physics.raycast({5.0f, 5.0f}, {0.0f, -1.0f}, 50.0f, wall);
    REQUIRE(down);
    CHECK(down->entity == floor);
    CHECK_FALSE(physics.raycast({0.0f, 1.0f}, {-1.0f, 0.0f}, 50.0f));

    const auto near = physics.overlapCircle({2.0f, 1.0f}, 0.2f);
    CHECK(std::find(near.begin(), near.end(), zone) != near.end());

    // A box sliding through the trigger is reported.
    const Entity box = boxAt(world, {0.0f, 0.5f});
    world.get<Collider2D>(box)->friction = 0.0f;
    world.get<RigidBody2D>(box)->velocity = {4.0f, 0.0f};
    bool entered = false;
    for (int i = 0; i < 60 && !entered; ++i) {
        physics.step(world, kDt);
        for (const ContactEvent& c : physics.contacts()) {
            entered = entered || (c.a == zone && c.b == box) || (c.a == box && c.b == zone);
        }
    }
    CHECK(entered);
}

TEST_CASE("2D kinematic platforms carry bodies") {
    World world;
    PhysicsWorld2D physics;
    const Entity lift = world.create("lift");
    world.add<Transform2D>(lift);
    Collider2D c;
    c.size = {3.0f, 0.5f};
    world.add<Collider2D>(lift, c);
    RigidBody2D kinematic;
    kinematic.motion = "kinematic";
    world.add<RigidBody2D>(lift, kinematic);
    const Entity box = boxAt(world, {0.0f, 0.75f});
    run(physics, world, 30);
    for (int i = 0; i < 60; ++i) {
        world.get<Transform2D>(lift)->position.y += 2.0f / 60.0f;
        physics.step(world, kDt);
    }
    CHECK(world.get<Transform2D>(box)->position.y == doctest::Approx(2.75f).epsilon(0.03));
}
