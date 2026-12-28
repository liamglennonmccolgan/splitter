#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/physics/Physics.hpp>

#include <doctest/doctest.h>

#include <algorithm>

using namespace splitter;

namespace {

constexpr float kDt = 1.0f / 60.0f;

Entity floorAt(World& world, float y = 0.0f) {
    const Entity floor = world.create("floor");
    Transform3D t;
    t.position = {0.0f, y - 0.5f, 0.0f};
    world.add<Transform3D>(floor, t);
    Collider c;
    c.size = {40.0f, 1.0f, 40.0f};
    world.add<Collider>(floor, c);
    return floor;
}

Entity crateAt(World& world, Vec3 position) {
    const Entity crate = world.create("crate");
    Transform3D t;
    t.position = position;
    world.add<Transform3D>(crate, t);
    world.add<Collider>(crate);
    world.add<RigidBody>(crate);
    return crate;
}

void run(PhysicsWorld& physics, World& world, int steps) {
    for (int i = 0; i < steps; ++i) {
        physics.step(world, kDt);
    }
}

} // namespace

TEST_CASE("physics components are registered for scene files and scripts") {
    World world;
    registerPhysicsComponents(world.registry());
    CHECK(world.registry().find("Collider") != nullptr);
    CHECK(world.registry().find("RigidBody") != nullptr);
    const auto* cc = world.registry().find("CharacterController");
    REQUIRE(cc != nullptr);
    REQUIRE(cc->field("maxSlope") != nullptr);
    CHECK(cc->field("maxSlope")->type == FieldType::Angle);
}

