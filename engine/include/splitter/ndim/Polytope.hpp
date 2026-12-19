#pragma once
// Polytopes of any dimension: polygons, polyhedra, 4D polychora, and beyond,
// with their full face structure (vertices, edges, polygons, cells, ...).
//
// Shapes come from presets (`shapes::`), from operations on other shapes
// (prism, pyramid, product, dual), or from any point set (`convexHull`).
// Named presets are centered on the origin with circumradius 1.

#include "splitter/ndim/VecN.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter::ndim {

/// One face of a polytope: a vertex, an edge, a polygon, a cell, ...
struct Face {
    /// Indices into Polytope::vertices, ascending.
    std::vector<std::uint32_t> vertices;
    /// The faces one rank lower that bound this one, as indices into
    /// Polytope::faces[rank - 1]. Empty for vertices.
    std::vector<std::uint32_t> boundary;
};

/// A convex polytope with its whole face lattice.
struct Polytope {
    /// Coordinates per vertex (the space it lives in).
    std::size_t dimension = 0;
    /// The polytope's own dimension (a square in 4D space has rank 2).
    std::size_t rank = 0;
    std::vector<VecN> vertices;
    /// faces[k] holds the k-dimensional faces: faces[0] the vertices (one
    /// each), faces[1] the edges, faces[2] the polygons, faces[3] the cells,
    /// ..., faces[rank] the polytope itself.
    std::vector<std::vector<Face>> faces;

    [[nodiscard]] bool empty() const { return vertices.empty(); }
    /// Number of k-dimensional faces (0 for k above the rank).
    [[nodiscard]] std::size_t count(std::size_t k) const;
    /// The k-dimensional faces (empty for k above the rank).
    [[nodiscard]] const std::vector<Face>& facesOfRank(std::size_t k) const;
    /// Each edge as a pair of vertex indices.
    [[nodiscard]] std::vector<std::pair<std::uint32_t, std::uint32_t>> edges() const;
    /// The facets: faces of rank - 1 (the cells of a 4D polytope, the
    /// polygons of a polyhedron).
    [[nodiscard]] const std::vector<Face>& facets() const;
    /// The vertices of 2D face `index` in order around its boundary.
    [[nodiscard]] std::vector<std::uint32_t> polygonLoop(std::size_t index) const;
    /// For each facet, the facets that share a ridge (rank - 2 face) with it.
    [[nodiscard]] std::vector<std::vector<std::uint32_t>> facetNeighbors() const;
    /// Largest distance from the vertices' centroid to a vertex.
    [[nodiscard]] double circumradius() const;
    /// Length of the shortest edge (0 if there are no edges).
    [[nodiscard]] double shortestEdge() const;
    [[nodiscard]] VecN center() const { return centroid(vertices); }
    /// The centroid of a face's vertices.
    [[nodiscard]] VecN faceCenter(std::size_t rankK, std::size_t index) const;

    /// A copy with each vertex mapped to `matrix * v + offset` (the face
    /// structure is unchanged, so `matrix` should be invertible).
    [[nodiscard]] Polytope transformed(const MatN& matrix, const VecN& offset = {}) const;
    [[nodiscard]] Polytope scaled(double factor) const;
    [[nodiscard]] Polytope translated(const VecN& offset) const;
    /// A copy living in `dimension` dimensions (extra coordinates are 0).
    [[nodiscard]] Polytope embedded(std::size_t dimension) const;
};

/// The convex hull of any points in any dimension, with its full face
/// structure. Points that lie inside the hull, or inside one of its faces,
/// are dropped; points closer than `epsilon` (relative to the size of the
/// set) are merged. A set that spans fewer dimensions than its points have
/// (a square in 4D) gives a lower-rank polytope.
Polytope convexHull(const std::vector<VecN>& points, double epsilon = 1e-7);

namespace shapes {

/// A regular polygon with `sides` sides in the xy plane.
Polytope polygon(int sides);
/// The regular simplex in `dimension` dimensions (triangle, tetrahedron, 5-cell, ...).
Polytope simplex(int dimension);
/// The hypercube (square, cube, tesseract, penteract, ...).
Polytope hypercube(int dimension);
/// The cross-polytope (square, octahedron, 16-cell, ...).
Polytope orthoplex(int dimension);
Polytope icosahedron();
Polytope dodecahedron();
/// The self-dual 24-cell, with 24 octahedral cells.
Polytope cell24();
/// The 600-cell: 120 vertices, 600 tetrahedral cells.
Polytope cell600();
/// The 120-cell: 600 vertices, 120 dodecahedral cells.
Polytope cell120();

/// `base` extruded one dimension up, `height` long.
Polytope prism(const Polytope& base, double height = 1.0);
/// `base` joined to an apex one dimension up, `height` above its center.
Polytope pyramid(const Polytope& base, double height = 1.0);
/// The Cartesian product: dimensions add up. A polygon times a polygon is a
/// duoprism; a polytope times a segment is a prism.
Polytope product(const Polytope& a, const Polytope& b);
/// The p-q duoprism (product of a p-gon and a q-gon), a 4D shape with p q vertices.
Polytope duoprism(int p, int q);
/// The polar dual about the center: facets become vertices and vice versa
/// (the cube's dual is the octahedron, the 600-cell's is the 120-cell).
Polytope dual(const Polytope& p);

/// A shape from a name used in data files and Lua:
///   - names: "triangle", "square", "pentagon", "hexagon", "octagon",
///     "tetrahedron", "cube", "octahedron", "icosahedron", "dodecahedron",
///     "5-cell", "tesseract", "16-cell", "24-cell", "120-cell", "600-cell",
///     "penteract"
///   - families with a number: "polygon:7", "simplex:5", "cube:6" (or
///     "hypercube:6"), "orthoplex:5", "duoprism:3,5"
///   - operations on another name: "prism:pentagon", "pyramid:cube",
///     "dual:24-cell", and products with " * " ("triangle * square * hexagon")
/// nullopt for anything else.
std::optional<Polytope> byName(std::string_view spec);

/// byName, built once and shared (thread-safe). nullptr for an unknown name.
/// Large shapes (the 120-cell) take a moment to build the first time.
std::shared_ptr<const Polytope> shared(std::string_view spec);

} // namespace shapes

} // namespace splitter::ndim
