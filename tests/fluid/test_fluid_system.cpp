// Fluid, Water, FluidSource, and FluidDrain components in a world with physics.
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/fluid/FluidSurface.hpp"
#include "splitter/fluid/FluidSystem.hpp"
#include "splitter/physics/Physics.hpp"
#include "splitter/physics/Physics2D.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace splitter;

namespace {

constexpr float kDt = 1.0f / 60.0f;

/// The same scenes in the 2D and the 3D world.
struct Pond {
    explicit Pond(bool flat) : twoD(flat) {}

    bool twoD;
    World world;
    PhysicsWorld physics;
    PhysicsWorld2D physics2D;
    FluidSystem fluids;

    Entity at(std::string name, Vec3 p) {
        const Entity e = world.create(std::move(name));
        if (twoD) {
            world.add<Transform2D>(e).position = {p.x, p.y};
        } else {
            world.add<Transform3D>(e).position = p;
        }
        return e;
    }
    Entity box(std::string name, Vec3 p, Vec3 size, float mass = 0.0f) {
        const Entity e = at(std::move(name), p);
        if (twoD) {
            world.add<Collider2D>(e).size = {size.x, size.y};
            if (mass > 0.0f) {
                world.add<RigidBody2D>(e).mass = mass;
            }
        } else {
            world.add<Collider>(e).size = size;
            if (mass > 0.0f) {
                world.add<RigidBody>(e).mass = mass;
            }
        }
        return e;
    }
    /// A basin 4 m wide, 2 m across (in 3D), and 2 m deep, with its floor at y = 0.
    void basin() {
        box("floor", {0, -0.5f, 0}, {6, 1, 4});
        box("side", {2.5f, 1, 0}, {1, 2, 4});
        box("side", {-2.5f, 1, 0}, {1, 2, 4});
        if (!twoD) {
            box("side", {0, 1, 1.5f}, {4, 2, 1});
            box("side", {0, 1, -1.5f}, {4, 2, 1});
        }
    }
    Water& water(std::string name, float level, float filled) {
        const Entity e = at(std::move(name), {0, level, 0});
        Water& w = world.add<Water>(e);
        w.size = {4, 2};
        w.depth = filled < 1.0f ? 1.0f : 3.0f; // a full one stops at the floor by itself
        w.filled = filled;
        return w;
    }
    void run(int steps) {
        for (int i = 0; i < steps; ++i) {
            FluidWorlds worlds;
            if (twoD) {
                physics2D.step(world, kDt);
                worlds.solids2D = &physics2D.fluidSolids();
            } else {
                physics.step(world, kDt);
                worlds.solids3D = &physics.fluidSolids();
            }
            fluids.step(world, worlds, kDt);
            for (const FluidEvent& e : fluids.events()) {
                events.push_back(e);
            }
        }
    }
    float height(Entity e) {
        return twoD ? world.get<Transform2D>(e)->position.y : world.get<Transform3D>(e)->position.y;
    }
    /// Volume in one unit of depth along Z.
    [[nodiscard]] float slab() const { return twoD ? 1.0f : 2.0f; }

    std::vector<FluidEvent> events;
};

} // namespace

TEST_CASE("water lies on colliders, floats bodies, and reports what goes in and out") {
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        Pond pond(twoD);
        pond.basin();
        pond.water("pool", 1.0f, 1.0f);
        const float mass = twoD ? 0.125f : 62.5f; // half as dense as water
        const Entity crate = pond.box("crate", {0, 2.5f, 0}, {0.5f, 0.5f, 0.5f}, mass);
        pond.run(300);

        const Entity pool = pond.world.findByName("pool");
        // The floor is at 0, so it is 1 m deep and not 3.
        CHECK(pond.fluids.volume(pool) == doctest::Approx(4.0f * pond.slab()).epsilon(0.02));
        CHECK(pond.height(crate) == doctest::Approx(1.0f).epsilon(0.12));
        REQUIRE(pond.events.size() == 1);
        CHECK(pond.events[0].entered);
        CHECK(pond.events[0].body == crate);
        CHECK(pond.events[0].fluid == pool);
        CHECK(pond.events[0].speed > 2.0f);

        const auto inside = pond.fluids.at({1.2f, 0.4f, 0}, twoD);
        REQUIRE(inside.has_value());
        CHECK(inside->fluid == pool);
        CHECK(inside->depth == doctest::Approx(0.6f).epsilon(0.1));
        CHECK_FALSE(pond.fluids.at({1.2f, 1.4f, 0}, twoD).has_value());
        CHECK_FALSE(pond.fluids.at({1.2f, 0.4f, 0}, !twoD).has_value());

        if (twoD) {
            pond.world.get<Transform2D>(crate)->position = {0, 6};
        } else {
            pond.world.get<Transform3D>(crate)->position = {0, 6, 0};
        }
        pond.run(20);
        REQUIRE(pond.events.size() == 2);
        CHECK_FALSE(pond.events[1].entered);
    }
}

