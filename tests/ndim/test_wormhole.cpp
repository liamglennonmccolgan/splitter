// Wormholes: two windows anywhere in a hyperspace glued together through the
// space around its cells.
#include <splitter/ndim/HyperSpace.hpp>
#include <splitter/ndim/PortalViews.hpp>
#include <splitter/ndim/Wormhole.hpp>

#include <doctest/doctest.h>

#include <cmath>

using namespace splitter;
using namespace splitter::ndim;

namespace {

HyperSpace tesseract(float edge = 10.0f) {
    auto shape = shapes::byName("tesseract");
    REQUIRE(shape.has_value());
    auto space = HyperSpace::build(*shape, edge);
    REQUIRE(space.has_value());
    return std::move(*space);
}

Mat4 pose(Vec3 position, float yawDegrees) {
    return Mat4::trs(position, Quat::axisAngle(kUp, yawDegrees * kPi / 180.0f), {1.0f, 1.0f, 1.0f});
}

bool near(Vec3 a, Vec3 b, float eps = 1e-3f) {
    return length(a - b) < eps;
}

// Mouth A faces +x at (-3, 0, 0); mouth B faces +z at (2, 0, 3). Both in cell 0.
Wormhole sameCell() {
    return makeWormhole(0, pose({-3.0f, 0.0f, 0.0f}, 90.0f), 0, pose({2.0f, 0.0f, 3.0f}, 0.0f),
                        wormholeWindow(2.0f, 3.0f));
}

} // namespace

TEST_CASE("wormhole windows have the size asked for and match themselves turned around") {
    const std::vector<Vec2> rect = wormholeWindow(2.0f, 3.0f, 4);
    REQUIRE(rect.size() == 4);
    for (Vec2 p : rect) {
        CHECK(std::abs(p.x) == doctest::Approx(1.0f));
        CHECK(std::abs(p.y) == doctest::Approx(1.5f));
    }
    for (int sides = 3; sides <= 8; ++sides) {
        const std::vector<Vec2> w = wormholeWindow(2.0f, 3.0f, sides);
        REQUIRE(w.size() == static_cast<std::size_t>(sides));
        float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
        for (Vec2 p : w) {
            minX = std::min(minX, p.x);
            maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
            // Mirrored across local y, every corner is a corner again.
            bool mirrored = false;
            for (Vec2 q : w) {
                mirrored = mirrored || (std::abs(q.x + p.x) < 1e-4f && std::abs(q.y - p.y) < 1e-4f);
            }
            CHECK(mirrored);
        }
        CHECK(maxX - minX == doctest::Approx(2.0f));
        CHECK(maxY - minY == doctest::Approx(3.0f));
        CHECK(minY == doctest::Approx(-1.5f));
    }
    CHECK(wormholeWindow(1.0f, 1.0f, 40).size() == 8); // clamped
}

TEST_CASE("a wormhole glues just past one mouth to just past the other") {
    const Wormhole w = sameCell();
    const Mat4 product = w.through[1] * w.through[0];
    for (std::size_t i = 0; i < 16; ++i) {
        CHECK(product.m[i] == doctest::Approx(Mat4::identity().m[i]).epsilon(1e-4));
    }
    CHECK(near(transformPoint(w.through[0], w.mouths[0].center), w.mouths[1].center));
    // Just behind A (past its window going in at the front) is just in front of B.
    const Vec3 behindA = w.mouths[0].center - w.mouths[0].normal * 0.1f;
    CHECK(near(transformPoint(w.through[0], behindA),
               w.mouths[1].center + w.mouths[1].normal * 0.1f));
    // Every corner of A's window lands on a corner of B's.
    for (Vec3 corner : w.mouths[0].outline) {
        const Vec3 there = transformPoint(w.through[0], corner);
        bool onCorner = false;
        for (Vec3 c : w.mouths[1].outline) {
            onCorner = onCorner || near(there, c);
        }
        CHECK(onCorner);
    }
}

