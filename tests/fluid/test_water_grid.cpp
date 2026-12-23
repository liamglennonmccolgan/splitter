#include "splitter/fluid/WaterGrid.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace splitter;

namespace {

constexpr float kDt = 1.0f / 60.0f;
constexpr float kGravity = 9.81f;

void run(WaterGrid& water, float seconds) {
    for (int i = 0; i < static_cast<int>(seconds / kDt); ++i) {
        water.step(kDt, kGravity);
    }
}

} // namespace

TEST_CASE("a wall of water collapses and levels out without losing a drop") {
    WaterGrid water;
    water.resize(40, 20, 0.25f, 0.0f);
    for (int z = 0; z < 20; ++z) {
        for (int x = 0; x < 10; ++x) {
            water.setDepth(water.index(x, z), 2.0f);
        }
    }
    const double before = water.volume();
    CHECK(before == doctest::Approx(25.0));
    run(water, 0.5f);
    CHECK(water.wet(water.index(15, 10)));
    CHECK(water.flowX(water.index(12, 10)) > 1.0f);
    water.damping = 1.0f;
    run(water, 30.0f);
    CHECK(water.volume() == doctest::Approx(before).epsilon(1e-4));
    CHECK(water.surface(water.index(2, 2)) == doctest::Approx(0.5f).epsilon(0.05));
    CHECK(water.surface(water.index(37, 17)) == doctest::Approx(0.5f).epsilon(0.05));
}

TEST_CASE("still water over uneven ground stays still, and stops costing anything") {
    WaterGrid water;
    water.resize(30, 30, 0.5f, -2.0f);
    for (int z = 0; z < 30; ++z) {
        for (int x = 0; x < 30; ++x) {
            water.setGround(water.index(x, z), -2.0f + 0.15f * static_cast<float>(x));
        }
    }
    water.fillTo(0.0f);
    run(water, 2.0f);
    CHECK(water.calm());
    CHECK(water.surface(water.index(3, 3)) == doctest::Approx(0.0f));
    CHECK_FALSE(water.wet(water.index(25, 3)));
    const auto revision = water.revision();
    run(water, 1.0f);
    CHECK(water.revision() == revision);
    CHECK(water.addVolume(2.0f, 2.0f, 1.0f, 1.0f) == doctest::Approx(1.0f));
    CHECK_FALSE(water.calm());
    run(water, 0.2f);
    CHECK(water.revision() != revision);
}

TEST_CASE("water runs downhill, and off open sides") {
    WaterGrid water;
    water.resize(40, 1, 0.5f, 0.0f);
    water.edges = WaterEdges::Open;
    for (int x = 0; x < 40; ++x) {
        water.setGround(water.index(x, 0), -0.1f * static_cast<float>(x));
    }
    for (int i = 0; i < 600; ++i) {
        water.addVolume(0.5f, 0.0f, 0.5f, 0.5f * kDt);
        water.step(kDt, kGravity);
    }
    // A steady river: as much passes as was poured in.
    const std::size_t middle = water.index(25, 0);
    CHECK(water.flowX(middle) > 0.5f);
    CHECK(water.flowX(middle) * water.depth(middle) == doctest::Approx(0.5f).epsilon(0.2));
    run(water, 30.0f);
    CHECK(water.volume() < 0.2);
}

TEST_CASE("a level side keeps water at its height") {
    WaterGrid water;
    water.resize(20, 20, 0.5f, -1.0f);
    water.edges = WaterEdges::Level;
    water.level = 0.0f;
    run(water, 20.0f); // starts empty: the sea comes in
    CHECK(water.surface(water.index(10, 10)) == doctest::Approx(0.0f).epsilon(0.05));
}

TEST_CASE("things in water push it aside, and it comes back") {
    WaterGrid water;
    water.resize(100, 1, 0.1f, -1.0f);
    water.damping = 1.0f;
    water.fillTo(0.0f);
    for (int x = 40; x < 60; ++x) {
        water.displace(water.index(x, 0), 0.2f);
    }
    run(water, 20.0f);
    // 0.4 square units pushed out over 10 units raises the surface by 0.04.
    CHECK(water.surface(water.index(5, 0)) == doctest::Approx(0.04f).epsilon(0.1));
    CHECK(water.surface(water.index(50, 0)) == doctest::Approx(0.04f).epsilon(0.1));
    CHECK(water.volume() == doctest::Approx(10.0).epsilon(1e-4));
    water.clearDisplaced();
    run(water, 20.0f);
    CHECK(std::abs(water.surface(water.index(50, 0))) < 0.01f);
}

TEST_CASE("water can be sampled, drained, saved, and restored") {
    WaterGrid water;
    water.resize(10, 10, 1.0f, -2.0f);
    water.fillTo(0.0f);
    const WaterGrid::Sample inside = water.sample(5.0f, 5.0f);
    CHECK(inside.wet);
    CHECK(inside.depth == doctest::Approx(2.0f));
    CHECK_FALSE(water.sample(-1.0f, 5.0f).wet);
    CHECK_FALSE(water.sample(5.0f, 11.0f).wet);
    // No more comes out than there was.
    CHECK(water.addVolume(5.0f, 5.0f, 0.5f, -1000.0f) > -30.0f);
    water.push(5.0f, 5.0f, 2.0f, 1.0f, 0.0f);
    run(water, 0.3f);

    WaterGrid copy;
    copy.resize(10, 10, 1.0f, -2.0f);
    REQUIRE(copy.restore(water.depths(), water.flowsX(), water.flowsZ()));
    run(copy, 0.5f);
    run(water, 0.5f);
    CHECK(copy.surface(copy.index(2, 7)) == doctest::Approx(water.surface(water.index(2, 7))));
    copy.resize(5, 5, 1.0f, 0.0f);
    CHECK_FALSE(copy.restore(water.depths(), water.flowsX(), water.flowsZ()));
}
