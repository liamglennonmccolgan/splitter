#pragma once
// Finding entities under the cursor and measuring them, for the editor's
// scene view (click to select, selection outlines, frame selected).

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"

#include <functional>
#include <optional>

namespace splitter {

class World;

/// The world-space rectangle (x, y = bottom-left) an entity covers in 2D:
/// its sprite (ignoring rotation) or tilemap, else a `markerSize` square
/// around its position. nullopt without a Transform2D.
std::optional<Rect> bounds2D(World& world, Entity entity, float markerSize);

/// The top-most entity at a 2D world point, or kNullEntity. Markers (entities
/// with no sprite or tilemap, such as cameras) win, then sprites and tilemaps
/// by layer. A tilemap counts only where it has a tile.
Entity pick2D(World& world, Vec2 point, float markerSize);

/// A model's local bounds by MeshRenderer mesh name, or nullopt if unknown.
using ModelBounds = std::function<std::optional<Aabb>(Entity entity)>;

/// The world-space box an entity covers in 3D: its MeshRenderer's model, else
/// a `markerSize` cube around its position. nullopt without a Transform3D.
std::optional<Aabb> bounds3D(World& world, Entity entity, const ModelBounds& modelBounds,
                             float markerSize);

/// How far along a ray an entity's own triangles are hit, or nullopt.
using ExactPick = std::function<std::optional<float>(Entity entity, const Ray& ray)>;

/// The nearest entity along a ray, or kNullEntity. Entities are tested by
/// their boxes, except ones with a SplineMesh, whose box can surround half the
/// level: those count only where `exact` hits them.
Entity pick3D(World& world, const Ray& ray, const ModelBounds& modelBounds, float markerSize,
              const ExactPick& exact = {});

} // namespace splitter
