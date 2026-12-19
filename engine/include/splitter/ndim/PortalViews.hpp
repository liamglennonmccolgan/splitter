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
#include "splitter/ndim/Wormhole.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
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
    /// The wormhole (index into the list given to portalViews) whose mouth
    /// this view looks through, or -1 for a cell face. A mouth sits inside its
    /// cell, so the parent view must not draw what lies behind it: its `clip`
    /// is a hole in the parent (see holes()).
    int wormhole = -1;
    /// Which of that wormhole's mouths (0 or 1) this view looks through.
    int mouth = -1;
};

struct PortalViewOptions {
    /// Most portals a line of sight passes through.
    int maxDepth = 6;
    /// Most views in total; the nearest (fewest portals) come first.
    std::size_t maxViews = 64;
    /// Most planes per view; a window with more edges keeps the longest ones.
    std::size_t maxPlanes = 12;
    /// Most planes of a view through a wormhole mouth (that view is also a
    /// hole in its parent, and holes have a smaller budget).
    std::size_t maxMouthPlanes = 8;
    /// Windows that look smaller than this from the eye (in steradians: a
    /// pixel of a 1080p screen is about 1e-6) are not looked through. Slivers
    /// at the edges of windows would otherwise use up maxViews, and which
    /// far views fit would change from frame to frame.
    double minSolidAngle = 0.0;
};

/// The views seen by an eye at `eye` (world space) in cell `eyeCell`, whose
/// frame is at `eyeCellToWorld`, looking through `frustum` (the camera's
/// planes, normals inward; see Frustum). The first view is the eye's cell.
/// Wormhole mouths are windows too, from either side.
std::vector<PortalView> portalViews(const HyperSpace& space, std::uint32_t eyeCell,
                                    const Mat4& eyeCellToWorld, Vec3 eye,
                                    const std::array<Plane, 6>& frustum,
                                    const PortalViewOptions& options = {},
                                    std::span<const Wormhole> wormholes = {});

/// The views through wormholes in an ordinary 3D world with no cells: one
/// boundless cell 0 whose frame is at `eyeToWorld` (usually the identity),
/// and every mouth in it.
std::vector<PortalView> portalViews(std::span<const Wormhole> wormholes, const Mat4& eyeToWorld,
                                    Vec3 eye, const std::array<Plane, 6>& frustum,
                                    const PortalViewOptions& options = {});

/// The regions view `view` must not draw, because a wormhole mouth seen in it
/// shows somewhere else there: the `clip` of each view through a mouth seen
/// in this view, and, for a view through a cell face, those of the view it
/// was seen through (a face is farther away than every mouth in its cell).
/// The nearest come first; at most `maxHoles`.
std::vector<std::vector<Plane>> holes(const std::vector<PortalView>& views, std::size_t view,
                                      std::size_t maxHoles);

/// Keeps the part of a convex polygon on the positive side of `plane`.
std::vector<Vec3> clipPolygon(const std::vector<Vec3>& polygon, const Plane& plane);

} // namespace splitter::ndim
