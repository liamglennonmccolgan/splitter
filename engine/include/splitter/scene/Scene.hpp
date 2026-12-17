#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace splitter {

class World;

/// Scene files are JSON lists of entities with their components, using the
/// names registered in the world's ComponentRegistry:
///
///     {
///       "entities": [
///         {
///           "name": "player",
///           "Transform2D": {"position": {"x": 2.0, "y": 3.0}},
///           "Sprite": {"texture": "textures/sprites.png", "layer": 5}
///         }
///       ]
///     }
///
/// Fields left out keep their default values. Angles are in degrees.
///
/// Saving writes only fields that differ from their defaults, with components
/// and fields in registration order. A saved file therefore loads and saves
/// back to exactly the same bytes, which keeps diffs readable.
namespace scene {

/// Adds the scene's entities to `world`. On error returns false, fills
/// `error`, and leaves the world unchanged.
bool load(World& world, std::string_view json, std::string* error = nullptr);

/// Serializes every entity in `world` that has at least one registered component.
std::string save(const World& world);

} // namespace scene
} // namespace splitter