TEST_CASE("a dynamic box falls and comes to rest on a static floor") {
    World world;
    PhysicsWorld physics;
    floorAt(world);
    const Entity crate = crateAt(world, {0.0f, 5.0f, 0.0f});

    physics.step(world, kDt);
    CHECK(physics.bodyCount() == 2);
    CHECK(world.get<Transform3D>(crate)->position.y < 5.0f);
    CHECK(world.get<RigidBody>(crate)->velocity.y < 0.0f);

    run(physics, world, 180);
    const auto& t = *world.get<Transform3D>(crate);
    CHECK(t.position.y == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(std::abs(world.get<RigidBody>(crate)->velocity.y) < 0.05f);
}

TEST_CASE("contacts report the moment two bodies start touching") {
    World world;
    PhysicsWorld physics;
    const Entity floor = floorAt(world);
    const Entity crate = crateAt(world, {0.0f, 1.0f, 0.0f});
    bool touched = false;
    for (int i = 0; i < 60 && !touched; ++i) {
        physics.step(world, kDt);
        for (const ContactEvent& c : physics.contacts()) {
            touched = touched || ((c.a == floor && c.b == crate) || (c.a == crate && c.b == floor));
        }
    }
    CHECK(touched);
}

TEST_CASE("game code can teleport bodies and set their velocity") {
    World world;
    PhysicsWorld physics;
    physics.setGravity({});
    const Entity crate = crateAt(world, {0.0f, 0.0f, 0.0f});
    run(physics, world, 2);
    world.get<Transform3D>(crate)->position = {10.0f, 0.0f, 0.0f};
    world.get<RigidBody>(crate)->velocity = {0.0f, 0.0f, -6.0f};
    run(physics, world, 30);
    const auto& t = *world.get<Transform3D>(crate);
    CHECK(t.position.x == doctest::Approx(10.0f));
    CHECK(t.position.z == doctest::Approx(-3.0f).epsilon(0.05));
}

TEST_CASE("removing a collider or destroying the entity removes its body") {
    World world;
    PhysicsWorld physics;
    floorAt(world);
    const Entity a = crateAt(world, {0.0f, 3.0f, 0.0f});
    const Entity b = crateAt(world, {3.0f, 3.0f, 0.0f});
    physics.step(world, kDt);
    CHECK(physics.bodyCount() == 3);
    world.remove<Collider>(a);
    world.destroy(b);
    physics.step(world, kDt);
    CHECK(physics.bodyCount() == 1);
    physics.clear();
    CHECK(physics.bodyCount() == 0);
}

TEST_CASE("ray casts hit the nearest solid body, skipping triggers and the ignored entity") {
    World world;
    PhysicsWorld physics;
    const Entity floor = floorAt(world);
    const Entity crate = crateAt(world, {0.0f, 0.5f, -5.0f});
    world.get<RigidBody>(crate)->motion = "static";
    const Entity zone = world.create("zone");
    Transform3D zt;
    zt.position = {0.0f, 0.5f, -2.0f};
    world.add<Transform3D>(zone, zt);
    Collider trigger;
    trigger.trigger = true;
    world.add<Collider>(zone, trigger);
    physics.step(world, kDt);

    auto hit = physics.raycast({0.0f, 0.5f, 0.0f}, {0.0f, 0.0f, -1.0f}, 100.0f);
    REQUIRE(hit);
    CHECK(hit->entity == crate);
    CHECK(hit->distance == doctest::Approx(4.5f).epsilon(0.01));
    CHECK(hit->normal.z == doctest::Approx(1.0f).epsilon(0.01));

    auto down = physics.raycast({0.0f, 0.5f, -5.0f}, {0.0f, -1.0f, 0.0f}, 100.0f, crate);
    REQUIRE(down);
    CHECK(down->entity == floor);
    CHECK(down->point.y == doctest::Approx(0.0f).epsilon(0.01));

    CHECK_FALSE(physics.raycast({0.0f, 0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, 100.0f));

    const auto near = physics.overlapSphere({0.0f, 0.5f, -2.0f}, 0.3f);
    CHECK(std::find(near.begin(), near.end(), zone) != near.end());
}

TEST_CASE("impulses push dynamic bodies") {
    World world;
    PhysicsWorld physics;
    physics.setGravity({});
    const Entity crate = crateAt(world, {});
    RigidBody& rb = *world.get<RigidBody>(crate);
    rb.mass = 2.0f;
    physics.step(world, kDt);
    physics.addImpulse(crate, {4.0f, 0.0f, 0.0f});
    physics.step(world, kDt);
    CHECK(world.get<RigidBody>(crate)->velocity.x == doctest::Approx(2.0f).epsilon(0.05));
}

TEST_CASE("a character walks, is stopped by walls, and jumps only from the ground") {
    World world;
    PhysicsWorld physics;
    floorAt(world);
    const Entity wall = world.create("wall");
    Transform3D wt;
    wt.position = {5.0f, 1.5f, 0.0f};
    world.add<Transform3D>(wall, wt);
    Collider wc;
    wc.size = {1.0f, 3.0f, 10.0f};
    world.add<Collider>(wall, wc);

    const Entity player = world.create("player");
    Transform3D pt;
    pt.position = {0.0f, 0.5f, 0.0f};
    world.add<Transform3D>(player, pt);
    world.add<CharacterController>(player);

    run(physics, world, 60);
    CHECK(world.get<CharacterController>(player)->onGround);
    CHECK(world.get<Transform3D>(player)->position.y == doctest::Approx(0.0f).epsilon(0.05));

    // Walk into the wall: stopped at its face, minus the capsule radius.
    for (int i = 0; i < 180; ++i) {
        world.get<CharacterController>(player)->move = {4.0f, 0.0f, 0.0f};
        physics.step(world, kDt);
    }
    const float x = world.get<Transform3D>(player)->position.x;
    CHECK(x > 3.9f);
    CHECK(x < 4.5f - 0.35f);

    world.get<CharacterController>(player)->move = {};
    world.get<CharacterController>(player)->jump = true;
    physics.step(world, kDt);
    CHECK_FALSE(world.get<CharacterController>(player)->jump);
    float peak = 0.0f;
    bool airborne = false;
    for (int i = 0; i < 30; ++i) {
        physics.step(world, kDt);
        peak = std::max(peak, world.get<Transform3D>(player)->position.y);
        airborne = airborne || !world.get<CharacterController>(player)->onGround;
    }
    CHECK(airborne);
    CHECK(peak > 1.0f); // v^2 / 2g = 25 / 19.6 = 1.27 m

    // A jump requested in mid-air does nothing.
    world.get<CharacterController>(player)->jump = true;
    const float before = world.get<CharacterController>(player)->velocity.y;
    physics.step(world, kDt);
    CHECK(world.get<CharacterController>(player)->velocity.y < before);
}

TEST_CASE("a character climbs a low step but not a high one") {
    World world;
    PhysicsWorld physics;
    floorAt(world);
    auto ledge = [&](float z, float height) {
        const Entity e = world.create();
        Transform3D t;
        t.position = {3.0f, height * 0.5f, z};
        world.add<Transform3D>(e, t);
        Collider c;
        c.size = {2.0f, height, 2.0f};
        world.add<Collider>(e, c);
    };
    ledge(0.0f, 0.25f);
    ledge(10.0f, 0.8f);
    auto walker = [&](float z) {
        const Entity e = world.create();
        Transform3D t;
        t.position = {0.0f, 0.0f, z};
        world.add<Transform3D>(e, t);
        world.add<CharacterController>(e);
        return e;
    };
    const Entity low = walker(0.0f);
    const Entity high = walker(10.0f);
    for (int i = 0; i < 90; ++i) {
        world.get<CharacterController>(low)->move = {2.0f, 0.0f, 0.0f};
        world.get<CharacterController>(high)->move = {2.0f, 0.0f, 0.0f};
        physics.step(world, kDt);
    }
    CHECK(world.get<Transform3D>(low)->position.y == doctest::Approx(0.25f).epsilon(0.05));
    CHECK(world.get<Transform3D>(low)->position.x > 2.5f);
    CHECK(world.get<Transform3D>(high)->position.y < 0.05f);
    CHECK(world.get<Transform3D>(high)->position.x < 2.0f);
}

TEST_CASE("triggers report characters and bodies entering them") {
    World world;
    PhysicsWorld physics;
    floorAt(world);
    const Entity zone = world.create("zone");
    Transform3D zt;
    zt.position = {3.0f, 1.0f, 0.0f};
    world.add<Transform3D>(zone, zt);
    Collider trigger;
    trigger.size = {1.0f, 2.0f, 4.0f};
    trigger.trigger = true;
    world.add<Collider>(zone, trigger);

    const Entity player = world.create("player");
    world.add<Transform3D>(player);
    world.add<CharacterController>(player);

    bool entered = false;
    for (int i = 0; i < 120 && !entered; ++i) {
        world.get<CharacterController>(player)->move = {3.0f, 0.0f, 0.0f};
        physics.step(world, kDt);
        for (const ContactEvent& c : physics.contacts()) {
            entered = entered || (c.a == zone && c.b == player) || (c.a == player && c.b == zone);
        }
    }
    CHECK(entered);
    // The trigger does not block the character.
    run(physics, world, 30);
    CHECK(world.get<Transform3D>(player)->position.x > 3.5f);
}

TEST_CASE("static mesh colliders use exact triangles") {
    World world;
    PhysicsWorld physics;
    const Entity ground = world.create("ground");
    Transform3D gt;
    gt.scale = {4.0f, 1.0f, 4.0f};
    world.add<Transform3D>(ground, gt);
    Collider c;
    c.shape = "mesh";
    c.mesh = "plane"; // 1 m square, scaled to 4 m
    world.add<Collider>(ground, c);
    const Entity ball = world.create("ball");
    Transform3D bt;
    bt.position = {1.5f, 3.0f, 0.0f};
    world.add<Transform3D>(ball, bt);
    Collider sphere;
    sphere.shape = "sphere";
    world.add<Collider>(ball, sphere);
    world.add<RigidBody>(ball);
    run(physics, world, 120);
    CHECK(world.get<Transform3D>(ball)->position.y == doctest::Approx(0.5f).epsilon(0.03));
}

TEST_CASE("dynamic mesh colliders become convex hulls, one per model part") {
    World world;
    PhysicsWorld physics;
    // An L-shaped model in two parts: a long flat slab and a post at one end.
    physics.setMeshSource([](std::string_view name) -> std::vector<MeshData> {
        if (name != "models/l.glb") {
            return {};
        }
        MeshData slab = primitives::box({3.0f, 0.5f, 1.0f});
        MeshData post;
        post.append(primitives::box({0.5f, 2.0f, 1.0f}), Mat4::translation({1.25f, 1.25f, 0.0f}));
        return {slab, post};
    });
    floorAt(world);
    const Entity l = world.create("l");
    Transform3D lt;
    lt.position = {0.0f, 2.0f, 0.0f};
    world.add<Transform3D>(l, lt);
    Collider c;
    c.shape = "mesh";
    c.mesh = "models/l.glb";
    world.add<Collider>(l, c);
    world.add<RigidBody>(l);
    run(physics, world, 240);
    // It lands on its slab. A single hull around both parts would rest the
    // same way, so also check the hollow under the L's arm is empty.
    CHECK(world.get<Transform3D>(l)->position.y == doctest::Approx(0.25f).epsilon(0.05));
    const Vec3 at = world.get<Transform3D>(l)->position;
    auto probe = physics.raycast(at + Vec3{-1.0f, 3.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f);
    REQUIRE(probe);
    CHECK(probe->entity == l);
    CHECK(probe->point.y == doctest::Approx(0.5f).epsilon(0.05)); // top of the slab, not a hull
}

TEST_CASE("convex colliders wrap a mesh, and kinematic meshes carry bodies") {
    World world;
    PhysicsWorld physics;
    floorAt(world);
    const Entity rock = world.create("rock");
    Transform3D rt;
    rt.position = {-3.0f, 2.0f, 0.0f};
    world.add<Transform3D>(rock, rt);
    Collider convex;
    convex.shape = "convex";
    convex.mesh = "sphere";
    world.add<Collider>(rock, convex);
    world.add<RigidBody>(rock);

    const Entity lift = world.create("lift");
    Transform3D pt;
    pt.position = {3.0f, 0.5f, 0.0f};
    pt.scale = {3.0f, 1.0f, 3.0f};
    world.add<Transform3D>(lift, pt);
    Collider mesh;
    mesh.shape = "mesh";
    mesh.mesh = "plane";
    world.add<Collider>(lift, mesh);
    RigidBody kinematic;
    kinematic.motion = "kinematic";
    world.add<RigidBody>(lift, kinematic);
    const Entity crate = crateAt(world, {3.0f, 1.2f, 0.0f});

    run(physics, world, 60);
    CHECK(world.get<Transform3D>(rock)->position.y == doctest::Approx(0.5f).epsilon(0.05));
    CHECK(world.get<Transform3D>(crate)->position.y == doctest::Approx(1.0f).epsilon(0.05));
    // Raise the lift; the crate rides up with it.
    for (int i = 0; i < 60; ++i) {
        world.get<Transform3D>(lift)->position.y += 1.0f / 60.0f;
        physics.step(world, kDt);
    }
    CHECK(world.get<Transform3D>(crate)->position.y == doctest::Approx(2.0f).epsilon(0.05));
    // Where it stops, it stays, and does not coast on.
    run(physics, world, 120);
    CHECK(world.get<Transform3D>(crate)->position.y == doctest::Approx(2.0f).epsilon(0.05));
    const auto hit = physics.raycast({4.0f, 5.0f, 1.0f}, {0.0f, -1.0f, 0.0f}, 10.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->entity == lift);
    CHECK(hit->point.y == doctest::Approx(1.5f).epsilon(0.01));
}

TEST_CASE("syncing bodies lets rays find them without moving anything") {
    World world;
    PhysicsWorld physics;
    const Entity crate = crateAt(world, {0.0f, 4.0f, 0.0f});
    world.get<RigidBody>(crate)->motion = "kinematic";
    const Entity loose = crateAt(world, {9.0f, 4.0f, 0.0f});
    physics.sync(world);
    CHECK(physics.raycast({0.0f, 8.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f));
    world.get<Transform3D>(crate)->position.x = 5.0f; // as dragged in the editor
    physics.sync(world);
    CHECK_FALSE(physics.raycast({0.0f, 8.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f));
    CHECK(physics.raycast({5.0f, 8.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f));
    CHECK(world.get<Transform3D>(loose)->position.y == 4.0f);
}

TEST_CASE("game code reads and sets how fast a body spins") {
    World world;
    PhysicsWorld physics;
    floorAt(world);
    const Entity ball = world.create("ball");
    Transform3D t;
    t.position = {0.0f, 0.5f, 0.0f};
    world.add<Transform3D>(ball, t);
    Collider c;
    c.shape = "sphere";
    world.add<Collider>(ball, c);
    RigidBody body;
    body.angularVelocity = {0.0f, 3.0f, 0.0f};
    world.add<RigidBody>(ball, body);
    run(physics, world, 1);
    CHECK(world.get<RigidBody>(ball)->angularVelocity.y == doctest::Approx(3.0f).epsilon(0.05));

    // Spun about X, it rolls along Z, at its spin times its radius once it stops slipping.
    for (int i = 0; i < 180; ++i) {
        world.get<RigidBody>(ball)->angularVelocity = {10.0f, 0.0f, 0.0f};
        physics.step(world, kDt);
    }
    CHECK(world.get<Transform3D>(ball)->position.z > 5.0f);
    CHECK(world.get<RigidBody>(ball)->velocity.z == doctest::Approx(5.0f).epsilon(0.1));
}
