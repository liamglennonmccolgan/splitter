#include <splitter/ecs/Hierarchy.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/spline/Polygon.hpp>
#include <splitter/spline/SplineSystem.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace splitter;

namespace {

void checkNear(Vec3 a, Vec3 b, float tolerance = 1e-3f) {
    INFO("(" << a.x << ", " << a.y << ", " << a.z << ") should be (" << b.x << ", " << b.y << ", "
             << b.z << ")");
    CHECK(distance(a, b) < tolerance);
}

/// Eight points around a circle on the ground.
Spline circle(float radius) {
    Spline s;
    s.closed = true;
    for (int i = 0; i < 8; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) / 8.0f;
        s.points.push_back({radius * std::cos(a), 0.0f, radius * std::sin(a)});
    }
    return s;
}

Spline wavy() {
    Spline s;
    s.points = {{0, 0, 0}, {3, 1, -2}, {5, 0, -7}, {12, 2, -8}, {13, 0, 0}};
    return s;
}

/// Checks that two splines trace the same path.
void checkSameShape(const Spline& a, const Spline& b, float tolerance = 2e-3f) {
    const SplineCurve ca(a);
    const SplineCurve cb(b);
    CHECK(ca.length() == doctest::Approx(cb.length()).epsilon(0.001));
    for (int i = 0; i <= 40; ++i) {
        const Vec3 p = ca.at(ca.length() * static_cast<float>(i) / 40.0f).position;
        checkNear(cb.at(cb.nearest(p)).position, p, tolerance);
    }
}

} // namespace

TEST_CASE("a corner spline is straight lines, measured in meters") {
    Spline s;
    s.mode = "corner";
    s.points = {{0, 0, 0}, {4, 0, 0}, {4, 0, -3}};
    const SplineCurve c(s);
    CHECK(c.length() == doctest::Approx(7.0f));
    CHECK(c.segmentCount() == 2);
    checkNear(c.at(1.0f).position, {1, 0, 0});
    checkNear(c.at(1.0f).direction, kRight);
    checkNear(c.at(6.0f).position, {4, 0, -2});
    checkNear(c.at(6.0f).direction, kForward);
    CHECK(c.distanceOfPoint(1) == doctest::Approx(4.0f));
    CHECK(c.distanceOfPoint(2) == doctest::Approx(7.0f));
    // Open paths stop at their ends.
    checkNear(c.at(-5.0f).position, {0, 0, 0});
    checkNear(c.at(50.0f).position, {4, 0, -3});

    s.closed = true;
    const SplineCurve loop(s);
    CHECK(loop.length() == doctest::Approx(12.0f));
    checkNear(loop.at(13.0f).position, {1, 0, 0});
    checkNear(loop.at(-1.0f).position, loop.at(11.0f).position);
}

TEST_CASE("a smooth spline passes through its points at an even pace") {
    const Spline s = wavy();
    const SplineCurve c(s);
    for (std::size_t i = 0; i < s.points.size(); ++i) {
        checkNear(c.at(c.distanceOfPoint(i)).position, s.points[i]);
        checkNear(c.atParameter(static_cast<float>(i)).position, s.points[i]);
    }
    // Equal distances along the path are equal steps, however far apart the points are.
    const float step = c.length() / 400.0f;
    for (int i = 0; i < 400; ++i) {
        const SplineSample a = c.at(step * static_cast<float>(i));
        const SplineSample b = c.at(step * static_cast<float>(i + 1));
        CHECK(distance(a.position, b.position) == doctest::Approx(step).epsilon(0.02));
        CHECK(dot(a.direction, b.direction) > 0.95f);
        CHECK(std::abs(dot(a.direction, a.up)) < 1e-3f);
        CHECK(length(a.up) == doctest::Approx(1.0f));
        CHECK(a.up.y > 0.5f); // "level"
    }
}