TEST_CASE("segments pass through a mouth only inside its window") {
    const Wormhole w = sameCell();
    const WormholeMouth& a = w.mouths[0];
    const auto t = crossesMouth(a, {-1.0f, 0.0f, 0.0f}, {-5.0f, 0.0f, 0.0f});
    REQUIRE(t.has_value());
    CHECK(*t == doctest::Approx(0.5f));
    CHECK(crossesMouth(a, {-5.0f, 0.5f, 0.5f}, {-1.0f, 0.5f, 0.5f}).has_value()); // from behind
    CHECK_FALSE(crossesMouth(a, {-1.0f, 2.0f, 0.0f}, {-5.0f, 2.0f, 0.0f}));       // above it
    CHECK_FALSE(crossesMouth(a, {-1.0f, 0.0f, 1.5f}, {-5.0f, 0.0f, 1.5f}));       // beside it
    CHECK_FALSE(crossesMouth(a, {-1.0f, 0.0f, 0.0f}, {-2.0f, 0.0f, 0.0f}));       // stops short
    CHECK_FALSE(crossesMouth(a, {-3.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f})); // leaves the plane
    // Feet on the floor at a doorway's sill (exactly on the bottom edge, or
    // a hair below it) still go through; a hand's width below does not.
    CHECK(crossesMouth(a, {-1.0f, -1.5f, 0.0f}, {-5.0f, -1.5f, 0.0f}).has_value());
    CHECK(crossesMouth(a, {-1.0f, -1.51f, 0.0f}, {-5.0f, -1.51f, 0.0f}).has_value());
    CHECK_FALSE(crossesMouth(a, {-1.0f, -1.6f, 0.0f}, {-5.0f, -1.6f, 0.0f}));
}

TEST_CASE("walking into one mouth comes out of the other, in the same cell") {
    const HyperSpace space = tesseract();
    const std::vector<Wormhole> holes{sameCell()};
    const Wormhole& w = holes[0];

    // In at A's front, heading -x: out of B's front, heading +z.
    const HyperLocation front =
        moveThrough(space, holes, 0, {-2.0f, 0.0f, 0.0f}, {-4.0f, 0.0f, 0.0f});
    CHECK(front.cell == 0);
    CHECK(front.crossings == 1);
    CHECK(near(front.position, w.mouths[1].center + Vec3{0.0f, 0.0f, 1.0f}));
    CHECK(near(normalize(transformDirection(front.jump, {-1.0f, 0.0f, 0.0f})), {0.0f, 0.0f, 1.0f}));
    CHECK(near(rotate(front.rotation, kForward), transformDirection(front.jump, kForward)));

    // In at A's back: out of B's back.
    const HyperLocation back =
        moveThrough(space, holes, 0, {-4.0f, 0.5f, 0.0f}, {-2.0f, 0.5f, 0.0f});
    CHECK(back.crossings == 1);
    CHECK(near(back.position, w.mouths[1].center + Vec3{0.0f, 0.5f, -1.0f}));

    // Out of B and straight back in: home again, unturned.
    const HyperLocation round =
        moveThrough(space, holes, 0, front.position, w.mouths[1].center - Vec3{0.0f, 0.0f, 2.0f});
    CHECK(round.crossings == 1);
    CHECK(near(round.position, {-1.0f, 0.0f, 0.0f})); // two meters out of A's front
    CHECK(near(transformPoint(round.jump * front.jump, {1.0f, 2.0f, 3.0f}), {1.0f, 2.0f, 3.0f}));

    // Missing the window, the cell's faces still work as before.
    const HyperLocation miss =
        moveThrough(space, holes, 0, {-2.0f, 3.0f, 0.0f}, {-6.0f, 3.0f, 0.0f});
    const HyperLocation plain = space.move(0, Vec3{-2.0f, 3.0f, 0.0f}, Vec3{-6.0f, 3.0f, 0.0f});
    CHECK(miss.cell == plain.cell);
    CHECK(miss.cell != 0);
    CHECK(near(miss.position, plain.position));
}

