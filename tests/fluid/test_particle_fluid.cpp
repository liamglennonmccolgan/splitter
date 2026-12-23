#include "splitter/fluid/FluidSurface.hpp"
#include "splitter/fluid/ParticleFluid.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

using namespace splitter;

namespace {

/// Flat walls, and nothing that moves.
class Tank final : public FluidSolids {
public:
    explicit Tank(std::vector<Plane> planes) : walls(std::move(planes)) {}

    std::vector<Plane> walls;

    void findContacts(const FluidProbe& probe, std::vector<FluidContact>& contacts,
                      std::vector<FluidBody>& bodies) override {
        bodies.emplace_back();
        for (std::uint32_t i = 0; i < probe.to.size(); ++i) {
            for (const Plane& wall : walls) {
                if (wall.distanceTo(probe.to[i]) < probe.reach) {
                    contacts.push_back({i, 0, wall});
                }
            }
        }
    }
    void applyImpulses(std::span<const FluidBody>, float) override {}
    std::vector<FloatingBody> bodiesIn(const Aabb&) override { return {}; }
    float applyBuoyancy(std::uint64_t, const Buoyancy&, float) override { return 0.0f; }
    std::optional<float> groundBelow(Vec3, float) override { return std::nullopt; }
};

constexpr float kDt = 1.0f / 60.0f;
constexpr Vec3 kGravity{0.0f, -9.81f, 0.0f};

/// The insides of a tank one unit wide, and that deep in 3D.
std::vector<Plane> tank(bool twoD) {
    std::vector<Plane> walls{Plane::fromPointNormal({0, 0, 0}, {0, 1, 0}),
                             Plane::fromPointNormal({0, 0, 0}, {1, 0, 0}),
                             Plane::fromPointNormal({1, 0, 0}, {-1, 0, 0})};
    if (!twoD) {
        walls.push_back(Plane::fromPointNormal({0, 0, 0}, {0, 0, 1}));
        walls.push_back(Plane::fromPointNormal({0, 0, 1}, {0, 0, -1}));
    }
    return walls;
}

/// Fills a box with particles.
void fill(ParticleFluid& fluid, Vec3 from, Vec3 to) {
    const float d = fluid.settings().spacing;
    for (float y = from.y + d / 2; y < to.y; y += d) {
        for (float x = from.x + d / 2; x < to.x; x += d) {
            for (float z = fluid.twoD() ? 0.0f : from.z + d / 2; z < (fluid.twoD() ? d / 2 : to.z);
                 z += d) {
                fluid.add({x, y, z}, {});
            }
        }
    }
}

float averageHeight(const ParticleFluid& fluid) {
    float sum = 0.0f;
    for (const Vec3 p : fluid.positions()) {
        sum += p.y;
    }
    return sum / static_cast<float>(fluid.size());
}

float averageSpeed(const ParticleFluid& fluid) {
    float sum = 0.0f;
    for (const Vec3 v : fluid.velocities()) {
        sum += length(v);
    }
    return sum / static_cast<float>(fluid.size());
}

} // namespace

TEST_CASE("liquid levels out, keeps its volume, and comes to rest") {
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        Tank world(tank(twoD));
        ParticleFluid fluid(twoD);
        ParticleFluidSettings settings;
        settings.spacing = twoD ? 0.05f : 0.1f;
        settings.density = twoD ? 1.0f : 1000.0f;
        settings.viscosity = 0.2f;
        fluid.configure(settings);
        fill(fluid, {0, 0, 0}, {0.5f, 1.0f, 1.0f}); // half the tank, so half as high at rest
        const std::size_t count = fluid.size();
        for (int i = 0; i < 480; ++i) {
            fluid.step(kDt, kGravity, &world);
        }
        REQUIRE(fluid.size() == count);
        CHECK(2.0f * averageHeight(fluid) == doctest::Approx(0.5f).epsilon(0.1));
        CHECK(averageSpeed(fluid) < 0.08f);
        float left = 0.0f;
        for (const Vec3 p : fluid.positions()) {
            left += p.x < 0.5f ? 1.0f : 0.0f;
            CHECK(p.y > -0.01f);
            CHECK(p.x > -0.01f);
            CHECK(p.x < 1.01f);
            if (twoD) {
                CHECK(p.z == 0.0f);
            }
        }
        CHECK(left / static_cast<float>(count) == doctest::Approx(0.5f).epsilon(0.1));
    }
}