TEST_CASE("a closed smooth spline is round and joins up") {
    const SplineCurve c(circle(10.0f));
    CHECK(c.length() == doctest::Approx(2.0f * kPi * 10.0f).epsilon(0.01));
    for (int i = 0; i < 50; ++i) {
        const Vec3 p = c.at(static_cast<float>(i) * 1.3f).position;
        CHECK(length(p) == doctest::Approx(10.0f).epsilon(0.01));
    }
    CHECK(dot(c.at(0.001f).direction, c.at(c.length() - 0.001f).direction) > 0.999f);
}

TEST_CASE("the nearest place on a spline is found between samples") {
    const SplineCurve c(circle(10.0f));
    for (int i = 0; i < 30; ++i) {
        const float a = 0.2f * static_cast<float>(i);
        const Vec3 outside{17.0f * std::cos(a), 3.0f, 17.0f * std::sin(a)};
        const Vec3 p = c.at(c.nearest(outside)).position;
        checkNear(normalize(p), {std::cos(a), 0.0f, std::sin(a)}, 0.02f);
    }
    Spline line;
    line.points = {{0, 0, 0}, {10, 0, 0}};
    CHECK(SplineCurve(line).nearest({3.0f, 5.0f, 0.0f}) == doctest::Approx(3.0f).epsilon(0.001));
    CHECK(SplineCurve(line).nearest({-3.0f, 5.0f, 0.0f}) == doctest::Approx(0.0f));
}

TEST_CASE("leans and widths blend from point to point without overshooting") {
    Spline s;
    s.points = {{0, 0, 0}, {0, 0, -10}, {0, 0, -20}, {0, 0, -30}};
    s.rolls = {0.0f, kPi / 2.0f};
    s.widths = {1.0f, 3.0f, 3.0f, 1.0f};
    const SplineCurve c(s);
    // Leaning right by 90 degrees points "up" to the right.
    checkNear(c.at(10.0f).up, kRight);
    checkNear(c.at(20.0f).up, kUp);
    CHECK(c.at(15.0f).width == doctest::Approx(3.0f));
    for (int i = 0; i <= 60; ++i) {
        const float w = c.at(static_cast<float>(i) * 0.5f).width;
        CHECK(w >= 0.999f);
        CHECK(w <= 3.001f);
    }
    s.rolls = {};
    s.widths = {1.0f, 2.0f, 3.0f, 4.0f};
    CHECK(SplineCurve(s).at(12.0f).width == doctest::Approx(2.2f).epsilon(0.001)); // steady
}

TEST_CASE("a free frame carries on through a loop, and joins up around a closed path") {
    // A vertical loop: "level" would flip over at the top.
    Spline s;
    for (int i = 0; i < 8; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) / 8.0f;
        s.points.push_back({0.0f, 5.0f - 5.0f * std::cos(a), -5.0f * std::sin(a)});
    }
    s.closed = true;
    s.frame = "free";
    const SplineCurve loop(s);
    checkNear(loop.at(loop.length() / 2.0f).up, {0, -1, 0}, 0.05f);
    // A closed path that wanders in 3D.
    Spline knot;
    for (int i = 0; i < 12; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) / 12.0f;
        knot.points.push_back({std::sin(a) + 2.0f * std::sin(2.0f * a),
                               std::cos(a) - 2.0f * std::cos(2.0f * a), -std::sin(3.0f * a)});
    }
    knot.closed = true;
    knot.frame = "free";
    for (const Spline* path : {&s, &knot}) {
        const SplineCurve c(*path);
        CHECK(dot(c.samples().front().up, c.samples().back().up) > 0.999f);
        for (std::size_t i = 1; i < c.samples().size(); ++i) {
            CHECK(dot(c.samples()[i - 1].up, c.samples()[i].up) > 0.9f);
        }
    }
}