TEST_CASE("a mouth can lead into another cell, and faces and mouths chain in one move") {
    const HyperSpace space = tesseract();
    const std::uint32_t other = space.cell(0).portals[0].neighbor;
    const std::vector<Wormhole> holes{makeWormhole(0, pose({0.0f, 0.0f, -2.0f}, 0.0f), other,
                                                   pose({1.0f, 1.0f, 1.0f}, 180.0f),
                                                   wormholeWindow(2.0f, 2.0f))};
    // Into A's front heading -z: out of B (facing -z in `other`) heading -z.
    const HyperLocation loc =
        moveThrough(space, holes, 0, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, -3.0f});
    CHECK(loc.cell == other);
    CHECK(loc.crossings == 1);
    CHECK(near(loc.position, {1.0f, 1.0f, 0.0f}));
    // Far enough to go on through `other`'s -z face as well.
    const HyperLocation further =
        moveThrough(space, holes, 0, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, -9.0f});
    CHECK(further.crossings == 2);
    CHECK(further.cell == space.move(other, Vec3{1.0f, 1.0f, 1.0f}, Vec3{1.0f, 1.0f, -6.0f}).cell);
}

TEST_CASE("a wormhole's throat runs through the 4D space outside the cells") {
    const HyperSpace space = tesseract();
    const Wormhole w = sameCell();
    const std::vector<VecN> throat = wormholeThroat(space, w, 17);
    REQUIRE(throat.size() == 17);
    CHECK(length(throat.front() - space.toGlobal(0, w.mouths[0].center)) < 1e-4);
    CHECK(length(throat.back() - space.toGlobal(0, w.mouths[1].center)) < 1e-4);
    // The tesseract is the cube |x_i| <= 5 in 4D: every point between the
    // ends lies outside it, so the throat leaves the 3D space of the cells.
    for (std::size_t i = 1; i + 1 < throat.size(); ++i) {
        double largest = 0.0;
        for (double c : throat[i].values()) {
            largest = std::max(largest, std::abs(c));
        }
        CHECK(largest > 5.0 + 1e-3);
    }
}

TEST_CASE("portal views look through wormhole mouths from either side, and cut holes") {
    const HyperSpace space = tesseract();
    // A faces +z at the origin of cell 0; B faces +x at (3, 0, -3).
    const std::vector<Wormhole> holes{makeWormhole(
        0, pose({}, 0.0f), 0, pose({3.0f, 0.0f, -3.0f}, 90.0f), wormholeWindow(2.0f, 2.0f))};
    const Mat4 projection = Mat4::perspective(1.2f, 1.0f, 0.1f, 100.0f);
    for (float side : {1.0f, -1.0f}) {
        const Vec3 eye{0.0f, 0.0f, 4.0f * side};
        const Mat4 view = Mat4::lookAt(eye, {});
        const Frustum frustum = Frustum::fromMatrix(projection * view);
        PortalViewOptions options;
        options.maxDepth = 1;
        const std::vector<PortalView> views =
            portalViews(space, 0, Mat4::identity(), eye, frustum.planes, options, holes);
        const PortalView* through = nullptr;
        std::size_t mouthViews = 0;
        for (const PortalView& v : views) {
            if (v.wormhole == 0) {
                ++mouthViews; // B may be in view too
                through = v.mouth == 0 ? &v : through;
            }
        }
        REQUIRE(through != nullptr);
        CHECK(through->cell == 0);
        CHECK(through->parent == 0);
        CHECK(through->clip.size() == 5); // four window edges and the mouth's plane
        // Points just past A show what is just past B.
        const Vec3 pastB = holes[0].mouths[1].center + holes[0].mouths[1].normal * side * 0.5f;
        const Vec3 seen = transformPoint(through->transform, pastB);
        CHECK(near(seen, {0.0f, 0.0f, -0.5f * side}));
        for (const Plane& p : through->clip) {
            CHECK(p.distanceTo(seen) >= -1e-4f);
        }
        // The eye's own view leaves out what lies behind the mouth.
        const auto cut = ndim::holes(views, 0, 4);
        REQUIRE(cut.size() == mouthViews);
        CHECK(cut[0].size() == through->clip.size());
        // A view through a cell face inherits it (the face is beyond the mouth).
        for (std::size_t i = 1; i < views.size(); ++i) {
            if (views[i].wormhole < 0) {
                CHECK(ndim::holes(views, i, 4).size() == mouthViews);
            }
        }
    }
}

