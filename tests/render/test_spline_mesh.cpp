// Geometry along splines, and colliding with and walking on it.
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/nav/Navigation.hpp>
#include <splitter/physics/Physics.hpp>
#include <splitter/physics/Physics2D.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/render/SplineMesh.hpp>
#include <splitter/spline/Polygon.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace splitter;

namespace {

constexpr float kDt = 1.0f / 60.0f;

/// Volume enclosed by a mesh: positive when every triangle faces outward.
float volume(const MeshData& m) {
    float v = 0.0f;
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        v += dot(m.vertices[m.indices[i]].position, cross(m.vertices[m.indices[i + 1]].position,
                                                          m.vertices[m.indices[i + 2]].position)) /
             6.0f;
    }
    return v;
}

/// Every triangle faces the way its normals point.
void checkFacing(const MeshData& m) {
    REQUIRE(m.triangleCount() > 0);
    int wrong = 0;
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const Vertex3D& a = m.vertices[m.indices[i]];
        const Vertex3D& b = m.vertices[m.indices[i + 1]];
        const Vertex3D& c = m.vertices[m.indices[i + 2]];
        const Vec3 face = cross(b.position - a.position, c.position - a.position);
        wrong += lengthSquared(face) > 1e-10f && dot(face, a.normal + b.normal + c.normal) <= 0.0f;
    }
    CHECK(wrong == 0);
}

Spline line(Vec3 a, Vec3 b) {
    Spline s;
    s.points = {a, b};
    return s;
}

Spline bendy() {
    Spline s;
    s.points = {{0, 0, 0}, {0, 0, -10}, {8, 2, -16}, {20, 2, -16}};
    return s;
}

} // namespace

TEST_CASE("a road is a solid box along its path, with its top on it") {
    SplineMesh road;
    road.size = {4.0f, 0.5f};
    const auto parts = buildSplineMesh(road, SplineCurve(line({0, 0, 0}, {0, 0, -10})), {});
    REQUIRE(parts.size() == 1);
    CHECK(volume(parts[0]) == doctest::Approx(20.0f));
    CHECK(parts[0].bounds.max.y == doctest::Approx(0.0f));
    CHECK(parts[0].bounds.min.y == doctest::Approx(-0.5f));
    CHECK(parts[0].bounds.max.x == doctest::Approx(2.0f));
    checkFacing(parts[0]);
    // A straight path needs no cross-sections in between: 4 sides and 2 caps.
    CHECK(parts[0].triangleCount() == 12);

    road.size.y = 0.0f;
    const auto strip = buildSplineMesh(road, SplineCurve(line({0, 0, 0}, {0, 0, -10})), {});
    CHECK(strip[0].triangleCount() == 2);
    checkFacing(strip[0]);
    // The texture reads from left to right, seen by someone walking along it.
    for (const Vertex3D& v : strip[0].vertices) {
        CHECK(v.uv.x == doctest::Approx(v.position.x + 2.0f));
    }
}

TEST_CASE("roads, tubes, and outlines follow bends and close loops") {
    SplineMesh mesh;
    for (const char* shape : {"road", "tube", "outline"}) {
        INFO(std::string(shape));
        mesh.shape = shape;
        mesh.size = {2.0f, 1.0f};
        mesh.outline = {{-1, 0}, {-1, 1}, {0, 2}, {1, 1}, {1, 0}}; // clockwise: fixed for you
        const SplineCurve open(bendy());
        const auto parts = buildSplineMesh(mesh, open, {});
        REQUIRE(parts.size() == 1);
        checkFacing(parts[0]);
        const float area = mesh.shape == "road" ? 2.0f : mesh.shape == "tube" ? 1.53f : 3.0f;
        CHECK(volume(parts[0]) == doctest::Approx(area * open.length()).epsilon(0.03));
        Spline ring;
        ring.closed = true;
        ring.points = {{8, 0, 0}, {0, 2, -9}, {-10, 0, 0}, {0, 1, 7}};
        const auto loop = buildSplineMesh(mesh, SplineCurve(ring), {});
        checkFacing(loop[0]);
        CHECK(volume(loop[0]) > 0.0f); // closed without caps
    }
}