TEST_CASE("a transform moves, turns, and scales the path") {
    Spline s;
    s.points = {{0, 0, 0}, {0, 0, -2}};
    const Quat left = Quat::fromEuler({0.0f, kPi / 2.0f, 0.0f});
    const SplineCurve c(s, Mat4::trs({5, 1, 0}, left, {3, 3, 3}));
    CHECK(c.length() == doctest::Approx(6.0f));
    checkNear(c.at(6.0f).position, {-1, 1, 0});
    checkNear(rotate(c.at(0.0f).rotation(), kForward), {-1, 0, 0});
}

TEST_CASE("degenerate splines are harmless") {
    CHECK(SplineCurve(Spline{}).empty());
    Spline one;
    one.points = {{1, 2, 3}};
    one.closed = true;
    const SplineCurve c(one);
    CHECK(c.length() == 0.0f);
    checkNear(c.at(4.0f).position, {1, 2, 3});
    CHECK(c.nearest({0, 0, 0}) == 0.0f);
    Spline stacked;
    stacked.points = {{1, 0, 0}, {1, 0, 0}, {1, 0, 0}, {2, 0, 0}};
    const SplineCurve d(stacked);
    CHECK(std::isfinite(d.at(0.5f).position.x));
    CHECK(d.length() == doctest::Approx(1.0f).epsilon(0.01));
    Spline vertical;
    vertical.points = {{0, 0, 0}, {0, 5, 0}};
    CHECK(length(SplineCurve(vertical).at(2.0f).up) == doctest::Approx(1.0f));
}

TEST_CASE("editing a spline keeps its shape and its per-point lists in step") {
    SUBCASE("turning a point into bezier changes nothing until a handle moves") {
        Spline s = wavy();
        const Spline before = s;
        for (std::size_t i = 0; i < s.points.size(); ++i) {
            spline::setPointMode(s, i, spline::PointMode::Bezier);
        }
        checkSameShape(before, s);
        spline::setPointMode(s, 2, spline::PointMode::Smooth);
        CHECK(spline::pointMode(s, 2) == spline::PointMode::Smooth);
        CHECK(s.handlesIn[2] == Vec3{});
    }
    SUBCASE("splitting beside a bezier point keeps the exact shape") {
        for (const bool closed : {false, true}) {
            Spline s = wavy();
            s.closed = closed;
            spline::setPointMode(s, 1, spline::PointMode::Bezier);
            const Spline before = s;
            CHECK(spline::splitAt(s, 1.3f) == 2);
            CHECK(s.points.size() == 6);
            checkNear(s.points[2], SplineCurve(before).atParameter(1.3f).position, 0.01f);
        }
        Spline all = wavy();
        all.closed = true;
        for (std::size_t i = 0; i < all.points.size(); ++i) {
            spline::setPointMode(all, i, spline::PointMode::Bezier);
        }
        const Spline before = all;
        spline::splitAt(all, 4.6f); // on the way from the last point to the first
        CHECK(all.points.size() == 6);
        checkSameShape(before, all);
    }
    SUBCASE("lists shift with the points and stay short") {
        Spline s = wavy();
        spline::setRoll(s, 3, 1.0f);
        spline::setWidth(s, 1, 2.0f);
        spline::setPointMode(s, 3, spline::PointMode::Corner);
        spline::insertPoint(s, 2, {4, 4, 4});
        CHECK(spline::roll(s, 4) == 1.0f);
        CHECK(spline::roll(s, 3) == 0.0f);
        CHECK(spline::width(s, 1) == 2.0f);
        CHECK(spline::pointMode(s, 4) == spline::PointMode::Corner);
        spline::insertPoint(s, s.points.size(), {0, 0, 0}); // the origin is a point too
        CHECK(s.points.size() == 7);
        spline::removePoint(s, 0);
        CHECK(spline::roll(s, 3) == 1.0f);
        spline::setRoll(s, 3, 0.0f);
        CHECK(s.rolls.empty());
    }
    SUBCASE("reversing keeps the shape and flips the lean") {
        Spline s = wavy();
        spline::setPointMode(s, 1, spline::PointMode::Bezier);
        spline::setRoll(s, 0, 0.5f);
        const Spline before = s;
        spline::reverse(s);
        checkSameShape(before, s);
        checkNear(SplineCurve(s).at(0.0f).position, before.points.back());
        CHECK(spline::roll(s, 4) == -0.5f);
        checkNear(SplineCurve(s).at(100.0f).up, SplineCurve(before).at(0.0f).up, 0.01f);
    }
}

