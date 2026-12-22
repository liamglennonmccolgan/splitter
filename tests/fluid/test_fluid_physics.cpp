// Liquids against the real physics engines.
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/fluid/ParticleFluid.hpp"
#include "splitter/physics/Physics.hpp"
#include "splitter/physics/Physics2D.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace splitter;

namespace {

constexpr float kDt = 1.0f / 60.0f;
constexpr Vec3 kGravity{0.0f, -9.81f, 0.0f};

struct Scene3D {
    World world;
    PhysicsWorld physics;
    ParticleFluid fluid;

    Entity box(Vec3 at, Vec3 size, float mass = 0.0f) {
        const Entity e = world.create();
        world.add<Transform3D>(e).position = at;
        world.add<Collider>(e).size = size;
        if (mass > 0.0f) {
            world.add<RigidBody>(e).mass = mass;
        }
        return e;
    }
    /// An open tank, 1.2 m wide inside, on a floor of tiles.
    void tank() {
        for (int x = -1; x <= 1; ++x) {
            for (int z = -1; z <= 1; ++z) {
                box({static_cast<float>(x), -0.5f, static_cast<float>(z)}, {1, 1, 1});
            }
        }
        box({0.7f, 0.75f, 0}, {0.2f, 1.5f, 1.6f});
        box({-0.7f, 0.75f, 0}, {0.2f, 1.5f, 1.6f});
        box({0, 0.75f, 0.7f}, {1.2f, 1.5f, 0.2f});
        box({0, 0.75f, -0.7f}, {1.2f, 1.5f, 0.2f});
    }
    void pour(Vec3 from, Vec3 to) {
        const float d = fluid.settings().spacing;
        for (float y = from.y + d / 2; y < to.y; y += d) {
            for (float x = from.x + d / 2; x < to.x; x += d) {
                for (float z = from.z + d / 2; z < to.z; z += d) {
                    fluid.add({x, y, z}, {});
                }
            }
        }
    }
    void run(int steps) {
        for (int i = 0; i < steps; ++i) {
            physics.step(world, kDt);
            fluid.step(kDt, kGravity, &physics.fluidSolids());
            physics.fluidSolids().endStep();
        }
    }
};

struct Scene2D {
    World world;
    PhysicsWorld2D physics;
    ParticleFluid fluid{true};

    Entity box(Vec2 at, Vec2 size, float mass = 0.0f) {
        const Entity e = world.create();
        world.add<Transform2D>(e).position = at;
        world.add<Collider2D>(e).size = size;
        if (mass > 0.0f) {
            world.add<RigidBody2D>(e).mass = mass;
        }
        return e;
    }
    /// An open tank, 3 units wide inside, on a floor of tiles.
    void tank() {
        for (int x = -2; x <= 2; ++x) {
            box({static_cast<float>(x), -0.5f}, {1, 1});
        }
        box({1.75f, 1.0f}, {0.5f, 2.0f});
        box({-1.75f, 1.0f}, {0.5f, 2.0f});
    }
    void pour(Vec2 from, Vec2 to) {
        const float d = fluid.settings().spacing;
        for (float y = from.y + d / 2; y < to.y; y += d) {
            for (float x = from.x + d / 2; x < to.x; x += d) {
                fluid.add({x, y, 0}, {});
            }
        }
    }
    void run(int steps) {
        for (int i = 0; i < steps; ++i) {
            physics.step(world, kDt);
            fluid.step(kDt, kGravity, &physics.fluidSolids());
            physics.fluidSolids().endStep();
        }
    }
};

ParticleFluidSettings settingsOf(float spacing, float density) {
    ParticleFluidSettings s;
    s.spacing = spacing;
    s.density = density;
    s.viscosity = 0.2f;
    return s;
}

float lowest(const ParticleFluid& fluid) {
    return std::ranges::min(fluid.positions(), {}, &Vec3::y).y;
}
float highest(const ParticleFluid& fluid) {
    return std::ranges::max(fluid.positions(), {}, &Vec3::y).y;
}

} // namespace