TEST_CASE("a road's sharp corner is mitered") {
    Spline s;
    s.mode = "corner";
    s.points = {{0, 0, 0}, {0, 0, -10}, {10, 0, -10}};
    SplineMesh road;
    road.size = {2.0f, 1.0f};
    const auto parts = buildSplineMesh(road, SplineCurve(s), {});
    checkFacing(parts[0]);
    // Two lengths of 10 meeting on the diagonal: exactly 2 x 1 x 20.
    CHECK(volume(parts[0]) == doctest::Approx(40.0f));
    CHECK(parts[0].bounds.min.z == doctest::Approx(-11.0f)); // the outer corner
}

TEST_CASE("widths widen a road, and a finer angle makes more cross-sections") {
    Spline s = line({0, 0, 0}, {0, 0, -10});
    s.widths = {1.0f, 2.0f};
    SplineMesh road;
    road.size = {2.0f, 1.0f};
    const auto parts = buildSplineMesh(road, SplineCurve(s), {});
    CHECK(parts[0].bounds.max.x == doctest::Approx(2.0f));
    CHECK(parts[0].bounds.min.y == doctest::Approx(-1.0f)); // not thicker
    CHECK(volume(parts[0]) == doctest::Approx(30.0f).epsilon(0.01));

    const auto coarse = buildSplineMesh(road, SplineCurve(bendy()), {});
    road.maxAngle = degreesToRadians(1.0f);
    const auto fine = buildSplineMesh(road, SplineCurve(bendy()), {});
    CHECK(fine[0].triangleCount() > coarse[0].triangleCount() * 2);
}

TEST_CASE("models bend along a path or stand in a row") {
    const std::vector<MeshData> cube{primitives::box()};
    SplineMesh mesh;
    mesh.shape = "bend";
    const SplineCurve straight(line({0, 0, 0}, {0, 0, -10}));
    auto bent = buildSplineMesh(mesh, straight, cube);
    REQUIRE(bent.size() == 1);
    CHECK(bent[0].triangleCount() == 12 * 10); // a 1 m model, ten times
    CHECK(volume(bent[0]) == doctest::Approx(10.0f));
    checkFacing(bent[0]);
    checkFacing(buildSplineMesh(mesh, SplineCurve(bendy()), cube)[0]);

    mesh.shape = "repeat";
    mesh.spacing = 3.0f; // 10 m fits 3 gaps, so 4 posts
    mesh.scale = {0.2f, 1.0f, 0.2f};
    mesh.offset = {0.0f, 0.5f};
    const auto posts = buildSplineMesh(mesh, straight, cube);
    CHECK(posts[0].triangleCount() == 12 * 4);
    CHECK(posts[0].bounds.min.y == doctest::Approx(0.0f));
    CHECK(posts[0].bounds.min.z == doctest::Approx(-10.1f));
    CHECK(volume(posts[0]) == doctest::Approx(4.0f * 0.04f));

    // On a slope, copies lean with the path unless told to stand upright.
    const SplineCurve slope(line({0, 0, 0}, {0, 10, -10}));
    mesh.offset = {};
    mesh.scale = {1.0f, 1.0f, 1.0f};
    CHECK(buildSplineMesh(mesh, slope, cube)[0].bounds.min.y < -0.6f);
    mesh.upright = true;
    CHECK(buildSplineMesh(mesh, slope, cube)[0].bounds.min.y == doctest::Approx(-0.5f));

    // One piece per copy, for moving colliders.
    CHECK(buildSplineMesh(mesh, straight, cube, true).size() == 4);
    mesh.spacing = 0.00001f;
    CHECK(buildSplineMesh(mesh, straight, cube)[0].triangleCount() <= 12u * 5000u);
}

