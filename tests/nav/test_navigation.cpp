#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/nav/Navigation.hpp>
#include <splitter/physics/Physics.hpp>

#include <doctest/doctest.h>

#include <cmath>

using namespace splitter;

namespace {

constexpr float kDt = 1.0f / 60.0f;

void setUp(World& world) {
    registerPhysicsComponents(world.registry());
    registerNavComponents(world.registry());
}

Entity box(World& world, Vec3 center, Vec3 size, const char* name = "box") {
    const Entity e = world.create(name);
    Transform3D t;
    t.position = center;
    world.add<Transform3D>(e, t);
    Collider c;
    c.size = size;
    world.add<Collider>(e, c);
    return e;
}

/// A 20 x 20 m floor with its top at y = 0.
Entity floor(World& world) {
    return box(world, {0.0f, -0.5f, 0.0f}, {20.0f, 1.0f, 20.0f}, "floor");
}

float pathLength(const std::vector<Vec3>& path) {
    float total = 0.0f;
    for (std::size_t i = 1; i < path.size(); ++i) {
        total += distance(path[i - 1], path[i]);
    }
    return total;
}

float flatDistance(Vec3 a, Vec3 b) {
    return std::hypot(a.x - b.x, a.z - b.z);
}

Entity agentAt(World& world, Vec3 position, const char* name = "agent") {
    const Entity e = world.create(name);
    Transform3D t;
    t.position = position;
    world.add<Transform3D>(e, t);
    world.add<NavAgent>(e);
    return e;
}

void run(NavWorld& nav, World& world, int steps, PhysicsWorld* physics = nullptr) {
    for (int i = 0; i < steps; ++i) {
        nav.step(world, kDt);
        if (physics != nullptr) {
            physics->step(world, kDt);
        }
    }
}

} // namespace

TEST_CASE("nav components are registered for scene files and scripts") {
    World world;
    setUp(world);
    CHECK(world.registry().find("NavAgent") != nullptr);
    CHECK(world.registry().find("NavArea") != nullptr);
    const auto* settings = world.registry().find("NavMeshSettings");
    REQUIRE(settings != nullptr);
    REQUIRE(settings->field("maxSlope") != nullptr);
    CHECK(settings->field("maxSlope")->type == FieldType::Angle);
}

TEST_CASE("a navmesh is built from static colliders and finds a straight path") {
    World world;
    setUp(world);
    floor(world);
    NavWorld nav;
    CHECK_FALSE(nav.ready());
    nav.update(world);
    REQUIRE(nav.ready());
    CHECK(nav.tileCount() > 0);
    const auto path = nav.findPath({-8.0f, 0.0f, 0.0f}, {8.0f, 0.0f, 0.0f});
    REQUIRE(path);
    REQUIRE(path->size() == 2);
    CHECK(path->back().x == doctest::Approx(8.0f).epsilon(0.01));
    CHECK(std::abs(path->back().y) < 0.3f);

    const auto snapped = nav.nearestPoint({3.0f, 1.0f, 3.0f});
    REQUIRE(snapped);
    CHECK(std::abs(snapped->y) < 0.3f);
    CHECK_FALSE(nav.nearestPoint({0.0f, 50.0f, 0.0f}));

    const auto random = nav.randomPoint({0.0f, 0.0f, 0.0f}, 3.0f);
    REQUIRE(random);
    CHECK(flatDistance(*random, {}) < 3.5f);
    const auto anywhere = nav.randomPoint({}, 0.0f);
    REQUIRE(anywhere);
    CHECK(std::abs(anywhere->x) < 10.0f);
}