TEST_CASE("things floating close together in a small pool come to rest") {
    // They used to drive each other through the water they push aside, all the more
    // under the strong gravity that platformers have.
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        Pond pond(twoD);
        pond.basin();
        pond.water("pool", 1.2f, 1.0f);
        const float mass = twoD ? 0.25f : 200.0f;
        const Entity a = pond.box("crate", {-0.4f, 1.6f, 0}, {0.8f, 0.8f, 0.8f}, mass);
        const Entity b = pond.box("crate", {0.6f, 1.6f, 0}, {0.8f, 0.8f, 0.8f}, mass);
        pond.run(900);
        float lowest = 1e6f;
        float highest = -1e6f;
        for (int i = 0; i < 60; ++i) {
            pond.run(1);
            lowest = std::min({lowest, pond.height(a), pond.height(b)});
            highest = std::max({highest, pond.height(a), pond.height(b)});
        }
        CHECK(highest - lowest < 0.12f); // they may lean differently, but keep still
        CHECK(lowest > 1.0f);
        CHECK(highest < 1.7f);
    }
}

TEST_CASE("water makes way for a block that rises from the floor, and runs off its top") {
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        Pond pond(twoD);
        pond.basin();
        pond.water("pool", 1.0f, 1.0f).damping = 0.5f; // to lie still sooner
        const Entity block = pond.box("block", {0, -0.6f, 0}, {1, 1, 1});
        if (twoD) {
            pond.world.add<RigidBody2D>(block).motion = "kinematic";
        } else {
            pond.world.add<RigidBody>(block).motion = "kinematic";
        }
        pond.run(30);
        const Entity pool = pond.world.findByName("pool");
        const double before = pond.fluids.volume(pool);
        const auto rise = [&](float by) {
            for (int i = 0; i < 50; ++i) {
                (twoD ? pond.world.get<Transform2D>(block)->position.y
                      : pond.world.get<Transform3D>(block)->position.y) += by / 50.0f;
                pond.run(1);
            }
            pond.run(600);
        };
        // Up to 0.9 m, still under water: the level rises by the room it takes.
        rise(1.0f);
        const float room = 0.9f / (4.0f * pond.slab());
        auto shape = pond.fluids.shape(pool);
        CHECK(shape->volume == doctest::Approx(before).epsilon(0.001));
        CHECK(shape->highest == doctest::Approx(1.0f + room).epsilon(0.03));
        CHECK(shape->highest - shape->lowest < 0.05f);
        // And back down.
        rise(-1.0f);
        shape = pond.fluids.shape(pool);
        CHECK(shape->highest == doctest::Approx(1.0f).epsilon(0.03));
        CHECK(shape->highest - shape->lowest < 0.05f);
    }
}