TEST_CASE("looking out of a mouth never looks back through the mouth it came out of") {
    const HyperSpace space = tesseract();
    const std::vector<Wormhole> holes{makeWormhole(
        0, pose({}, 0.0f), 0, pose({3.0f, 0.0f, -3.0f}, 90.0f), wormholeWindow(2.0f, 2.0f))};
    const Vec3 eye{0.0f, 0.0f, 4.0f};
    const Frustum frustum =
        Frustum::fromMatrix(Mat4::perspective(1.2f, 1.0f, 0.1f, 100.0f) * Mat4::lookAt(eye, {}));
    PortalViewOptions options;
    options.maxDepth = 3;
    options.maxViews = 500;
    const std::vector<PortalView> views =
        portalViews(space, 0, Mat4::identity(), eye, frustum.planes, options, holes);
    std::size_t mouthViews = 0;
    for (std::size_t i = 0; i < views.size(); ++i) {
        if (views[i].wormhole < 0) {
            continue;
        }
        ++mouthViews;
        for (const PortalView& child : views) {
            if (child.parent == static_cast<int>(i) && child.wormhole == views[i].wormhole) {
                CHECK(child.mouth == views[i].mouth); // never the exit mouth
            }
        }
    }
    CHECK(mouthViews >= 1);
}

TEST_CASE("in an ordinary 3D world, a wormhole folds space with no cells at all") {
    // Mouths far apart, 100 meters: stepping through A lands just past B.
    const std::vector<Wormhole> holes{makeWormhole(
        0, pose({}, 0.0f), 0, pose({100.0f, 0.0f, -40.0f}, 90.0f), wormholeWindow(2.0f, 3.0f))};
    const HyperLocation through =
        moveThrough(holes, {0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, -0.5f}, Quat{});
    CHECK(through.crossings == 1);
    CHECK(near(through.position, {100.5f, 0.0f, -40.0f}));
    CHECK(near(rotate(through.rotation, kForward), {1.0f, 0.0f, 0.0f}));
    // Nothing bounds the world: far walks that miss the window stay put.
    const HyperLocation far =
        moveThrough(holes, {500.0f, 0.0f, 500.0f}, {-900.0f, 0.0f, 500.0f}, Quat{});
    CHECK(far.crossings == 0);
    CHECK(near(far.position, {-900.0f, 0.0f, 500.0f}));
    // Stepping out of B the other way goes back through A.
    const HyperLocation back =
        moveThrough(holes, {100.5f, 0.0f, -40.0f}, {99.5f, 0.0f, -40.0f}, Quat{});
    CHECK(back.crossings == 1);
    CHECK(near(back.position, {0.0f, 0.0f, 0.5f}));

    // The fold runs along a fourth axis the world never shows: the throat
    // leaves the world (w = 0) and comes back at the other mouth.
    const std::vector<VecN> throat = wormholeThroat(holes[0], 9);
    REQUIRE(throat.size() == 9);
    CHECK(std::abs(throat.front()[3]) < 1e-6);
    CHECK(std::abs(throat.back()[3]) < 1e-6);
    CHECK(throat[4][3] > 1.0);

    // Looking at A shows what lies past B, with a hole where A is.
    const Vec3 eye{0.0f, 0.0f, 4.0f};
    const Frustum frustum =
        Frustum::fromMatrix(Mat4::perspective(1.2f, 1.0f, 0.1f, 200.0f) * Mat4::lookAt(eye, {}));
    const std::vector<PortalView> views = portalViews(holes, Mat4::identity(), eye, frustum.planes);
    REQUIRE(views.size() >= 2);
    CHECK(near(transformPoint(views[0].transform, {1.0f, 2.0f, 3.0f}), {1.0f, 2.0f, 3.0f}));
    CHECK(views[1].wormhole == 0);
    CHECK(views[1].mouth == 0);
    CHECK(near(transformPoint(views[1].transform, {101.0f, 0.0f, -40.0f}), {0.0f, 0.0f, -1.0f}));
    CHECK(ndim::holes(views, 0, 4).size() >= 1);
}
