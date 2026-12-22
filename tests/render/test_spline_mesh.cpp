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
#include <array>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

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

TEST_CASE("any model bends along a path, cut finely enough to follow it") {
    const std::vector<MeshData> cube{primitives::box()};
    SplineMesh mesh;
    mesh.shape = "bend";
    const SplineCurve straight(line({0, 0, 0}, {0, 0, -10}));
    auto bent = buildSplineMesh(mesh, straight, cube);
    REQUIRE(bent.size() == 1);
    CHECK(bent[0].triangleCount() == 12 * 10); // a 1 m model, ten times, uncut
    CHECK(volume(bent[0]) == doctest::Approx(10.0f));
    checkFacing(bent[0]);

    // One plain cube stretched over the whole of a winding path still follows
    // it: it is the 1 m square swept along, as a road of that size would be.
    const SplineCurve winding(bendy());
    mesh.spacing = winding.length();
    bent = buildSplineMesh(mesh, winding, cube);
    checkFacing(bent[0]);
    SplineMesh road;
    road.size = {1.0f, 1.0f};
    road.offset = {0.0f, 0.5f};
    const auto swept = buildSplineMesh(road, winding, {});
    CHECK(volume(bent[0]) == doctest::Approx(volume(swept[0])).epsilon(0.001));
    CHECK(length(bent[0].bounds.min - swept[0].bounds.min) < 0.001f);
    CHECK(length(bent[0].bounds.max - swept[0].bounds.max) < 0.001f);

    // Around a sharp corner it is mitered.
    Spline corner;
    corner.mode = "corner";
    corner.points = {{0, 0, 0}, {0, 0, -10}, {10, 0, -10}};
    mesh.spacing = 20.0f;
    bent = buildSplineMesh(mesh, SplineCurve(corner), cube);
    checkFacing(bent[0]);
    CHECK(volume(bent[0]) == doctest::Approx(20.0f));
    CHECK(bent[0].bounds.min.z == doctest::Approx(-10.5f));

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

namespace {

/// Every way a body can move, and a mass that nothing here can budge.
constexpr const char* kMotions[] = {"static", "kinematic", "dynamic"};

void freeze(RigidBody& body) {
    body.gravityScale = 0.0f;
    body.mass = 1e7f;
}
void freeze(RigidBody2D& body) {
    body.gravityScale = 0.0f;
    body.mass = 1e7f;
}

/// An S-shaped path with a slope, as a road, tube, gutter, bent model, or strip.
Entity windingBody(World& world, const std::string& shape, const std::string& motion) {
    const Entity e = world.create("path");
    world.add<Transform3D>(e);
    Spline s;
    s.points = {{0, 1, 4}, {1.5f, 0.6f, 0}, {-1, 0.3f, -4}, {0, 0, -8}};
    s.rolls = {0.0f, 0.2f, -0.2f, 0.0f};
    world.add<Spline>(e, s);
    SplineMesh mesh;
    mesh.shape = shape == "strip" ? "road" : shape;
    mesh.size = {2.0f, shape == "strip" ? 0.0f : 0.5f};
    mesh.outline = {{-1, 0},      {1, 0},        {1, 1},     {0.7f, 1},
                    {0.7f, 0.2f}, {-0.7f, 0.2f}, {-0.7f, 1}, {-1, 1}};
    world.add<SplineMesh>(e, mesh);
    world.add<MeshRenderer>(e);
    world.add<Collider>(e).shape = "mesh";
    RigidBody body;
    body.motion = motion;
    freeze(body);
    world.add<RigidBody>(e, body);
    return e;
}

} // namespace

TEST_CASE("a 3D spline collider is the same shape however its body moves") {
    for (const char* shape : {"road", "tube", "outline", "bend", "strip"}) {
        INFO(std::string(shape));
        std::vector<float> hits[3];
        std::vector<Vec3> paths[3];
        for (int m = 0; m < 3; ++m) {
            World world;
            PhysicsWorld physics;
            windingBody(world, shape, kMotions[m]);
            const Entity ball = world.create("ball");
            world.add<Transform3D>(ball).position = {0.1f, 2.5f, 3.5f};
            Collider c;
            c.shape = "sphere";
            c.radius = 0.25f;
            world.add<Collider>(ball, c);
            world.add<RigidBody>(ball);
            physics.step(world, 1e-4f);
            // Feel it all over from above, from below, and from the side.
            for (float x = -3.03f; x < 3.0f; x += 0.2f) {
                for (float z = -8.51f; z < 4.5f; z += 0.4f) {
                    for (const auto& [from, to] : {std::pair{Vec3{x, 5, z}, Vec3{0, -1, 0}},
                                                   std::pair{Vec3{x, -5, z}, Vec3{0, 1, 0}},
                                                   std::pair{Vec3{-5, x, z}, Vec3{1, 0, 0}}}) {
                        const auto hit = physics.raycast(from, to, 10.0f, ball);
                        hits[m].push_back(hit ? hit->distance : -1.0f);
                    }
                }
            }
            for (int i = 0; i < 90; ++i) {
                physics.step(world, kDt);
                paths[m].push_back(world.get<Transform3D>(ball)->position);
            }
        }
        CHECK(std::count_if(hits[0].begin(), hits[0].end(), [](float d) { return d > 0.0f; }) >
              200);
        for (int m = 1; m < 3; ++m) {
            INFO(std::string(kMotions[m]));
            float worstHit = 0.0f;
            for (std::size_t i = 0; i < hits[0].size(); ++i) {
                worstHit = std::max(worstHit, std::abs(hits[m][i] - hits[0][i]));
            }
            CHECK(worstHit < 0.001f);
            float worstStep = 0.0f;
            for (std::size_t i = 0; i < paths[0].size(); ++i) {
                worstStep = std::max(worstStep, length(paths[m][i] - paths[0][i]));
            }
            CHECK(worstStep < 0.02f); // the ball rolls the same way down it
        }
    }
}

TEST_CASE("nothing catches on the seams of a 3D spline collider") {
    for (const char* shape : {"road", "bend", "strip"}) {
        for (const char* motion : kMotions) {
            INFO((std::string(shape) + ", " + motion));
            World world;
            PhysicsWorld physics;
            const Entity track = windingBody(world, shape, motion);
            Spline& s = *world.get<Spline>(track);
            s = Spline{};
            s.mode = "corner";
            for (int i = 0; i <= 40; ++i) { // flat, in many pieces
                s.points.push_back({0.0f, 0.0f, static_cast<float>(i) * -0.5f});
                s.widths.push_back(i % 2 == 0 ? 1.0f : 1.01f);
            }
            world.get<Collider>(track)->friction = 0.0f;
            const Entity puck = world.create("puck");
            const float top = std::string(shape) == "bend" ? 0.5f : 0.0f;
            world.add<Transform3D>(puck).position = {0.0f, top + 0.26f, -1.0f};
            Collider c;
            c.size = {0.5f, 0.5f, 0.5f};
            c.friction = 0.0f;
            world.add<Collider>(puck, c);
            RigidBody body;
            body.velocity = {0.0f, 0.0f, -8.0f};
            world.add<RigidBody>(puck, body);
            for (int i = 0; i < 120; ++i) {
                physics.step(world, kDt);
            }
            CHECK(world.get<Transform3D>(puck)->position.y ==
                  doctest::Approx(top + 0.25f).epsilon(0.05));
            CHECK(world.get<RigidBody>(puck)->velocity.z == doctest::Approx(-8.0f).epsilon(0.12));
        }
    }
}

TEST_CASE("a moving bent model rests on a triangle mesh floor") {
    World world;
    PhysicsWorld physics;
    const Entity floor = world.create("floor");
    world.add<Transform3D>(floor).scale = {30, 1, 30};
    world.add<MeshRenderer>(floor).mesh = "plane";
    world.add<Collider>(floor).shape = "mesh";
    const Entity e = windingBody(world, "bend", "dynamic");
    world.get<Spline>(e)->rolls.clear();
    world.get<Transform3D>(e)->position.y = 2.0f;
    *world.get<RigidBody>(e) = RigidBody{};
    for (int i = 0; i < 240; ++i) {
        physics.step(world, kDt);
    }
    CHECK(world.get<Transform3D>(e)->position.y > -1.0f);
    CHECK(world.get<Transform3D>(e)->position.y < 1.0f);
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

TEST_CASE("ribbons and fills cover the right area") {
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
    for (int pass = 0; pass < 2; ++pass) {
        const SplineCurve c(square);
        CHECK(covered(buildFill(c)) == doctest::Approx(100.0f));
        CHECK(covered(buildFill(c, 1.0f)) == doctest::Approx(144.0f));
        const Shape2D ribbon = buildRibbon(c, 2.0f);
        CHECK(covered(ribbon) == doctest::Approx(80.0f)); // 12 x 12 less 8 x 8
        std::reverse(square.points.begin(), square.points.end());
    }
    const Shape2D open = buildRibbon(SplineCurve(line({0, 0, 0}, {5, 0, 0})), 2.0f);
    CHECK(covered(open) == doctest::Approx(10.0f));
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

TEST_CASE("a 2D spline collider is the same shape however its body moves") {
    for (const bool filled : {false, true}) {
        INFO(filled);
        std::vector<float> hits[3];
        std::vector<Vec2> paths[3];
        for (int m = 0; m < 3; ++m) {
            World world;
            PhysicsWorld2D physics;
            const Entity hill = world.create("hill");
            world.add<Transform2D>(hill);
            Spline s;
            s.points = {{-8, 3, 0}, {-3, 0.5f, 0}, {1, 1.2f, 0}, {5, 0, 0}, {9, 0, 0}};
            world.add<Spline>(hill, s);
            SplineShape2D shape;
            shape.width = 0.4f;
            shape.filled = filled;
            world.add<SplineShape2D>(hill, shape);
            world.add<Collider2D>(hill).shape = "spline";
            RigidBody2D body;
            body.motion = kMotions[m];
            freeze(body);
            world.add<RigidBody2D>(hill, body);
            const Entity crate = world.create("crate");
            world.add<Transform2D>(crate).position = {-6.5f, 4.0f};
            Collider2D c;
            c.size = {0.5f, 0.5f};
            c.friction = 0.0f;
            world.add<Collider2D>(crate, c);
            world.add<RigidBody2D>(crate);
            physics.step(world, 1e-4f);
            for (float x = -8.97f; x < 9.5f; x += 0.05f) {
                for (const auto& [from, to] :
                     {std::pair{Vec2{x, 9}, Vec2{0, -1}}, std::pair{Vec2{x, -9}, Vec2{0, 1}}}) {
                    const auto hit = physics.raycast(from, to, 20.0f, crate);
                    hits[m].push_back(hit ? hit->distance : -1.0f);
                }
            }
            for (int i = 0; i < 120; ++i) {
                physics.step(world, kDt);
                paths[m].push_back(world.get<Transform2D>(crate)->position);
            }
        }
        CHECK(paths[0].back().x > -4.0f); // it slid down
        for (int m = 1; m < 3; ++m) {
            INFO(std::string(kMotions[m]));
            float worstHit = 0.0f;
            for (std::size_t i = 0; i < hits[0].size(); ++i) {
                worstHit = std::max(worstHit, std::abs(hits[m][i] - hits[0][i]));
            }
            CHECK(worstHit < 0.001f);
            float worstStep = 0.0f;
            for (std::size_t i = 0; i < paths[0].size(); ++i) {
                const Vec2 d = paths[m][i] - paths[0][i];
                worstStep = std::max(worstStep, std::hypot(d.x, d.y));
            }
            CHECK(worstStep < 0.02f);
        }
    }
}

TEST_CASE("nothing catches on the seams of a 2D spline collider") {
    for (const char* motion : kMotions) {
        INFO(std::string(motion));
        World world;
        PhysicsWorld2D physics;
        const Entity track = world.create("track");
        world.add<Transform2D>(track);
        Spline s;
        s.mode = "corner"; // flat, with a seam at every point
        for (int i = 0; i <= 60; ++i) {
            s.points.push_back({static_cast<float>(i) * 0.5f, 0.0f, 0.0f});
        }
        s.widths.assign(s.points.size(), 1.0f);
        for (std::size_t i = 0; i < s.widths.size(); i += 2) {
            s.widths[i] = 1.0001f;
        }
        world.add<Spline>(track, s);
        SplineShape2D shape;
        shape.width = 1.0f;
        world.add<SplineShape2D>(track, shape);
        Collider2D ice;
        ice.shape = "spline";
        ice.friction = 0.0f;
        world.add<Collider2D>(track, ice);
        RigidBody2D body;
        body.motion = motion;
        freeze(body);
        world.add<RigidBody2D>(track, body);
        const Entity puck = world.create("puck");
        world.add<Transform2D>(puck).position = {1.0f, 0.76f};
        Collider2D c;
        c.size = {0.5f, 0.5f};
        c.friction = 0.0f;
        world.add<Collider2D>(puck, c);
        world.add<RigidBody2D>(puck).velocity = {8.0f, 0.0f};
        for (int i = 0; i < 180; ++i) {
            physics.step(world, kDt);
        }
        CHECK(world.get<RigidBody2D>(puck)->velocity.x == doctest::Approx(8.0f).epsilon(0.01));
        CHECK(world.get<Transform2D>(puck)->position.y == doctest::Approx(0.75f).epsilon(0.02));
    }
}