TEST_CASE("light things pop up and float the same wherever the water is") {
    // Far from the origin, too: mixed up positions would show there.
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        Pond pond(twoD);
        const Vec3 middle{-30, 5, twoD ? 0.0f : 20.0f};
        pond.box("floor", middle + Vec3{0, -0.5f, 0}, {8, 1, 8});
        const Entity pool = pond.at("pool", middle + Vec3{0, 1, 0});
        Water& water = pond.world.add<Water>(pool);
        water.size = {5, 5};
        water.depth = 1.0f;
        const Entity cork = pond.box("cork", middle + Vec3{0.3f, 0.4f, 0.2f}, {0.4f, 0.4f, 0.4f},
                                     twoD ? 0.016f : 6.4f); // a tenth as dense as water
        float highest = -1e6f;
        for (int i = 0; i < 400; ++i) {
            pond.run(1);
            highest = std::max(highest, pond.height(cork));
        }
        CHECK(highest < middle.y + 2.2f);
        CHECK(pond.height(cork) == doctest::Approx(middle.y + 1.16f).epsilon(0.015));
    }
}

TEST_CASE("water casts rays for its ground only where solids have changed") {
    /// Passes everything on, and counts.
    struct Counting final : FluidSolids {
        FluidSolids* real = nullptr;
        int looks = 0;
        void findContacts(const FluidProbe& probe, std::vector<FluidContact>& contacts,
                          std::vector<FluidBody>& bodies) override {
            real->findContacts(probe, contacts, bodies);
        }
        void applyImpulses(std::span<const FluidBody> bodies, float dt) override {
            real->applyImpulses(bodies, dt);
        }
        std::vector<FloatingBody> bodiesIn(const Aabb& box) override { return real->bodiesIn(box); }
        float applyBuoyancy(std::uint64_t id, const Buoyancy& water, float dt) override {
            return real->applyBuoyancy(id, water, dt);
        }
        std::optional<float> groundBelow(Vec3 point, float distance) override {
            ++looks;
            return real->groundBelow(point, distance);
        }
        std::optional<std::uint64_t> groundState(const Aabb& box) override {
            return real->groundState(box);
        }
        void endStep() override { real->endStep(); }
    } solids;

    Pond pond(false);
    pond.basin();
    pond.water("pool", 1.0f, 1.0f);
    pond.box("crate", {-1.0f, 1.5f, 0}, {0.5f, 0.5f, 0.5f}, 62.5f);
    const Entity step = pond.box("step", {1.0f, -2.0f, 0}, {1, 1, 2});
    const auto run = [&](int steps) {
        solids.looks = 0;
        for (int i = 0; i < steps; ++i) {
            pond.physics.step(pond.world, kDt);
            solids.real = &pond.physics.fluidSolids();
            FluidWorlds worlds;
            worlds.solids3D = &solids;
            pond.fluids.step(pond.world, worlds, kDt);
        }
        return solids.looks;
    };
    const WaterGrid& grid = [&]() -> const WaterGrid& {
        run(1);
        return pond.fluids.water(pond.world.findByName("pool"))->grid;
    }();
    const auto cells = static_cast<int>(grid.cellCount());
    const auto groundAt = [&](float x) {
        const auto cx = static_cast<int>((x + 2.0f) / grid.cellSize());
        return grid.ground(grid.index(cx, grid.cellsZ() / 2));
    };
    CHECK(solids.looks == cells);
    // The crate falls in and bobs, but water does not lie on things that float.
    CHECK(run(120) == 0);

    // The step comes up through the floor, half a meter high.
    pond.world.get<Transform3D>(step)->position.y = 0.0f;
    CHECK(run(120) == cells);
    CHECK(groundAt(1.0f) == doctest::Approx(0.5f).epsilon(0.01));
    CHECK(groundAt(-1.0f) == doctest::Approx(0.0f).epsilon(0.01));
    pond.world.destroy(step);
    CHECK(run(120) == cells);
    CHECK(groundAt(1.0f) == doctest::Approx(0.0f).epsilon(0.01));

    // The water itself moves, over the same ground.
    pond.world.get<Transform3D>(pond.world.findByName("pool"))->position.x += 0.5f;
    CHECK(run(120) == cells);
}