namespace {

/// A 3 m wide ramp climbing from the origin to 4 m up at z = -12.
Entity ramp(World& world) {
    const Entity e = world.create("ramp");
    world.add<Transform3D>(e);
    world.add<Spline>(e, line({0, 0, 0}, {0, 4, -12}));
    SplineMesh mesh;
    mesh.size = {3.0f, 0.3f};
    world.add<SplineMesh>(e, mesh);
    world.add<MeshRenderer>(e);
    Collider c;
    c.shape = "mesh";
    world.add<Collider>(e, c);
    return e;
}

} // namespace

TEST_CASE("a spline mesh is solid in 3D, and rebuilt when its path changes") {
    World world;
    PhysicsWorld physics;
    const Entity e = ramp(world);
    physics.step(world, kDt);
    auto hit = physics.raycast({0, 10, -6}, {0, -1, 0}, 20.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->point.y == doctest::Approx(2.0f).epsilon(0.01));
    world.get<Spline>(e)->points[1].y = 0.0f;
    physics.step(world, kDt);
    hit = physics.raycast({0, 10, -6}, {0, -1, 0}, 20.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->point.y == doctest::Approx(0.0f));
}

TEST_CASE("a moving body can have a bent shape") {
    World world;
    PhysicsWorld physics;
    const Entity e = ramp(world);
    Spline s;
    s.mode = "corner";
    s.points = {{-3, 0, 0}, {-3, 0, -6}, {3, 0, -6}, {3, 0, 0}}; // a U
    *world.get<Spline>(e) = s;
    world.get<SplineMesh>(e)->size = {1.0f, 0.5f};
    world.get<Transform3D>(e)->position = {0, 5, 0};
    world.add<RigidBody>(e).gravityScale = 0.0f;
    physics.step(world, kDt);
    CHECK(physics.raycast({-3, 10, -3}, {0, -1, 0}, 20.0f).has_value());
    CHECK_FALSE(physics.raycast({0, 10, -3}, {0, -1, 0}, 20.0f).has_value()); // open inside
    world.get<RigidBody>(e)->gravityScale = 1.0f;
    for (int i = 0; i < 30; ++i) {
        physics.step(world, kDt);
    }
    CHECK(world.get<Transform3D>(e)->position.y < 4.5f);
}

TEST_CASE("agents walk up a spline mesh") {
    World world;
    NavWorld nav;
    const Entity floor = world.create("floor");
    world.add<Transform3D>(floor).position = {0, -0.5f, 5};
    world.add<Collider>(floor).size = {10, 1, 12};
    ramp(world);
    nav.update(world);
    const auto path = nav.findPath({0, 0, 5}, {0, 3.8f, -11.0f});
    REQUIRE(path.has_value());
    CHECK(path->back().y > 3.0f);
}

TEST_CASE("ribbons and fills cover the right area, solid side on the left") {
    Spline square;
    square.mode = "corner";
    square.closed = true;
    square.points = {{0, 0, 0}, {10, 0, 0}, {10, 10, 0}, {0, 10, 0}};
    const auto covered = [](const Shape2D& s) {
        float area = 0.0f;
        for (std::size_t i = 0; i + 2 < s.indices.size(); i += 3) {
            const Vec2 t[3] = {s.points[s.indices[i]], s.points[s.indices[i + 1]],
                               s.points[s.indices[i + 2]]};
            area += signedArea(t);
        }
        return area;
    };
    const auto outlined = [](const Shape2D& s) {
        float area = 0.0f;
        for (const auto& loop : s.edges) {
            area += signedArea(loop);
        }
        return area;
    };
    for (int pass = 0; pass < 2; ++pass) {
        const SplineCurve c(square);
        CHECK(covered(buildFill(c)) == doctest::Approx(100.0f));
        CHECK(covered(buildFill(c, 1.0f)) == doctest::Approx(144.0f));
        CHECK(outlined(buildFill(c, 1.0f)) == doctest::Approx(144.0f));
        const Shape2D ribbon = buildRibbon(c, 2.0f);
        CHECK(ribbon.edges.size() == 2);
        CHECK(covered(ribbon) == doctest::Approx(80.0f)); // 12 x 12 less 8 x 8
        CHECK(outlined(ribbon) == doctest::Approx(80.0f));
        std::reverse(square.points.begin(), square.points.end());
    }
    const Shape2D open = buildRibbon(SplineCurve(line({0, 0, 0}, {5, 0, 0})), 2.0f);
    CHECK(open.edges.size() == 1);
    CHECK(outlined(open) == doctest::Approx(10.0f));
}

