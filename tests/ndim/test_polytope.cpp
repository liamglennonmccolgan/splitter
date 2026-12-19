// N-dimensional vectors, rotations, polytopes, projections, and slices.
#include <splitter/ndim/Polytope.hpp>
#include <splitter/ndim/Projection.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <random>

using namespace splitter;
using namespace splitter::ndim;

namespace {

std::vector<std::size_t> counts(const Polytope& p) {
    std::vector<std::size_t> c;
    for (std::size_t k = 0; k <= p.rank; ++k) {
        c.push_back(p.count(k));
    }
    return c;
}

/// Euler's formula for the boundary of a convex polytope of rank n:
/// f0 - f1 + f2 - ... (up to rank n - 1) = 1 - (-1)^n.
long long eulerCharacteristic(const Polytope& p) {
    long long sum = 0;
    for (std::size_t k = 0; k < p.rank; ++k) {
        sum += (k % 2 == 0 ? 1 : -1) * static_cast<long long>(p.count(k));
    }
    return sum;
}

} // namespace

TEST_CASE("plane rotations turn one axis toward another and stay orthonormal") {
    const MatN r = MatN::planeRotation(4, 0, 3, std::acos(-1.0) / 2.0); // xw, 90 degrees
    const VecN x = r * VecN::axis(4, 0);
    CHECK(x[3] == doctest::Approx(1.0));
    CHECK(std::abs(x[0]) < 1e-12);
    CHECK((r * VecN::axis(4, 1))[1] == doctest::Approx(1.0)); // y untouched
    CHECK(r.determinant() == doctest::Approx(1.0));

    const MatN many = rotationFromAngles(5, {0.3f, -1.1f, 0.7f, 2.0f, 0.1f, 0.2f, 0.4f, 1.5f});
    const MatN product = many.transposed() * many;
    for (std::size_t i = 0; i < 5; ++i) {
        for (std::size_t j = 0; j < 5; ++j) {
            CHECK(product.at(i, j) == doctest::Approx(i == j ? 1.0 : 0.0).epsilon(1e-6));
        }
    }

    const VecN from = normalize(VecN{1.0, 2.0, -1.0, 0.5});
    const VecN to = normalize(VecN{-0.3, 0.1, 0.9, 2.0});
    CHECK(distance(MatN::rotationBetween(from, to) * from, to) < 1e-12);
    CHECK(distance(MatN::rotationBetween(from, -from) * from, -from) < 1e-12);
}

TEST_CASE("axes and planes have names") {
    CHECK(axisName(3) == "w");
    CHECK(parseAxis("w") == 3u);
    CHECK(parseAxis("a12") == 12u);
    CHECK(parsePlane("xw") == std::pair<std::size_t, std::size_t>{0, 3});
    CHECK(parsePlane("x,a11") == std::pair<std::size_t, std::size_t>{0, 11});
    CHECK_FALSE(parsePlane("xx").has_value());
    CHECK(planeCount(4) == 6);
    CHECK(planeAxes(4, 2) == std::pair<std::size_t, std::size_t>{0, 3}); // xy, xz, xw
    CHECK(planeAxes(4, 5) == std::pair<std::size_t, std::size_t>{2, 3}); // ..., zw
}

TEST_CASE("presets have the right number of faces of every rank") {
    using Counts = std::vector<std::size_t>;
    CHECK(counts(*shapes::byName("pentagon")) == Counts{5, 5, 1});
    CHECK(counts(*shapes::byName("cube")) == Counts{8, 12, 6, 1});
    CHECK(counts(*shapes::byName("icosahedron")) == Counts{12, 30, 20, 1});
    CHECK(counts(*shapes::byName("dodecahedron")) == Counts{20, 30, 12, 1});
    CHECK(counts(*shapes::byName("5-cell")) == Counts{5, 10, 10, 5, 1});
    CHECK(counts(*shapes::byName("tesseract")) == Counts{16, 32, 24, 8, 1});
    CHECK(counts(*shapes::byName("16-cell")) == Counts{8, 24, 32, 16, 1});
    CHECK(counts(*shapes::byName("24-cell")) == Counts{24, 96, 96, 24, 1});
    CHECK(counts(*shapes::byName("600-cell")) == Counts{120, 720, 1200, 600, 1});
    CHECK(counts(*shapes::byName("120-cell")) == Counts{600, 1200, 720, 120, 1});
    CHECK(counts(*shapes::byName("cube:6")) == Counts{64, 192, 240, 160, 60, 12, 1});
    CHECK(counts(*shapes::byName("simplex:6")) == Counts{7, 21, 35, 35, 21, 7, 1});
    CHECK(counts(*shapes::byName("orthoplex:5")) == Counts{10, 40, 80, 80, 32, 1});
    // 15 squares + 5 triangles + 3 pentagons; 3 pentagonal and 5 triangular prisms.
    CHECK(counts(*shapes::byName("duoprism:3,5")) == Counts{15, 30, 23, 8, 1});
    CHECK(counts(*shapes::byName("prism:hexagon")) == Counts{12, 18, 8, 1});
    CHECK(counts(*shapes::byName("pyramid:cube")) == Counts{9, 20, 18, 7, 1});
    CHECK(counts(*shapes::byName("dual:cube")) == Counts{6, 12, 8, 1});
    CHECK(counts(*shapes::byName("triangle * square * hexagon")).size() == 7);
    CHECK_FALSE(shapes::byName("hypercube:99").has_value());
    CHECK_FALSE(shapes::byName("blob").has_value());
}