TEST_CASE("liquid stays in a tank of 3D colliders, and light things float in it") {
    Scene3D s;
    s.tank();
    s.fluid.configure(settingsOf(0.1f, 1000.0f));
    s.pour({-0.6f, 0, -0.6f}, {0.6f, 0.7f, 0.6f});
    // 0.4 m boxes: 64 liters each, which water holds up to 64 kg.
    const Entity light = s.box({-0.3f, 1.2f, 0}, {0.4f, 0.4f, 0.4f}, 20.0f);
    const Entity heavy = s.box({0.3f, 1.2f, 0}, {0.4f, 0.4f, 0.4f}, 200.0f);
    s.run(360);
    CHECK(lowest(s.fluid) > -0.01f);
    CHECK(highest(s.fluid) < 1.2f);
    const float floating = s.world.get<Transform3D>(light)->position.y;
    CHECK(floating > 0.6f);
    CHECK(floating < 1.1f);
    CHECK(s.world.get<Transform3D>(heavy)->position.y < 0.3f);
}

TEST_CASE("liquid that falls fast does not go through a thin floor") {
    Scene3D s;
    s.box({0, 0, 0}, {60, 0.05f, 60});
    s.fluid.configure(settingsOf(0.1f, 1000.0f));
    s.pour({-0.2f, 1.0f, -0.2f}, {0.2f, 1.4f, 0.2f});
    s.fluid.push([](Vec3, Vec3) { return Vec3{0, -20, 0}; });
    s.run(60);
    CHECK(lowest(s.fluid) > 0.0f);
}

TEST_CASE("a stream of liquid pushes what it hits") {
    Scene3D s;
    s.box({0, -0.5f, 0}, {20, 1, 20});
    const Entity crate = s.box({0, 0.25f, 0}, {0.5f, 0.5f, 0.5f}, 10.0f);
    s.fluid.configure(settingsOf(0.1f, 1000.0f));
    for (int i = 0; i < 60; ++i) {
        for (int k = 0; k < 4; ++k) {
            s.fluid.add({-1.0f, 0.2f + 0.1f * static_cast<float>(k / 2),
                         0.1f * static_cast<float>(k % 2) - 0.05f},
                        {6, 0, 0});
        }
        s.run(1);
    }
    CHECK(s.world.get<Transform3D>(crate)->position.x > 0.3f);
}

TEST_CASE("things that float can sleep, and wake when the liquid leaves") {
    Scene3D s;
    s.tank();
    s.fluid.configure(settingsOf(0.1f, 1000.0f));
    s.pour({-0.6f, 0, -0.6f}, {0.6f, 0.7f, 0.6f});
    const Entity light = s.box({0, 0.7f, 0}, {0.4f, 0.4f, 0.4f}, 20.0f);
    s.run(300);
    const float floating = s.world.get<Transform3D>(light)->position.y;
    CHECK(floating > 0.5f);
    s.fluid.clear();
    s.run(120);
    CHECK(s.world.get<Transform3D>(light)->position.y == doctest::Approx(0.2f).epsilon(0.05));
}

TEST_CASE("liquid stays in a tank of 2D colliders, and light things float in it") {
    Scene2D s;
    s.tank();
    s.fluid.configure(settingsOf(0.1f, 1.0f));
    s.pour({-1.5f, 0}, {1.5f, 1.0f});
    const Entity light = s.box({-0.7f, 1.6f}, {0.6f, 0.6f}, 0.12f); // a third of the water's
    const Entity heavy = s.box({0.7f, 1.6f}, {0.6f, 0.6f}, 1.5f);
    s.run(420);
    CHECK(lowest(s.fluid) > -0.01f);
    CHECK(highest(s.fluid) < 1.6f);
    const float floating = s.world.get<Transform2D>(light)->position.y;
    CHECK(floating > 0.9f);
    CHECK(floating < 1.5f);
    CHECK(s.world.get<Transform2D>(heavy)->position.y < 0.45f);
}