TEST_CASE("polygons split into triangles that cover them") {
    // A U shape, which is not convex, both ways around.
    std::vector<Vec2> u{{0, 0}, {5, 0}, {5, 4}, {4, 4}, {4, 1}, {1, 1}, {1, 4}, {0, 4}};
    for (int pass = 0; pass < 2; ++pass) {
        const auto t = triangulate(u);
        CHECK(t.size() == 6 * 3);
        float area = 0.0f;
        for (std::size_t i = 0; i < t.size(); i += 3) {
            const std::vector<Vec2> tri{u[t[i]], u[t[i + 1]], u[t[i + 2]]};
            CHECK(signedArea(tri) > 0.0f);
            area += signedArea(tri);
        }
        CHECK(area == doctest::Approx(11.0f));
        std::reverse(u.begin(), u.end());
    }
    // Crossing itself must not hang.
    const std::vector<Vec2> bow{{0, 0}, {2, 2}, {2, 0}, {0, 2}};
    CHECK(triangulate(bow).size() <= 6);
}

namespace {

struct Track {
    World world;
    Entity path;
    Entity rider;
    SplineSystem system;

    explicit Track(bool closed = false) {
        path = world.create("path");
        world.add<Transform3D>(path);
        Spline s;
        s.mode = "corner";
        s.closed = closed;
        s.points = {{0, 0, 0}, {10, 0, 0}};
        if (closed) {
            s.points.push_back({10, 0, 10});
            s.points.push_back({0, 0, 10});
        }
        world.add<Spline>(path, s);
        rider = world.create("rider");
        world.add<Transform3D>(rider);
        SplineFollower f;
        f.spline = "path";
        f.speed = 4.0f;
        world.add<SplineFollower>(rider, f);
    }
    SplineFollower& follower() { return *world.get<SplineFollower>(rider); }
    Vec3 position() { return world.get<Transform3D>(rider)->position; }
};

} // namespace

TEST_CASE("a follower rides its path once, in laps, or back and forth") {
    SUBCASE("once") {
        Track t;
        t.follower().mode = "once";
        CHECK(t.system.step(t.world, 1.0f).reachedEnd.empty());
        checkNear(t.position(), {4, 0, 0});
        checkNear(t.world.get<Transform3D>(t.rider)->forward(), kRight);
        t.system.step(t.world, 1.0f);
        CHECK(t.system.step(t.world, 1.0f).reachedEnd == std::vector<Entity>{t.rider});
        checkNear(t.position(), {10, 0, 0});
        CHECK_FALSE(t.follower().playing);
        CHECK(t.system.step(t.world, 1.0f).reachedEnd.empty());
    }
    SUBCASE("loop jumps back on an open path and laps a closed one") {
        Track t;
        t.follower().distance = 9.0f;
        const SplineEvents events = t.system.step(t.world, 1.0f);
        CHECK(events.jumped.size() == 1);
        CHECK(events.reachedEnd.size() == 1);
        checkNear(t.position(), {3, 0, 0});
        Track lap(true);
        lap.follower().distance = 39.0f;
        const SplineEvents around = lap.system.step(lap.world, 1.0f);
        CHECK(around.jumped.empty());
        CHECK(around.reachedEnd.size() == 1);
        checkNear(lap.position(), {3, 0, 0});
    }
    SUBCASE("pingpong turns around at both ends") {
        Track t;
        t.follower().mode = "pingpong";
        t.follower().distance = 8.0f;
        CHECK(t.system.step(t.world, 1.0f).reachedEnd.size() == 1);
        checkNear(t.position(), {8, 0, 0});
        CHECK(t.follower().reverse);
        checkNear(t.world.get<Transform3D>(t.rider)->forward(), {-1, 0, 0});
        for (int i = 0; i < 3; ++i) {
            t.system.step(t.world, 1.0f);
        }
        checkNear(t.position(), {4, 0, 0});
        CHECK_FALSE(t.follower().reverse);
        // Landing exactly on an end turns it too, once.
        t.follower().distance = 6.0f;
        CHECK(t.system.step(t.world, 1.0f).reachedEnd.size() == 1);
        checkNear(t.position(), {10, 0, 0});
        CHECK(t.system.step(t.world, 1.0f).reachedEnd.empty());
        checkNear(t.position(), {6, 0, 0});
    }
    SUBCASE("a negative speed backs up without turning") {
        Track t;
        t.follower().distance = 8.0f;
        t.follower().speed = -4.0f;
        t.system.step(t.world, 1.0f);
        checkNear(t.position(), {4, 0, 0});
        checkNear(t.world.get<Transform3D>(t.rider)->forward(), kRight);
    }
}