TEST_CASE("paths go around walls, and moving a wall rebuilds only nearby tiles") {
    World world;
    setUp(world);
    floor(world);
    // A wall across the middle with a gap at z > 6.
    const Entity wall = box(world, {0.0f, 1.0f, -2.0f}, {0.5f, 2.0f, 16.0f}, "wall");
    NavMeshSettings settings;
    settings.tileSize = 16; // small tiles, so a local change leaves most of them alone
    world.add<NavMeshSettings>(world.create("settings"), settings);
    NavWorld nav;
    nav.update(world);
    const int fullBuild = nav.tileBuilds();
    const auto around = nav.findPath({-5.0f, 0.0f, 0.0f}, {5.0f, 0.0f, 0.0f});
    REQUIRE(around);
    CHECK(around->size() > 2);
    CHECK(pathLength(*around) > 14.0f);

    // Nothing changed: nothing rebuilds.
    nav.update(world);
    CHECK(nav.tileBuilds() == fullBuild);

    // Slide the wall out of the way: the path is straight again.
    world.get<Transform3D>(wall)->position.x = 8.0f;
    nav.update(world);
    CHECK(nav.tileBuilds() > fullBuild);
    CHECK(nav.tileBuilds() - fullBuild < fullBuild);
    const auto straight = nav.findPath({-5.0f, 0.0f, 0.0f}, {5.0f, 0.0f, 0.0f});
    REQUIRE(straight);
    CHECK(pathLength(*straight) == doctest::Approx(10.0f).epsilon(0.05));
}

TEST_CASE("costly nav areas are avoided and blocked ones cut the path") {
    World world;
    setUp(world);
    floor(world);
    // Mud across the direct route, a detour around it, and the wall from before.
    const Entity mud = world.create("mud");
    Transform3D t;
    t.position = {0.0f, 0.0f, 0.0f};
    world.add<Transform3D>(mud, t);
    NavArea area;
    area.size = {4.0f, 1.0f, 8.0f};
    area.cost = 10.0f;
    world.add<NavArea>(mud, area);

    NavWorld nav;
    nav.update(world);
    const auto detour = nav.findPath({-6.0f, 0.0f, 0.0f}, {6.0f, 0.0f, 0.0f});
    REQUIRE(detour);
    bool leftTheLine = false;
    for (const Vec3& p : *detour) {
        leftTheLine = leftTheLine || std::abs(p.z) > 3.9f;
    }
    CHECK(leftTheLine);

    // Make it a blocker that spans the whole floor: no way across.
    world.get<NavArea>(mud)->blocked = true;
    world.get<NavArea>(mud)->size = {2.0f, 1.0f, 30.0f};
    nav.update(world);
    const auto blocked = nav.findPath({-6.0f, 0.0f, 0.0f}, {6.0f, 0.0f, 0.0f});
    REQUIRE(blocked); // a partial path, ending as close as it can
    CHECK(blocked->back().x < -0.9f);
}

TEST_CASE("loading a scene again reuses the navmesh that was built for it") {
    const auto build = [](World& world, bool backwards, float doorX) {
        setUp(world);
        NavMeshSettings settings;
        settings.tileSize = 16;
        world.add<NavMeshSettings>(world.create("settings"), settings);
        // In another order the colliders get other entity numbers, as they do in a reload.
        if (backwards) {
            box(world, {doorX, 1.0f, -2.0f}, {0.5f, 2.0f, 16.0f}, "wall");
            floor(world);
        } else {
            floor(world);
            box(world, {doorX, 1.0f, -2.0f}, {0.5f, 2.0f, 16.0f}, "wall");
        }
    };
    const auto sameMesh = [](const MeshData& a, const MeshData& b) {
        REQUIRE(a.vertices.size() == b.vertices.size());
        bool same = a.indices == b.indices;
        for (std::size_t i = 0; i < a.vertices.size(); ++i) {
            same = same && a.vertices[i].position == b.vertices[i].position;
        }
        return same;
    };
    NavWorld nav;
    World first;
    build(first, false, 0.0f);
    nav.update(first);
    const int built = nav.tileBuilds();
    const MeshData mesh = nav.debugMesh();
    REQUIRE(built > 0);

    nav.clear();
    CHECK_FALSE(nav.ready());
    World again;
    build(again, true, 0.0f);
    nav.update(again);
    CHECK(nav.ready());
    CHECK(nav.tileBuilds() == built);
    CHECK(sameMesh(nav.debugMesh(), mesh));
    const auto path = nav.findPath({-5.0f, 0.0f, 0.0f}, {5.0f, 0.0f, 0.0f});
    REQUIRE(path);
    CHECK(pathLength(*path) > 14.0f);

    // A scene that differs in one place builds only the tiles there, and gets what a
    // navmesh without a past gets.
    nav.clear();
    World moved;
    build(moved, false, 4.0f);
    nav.update(moved);
    CHECK(nav.tileBuilds() > built);
    CHECK(nav.tileBuilds() - built < built);
    NavWorld fresh;
    fresh.update(moved);
    CHECK(sameMesh(nav.debugMesh(), fresh.debugMesh()));

    // Other settings make other tiles.
    nav.clear();
    const int before = nav.tileBuilds();
    moved.each<NavMeshSettings>([](Entity, NavMeshSettings& s) { s.agentRadius = 0.8f; });
    nav.update(moved);
    CHECK(nav.tileBuilds() - before == fresh.tileBuilds());
}