TEST_CASE("a drain empties the water inside its box, however both are turned") {
    World world;
    const Quat turned = Quat::axisAngle(kUp, 0.6f);
    const Entity lake = world.create("lake");
    auto& place = world.add<Transform3D>(lake);
    place.position = {30, 4, -20};
    place.rotation = turned;
    Water& water = world.add<Water>(lake);
    water.size = {8, 6};
    water.depth = 1.0f;
    const Entity plug = world.create("plug");
    auto& hole = world.add<Transform3D>(plug);
    hole.position = Vec3{30, 4, -20} + rotate(turned, {2.0f, 0.0f, -1.0f});
    hole.rotation = Quat::axisAngle(kUp, 1.1f);
    world.add<FluidDrain>(plug).size = {2.0f, 4.0f, 1.0f};

    PhysicsWorld physics; // empty, so the ground is at the water's depth
    FluidSystem fluids;
    physics.step(world, kDt);
    FluidWorlds worlds;
    worlds.solids3D = &physics.fluidSolids();
    worlds.gravity3D = {}; // so that nothing flows back in
    fluids.step(world, worlds, kDt);

    const WaterBody& body = *fluids.water(lake);
    int emptied = 0;
    for (int z = 0; z < body.grid.cellsZ(); ++z) {
        for (int x = 0; x < body.grid.cellsX(); ++x) {
            const Vec3 at = body.toWorld((static_cast<float>(x) + 0.5f) * body.grid.cellSize(),
                                         (static_cast<float>(z) + 0.5f) * body.grid.cellSize(), 4);
            const Vec3 local = rotate(conjugate(hole.rotation), at - hole.position);
            const bool inside = std::abs(local.x) <= 1.0f && std::abs(local.z) <= 0.5f;
            emptied += inside ? 1 : 0;
            CHECK(body.grid.depth(body.grid.index(x, z)) ==
                  doctest::Approx(inside ? 0.0f : 1.0f).epsilon(0.01));
        }
    }
    CHECK(emptied > 10);
}

TEST_CASE("sources fill liquids, drains empty them, and streams join the water below") {
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        Pond pond(twoD);
        pond.basin();
        pond.water("pool", 1.0f, 0.5f);
        const Entity tap = pond.at("tap", {0, 1.8f, 0});
        Fluid& stream = pond.world.add<Fluid>(tap);
        stream.spacing = 0.08f;
        FluidSource& source = pond.world.add<FluidSource>(tap);
        source.radius = 0.1f;
        source.velocity = {0, -2, 0};
        const Entity pool = pond.world.findByName("pool");
        pond.run(1);
        const double before = pond.fluids.volume(pool);
        pond.run(240);
        const double joined = pond.fluids.volume(pool) - before;
        CHECK(joined > (twoD ? 0.8 : 0.05));
        // Only what is still in the air is not in the pool.
        CHECK(pond.fluids.particles(tap)->size() > 0);
        CHECK(pond.fluids.volume(tap) < 0.35 * joined);

        pond.world.get<FluidSource>(tap)->enabled = false;
        const Entity plug = pond.at("plug", {0, 0, 0});
        FluidDrain& drain = pond.world.add<FluidDrain>(plug);
        drain.size = {0.5f, 0.2f, 0.5f};
        drain.rate = twoD ? 1.0f : 0.8f; // no more than can flow into it
        const double full = pond.fluids.volume(kNullEntity);
        pond.run(60);
        CHECK(full - pond.fluids.volume(kNullEntity) ==
              doctest::Approx(static_cast<double>(drain.rate)).epsilon(0.1));
        pond.run(600);
        CHECK(pond.fluids.volume(kNullEntity) < 0.12 * full);
    }
}

