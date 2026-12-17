#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/nav/GridNav.hpp>
#include <splitter/physics/Physics2D.hpp>
#include <splitter/render/Components.hpp>

#include <doctest/doctest.h>

#include <cmath>

using namespace splitter;

namespace {

constexpr float kDt = 1.0f / 60.0f;

// 10 x 6 cells, a wall down column 4 with a gap at the bottom row.
Tilemap roomMap() {
    Tilemap map;
    map.solid = "#";
    map.rows = {
        "##########", //
        "#...#....#", //
        "#...#....#", //
        "#...#....#", //
        "#........#", //
        "##########", //
    };
    return map;
}

float length2(Vec2 v) {
    return std::sqrt(v.x * v.x + v.y * v.y);
}

/// The world position of cell (c, r)'s center for a map at the origin.
Vec2 cell(int c, int r) {
    return {static_cast<float>(c) + 0.5f, -static_cast<float>(r) - 0.5f};
}

bool pathAvoidsWalls(const Tilemap& map, const std::vector<Vec2>& path) {
    for (std::size_t i = 1; i < path.size(); ++i) {
        for (int s = 0; s <= 20; ++s) {
            const Vec2 p = path[i - 1] + (path[i] - path[i - 1]) * (static_cast<float>(s) / 20.0f);
            const int c = static_cast<int>(std::floor(p.x));
            const int r = static_cast<int>(std::floor(-p.y));
            if (map.solid.find(
                    map.rows[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)]) !=
                std::string::npos) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

TEST_CASE("a grid path goes around a wall through the gap") {
    const Tilemap map = roomMap();
    bool reached = false;
    const auto path = findGridPath(map, {}, cell(2, 1), cell(7, 1), true, &reached);
    REQUIRE(path);
    CHECK(reached);
    CHECK(path->front() == cell(2, 1));
    CHECK(path->back() == cell(7, 1));
    CHECK(path->size() >= 3);
    CHECK(pathAvoidsWalls(map, *path));
    bool wentThroughGap = false;
    for (const Vec2& p : *path) {
        wentThroughGap = wentThroughGap || p.y < -4.0f;
    }
    CHECK(wentThroughGap);
}

TEST_CASE("an open grid path is a straight line") {
    const Tilemap map = roomMap();
    const auto path = findGridPath(map, {}, {5.2f, -1.3f}, {8.4f, -3.6f});
    REQUIRE(path);
    CHECK(path->size() == 2);
}

TEST_CASE("grid paths never cut solid corners, with or without diagonals") {
    Tilemap map;
    map.solid = "#";
    map.rows = {
        "....", //
        ".#..", //
        "....", //
    };
    for (const bool diagonal : {true, false}) {
        const auto path = findGridPath(map, {}, cell(0, 0), cell(2, 2), diagonal);
        REQUIRE(path);
        CHECK(pathAvoidsWalls(map, *path));
    }
}

TEST_CASE("an unreachable grid goal ends at the nearest reachable cell") {
    Tilemap map;
    map.solid = "#";
    map.rows = {
        "......", //
        "...###", //
        "...#..", //
    };
    bool reached = true;
    const auto path = findGridPath(map, {}, cell(0, 0), cell(5, 2), true, &reached);
    REQUIRE(path);
    CHECK_FALSE(reached);
    CHECK(length2(path->back() - cell(5, 2)) < 2.5f);
    // Off the map entirely.
    CHECK_FALSE(findGridPath(map, {}, {-5.0f, 0.0f}, cell(1, 1)));
}

TEST_CASE("a 2D nav agent walks to its destination around walls") {
    World world;
    registerRenderComponents(world.registry());
    registerGridNavComponents(world.registry());
    const Entity level = world.create("level");
    world.add<Transform2D>(level);
    world.add<Tilemap>(level, roomMap());
    const Entity agent = world.create("agent");
    Transform2D t;
    t.position = cell(2, 1);
    world.add<Transform2D>(agent, t);
    NavAgent2D a;
    a.destination = cell(7, 1);
    a.moving = true;
    world.add<NavAgent2D>(agent, a);

    GridNav nav;
    nav.step(world, kDt);
    CHECK(world.get<NavAgent2D>(agent)->state == "moving");
    for (int i = 0; i < 60 * 5; ++i) {
        nav.step(world, kDt);
        const Vec2 p = world.get<Transform2D>(agent)->position;
        const char tile =
            world.get<Tilemap>(level)->rows[static_cast<std::size_t>(std::floor(-p.y))]
                                           [static_cast<std::size_t>(std::floor(p.x))];
        REQUIRE(tile != '#');
    }
    CHECK(world.get<NavAgent2D>(agent)->state == "arrived");
    CHECK(length2(world.get<Transform2D>(agent)->position - cell(7, 1)) < 0.01f);
}

TEST_CASE("a 2D nav agent with a dynamic body steers it with velocity") {
    World world;
    registerRenderComponents(world.registry());
    registerPhysics2DComponents(world.registry());
    registerGridNavComponents(world.registry());
    const Entity level = world.create("level");
    world.add<Transform2D>(level);
    world.add<Tilemap>(level, roomMap());
    Collider2D walls;
    walls.shape = "tilemap";
    world.add<Collider2D>(level, walls);

    const Entity agent = world.create("agent");
    Transform2D t;
    t.position = cell(2, 1);
    world.add<Transform2D>(agent, t);
    Collider2D body;
    body.shape = "circle";
    body.radius = 0.3f;
    world.add<Collider2D>(agent, body);
    RigidBody2D rb;
    rb.gravityScale = 0.0f;
    rb.lockRotation = true;
    world.add<RigidBody2D>(agent, rb);
    NavAgent2D a;
    a.destination = cell(7, 2);
    a.moving = true;
    world.add<NavAgent2D>(agent, a);

    GridNav nav;
    PhysicsWorld2D physics;
    for (int i = 0; i < 60 * 8; ++i) {
        nav.step(world, kDt);
        physics.step(world, kDt);
    }
    CHECK(world.get<NavAgent2D>(agent)->state == "arrived");
    CHECK(length2(world.get<Transform2D>(agent)->position - cell(7, 2)) < 0.15f);
}