TEST_CASE("a door that opens and closes again builds its tiles once") {
    World world;
    setUp(world);
    floor(world);
    const Entity door = box(world, {0.0f, 1.0f, 0.0f}, {0.5f, 2.0f, 20.0f}, "door");
    NavWorld nav;
    const auto length = [&] {
        nav.update(world);
        const auto path = nav.findPath({-5.0f, 0.0f, 0.0f}, {5.0f, 0.0f, 0.0f});
        return path ? pathLength(*path) : 0.0f;
    };
    CHECK(length() < 6.0f); // as far as the door
    world.get<Transform3D>(door)->position.y = 20.0f;
    CHECK(length() == doctest::Approx(10.0f).epsilon(0.05));
    world.get<Transform3D>(door)->position.y = 1.0f;
    CHECK(length() < 6.0f);
    const int builds = nav.tileBuilds();
    for (int i = 0; i < 3; ++i) {
        world.get<Transform3D>(door)->position.y = 20.0f;
        CHECK(length() == doctest::Approx(10.0f).epsilon(0.05));
        world.get<Transform3D>(door)->position.y = 1.0f;
        CHECK(length() < 6.0f);
    }
    CHECK(nav.tileBuilds() == builds);
}

TEST_CASE("nav areas keep their own costs when a scene with others follows") {
    // Mud in the way, with room to go around it.
    const auto detours = [](NavWorld& nav, std::initializer_list<float> elsewhere, float cost) {
        World world;
        setUp(world);
        floor(world);
        const auto mud = [&](Vec3 position, Vec3 size, float price) {
            const Entity e = world.create("mud");
            Transform3D t;
            t.position = position;
            world.add<Transform3D>(e, t);
            NavArea area;
            area.size = size;
            area.cost = price;
            world.add<NavArea>(e, area);
        };
        float x = -8.0f;
        for (const float price : elsewhere) {
            mud({x, 0.0f, 8.0f}, {1.0f, 2.0f, 1.0f}, price);
            x += 2.0f;
        }
        mud({0.0f, 0.0f, 0.0f}, {4.0f, 2.0f, 8.0f}, cost);
        nav.clear();
        nav.update(world);
        const auto path = nav.findPath({-5.0f, 0.0f, 0.0f}, {5.0f, 0.0f, 0.0f});
        REQUIRE(path);
        return pathLength(*path) > 11.0f;
    };
    NavWorld nav;
    CHECK(detours(nav, {}, 10.0f));
    CHECK_FALSE(detours(nav, {}, 1.1f));
    CHECK(detours(nav, {1.1f}, 10.0f));
    CHECK_FALSE(detours(nav, {10.0f}, 1.1f));
}

TEST_CASE("an agent walks to its destination and reports arrival") {
    World world;
    setUp(world);
    floor(world);
    box(world, {0.0f, 1.0f, -2.0f}, {0.5f, 2.0f, 16.0f}, "wall");
    const Entity agent = agentAt(world, {-5.0f, 0.0f, 0.0f});
    auto* a = world.get<NavAgent>(agent);
    a->destination = {5.0f, 0.0f, 0.0f};
    a->moving = true;
    NavWorld nav;
    run(nav, world, 10);
    CHECK(world.get<NavAgent>(agent)->state == "moving");
    CHECK(length(world.get<NavAgent>(agent)->velocity) > 0.5f);
    run(nav, world, 60 * 10);
    const auto& done = *world.get<NavAgent>(agent);
    CHECK(done.state == "arrived");
    CHECK_FALSE(done.moving);
    CHECK(flatDistance(world.get<Transform3D>(agent)->position, {5.0f, 0.0f, 0.0f}) < 0.3f);

    // Somewhere off the navmesh entirely.
    world.get<NavAgent>(agent)->destination = {0.0f, 0.0f, 80.0f};
    world.get<NavAgent>(agent)->moving = true;
    run(nav, world, 2);
    CHECK(world.get<NavAgent>(agent)->state == "unreachable");
    CHECK_FALSE(world.get<NavAgent>(agent)->moving);
}