TEST_CASE("liquids can be added, taken, thrown about, and emptied") {
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        Pond pond(twoD);
        pond.basin();
        const Entity blob = pond.at("blob", {0, 0.5f, 0});
        Fluid& fluid = pond.world.add<Fluid>(blob);
        fluid.spacing = 0.1f;
        pond.run(1);
        CHECK(pond.fluids.volume(blob) == 0.0);
        const float wanted = twoD ? 0.5f : 0.1f;
        const float added = pond.fluids.add(pond.world, blob, {0, 1, 0}, wanted, {});
        CHECK(added == doctest::Approx(wanted).epsilon(0.1));
        CHECK(pond.fluids.volume(blob) == doctest::Approx(static_cast<double>(added)));
        const Aabb box{{-1, 0, -1}, {1, 2, 1}};
        CHECK(pond.fluids.volume(blob, &box) == doctest::Approx(static_cast<double>(added)));

        pond.fluids.push({0, 1, 0}, 1.0f, {3, 0, 0}, twoD);
        const auto mean = [&] {
            float sum = 0.0f;
            for (const Vec3 v : pond.fluids.particles(blob)->velocities()) {
                sum += v.x;
            }
            return sum / static_cast<float>(pond.fluids.particles(blob)->size());
        };
        CHECK(mean() > 0.5f);
        pond.fluids.push({0, 1, 0}, 1.0f, {3, 0, 0}, !twoD); // the other world
        const float now = mean();
        CHECK(now < 3.1f);
        CHECK(pond.fluids.remove(blob, {0, 1, 0}, 5.0f) == doctest::Approx(added));
        CHECK(pond.fluids.volume(blob) == 0.0);

        pond.water("pool", 1.0f, 1.0f);
        const Entity pool = pond.world.findByName("pool");
        pond.run(5);
        const double before = pond.fluids.volume(pool);
        const float taken = pond.fluids.remove(pool, {0, 1, 0}, 0.4f);
        CHECK(taken > 0.05f);
        CHECK(before - pond.fluids.volume(pool) ==
              doctest::Approx(static_cast<double>(taken)).epsilon(0.02));
        pond.fluids.clear(pool);
        CHECK(pond.fluids.volume(pool) == 0.0);
    }
}

TEST_CASE("rays find liquids, and their shape can be measured") {
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        Pond pond(twoD);
        pond.basin();
        pond.water("pool", 1.0f, 1.0f);
        const Entity pool = pond.world.findByName("pool");
        const Entity drop = pond.at("drop", {0, 3, 0});
        Fluid& liquid = pond.world.add<Fluid>(drop);
        liquid.size = {0.6f, 0.4f, 0.6f};
        liquid.gravityScale = 0.0f;
        pond.run(1);

        const auto down = [&](Vec3 from, float distance = 100.0f) {
            return pond.fluids.raycast(from, {0, -1, 0}, distance, twoD);
        };
        REQUIRE(down({1, 5, 0}).has_value());
        CHECK(down({1, 5, 0})->fluid == pool);
        CHECK(down({1, 5, 0})->distance == doctest::Approx(4.0f).epsilon(0.01));
        CHECK(down({1, 5, 0})->point.y == doctest::Approx(1.0f).epsilon(0.02));
        CHECK(down({0.05f, 5, 0.05f})->fluid == drop);
        CHECK(down({0.05f, 5, 0.05f})->point.y == doctest::Approx(3.2f).epsilon(0.03));
        CHECK_FALSE(down({1, 5, 0}, 3.0f).has_value());
        CHECK_FALSE(down({2.5f, 5, 0}).has_value());
        CHECK_FALSE(pond.fluids.raycast({1, 5, 0}, {0, 1, 0}, 100.0f, twoD).has_value());
        CHECK_FALSE(pond.fluids.raycast({1, 5, 0}, {0, -1, 0}, 100.0f, !twoD).has_value());
        CHECK(down({1, 0.5f, 0})->distance == 0.0f); // from inside
        const auto across =
            pond.fluids.raycast({-1, 3, 0}, normalize(Vec3{1.5f, -2.0f, 0.0f}), 100.0f, twoD);
        REQUIRE(across.has_value());
        CHECK(across->point.x == doctest::Approx(0.5f).epsilon(0.03));

        const auto still = pond.fluids.shape(pool);
        REQUIRE(still.has_value());
        CHECK(still->volume == doctest::Approx(4.0f * pond.slab()).epsilon(0.02));
        CHECK(still->highest - still->lowest < 0.01f);
        CHECK(still->bounds.min.y == doctest::Approx(0.0f).epsilon(0.01));
        CHECK(still->center.y == doctest::Approx(0.5f).epsilon(0.02));
        CHECK(still->topSpeed < 0.01f);
        CHECK(still->particles == 0);
        pond.fluids.burst({0, 0.8f, 0}, 1.0f, 4.0f, twoD);
        pond.run(5);
        const auto wavy = pond.fluids.shape(pool);
        CHECK(wavy->highest - wavy->lowest > 0.05f);
        CHECK(wavy->topSpeed > 0.5f);
        CHECK(wavy->averageSpeed < wavy->topSpeed);
        CHECK(wavy->volume == doctest::Approx(still->volume).epsilon(0.001));

        const auto block = pond.fluids.shape(drop);
        CHECK(block->particles == (twoD ? 24 : 144));
        CHECK(block->center.y == doctest::Approx(3.0f).epsilon(0.02));
        pond.fluids.clear(drop);
        CHECK(pond.fluids.shape(drop)->bounds.empty());
        CHECK_FALSE(pond.fluids.shape(pond.world.findByName("floor")).has_value());
    }
}