TEST_CASE("liquid moves the same way every time") {
    std::vector<Vec3> first;
    for (int run = 0; run < 2; ++run) {
        Tank world(tank(false));
        ParticleFluid fluid;
        fill(fluid, {0, 0, 0}, {0.5f, 1.0f, 1.0f});
        for (int i = 0; i < 60; ++i) {
            fluid.step(kDt, kGravity, &world);
        }
        if (run == 0) {
            first.assign(fluid.positions().begin(), fluid.positions().end());
        } else {
            CHECK(std::ranges::equal(first, fluid.positions()));
        }
    }
}

TEST_CASE("a swirl lasts in thin liquid, and not in thick") {
    // Turns liquid around once with a push, and measures what is left of it.
    const auto swirlAfter = [](bool twoD, float viscosity, int steps) {
        Tank world(tank(twoD));
        ParticleFluid fluid(twoD);
        ParticleFluidSettings settings;
        settings.spacing = twoD ? 0.05f : 0.1f;
        settings.density = twoD ? 1.0f : 1000.0f;
        settings.viscosity = 1.0f;
        fluid.configure(settings);
        fill(fluid, {0, 0, 0}, {1, 1, 1});
        for (int i = 0; i < 120; ++i) {
            fluid.step(kDt, kGravity, &world);
        }
        settings.viscosity = viscosity;
        fluid.configure(settings);
        const auto swirl = [](Vec3 p) {
            return Vec3{std::sin(kPi * p.x) * std::cos(kPi * p.y),
                        -std::cos(kPi * p.x) * std::sin(kPi * p.y), 0.0f};
        };
        const auto strength = [&] {
            float sum = 0.0f;
            for (std::size_t i = 0; i < fluid.size(); ++i) {
                sum += dot(fluid.velocities()[i], swirl(fluid.positions()[i]));
            }
            return sum;
        };
        fluid.push([&](Vec3 p, Vec3) { return swirl(p); });
        const float before = strength();
        for (int i = 0; i < steps; ++i) {
            fluid.step(kDt, kGravity, &world);
        }
        return strength() / before;
    };
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        const float thin = swirlAfter(twoD, 0.02f, 60);
        CHECK(thin > 0.5f);
        CHECK(thin < 1.0f);
        CHECK(swirlAfter(twoD, 2.0f, 60) < 0.2f);
    }
}

TEST_CASE("a thin liquid still comes to rest") {
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        Tank world(tank(twoD));
        ParticleFluid fluid(twoD);
        ParticleFluidSettings settings;
        settings.spacing = twoD ? 0.05f : 0.1f;
        settings.density = twoD ? 1.0f : 1000.0f;
        fluid.configure(settings);
        fill(fluid, {0, 0, 0}, {0.5f, 1.0f, 1.0f});
        for (int i = 0; i < 1200; ++i) {
            fluid.step(kDt, kGravity, &world);
        }
        CHECK(averageSpeed(fluid) < 0.05f);
        CHECK(2.0f * averageHeight(fluid) == doctest::Approx(0.5f).epsilon(0.1));
    }
}

TEST_CASE("thick liquid spreads more slowly than thin") {
    const auto widthAfter = [](float viscosity) {
        Tank world({Plane::fromPointNormal({0, 0, 0}, {0, 1, 0})});
        ParticleFluid fluid(true);
        ParticleFluidSettings settings;
        settings.spacing = 0.05f;
        settings.density = 1.0f;
        settings.viscosity = viscosity;
        settings.friction = viscosity > 1.0f ? 1.0f : 0.1f;
        fluid.configure(settings);
        fill(fluid, {0, 0, 0}, {0.5f, 0.5f, 0});
        for (int i = 0; i < 40; ++i) {
            fluid.step(kDt, kGravity, &world);
        }
        const auto [low, high] = std::ranges::minmax(fluid.positions(), {}, &Vec3::x);
        return high.x - low.x;
    };
    CHECK(widthAfter(6.0f) < 0.75f * widthAfter(0.02f));
}