TEST_CASE("an agent stops as close as it can to a destination it cannot reach") {
    World world;
    setUp(world);
    floor(world);
    // A raised island nobody can climb onto.
    box(world, {7.0f, 1.5f, 0.0f}, {4.0f, 3.0f, 4.0f}, "island");
    const Entity agent = agentAt(world, {-5.0f, 0.0f, 0.0f});
    world.get<NavAgent>(agent)->destination = {7.0f, 3.0f, 0.0f};
    world.get<NavAgent>(agent)->moving = true;
    NavWorld nav;
    run(nav, world, 60 * 8);
    CHECK(world.get<NavAgent>(agent)->state == "unreachable");
    CHECK(world.get<Transform3D>(agent)->position.x > 3.0f);
}

TEST_CASE("agents crossing paths steer around each other") {
    World world;
    setUp(world);
    floor(world);
    const Entity a = agentAt(world, {-5.0f, 0.0f, 0.0f}, "a");
    const Entity b = agentAt(world, {5.0f, 0.0f, 0.0f}, "b");
    world.get<NavAgent>(a)->destination = {5.0f, 0.0f, 0.0f};
    world.get<NavAgent>(a)->moving = true;
    world.get<NavAgent>(b)->destination = {-5.0f, 0.0f, 0.0f};
    world.get<NavAgent>(b)->moving = true;
    NavWorld nav;
    float closest = 100.0f;
    for (int i = 0; i < 60 * 8; ++i) {
        nav.step(world, kDt);
        closest = std::min(closest, flatDistance(world.get<Transform3D>(a)->position,
                                                 world.get<Transform3D>(b)->position));
    }
    CHECK(closest > 0.5f); // two radii of 0.4 would be 0.8; allow a little squeeze
    CHECK(world.get<NavAgent>(a)->state == "arrived");
    CHECK(world.get<NavAgent>(b)->state == "arrived");
}

TEST_CASE("an army sent off at once gets there, the same way every time") {
    std::vector<Vec3> ends[2];
    for (auto& end : ends) {
        World world;
        setUp(world);
        box(world, {0.0f, -0.5f, 0.0f}, {60.0f, 1.0f, 60.0f}, "floor");
        box(world, {0.0f, 1.0f, 0.0f}, {1.0f, 2.0f, 30.0f}, "wall");
        std::vector<Entity> army;
        for (int i = 0; i < 400; ++i) {
            const Vec3 place{static_cast<float>(i % 20) - 25.0f, 0.0f,
                             static_cast<float>(i / 20) - 10.0f};
            army.push_back(agentAt(world, place));
            auto* agent = world.get<NavAgent>(army.back());
            agent->destination = place + Vec3{30.0f, 0.0f, 0.0f};
            agent->moving = true;
        }
        NavWorld nav;
        run(nav, world, 1);
        // More orders than are planned in a step, but nobody is told anything else.
        for (const Entity e : army) {
            CHECK(world.get<NavAgent>(e)->state == "moving");
        }
        run(nav, world, 5);
        for (const Entity e : army) {
            CHECK(length(world.get<NavAgent>(e)->velocity) > 0.0f);
        }
        run(nav, world, 60 * 20);
        int across = 0;
        float closest = 100.0f;
        for (std::size_t i = 0; i < army.size(); ++i) {
            const Vec3 at = world.get<Transform3D>(army[i])->position;
            across += at.x > 0.5f ? 1 : 0;
            end.push_back(at);
            for (std::size_t j = 0; j < i; ++j) {
                closest = std::min(closest, flatDistance(at, end[j]));
            }
        }
        CHECK(across > 390);
        CHECK(closest > 0.3f); // two radii would be 0.8
    }
    CHECK(ends[0] == ends[1]);
}