TEST_CASE("a liquid's state survives being saved, and is refused where it does not fit") {
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        Pond pond(twoD);
        pond.basin();
        pond.water("pool", 1.0f, 0.7f);
        const Entity pool = pond.world.findByName("pool");
        const Entity blob = pond.at("blob", {0.5f, 1.4f, 0});
        Fluid& fluid = pond.world.add<Fluid>(blob);
        fluid.size = {0.5f, 0.5f, 0.5f};
        fluid.joinsWater = false;
        pond.run(30);
        pond.fluids.push({0, 0.5f, 0}, 1.0f, {2, 0, 0}, twoD);
        pond.run(10);
        const std::string water = pond.fluids.save(pool);
        const std::string drops = pond.fluids.save(blob);
        CHECK(pond.fluids.save(pond.world.findByName("floor")).empty());
        const double volume = pond.fluids.volume(pool);
        const auto positions = pond.fluids.particles(blob)->positions();
        const std::vector<Vec3> before(positions.begin(), positions.end());
        const auto surface = pond.fluids.at({0.7f, 0.2f, 0}, twoD);

        pond.fluids.reset();
        REQUIRE(pond.fluids.restore(pond.world, pool, water));
        REQUIRE(pond.fluids.restore(pond.world, blob, drops));
        CHECK(pond.fluids.volume(pool) == doctest::Approx(volume).epsilon(0.001));
        REQUIRE(pond.fluids.particles(blob)->size() == before.size());
        for (std::size_t i = 0; i < before.size(); ++i) {
            CHECK(distance(before[i], pond.fluids.particles(blob)->positions()[i]) < 1e-3f);
        }
        const auto again = pond.fluids.at({0.7f, 0.2f, 0}, twoD);
        REQUIRE((surface && again));
        CHECK(surface->surface == doctest::Approx(again->surface).epsilon(0.01));
        // It goes on from there instead of filling up again.
        pond.run(5);
        CHECK(pond.fluids.volume(pool) == doctest::Approx(volume).epsilon(0.03));

        pond.world.get<Water>(pool)->size = {3, 2};
        CHECK_FALSE(pond.fluids.restore(pond.world, pool, water));
        CHECK_FALSE(pond.fluids.restore(pond.world, pool, "nonsense"));
        CHECK_FALSE(pond.fluids.restore(pond.world, blob, "{}"));
    }
}

TEST_CASE("a liquid at rest fills its tank up to the walls") {
    Pond pond(false);
    pond.basin();
    const Entity blob = pond.at("blob", {0, 0.5f, 0});
    Fluid& fluid = pond.world.add<Fluid>(blob);
    fluid.spacing = 0.16f;
    fluid.size = {4, 0.8f, 2};
    pond.run(240);
    FluidMesh mesh;
    const ParticleFluid& particles = *pond.fluids.particles(blob);
    buildFluidSurface(particles.positions(), particles.velocities(), 0.16f, 1.25f, false, mesh);
    Aabb box;
    for (const Vec3 p : mesh.positions) {
        box.add(p);
    }
    // Half a particle into the walls at most, and never short of them.
    for (const float past : {-2.0f - box.min.x, box.max.x - 2.0f, -box.min.y}) {
        CHECK(past > -0.02f);
        CHECK(past < 0.08f);
    }
}
