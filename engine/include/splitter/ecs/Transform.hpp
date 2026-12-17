#pragma once

#include "splitter/core/Math.hpp"

namespace splitter {

class ComponentRegistry;

/// Position, rotation, and scale on the 2D XY plane (Y up, units are meters).
/// A 3D transform will sit beside this one; 2D games never need it.
struct Transform2D {
    Vec2 position;
    /// Counter-clockwise, in radians. Data files store degrees.
    float rotation = 0.0f;
    Vec2 scale{1.0f, 1.0f};
};

/// Registers Name and Transform2D. World does this automatically.
void registerCoreComponents(ComponentRegistry& registry);

} // namespace splitter