TEST_CASE("an agent gets past others who stand in its way for good") {
    World world;
    setUp(world);
    floor(world);
    NavWorld nav;
    // Two rings standing shoulder to shoulder around the place to go.
    std::vector<std::pair<Entity, Vec3>> ring;
    for (const auto& [count, radius] : {std::pair{14, 2.0f}, std::pair{21, 3.0f}}) {
        for (int i = 0; i < count; ++i) {
            const float angle = 6.2832f * static_cast<float>(i) / static_cast<float>(count);
            const Vec3 at{std::cos(angle) * radius, 0.0f, std::sin(angle) * radius};
            ring.emplace_back(agentAt(world, at), at);
        }
    }
    const Entity last = agentAt(world, {-8.0f, 0.0f, 0.0f});
    run(nav, world, 10);
    world.get<NavAgent>(last)->destination = {0.0f, 0.0f, 0.0f};
    world.get<NavAgent>(last)->moving = true;
    run(nav, world, 60 * 10);
    CHECK(world.get<NavAgent>(last)->state == "arrived");
    CHECK(flatDistance(world.get<Transform3D>(last)->position, {}) < 0.5f);
    // They made room, and no more than that.
    for (const auto& [entity, at] : ring) {
        CHECK(flatDistance(world.get<Transform3D>(entity)->position, at) < 1.0f);
    }
}

TEST_CASE("an agent told to stop, or sent elsewhere, forgets its old order") {
    World world;
    setUp(world);
    floor(world);
    const Entity e = agentAt(world, {-5.0f, 0.0f, 0.0f});
    auto* agent = world.get<NavAgent>(e);
    agent->destination = {5.0f, 0.0f, 0.0f};
    agent->moving = true;
    NavWorld nav;
    run(nav, world, 60);
    agent->moving = false;
    run(nav, world, 60);
    CHECK(agent->state == "idle");
    CHECK(length(agent->velocity) < 0.01f);
    agent->destination = {-5.0f, 0.0f, 5.0f};
    agent->moving = true;
    run(nav, world, 60 * 5);
    CHECK(agent->state == "arrived");
    CHECK(flatDistance(world.get<Transform3D>(e)->position, agent->destination) < 0.3f);
}

TEST_CASE("an agent with a character controller walks by driving it") {
    World world;
    setUp(world);
    floor(world);
    box(world, {0.0f, 1.0f, -2.0f}, {0.5f, 2.0f, 16.0f}, "wall");
    const Entity agent = agentAt(world, {-5.0f, 0.0f, 0.0f});
    world.add<CharacterController>(agent);
    world.get<NavAgent>(agent)->destination = {5.0f, 0.0f, 0.0f};
    world.get<NavAgent>(agent)->moving = true;
    NavWorld nav;
    PhysicsWorld physics;
    run(nav, world, 30, &physics);
    CHECK(length(world.get<CharacterController>(agent)->move) > 0.5f);
    run(nav, world, 60 * 12, &physics);
    CHECK(world.get<NavAgent>(agent)->state == "arrived");
    CHECK(flatDistance(world.get<Transform3D>(agent)->position, {5.0f, 0.0f, 0.0f}) < 0.4f);
    CHECK(length(world.get<CharacterController>(agent)->move) < 0.01f);
}

TEST_CASE("the navmesh debug mesh faces up") {
    World world;
    setUp(world);
    floor(world);
    NavWorld nav;
    nav.update(world);
    const MeshData mesh = nav.debugMesh();
    REQUIRE(mesh.triangleCount() > 0);
    const Vec3 p0 = mesh.vertices[mesh.indices[0]].position;
    const Vec3 p1 = mesh.vertices[mesh.indices[1]].position;
    const Vec3 p2 = mesh.vertices[mesh.indices[2]].position;
    CHECK(cross(p1 - p0, p2 - p0).y > 0.0f);
}