TEST_CASE("particles on top of each other come apart, and fast ones stay finite") {
    ParticleFluid fluid;
    for (int i = 0; i < 20; ++i) {
        fluid.add({0, 0, 0}, {0, 0, 0});
    }
    fluid.add({0.05f, 0, 0}, {1e6f, 0, 0});
    for (int i = 0; i < 60; ++i) {
        fluid.step(kDt, {}, nullptr);
    }
    float farthest = 0.0f;
    for (const Vec3 p : fluid.positions()) {
        REQUIRE(std::isfinite(length(p)));
        farthest = std::max(farthest, length(p));
    }
    CHECK(farthest > 0.05f);
}

TEST_CASE("liquid particles can be pushed and removed") {
    ParticleFluid fluid;
    fill(fluid, {0, 0, 0}, {1.0f, 0.1f, 0.1f});
    REQUIRE(fluid.size() == 10);
    fluid.push([](Vec3 p, Vec3) { return p.x > 0.5f ? Vec3{0, 3, 0} : Vec3{}; });
    CHECK(averageSpeed(fluid) == doctest::Approx(1.5f));
    CHECK(fluid.removeIf([&](std::size_t i) { return fluid.positions()[i].x < 0.5f; }) == 5);
    CHECK(fluid.size() == 5);
    CHECK(averageSpeed(fluid) == doctest::Approx(3.0f));
    fluid.clear();
    fluid.step(kDt, kGravity, nullptr);
    CHECK(fluid.size() == 0);
}

TEST_CASE("the surface of a liquid is closed and faces out") {
    ParticleFluid fluid;
    fill(fluid, {-0.3f, -0.4f, -0.7f}, {0.7f, 0.6f, 0.3f});
    FluidMesh mesh;
    buildFluidSurface(fluid.positions(), fluid.velocities(), 0.1f, 1.25f, false, mesh);
    REQUIRE(mesh.indices.size() > 300);
    REQUIRE(mesh.normals.size() == mesh.positions.size());
    REQUIRE(mesh.flows.size() == mesh.positions.size());
    double volume = 0.0;
    Vec3 total;
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
        const Vec3 a = mesh.positions[mesh.indices[i]];
        const Vec3 b = mesh.positions[mesh.indices[i + 1]];
        const Vec3 c = mesh.positions[mesh.indices[i + 2]];
        const Vec3 normal = cross(b - a, c - a);
        volume += dot(a, cross(b, c)) / 6.0;
        total += normal; // adds up to nothing if there are no holes
        CHECK(dot(normal, mesh.normals[mesh.indices[i]]) > -1e-6f);
    }
    CHECK(volume == doctest::Approx(1.0).epsilon(0.25));
    CHECK(length(total) < 1e-3f);
}

TEST_CASE("the surface of a 2D liquid fills its outline") {
    ParticleFluid fluid(true);
    fill(fluid, {-0.5f, -0.5f, 0}, {0.5f, 0.5f, 0});
    FluidMesh mesh;
    buildFluidSurface(fluid.positions(), fluid.velocities(), 0.1f, 2.0f, true, mesh);
    float area = 0.0f;
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
        const Vec3 a = mesh.positions[mesh.indices[i]];
        const Vec3 normal =
            cross(mesh.positions[mesh.indices[i + 1]] - a, mesh.positions[mesh.indices[i + 2]] - a);
        CHECK(normal.z >= 0.0f);
        area += 0.5f * normal.z;
    }
    CHECK(area == doctest::Approx(1.0f).epsilon(0.15));
}
