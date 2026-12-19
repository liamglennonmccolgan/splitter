#pragma once
// Wormholes: shortcuts between two places of a hyperspace through the space
// around it.
//
// A hyperspace's cells are the boundary of a 4D polytope, a curved 3D space
// sitting in 4D. A wormhole leaves that 3D space at one mouth, arcs through
// the surrounding 4D space, and comes back in at the other mouth, which can
// be anywhere: in another cell, or elsewhere in the same one. The tunnel
// lies outside every cell, so for someone living in the cells it has no
// length: the two mouths are glued together, and whatever enters one comes
// out of the other at once, still moving the same way relative to it.
//
// The same works in an ordinary 3D world with no cells at all: one
// borderless space, folded along a hidden fourth axis so that two places far
// apart in it touch (the overloads without a HyperSpace).
//
// Each mouth is a flat convex window (a rectangle, or a polygon with more
// sides) with a front and a back. Both sides work: walking into the front of
// one mouth comes out of the front of the other, and walking into the back
// comes out of the back. Looking through a mouth shows what is past the
// other one, like a cell portal (see PortalViews.hpp).

#include "splitter/core/Math3D.hpp"
#include "splitter/ndim/HyperSpace.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace splitter::ndim {

/// One end of a wormhole.
struct WormholeMouth {
    std::uint32_t cell = 0;
    /// Where the mouth is in its cell's frame (rigid). The window lies in the
    /// pose's local xy plane, centered on its origin; its front faces +z.
    Mat4 pose;
    /// The window's corners in order, in the cell's frame.
    std::vector<Vec3> outline;
    /// Center and front normal in the cell's frame.
    Vec3 center;
    Vec3 normal;
};

/// Two mouths glued together.
struct Wormhole {
    std::array<WormholeMouth, 2> mouths;
    /// Maps mouth i's cell frame onto the other mouth's cell frame (rigid):
    /// a point just past mouth i maps to the same spot just past the other.
    std::array<Mat4, 2> through;
    /// The window in each mouth's own xy plane, corners in order.
    std::vector<Vec2> shape;
};

/// A convex window `width` by `height` meters: a rectangle for 4 sides, or a
/// regular polygon with `sides` corners (3 to 8) stretched to that size.
std::vector<Vec2> wormholeWindow(float width, float height, int sides = 4);

/// Glues a window shape at `poseA` in cell `cellA` to the same shape at
/// `poseB` in cell `cellB`. The cells may be the same. Poses must be rigid.
Wormhole makeWormhole(std::uint32_t cellA, const Mat4& poseA, std::uint32_t cellB,
                      const Mat4& poseB, std::vector<Vec2> shape);

/// How far outside a window's edge (meters) a segment still passes through
/// it: a body standing on the floor at a doorway's sill, exactly on the
/// bottom edge, must not miss.
inline constexpr float kMouthEdgeSlack = 0.02f;

/// Where the segment `from` -> `to` (in the mouth's cell frame) passes
/// through the mouth's window, as a fraction of the way along it. nullopt if
/// it misses, or only touches the window's plane without crossing it.
std::optional<float> crossesMouth(const WormholeMouth& mouth, Vec3 from, Vec3 to);

/// HyperSpace::move along the segment `from` -> `to`, but also passing
/// through any wormhole mouth the segment meets first, as many times as
/// needed. The result's `jump` and `crossings` count both kinds of crossing.
HyperLocation moveThrough(const HyperSpace& space, std::span<const Wormhole> wormholes,
                          std::uint32_t cell, Vec3 from, Vec3 to, Quat rotation = Quat{});

/// The same in an ordinary 3D world with no cells: only mouths are crossed,
/// and the result's cell is always 0.
HyperLocation moveThrough(std::span<const Wormhole> wormholes, Vec3 from, Vec3 to,
                          Quat rotation = Quat{});

/// The tunnel through the surrounding space, as `samples` N-dimensional
/// points from the center of mouth 0 to the center of mouth 1. It leaves
/// each mouth along its cell's outward normal, so it runs outside the
/// polytope (in the space around the cells) between its ends. Its length is
/// what the shortcut skips; travelling it takes no time inside the cells.
std::vector<VecN> wormholeThroat(const HyperSpace& space, const Wormhole& wormhole,
                                 std::size_t samples = 32);

/// The same for an ordinary 3D world with no cells (mouths in cell 0, poses
/// in world space): the world is taken as the hyperplane w = 0 of 4D space,
/// folded along w, so the tunnel arcs out to w > 0 and back.
std::vector<VecN> wormholeThroat(const Wormhole& wormhole, std::size_t samples = 32);

} // namespace splitter::ndim