TEST_CASE("followers use offsets, carry children, and follow a path that moves") {
    Track t;
    t.follower().offset = {1.0f, 2.0f, 0.0f}; // to the right and up
    t.follower().distance = 5.0f;
    t.follower().playing = false;
    const Entity lamp = t.world.create("lamp");
    t.world.add<Transform3D>(lamp).position = {0, 1, 0};
    t.world.setParent(lamp, t.rider, false);
    t.system.step(t.world, 1.0f);
    checkNear(t.position(), {5, 2, 1});
    checkNear(t.world.get<Transform3D>(lamp)->position, {5, 3, 1});
    t.world.get<Transform3D>(t.path)->position = {0, 10, 0};
    t.system.step(t.world, 1.0f);
    checkNear(t.position(), {5, 12, 1});
}

TEST_CASE("a prefab's follower finds the path beside it before others of the same name") {
    Track t;
    const Entity lift = t.world.create("lift");
    t.world.add<Transform3D>(lift).position = {100, 0, 0};
    const Entity path = t.world.create("path");
    t.world.add<Transform3D>(path);
    Spline s;
    s.points = {{0, 0, 0}, {0, 8, 0}};
    t.world.add<Spline>(path, s);
    t.world.setParent(path, lift, false);
    const Entity platform = t.world.create("platform");
    t.world.add<Transform3D>(platform);
    SplineFollower f;
    f.spline = "path";
    f.orient = false;
    t.world.add<SplineFollower>(platform, f);
    t.world.setParent(platform, lift, false);
    updateTransforms(t.world);
    t.system.step(t.world, 1.0f);
    checkNear(t.world.get<Transform3D>(platform)->position, {100, 2, 0});
    // With no name, a child rides its parent's path.
    t.world.get<SplineFollower>(platform)->spline.clear();
    t.world.setParent(platform, path);
    t.system.step(t.world, 1.0f);
    checkNear(t.world.get<Transform3D>(platform)->position, {100, 4, 0});
}

TEST_CASE("a follower that would drag its own path along stays put") {
    Track t;
    t.world.setParent(t.path, t.rider);
    t.system.step(t.world, 1.0f);
    checkNear(t.position(), {0, 0, 0});
    t.follower().spline = "missing";
    CHECK(t.system.step(t.world, 1.0f).reachedEnd.empty());
}

TEST_CASE("dragging a follower in the editor slides it along its path") {
    Track t;
    t.follower().distance = 2.0f;
    t.system.preview(t.world);
    checkNear(t.position(), {2, 0, 0});
    t.world.get<Transform3D>(t.rider)->position = {7.0f, 3.0f, 1.0f};
    t.system.preview(t.world);
    checkNear(t.position(), {7, 0, 0}, 0.01f);
    CHECK(t.follower().distance == doctest::Approx(7.0f).epsilon(0.001));
}
