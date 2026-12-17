#include <splitter/core/Math3D.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {
bool near(Vec3 a, Vec3 b, float eps = 1e-4f) {
    return distance(a, b) < eps;
}
} // namespace

TEST_CASE("quaternions rotate by yaw, then pitch, then roll") {
    // Yaw 90 degrees turns forward (-Z) to the left (-X).
    const Quat yaw = Quat::fromEuler({0.0f, kPi / 2, 0.0f});
    CHECK(near(rotate(yaw, kForward), {-1.0f, 0.0f, 0.0f}));
    // Positive pitch looks up.
    const Quat pitch = Quat::fromEuler({kPi / 4, 0.0f, 0.0f});
    CHECK(rotate(pitch, kForward).y > 0.7f);
    // Euler angles survive a round trip.
    const Vec3 angles{0.3f, -2.0f, 0.5f};
    const Vec3 back = toEuler(Quat::fromEuler(angles));
    CHECK(near(back, angles));
}

TEST_CASE("lookRotation points forward at the target") {
    const Vec3 dir = normalize(Vec3{1.0f, -1.0f, 2.0f});
    const Quat q = Quat::lookRotation(dir);
    CHECK(near(rotate(q, kForward), dir));
    CHECK(rotate(q, kUp).y > 0.0f); // stays upright
}

TEST_CASE("matrices compose, invert, and transform points") {
    const Mat4 m =
        Mat4::trs({1.0f, 2.0f, 3.0f}, Quat::fromEuler({0.0f, 0.5f, 0.0f}), {2.0f, 2.0f, 2.0f});
    const Vec3 p{0.5f, -1.0f, 4.0f};
    CHECK(near(transformPoint(inverse(m), transformPoint(m, p)), p));
    CHECK(near(transformPoint(Mat4::translation({1, 2, 3}), {}), {1.0f, 2.0f, 3.0f}));

    const Mat4 view = Mat4::lookAt({0.0f, 0.0f, 5.0f}, {});
    CHECK(near(transformPoint(view, {}), {0.0f, 0.0f, -5.0f})); // in front is -Z
}

TEST_CASE("perspective maps the near plane to depth 0 and the far plane to 1") {
    const Mat4 proj = Mat4::perspective(degreesToRadians(60.0f), 16.0f / 9.0f, 0.5f, 100.0f);
    CHECK(transformPoint(proj, {0.0f, 0.0f, -0.5f}).z == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(transformPoint(proj, {0.0f, 0.0f, -100.0f}).z == doctest::Approx(1.0f).epsilon(1e-4));
    const Mat4 ortho = Mat4::orthographic(-1, 1, -1, 1, 1, 11);
    CHECK(transformPoint(ortho, {0.0f, 0.0f, -6.0f}).z == doctest::Approx(0.5f));
}

TEST_CASE("frustum culling keeps visible boxes and rejects hidden ones") {
    const Mat4 vp = Mat4::perspective(degreesToRadians(60.0f), 1.0f, 0.1f, 50.0f) *
                    Mat4::lookAt({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
    const Frustum f = Frustum::fromMatrix(vp);
    CHECK(f.intersects({{-1, -1, -11}, {1, 1, -9}}));        // ahead
    CHECK_FALSE(f.intersects({{-1, -1, 9}, {1, 1, 11}}));    // behind
    CHECK_FALSE(f.intersects({{40, -1, -11}, {42, 1, -9}})); // far to the side
    CHECK_FALSE(f.intersects({{-1, -1, -80}, {1, 1, -60}})); // past the far plane
}

TEST_CASE("screen rays hit the ground under the cursor") {
    const Vec2 viewport{800.0f, 600.0f};
    const Mat4 vp = Mat4::perspective(degreesToRadians(60.0f), 800.0f / 600.0f, 0.1f, 100.0f) *
                    Mat4::lookAt({0.0f, 10.0f, 10.0f}, {});
    const Ray center = screenRay(inverse(vp), {400.0f, 300.0f}, viewport);
    const auto t = intersect(center, Plane{kUp, 0.0f});
    REQUIRE(t.has_value());
    CHECK(near(center.at(*t), {}, 1e-3f));
    // And the ground point projects back to the same pixel.
    const auto pixel = worldToScreen(vp, {}, viewport);
    REQUIRE(pixel.has_value());
    CHECK(pixel->x == doctest::Approx(400.0f));
    CHECK(pixel->y == doctest::Approx(300.0f));
}

TEST_CASE("boxes transform conservatively and rays hit them") {
    const Aabb unit{{-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}};
    const Aabb turned = transformAabb(Mat4::rotation(Quat::fromEuler({0.0f, kPi / 4, 0.0f})), unit);
    CHECK(turned.max.x == doctest::Approx(0.7071f).epsilon(1e-3));
    const auto hit = intersect(Ray{{0.0f, 0.0f, 5.0f}, kForward}, unit);
    REQUIRE(hit.has_value());
    CHECK(*hit == doctest::Approx(4.5f));
    CHECK_FALSE(intersect(Ray{{3.0f, 0.0f, 5.0f}, kForward}, unit).has_value());
}

TEST_CASE("decompose splits a transform matrix back into its parts") {
    const Vec3 position{1.0f, -2.0f, 3.5f};
    const Quat rotation = Quat::fromEuler({0.3f, -1.2f, 0.5f});
    const Vec3 scale{2.0f, 0.5f, 1.5f};
    Vec3 p;
    Quat r;
    Vec3 s;
    decompose(Mat4::trs(position, rotation, scale), p, r, s);
    CHECK(p.x == doctest::Approx(1.0f));
    CHECK(p.z == doctest::Approx(3.5f));
    CHECK(s.x == doctest::Approx(2.0f));
    CHECK(s.y == doctest::Approx(0.5f));
    CHECK(s.z == doctest::Approx(1.5f));
    // Same rotation (q and -q are equal rotations).
    CHECK(std::abs(r.x * rotation.x + r.y * rotation.y + r.z * rotation.z + r.w * rotation.w) ==
          doctest::Approx(1.0f));
}
