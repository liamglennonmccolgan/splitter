#pragma once
// A space made of the cells of a polytope's boundary, for games that take
// place in it.
//
// The boundary of a 4D polytope is a closed 3D space built from 3D cells
// glued face to face, just as a cube's surface is a 2D space built from
// squares glued edge to edge. HyperSpace turns that boundary into a playable
// world: each cell has its own 3D frame (a room or level), and anything that
// leaves a cell through one of its faces continues into the neighboring cell
// as if the two were one continuous space, instead of teleporting. Walk
// straight through a tesseract and you cross four cubes and come back into
// the first one from the opposite side.
//
// The same works one dimension down: the cells of a 3D polyhedron are its
// polygons, and a body moves over its surface (local y is height above the
// face). Only rank 3 and rank 4 polytopes can be turned into a HyperSpace,
// because each cell must fit the engine's 3D world.
//
// Cell frames: a cell's local origin is its center. In 4D, local y is the
// global y axis wherever the cell contains that direction (so cells side by
// side share "up"), local x follows global x, z, or w, and local z completes
// a right-handed frame consistent across all cells, so crossing a face never
// mirrors anything. On a polyhedron local y is the face's outward normal.

#include "splitter/core/Math3D.hpp"
#include "splitter/ndim/Polytope.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace splitter::ndim {

/// Where a cell meets a neighbor: a doorway to the next cell.
struct CellPortal {
    /// The shared face, as an index into Polytope::faces[rank - 2].
    std::uint32_t ridge = 0;
    /// The cell on the other side.
    std::uint32_t neighbor = 0;
    /// The face's plane in this cell's frame: a point is past it when
    /// dot(normal, p) > distance. `normal` points out of the cell.
    Vec3 normal;
    float distance = 0.0f;
    /// Center of the shared face, in this cell's frame.
    Vec3 center;
    /// The shared face's corners in order around it, in this cell's frame:
    /// the window through which the neighbor is seen. On a polyhedron the
    /// face is an edge, so this is a tall doorway standing on it.
    std::vector<Vec3> outline;
    /// Maps this cell's frame onto the neighbor's (a rigid transform). The
    /// two frames agree along the shared face, so a point on it maps to
    /// the same spot seen from the other side.
    Mat4 toNeighbor;
};

/// One cell: a 3D room of the hyperspace.
struct HyperCell {
    /// Center and outward normal in N dimensions.
    VecN center;
    VecN normal;
    /// The N-dimensional directions of local x, y, and z.
    std::array<VecN, 3> axes;
    /// The cell's vertices in its own frame, and its edges as vertex pairs.
    std::vector<Vec3> vertices;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;
    /// The polytope's vertex index of each local vertex.
    std::vector<std::uint32_t> polytopeVertices;
    std::vector<CellPortal> portals;
    /// Distance from the center to the nearest face and the farthest vertex.
    float inradius = 0.0f;
    float circumradius = 0.0f;
};

/// Where a cell appears when its neighbors are laid out around a central
/// cell (see HyperSpace::unfold).
struct CellPlacement {
    std::uint32_t cell = 0;
    /// The cell's frame in the central cell's frame.
    Mat4 transform;
    /// Number of faces crossed from the central cell.
    int depth = 0;
};

/// The result of moving something within the hyperspace.
struct HyperLocation {
    std::uint32_t cell = 0;
    Vec3 position;
    Quat rotation;
    /// How the body's frame changed: new = jump * old. Identity when no face
    /// was crossed. Apply it to velocities and anything else carried along.
    Mat4 jump;
    int crossings = 0;
};

class HyperSpace {
public:
    /// Builds the space from a rank 3 or rank 4 polytope, scaled so its
    /// shortest edge is `edgeLength` (meters). nullopt for other ranks.
    static std::optional<HyperSpace> build(const Polytope& shape, float edgeLength = 1.0f);

    /// The polytope, centered on the origin and scaled.
    [[nodiscard]] const Polytope& shape() const { return m_shape; }
    /// 4 for a 4D polytope, 3 for a polyhedron.
    [[nodiscard]] std::size_t rank() const { return m_shape.rank; }
    [[nodiscard]] std::size_t cellCount() const { return m_cells.size(); }
    [[nodiscard]] const HyperCell& cell(std::size_t index) const { return m_cells.at(index); }
    [[nodiscard]] const std::vector<HyperCell>& cells() const { return m_cells; }

    /// A point of cell `cell`'s frame as an N-dimensional point. On a
    /// polyhedron local y is height above the face.
    [[nodiscard]] VecN toGlobal(std::uint32_t cell, Vec3 local) const;
    /// An N-dimensional point in cell `cell`'s frame (projected onto it).
    [[nodiscard]] Vec3 toLocal(std::uint32_t cell, const VecN& point) const;
    /// The cell a point lies in, seen from the center (the cell the ray from
    /// the center through the point exits), and the point in its frame.
    [[nodiscard]] std::pair<std::uint32_t, Vec3> locate(const VecN& point) const;

    /// Moves to `position` (and `rotation`) in `cell`'s frame, crossing into
    /// neighbors through any face it passed, as many times as needed. Without
    /// a start point the path is taken from the cell's center.
    [[nodiscard]] HyperLocation move(std::uint32_t cell, Vec3 position,
                                     Quat rotation = Quat{}) const;
    /// Moves along the straight segment `from` -> `to` (both in `cell`'s
    /// frame), crossing faces in the order the segment meets them. Prefer this
    /// when the start is known: near a ridge, where several cells meet, the end
    /// point alone can't tell which face was crossed first.
    [[nodiscard]] HyperLocation move(std::uint32_t cell, Vec3 from, Vec3 to,
                                     Quat rotation = Quat{}) const;

    /// The portal of `from` that leads to `to`, if they are neighbors.
    [[nodiscard]] const CellPortal* portal(std::uint32_t from, std::uint32_t to) const;
    /// Cells to walk through from `from` to `to`, both included, crossing the
    /// fewest faces. Empty if either index is out of range.
    [[nodiscard]] std::vector<std::uint32_t> path(std::uint32_t from, std::uint32_t to) const;
    /// The frame of `to` seen from `from`'s frame by walking `path` (as
    /// returned by path()). Identity for a path of one cell.
    [[nodiscard]] Mat4 transformAlong(const std::vector<std::uint32_t>& cells) const;

    /// Lays cells out around `center` the way they connect: the center at
    /// the origin, each neighbor through its shared face, and so on up to
    /// `maxDepth` faces away, skipping any cell that would overlap one
    /// already laid out. Space curves where cells meet (three cubes meet at
    /// each edge of a tesseract, where four would in flat space), so a
    /// layout is only exact near the center; this is what a player standing
    /// in `center` sees through its faces.
    [[nodiscard]] std::vector<CellPlacement> unfold(std::uint32_t center, int maxDepth) const;

private:
    Polytope m_shape;
    std::vector<HyperCell> m_cells;
};

} // namespace splitter::ndim