TEST_CASE("every preset satisfies Euler's formula and has circumradius 1") {
    for (const char* name : {"triangle", "cube", "icosahedron", "dodecahedron", "5-cell",
                             "tesseract", "16-cell", "24-cell", "600-cell", "120-cell", "penteract",
                             "simplex:7", "orthoplex:6", "polygon:11"}) {
        CAPTURE(name);
        const auto shape = shapes::shared(name);
        REQUIRE(shape != nullptr);
        CHECK(shape->rank == shape->dimension);
        CHECK(eulerCharacteristic(*shape) == (shape->rank % 2 == 0 ? 0 : 2));
        CHECK(shape->circumradius() == doctest::Approx(1.0));
        // Every edge of a regular polytope has the same length.
        const double edge = shape->shortestEdge();
        for (const auto& [a, b] : shape->edges()) {
            CHECK(distance(shape->vertices[a], shape->vertices[b]) == doctest::Approx(edge));
        }
    }
    CHECK(shapes::shared("tesseract") == shapes::shared("tesseract")); // built once
}

TEST_CASE("the convex hull drops inner points and keeps lower-rank sets flat") {
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> inside(-0.9, 0.9);
    std::vector<VecN> points;
    for (int i = 0; i < 200; ++i) {
        points.push_back(VecN{inside(rng), inside(rng), inside(rng), inside(rng)});
    }
    for (const VecN& corner : shapes::hypercube(4).vertices) {
        points.push_back(corner * 2.0);
    }
    const Polytope hull = convexHull(points);
    CHECK(hull.count(0) == 16);
    CHECK(hull.count(3) == 8);

    // A square in 4D space is a rank-2 polytope with dimension 4.
    const Polytope square = convexHull({VecN{0, 0, 0, 0}, VecN{1, 0, 0, 1}, VecN{0, 1, 0, 0},
                                        VecN{1, 1, 0, 1}, VecN{0.5, 0.5, 0, 0.5}});
    CHECK(square.dimension == 4);
    CHECK(square.rank == 2);
    CHECK(counts(square) == std::vector<std::size_t>{4, 4, 1});
    CHECK(square.polygonLoop(0).size() == 4);
}

TEST_CASE("faces know their boundaries and polygons can be walked in order") {
    const auto tesseract = shapes::shared("tesseract");
    for (const Face& cell : tesseract->facesOfRank(3)) {
        CHECK(cell.vertices.size() == 8);
        CHECK(cell.boundary.size() == 6); // a cube has six squares
    }
    for (std::size_t f = 0; f < tesseract->count(2); ++f) {
        const auto loop = tesseract->polygonLoop(f);
        REQUIRE(loop.size() == 4);
        for (std::size_t i = 0; i < 4; ++i) {
            const double d =
                distance(tesseract->vertices[loop[i]], tesseract->vertices[loop[(i + 1) % 4]]);
            CHECK(d == doctest::Approx(tesseract->shortestEdge()));
        }
    }
    const auto neighbors = tesseract->facetNeighbors();
    for (const auto& list : neighbors) {
        CHECK(list.size() == 6); // each cube touches all but its opposite
    }
}

TEST_CASE("slices cut a 3D cross-section out of a 4D shape") {
    // Straight through the middle of a tesseract along w: a cube.
    const Polytope cube = slice(*shapes::shared("tesseract"), VecN::axis(4, 3), 0.0);
    CHECK(cube.dimension == 3);
    CHECK(counts(cube) == std::vector<std::size_t>{8, 12, 6, 1});
    // Through a 16-cell: an octahedron.
    const Polytope octa = slice(*shapes::shared("16-cell"), VecN::axis(4, 3), 0.0);
    CHECK(counts(octa) == std::vector<std::size_t>{6, 12, 8, 1});
    // A tesseract cut corner-first along its long diagonal: an octahedron in the middle.
    const Polytope diagonal = slice(*shapes::shared("tesseract"), normalize(VecN{1, 1, 1, 1}), 0.0);
    CHECK(counts(diagonal) == std::vector<std::size_t>{6, 12, 8, 1});
    // Missing the shape entirely.
    CHECK(slice(*shapes::shared("tesseract"), VecN::axis(4, 3), 5.0).empty());
}

TEST_CASE("projections bring any dimension down to 3D") {
    const std::vector<VecN> points{VecN{1, 0, 0, 0.5}, VecN{1, 0, 0, -0.5}, VecN{0, 2, 0, 0}};
    const Projected3D ortho = projectOrthographic(points);
    CHECK(ortho.points[0] == Vec3{1, 0, 0});
    CHECK(ortho.depth[0] == doctest::Approx(0.5));
    const Projected3D persp = projectPerspective(points, 2.0);
    // Nearer the eye along w looks bigger.
    CHECK(persp.points[0].x == doctest::Approx(2.0 / 1.5));
    CHECK(persp.points[1].x == doctest::Approx(2.0 / 2.5));
    CHECK(persp.points[2].y == doctest::Approx(2.0));
    // Five dimensions: each extra axis is dropped in turn.
    const Projected3D five = projectPerspective({VecN{1, 1, 1, 0, 0}}, 3.0);
    CHECK(five.points[0] == Vec3{1, 1, 1});

    const FaceTriangles tris = triangulateFaces(*shapes::shared("cube"), true);
    CHECK(tris.indices.size() == 6 * 2 * 2 * 3); // 6 squares, 2 triangles, both sides
}
