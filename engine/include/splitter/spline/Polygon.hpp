#pragma once
// Flat polygons, for the ends of extruded shapes and filled 2D areas.

#include "splitter/core/Math.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace splitter {

/// Positive when the outline runs counter-clockwise (Y up).
[[nodiscard]] float signedArea(std::span<const Vec2> outline);

/// Splits a simple polygon (no holes, either winding) into counter-clockwise
/// triangles, as indices into `outline`. An outline that crosses itself still
/// gives triangles, but not a meaningful fill.
[[nodiscard]] std::vector<std::uint32_t> triangulate(std::span<const Vec2> outline);

/// Joins counter-clockwise triangles into fewer, larger convex polygons with
/// at most `maxCorners` corners, as indices into `points`. Points in the same
/// place count as one: the first of them.
[[nodiscard]] std::vector<std::vector<std::uint32_t>>
convexParts(std::span<const Vec2> points, std::span<const std::uint32_t> triangles,
            std::size_t maxCorners);

} // namespace splitter
