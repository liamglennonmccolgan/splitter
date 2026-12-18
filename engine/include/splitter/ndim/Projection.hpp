#pragma once
// Bringing N-dimensional geometry into the 3D world: projections (shadows
// of the shape, the way a 3D object casts a 2D picture) and slices (the 3D
// cross-section a hyperplane cuts through it, which is what a 3D being
// would see of a 4D object passing through its space).

#include "splitter/core/Math3D.hpp"
#include "splitter/ndim/Polytope.hpp"

#include <vector>

namespace splitter::ndim {

/// The first three coordinates as a Vec3 (missing ones are 0).
Vec3 toVec3(const VecN& v);
/// A Vec3 as an N-dimensional point (extra coordinates 0).
VecN fromVec3(Vec3 v, std::size_t dimension);

/// Points projected to 3D, with how deep each one lay in the dropped axes.
struct Projected3D {
    std::vector<Vec3> points;
    /// Per point: the last dropped coordinate (w for a 4D shape), divided by
    /// the shape's circumradius, so roughly -1 (far) to 1 (near). 0 for 3D input.
    std::vector<float> depth;
};

/// Drops every axis past z.
Projected3D projectOrthographic(const std::vector<VecN>& points, double circumradius = 1.0);

/// Perspective projection one axis at a time, from the last down to z: each
/// point is scaled by `viewDistance / (viewDistance - last)` as if seen by an
/// eye `viewDistance` along that axis, then the axis is dropped. Distances
/// are in the same units as the points; an eye at 2 to 4 circumradii looks
/// natural. Points at or behind the eye are pushed just in front of it.
Projected3D projectPerspective(const std::vector<VecN>& points, double viewDistance,
                               double circumradius = 1.0);

/// The cross-section of `shape` with the hyperplane `dot(normal, x) = offset`,
/// as a polytope one dimension down, in coordinates of the hyperplane. When
/// `normal` is an axis the coordinates are the remaining axes in order (so
/// slicing a 4D shape along w gives x, y, z); otherwise an orthonormal basis
/// of the hyperplane is used. Empty if the hyperplane misses the shape.
Polytope slice(const Polytope& shape, const VecN& normal, double offset);

/// A triangle mesh of a polytope's 2D faces after projection to 3D, for
/// drawing. Each polygon is fanned from its first vertex; `doubleSided`
/// adds every triangle again with the opposite winding.
struct FaceTriangles {
    std::vector<std::uint32_t> indices; ///< into the projected points
    std::vector<std::uint32_t> faceOfTriangle;
};
FaceTriangles triangulateFaces(const Polytope& shape, bool doubleSided);

} // namespace splitter::ndim
