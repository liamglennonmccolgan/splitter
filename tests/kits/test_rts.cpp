#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/kits/rts/Rts.hpp>
#include <splitter/nav/Navigation.hpp>
#include <splitter/physics/Physics.hpp>

#include <doctest/doctest.h>

#include <cmath>

using namespace splitter;

namespace {

/// A camera 20 m above the origin looking straight down, 800 x 600 pixels.
rts::ScreenView topDown() {
    const Mat4 view = Mat4::lookAt({0.0f, 20.0f, 0.0f}, {}, {0.0f, 0.0f, -1.0f});
    const Mat4 projection =
        Mat4::perspective(degreesToRadians(60.0f), 800.0f / 600.0f, 0.1f, 100.0f);
    return {projection * view, {800.0f, 600.0f}};
}

Entity unitAt(World& world, Vec3 position, const char* team = "player") {
    const Entity e = world.create("unit");
    Transform3D t;
    t.position = position;
    world.add<Transform3D>(e, t);
    rts::Selectable s;
    s.team = team;
    world.add<rts::Selectable>(e, s);
    world.add<NavAgent>(e);
    return e;
}

Vec2 pixelOf(const rts::ScreenView& v, Vec3 p) {
    return *worldToScreen(v.viewProjection, p + Vec3{0.0f, 0.9f, 0.0f}, v.viewport);
}

} // namespace

TEST_CASE("box selection picks the team's units inside the box") {
    World world;
    rts::registerComponents(world.registry());
    registerNavComponents(world.registry());
    const auto view = topDown();
    const Entity left = unitAt(world, {-4.0f, 0.0f, 0.0f});
    const Entity middle = unitAt(world, {0.0f, 0.0f, 0.0f});
    const Entity right = unitAt(world, {4.0f, 0.0f, 0.0f});
    const Entity enemy = unitAt(world, {-1.0f, 0.0f, 0.0f}, "enemy");

    const Vec2 a = pixelOf(view, {-5.0f, 0.0f, -1.0f});
    const Vec2 b = pixelOf(view, {1.0f, 0.0f, 1.0f});
    CHECK(rts::selectInBox(world, view, {b.x, b.y, a.x - b.x, a.y - b.y}, "player") == 2);
    CHECK(world.get<rts::Selectable>(left)->selected);
    CHECK(world.get<rts::Selectable>(middle)->selected);
    CHECK_FALSE(world.get<rts::Selectable>(right)->selected);
    CHECK_FALSE(world.get<rts::Selectable>(enemy)->selected);
    CHECK(rts::selected(world, "player").size() == 2);

    // A click on the right unit replaces the selection; shift-click adds.
    const Vec2 r = pixelOf(view, {4.0f, 0.0f, 0.0f});
    CHECK(rts::selectInBox(world, view, {r.x, r.y, 1.0f, 1.0f}, "player") == 1);
    CHECK(world.get<rts::Selectable>(right)->selected);
    const Vec2 l = pixelOf(view, {-4.0f, 0.0f, 0.0f});
    CHECK(rts::selectInBox(world, view, {l.x, l.y, 0.0f, 0.0f}, "player", true) == 2);
    CHECK(rts::pickAt(world, view, l, "player") == left);
    CHECK(rts::pickAt(world, view, {1.0f, 1.0f}, "player") == kNullEntity);

    // Clicking empty ground clears it.
    CHECK(rts::selectInBox(world, view, {1.0f, 1.0f, 0.0f, 0.0f}, "player") == 0);
}

TEST_CASE("formation slots form a wide block facing the given way") {
    const auto slots = rts::formationSlots({10.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, 10, 2.0f);
    REQUIRE(slots.size() == 10);
    // 10 units: 5 columns by 2 rows, front row (smaller z) first.
    CHECK(slots[0].z == doctest::Approx(-1.0f));
    CHECK(slots[9].z == doctest::Approx(1.0f));
    CHECK(slots[0].x == doctest::Approx(6.0f));
    CHECK(slots[4].x == doctest::Approx(14.0f));
    Vec3 center;
    for (const Vec3& s : slots) {
        center += s;
    }
    center = center / 10.0f;
    CHECK(center.x == doctest::Approx(10.0f));
    CHECK(center.z == doctest::Approx(0.0f));
    CHECK(rts::formationSlots({}, {}, 0, 1.0f).empty());
}

TEST_CASE("a group ordered to move keeps its order and arrives in formation") {
    World world;
    rts::registerComponents(world.registry());
    registerNavComponents(world.registry());
    registerPhysicsComponents(world.registry());
    const Entity ground = world.create("ground");
    Transform3D gt;
    gt.position = {0.0f, -0.5f, 0.0f};
    world.add<Transform3D>(ground, gt);
    Collider c;
    c.size = {40.0f, 1.0f, 40.0f};
    world.add<Collider>(ground, c);

    std::vector<Entity> units;
    for (int i = 0; i < 6; ++i) {
        units.push_back(unitAt(world, {static_cast<float>(i) * 1.5f - 4.0f, 0.0f, 10.0f}));
    }
    NavWorld nav;
    CHECK(rts::moveInFormation(world, nav, units, {0.0f, 0.0f, -8.0f}, 1.5f) == 6);
    for (int i = 0; i < 60 * 10; ++i) {
        nav.step(world, 1.0f / 60.0f);
    }
    for (std::size_t i = 0; i < units.size(); ++i) {
        CHECK(world.get<NavAgent>(units[i])->state == "arrived");
        const Vec3 p = world.get<Transform3D>(units[i])->position;
        CHECK(std::abs(p.z + 8.0f) < 2.5f);
        // Marching north, units that share a row keep their left-to-right order.
        for (std::size_t j = 0; j < i; ++j) {
            const Vec3 q = world.get<Transform3D>(units[j])->position;
            if (std::abs(p.z - q.z) < 0.5f) {
                CHECK(q.x < p.x);
            }
        }
    }
}
