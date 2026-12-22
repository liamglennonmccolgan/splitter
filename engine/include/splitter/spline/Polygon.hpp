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

} // namespace splitter
