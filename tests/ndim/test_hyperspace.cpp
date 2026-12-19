// Hyperspaces: the cells of a polytope's boundary as a world to move through.
#include <splitter/ndim/HyperSpace.hpp>
#include <splitter/ndim/PortalViews.hpp>

#include <doctest/doctest.h>

#include <cmath>

using namespace splitter;
using namespace splitter::ndim;

namespace {

HyperSpace build(const char* name, float edge = 10.0f) {
    auto shape = shapes::byName(name);
    REQUIRE(shape.has_value());
    auto space = HyperSpace::build(*shape, edge);
    REQUIRE(space.has_value());
    return std::move(*space);
}

bool nearlyEqual(const Mat4& a, const Mat4& b, float eps = 1e-4f) {
    for (std::size_t i = 0; i < 16; ++i) {
        if (std::abs(a.m[i] - b.m[i]) > eps) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("a tesseract becomes eight cube-shaped cells joined face to face") {
    const HyperSpace space = build("tesseract");
    CHECK(space.rank() == 4);
    REQUIRE(space.cellCount() == 8);
    for (const HyperCell& cell : space.cells()) {
        CHECK(cell.vertices.size() == 8);
        CHECK(cell.edges.size() == 12);
        CHECK(cell.portals.size() == 6);
        CHECK(cell.inradius == doctest::Approx(5.0f)); // half the 10 m edge
        for (Vec3 v : cell.vertices) {
            CHECK(std::abs(v.x) == doctest::Approx(5.0f));
            CHECK(std::abs(v.y) == doctest::Approx(5.0f));
            CHECK(std::abs(v.z) == doctest::Approx(5.0f));
        }
    }
    CHECK_FALSE(HyperSpace::build(*shapes::byName("cube:5"), 1.0f).has_value());
}

TEST_CASE("portals agree from both sides and never mirror") {
    for (const char* name : {"tesseract", "24-cell", "600-cell", "120-cell", "duoprism:3,7", "cube",
                             "icosahedron", "prism:pentagon"}) {
        CAPTURE(name);
        const HyperSpace space = build(name);
        for (std::uint32_t a = 0; a < space.cellCount(); ++a) {
            for (const CellPortal& p : space.cell(a).portals) {
                const CellPortal* back = space.portal(p.neighbor, a);
                REQUIRE(back != nullptr);
                CHECK(nearlyEqual(back->toNeighbor * p.toNeighbor, Mat4::identity()));
                CHECK(length(transformPoint(p.toNeighbor, p.center) - back->center) < 1e-3f);
                const Vec3 x = transformDirection(p.toNeighbor, kRight);
                const Vec3 y = transformDirection(p.toNeighbor, kUp);
                const Vec3 z = transformDirection(p.toNeighbor, {0.0f, 0.0f, 1.0f});
                CHECK(dot(cross(x, y), z) == doctest::Approx(1.0f).epsilon(1e-4));
                // The doorway is on the cell's surface, facing out.
                CHECK(p.distance > 0.0f);
                CHECK(dot(p.normal, p.center) == doctest::Approx(p.distance).epsilon(1e-4));
            }
        }
    }
}

TEST_CASE("walking straight through a tesseract comes back into the first cube") {
    const HyperSpace space = build("tesseract");
    HyperLocation loc;
    std::vector<std::uint32_t> visited{0};
    for (int i = 0; i < 400; ++i) {
        const Vec3 step = rotate(loc.rotation, kForward) * 0.1f;
        loc = space.move(loc.cell, loc.position + step, loc.rotation);
        if (loc.cell != visited.back()) {
            visited.push_back(loc.cell);
        }
    }
    // Four cubes around a great circle, ending where it started (40 m walked).
    CHECK(visited.size() == 5);
    CHECK(visited.back() == 0);
    CHECK(length(loc.position) < 1e-3f);
    // Walking level stays level: cells side by side share "up".
    CHECK(rotate(loc.rotation, kUp).y == doctest::Approx(1.0f));
}

TEST_CASE("crossing a face reports how the frame turned") {
    const HyperSpace space = build("tesseract");
    const CellPortal& door = space.cell(0).portals.front();
    const Vec3 start = door.normal * (door.distance - 0.5f);
    const HyperLocation loc = space.move(0, start + door.normal * 1.0f);
    CHECK(loc.cell == door.neighbor);
    CHECK(loc.crossings == 1);
    CHECK(nearlyEqual(loc.jump, door.toNeighbor));
    // Just inside the neighbor, half a meter past the shared face.
    const CellPortal* back = space.portal(loc.cell, 0);
    REQUIRE(back != nullptr);
    CHECK(dot(back->normal, loc.position) - back->distance == doctest::Approx(-0.5f));
}

TEST_CASE("cells convert to and from N-dimensional points") {
    const HyperSpace space = build("24-cell", 4.0f);
    for (std::uint32_t c = 0; c < space.cellCount(); ++c) {
        const Vec3 local{0.3f, -0.2f, 0.1f};
        const VecN global = space.toGlobal(c, local);
        CHECK(length(space.toLocal(c, global) - local) < 1e-4f);
        const auto [found, back] = space.locate(global);
        CHECK(found == c);
        CHECK(length(back - local) < 1e-4f);
    }
}

TEST_CASE("paths and layouts follow the cells' connections") {
    const HyperSpace space = build("tesseract");
    // Opposite cubes are two faces apart.
    std::uint32_t opposite = 0;
    for (std::uint32_t c = 1; c < 8; ++c) {
        if (space.portal(0, c) == nullptr) {
            opposite = c;
        }
    }
    const auto path = space.path(0, opposite);
    REQUIRE(path.size() == 3);
    CHECK(path.front() == 0);
    CHECK(path.back() == opposite);
    CHECK(space.path(0, 0) == std::vector<std::uint32_t>{0});
    CHECK(space.path(0, 99).empty());

    // Its unfolding is the classic cross of eight cubes, with no overlaps.
    const auto layout = space.unfold(0, 2);
    CHECK(layout.size() == 8);
    for (const CellPlacement& p : layout) {
        if (p.depth == 1) {
            const CellPortal* door = space.portal(0, p.cell);
            REQUIRE(door != nullptr);
            // A neighbor's center sits one cell over, through the shared face.
            const Vec3 center = transformPoint(p.transform, {});
            CHECK(length(center - door->normal * 10.0f) < 1e-3f);
            CHECK(nearlyEqual(p.transform, space.transformAlong({0, p.cell})));
        }
    }
    CHECK(space.unfold(0, 0).size() == 1);
    CHECK(space.unfold(0, 1).size() == 7);
}

TEST_CASE("bodies walk over the surface of a polyhedron one face at a time") {
    const HyperSpace space = build("cube", 4.0f);
    CHECK(space.rank() == 3);
    REQUIRE(space.cellCount() == 6);
    for (const HyperCell& cell : space.cells()) {
        CHECK(cell.portals.size() == 4);
        for (Vec3 v : cell.vertices) {
            CHECK(v.y == doctest::Approx(0.0f).epsilon(1e-5)); // faces lie flat in their frame
        }
    }
    // Height above the face is kept when crossing an edge.
    HyperLocation loc{0, {0.0f, 1.0f, 0.0f}, {}, {}, 0};
    for (int i = 0; i < 40; ++i) {
        loc = space.move(loc.cell, loc.position + rotate(loc.rotation, kForward) * 0.1f,
                         loc.rotation);
    }
    CHECK(loc.cell != 0);
    CHECK(loc.position.y == doctest::Approx(1.0f));
    // Unfolding a cube's surface around one face gives a flat net.
    for (const CellPlacement& p : space.unfold(0, 2)) {
        CHECK(transformPoint(p.transform, {}).y == doctest::Approx(0.0f).epsilon(1e-4));
    }
}

TEST_CASE("a polytope living in more dimensions than its rank still makes a hyperspace") {
    // A cube in 4D space (its w is always 0) is a rank 3 polytope.
    const Polytope cube = shapes::hypercube(3).embedded(5);
    auto space = HyperSpace::build(cube, 2.0f);
    REQUIRE(space.has_value());
    CHECK(space->rank() == 3);
    CHECK(space->cellCount() == 6);
    CHECK(space->shape().dimension == 3);
}

TEST_CASE("moving along a segment crosses faces in the order it meets them") {
    // Cutting a corner of a tesseract cell: the end point is past two faces,
    // but the path crossed only one, and the other belongs to the neighbor.
    const HyperSpace space = build("tesseract");
    const HyperCell& c = space.cell(0);
    const CellPortal& a = c.portals[0];
    const CellPortal* b = nullptr;
    for (const CellPortal& p : c.portals) {
        if (std::abs(dot(p.normal, a.normal)) < 0.5f) {
            b = &p;
            break;
        }
    }
    REQUIRE(b != nullptr);
    // Start just inside face A, near the ridge with B, and step out through A
    // a little, then past B's plane by more.
    const Vec3 from = a.normal * (a.distance - 0.1f) + b->normal * (b->distance - 0.3f);
    const Vec3 to = from + a.normal * 0.2f + b->normal * 0.5f;
    // The segment meets A at t = 0.5 and B's plane at t = 0.6: A comes first.
    const HyperLocation viaSegment = space.move(0, from, to);
    CHECK(viaSegment.crossings >= 1);
    const HyperLocation firstStep = space.move(0, from, from + (to - from) * 0.55f);
    CHECK(firstStep.cell == a.neighbor);
    // From the end point alone, B is the deeper face and would be taken first.
    CHECK(space.move(0, to).cell != viaSegment.cell);
}

TEST_CASE("portal views show every line of sight its true cell, with no gaps at the edges") {
    const HyperSpace space = build("tesseract");
    const Vec3 eye{1.0f, 0.5f, 2.0f};
    // Looking toward an edge of the cube, where unfolding leaves a gap.
    const Mat4 view = Mat4::lookAt(eye, {6.0f, 0.5f, -6.0f});
    const Mat4 projection = Mat4::perspective(degreesToRadians(90.0f), 16.0f / 9.0f, 0.05f, 200.0f);
    const Frustum frustum = Frustum::fromMatrix(projection * view);
    const std::vector<PortalView> views =
        portalViews(space, 0, Mat4::identity(), eye, frustum.planes, {6, 256, 12});
    REQUIRE(views.size() > 3);
    CHECK(views[0].cell == 0);
    CHECK(views[0].clip.empty());

    const Mat4 inverseViewProjection = inverse(projection * view);
    int checked = 0;
    for (int sy = 0; sy <= 8; ++sy) {
        for (int sx = 0; sx <= 8; ++sx) {
            const Ray ray =
                screenRay(inverseViewProjection,
                          {static_cast<float>(sx) * 160.0f, static_cast<float>(sy) * 90.0f},
                          {1280.0f, 720.0f});
            // March along the ray through the curved space: where it really ends up.
            for (const float reach : {4.0f, 9.0f, 14.0f}) {
                HyperLocation truth{0, ray.origin, {}, {}, 0};
                Mat4 carried = Mat4::identity(); // the ray's frame, carried across faces
                const int steps = static_cast<int>(reach / 0.05f);
                for (int i = 0; i < steps; ++i) {
                    truth = space.move(truth.cell, truth.position,
                                       truth.position +
                                           transformDirection(carried, ray.direction) * 0.05f);
                    carried = truth.jump * carried;
                }
                const Vec3 seen = ray.origin + ray.direction * reach;
                // Some view shows that point, and shows the true cell there.
                int showing = 0;
                for (const PortalView& v : views) {
                    bool inside = true;
                    for (const Plane& p : v.clip) {
                        inside = inside && p.distanceTo(seen) >= -1e-3f;
                    }
                    if (!inside || v.cell != truth.cell) {
                        continue;
                    }
                    if (length(transformPoint(v.transform, truth.position) - seen) < 0.05f) {
                        ++showing;
                    }
                }
                CAPTURE(sx);
                CAPTURE(sy);
                CAPTURE(reach);
                CHECK(showing >= 1);
                ++checked;
            }
        }
    }
    CHECK(checked == 243);
}

TEST_CASE("portal views stop at the depth and view limits") {
    const HyperSpace space = build("tesseract");
    const Mat4 projection = Mat4::perspective(degreesToRadians(100.0f), 1.0f, 0.05f, 500.0f);
    const Frustum frustum =
        Frustum::fromMatrix(projection * Mat4::lookAt({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}));
    const auto shallow = portalViews(space, 0, Mat4::identity(), {}, frustum.planes, {1, 100, 12});
    for (const PortalView& v : shallow) {
        CHECK(v.depth <= 1);
    }
    CHECK(shallow.size() == 6); // its own cell, the face ahead and the four around it
    const auto capped = portalViews(space, 0, Mat4::identity(), {}, frustum.planes, {8, 10, 12});
    CHECK(capped.size() == 10);
    for (const PortalView& v : capped) {
        CHECK(v.clip.size() <= 12);
    }
}

TEST_CASE("clipping a polygon keeps the part on the positive side") {
    const std::vector<Vec3> square{{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}};
    const auto half = clipPolygon(square, Plane{{1.0f, 0.0f, 0.0f}, 0.0f});
    REQUIRE(half.size() == 4);
    for (Vec3 p : half) {
        CHECK(p.x >= -1e-6f);
    }
    CHECK(clipPolygon(square, Plane{{1.0f, 0.0f, 0.0f}, -5.0f}).empty());
}