namespace {

Entity ballAt(World& world, Vec2 position) {
    const Entity e = world.create("ball");
    world.add<Transform2D>(e).position = position;
    Collider2D c;
    c.shape = "circle";
    c.radius = 0.25f;
    world.add<Collider2D>(e, c);
    world.add<RigidBody2D>(e);
    return e;
}

} // namespace

TEST_CASE("a 2D spline collider holds things up, inside or on top") {
    World world;
    PhysicsWorld2D physics;
    const Entity valley = world.create("valley");
    world.add<Transform2D>(valley);
    Spline s;
    s.points = {{-6, 4, 0}, {0, 0, 0}, {6, 4, 0}};
    world.add<Spline>(valley, s);
    Collider2D c;
    c.shape = "spline";
    c.radius = 0.1f;
    world.add<Collider2D>(valley, c);
    const Entity ball = ballAt(world, {-4.0f, 5.0f});
    for (int i = 0; i < 1200; ++i) {
        physics.step(world, kDt);
    }
    // It rolled to the bottom and stayed on top of the line.
    const Vec2 end = world.get<Transform2D>(ball)->position;
    CHECK(std::abs(end.x) < 3.0f);
    CHECK(end.y > 0.3f);
    CHECK(end.y < 2.0f);

    // As a filled hill, the same path is solid underneath.
    SplineShape2D shape;
    shape.width = 0.0f;
    shape.filled = true;
    world.add<SplineShape2D>(valley, shape);
    *world.get<Spline>(valley) = Spline{};
    world.get<Spline>(valley)->points = {{-6, 0, 0}, {0, 3, 0}, {6, 0, 0}};
    physics.step(world, kDt);
    const auto down = physics.raycast({0.0f, 10.0f}, {0.0f, -1.0f}, 20.0f, ball);
    REQUIRE(down.has_value());
    CHECK(down->point.y == doctest::Approx(3.0f).epsilon(0.01));
    CHECK(down->entity == valley);
}

TEST_CASE("2D characters walk over spline ground, and spline triggers notice them") {
    World world;
    PhysicsWorld2D physics;
    const Entity hills = world.create("hills");
    world.add<Transform2D>(hills);
    Spline s;
    s.points = {{0, 0, 0}, {5, 1, 0}, {10, 0, 0}, {15, 1, 0}, {20, 0, 0}};
    world.add<Spline>(hills, s);
    world.add<Collider2D>(hills).shape = "spline";
    const Entity zone = world.create("zone");
    world.add<Transform2D>(zone).position = {15.0f, 2.0f};
    Spline ring;
    ring.closed = true;
    ring.points = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
    world.add<Spline>(zone, ring);
    Collider2D trigger;
    trigger.shape = "spline";
    trigger.trigger = true;
    world.add<Collider2D>(zone, trigger);

    const Entity hero = world.create("hero");
    world.add<Transform2D>(hero).position = {2.0f, 3.0f};
    world.add<CharacterController2D>(hero);
    bool entered = false;
    int grounded = 0;
    for (int i = 0; i < 360; ++i) {
        world.get<CharacterController2D>(hero)->velocity.x = 3.0f;
        physics.step(world, kDt);
        grounded += world.get<CharacterController2D>(hero)->onGround;
        for (const ContactEvent& contact : physics.contacts()) {
            entered |= (contact.a == hero && contact.b == zone) ||
                       (contact.a == zone && contact.b == hero);
        }
        if (world.get<Transform2D>(hero)->position.x > 18.0f) {
            break;
        }
    }
    CHECK(world.get<Transform2D>(hero)->position.x > 17.0f);
    CHECK(world.get<Transform2D>(hero)->position.y > 0.5f);
    CHECK(grounded > 200);
    CHECK(entered);
}
