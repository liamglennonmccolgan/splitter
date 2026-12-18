#pragma once
// What an eye inside a hyperspace sees through the faces of its cell.
//
// Laying cells out flat (HyperSpace::unfold) leaves gaps where space curves,
// at the edges where fewer cells meet than flat space needs. Seen through
// portals there are no gaps: each face of the eye's cell is a window onto
// the neighbor behind it, that neighbor's faces are windows onto the cells
// behind them, and so on. A cell may be seen through several windows, each
// time from a different direction, and each view shows only what lies inside
// its window. Every line of sight ends in some cell, exactly as it would for
// someone living in the curved space.

#include "splitter/core/Math3D.hpp"
#include "splitter/ndim/HyperSpace.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace splitter::ndim {

/// One view of a cell, seen through a chain of portals.
struct PortalView {
    std::uint32_t cell = 0;
    /// The cell's frame in the world, as seen along this chain of portals.
    Mat4 transform;
    /// The window: only points on the positive side of every plane
    /// (Plane::distanceTo >= 0) belong to this view. Empty for the eye's own
    /// cell, which is seen directly. One plane per edge of the visible part
    /// of the last portal (through the eye), then the portal's own plane.
    std::vector<Plane> clip;
    /// Portals crossed from the eye's cell.
    int depth = 0;
    /// Index of the view this one was seen through (-1 for the eye's cell).
    int parent = -1;
};

struct PortalViewOptions {
    /// Most portals a line of sight passes through.
    int maxDepth = 6;
    /// Most views in total; the nearest (fewest portals) come first.
    std::size_t maxViews = 64;
    /// Most planes per view; a window with more edges keeps the longest ones.
    std::size_t maxPlanes = 12;
};

/// The views seen by an eye at `eye` (world space) in cell `eyeCell`, whose
/// frame is at `eyeCellToWorld`, looking through `frustum` (the camera's
/// planes, normals inward; see Frustum). The first view is the eye's cell.
std::vector<PortalView> portalViews(const HyperSpace& space, std::uint32_t eyeCell,
                                    const Mat4& eyeCellToWorld, Vec3 eye,
                                    const std::array<Plane, 6>& frustum,
                                    const PortalViewOptions& options = {});

/// Keeps the part of a convex polygon on the positive side of `plane`.
std::vector<Vec3> clipPolygon(const std::vector<Vec3>& polygon, const Plane& plane);

} // namespace splitter::ndim
