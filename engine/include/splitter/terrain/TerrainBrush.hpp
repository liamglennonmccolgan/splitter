#pragma once
// Brushes that change a TerrainData: what the editor's terrain tool and Lua's
// `terrain` functions use.

#include "splitter/core/Math.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/terrain/TerrainData.hpp"

#include <string_view>

namespace splitter {

/// A round brush, in the terrain's own space.
struct TerrainBrush {
    /// x and z of the middle.
    Vec2 center;
    float radius = 4.0f;
    /// How much of the radius works at full strength: 0 fades from the middle
    /// out, 1 has a sharp edge.
    float hardness = 0.3f;

    /// Strength at a place, 1 in the middle to 0 at the edge.
    [[nodiscard]] float weight(float x, float z) const;
};

/// A brush given in world space, in one terrain's own space.
struct PlacedBrush {
    TerrainBrush brush;
    /// The brush's middle.
    Vec3 point;
    /// World meters per terrain meter, upward.
    float up = 1.0f;
};
/// `point` and `radius` are in world space, `terrain` is the terrain's transform.
[[nodiscard]] PlacedBrush placeBrush(const Transform3D& terrain, Vec3 point, float radius,
                                     float hardness);

namespace terrain {

/// Adds `amount` meters in the middle, less toward the edge. Negative digs.
void raise(TerrainData& data, const TerrainBrush& brush, float amount);
/// Moves the ground toward `height` by `strength` (1 goes all the way).
void level(TerrainData& data, const TerrainBrush& brush, float height, float strength);
/// Evens out bumps by `strength` (0 to 1).
void smooth(TerrainData& data, const TerrainBrush& brush, float strength);
/// Adds natural bumps up to `amount` meters high and about `size` meters wide,
/// with finer ones on top. The same place always gets the same bump, so
/// strokes join up. Another `seed` gives other bumps.
void roughen(TerrainData& data, const TerrainBrush& brush, float amount, float size, int seed = 0);
/// Moves a mask toward `value` by `strength`, adding the mask if it is missing.
void paint(TerrainData& data, std::string_view mask, const TerrainBrush& brush, float value,
           float strength);

} // namespace terrain
} // namespace splitter
