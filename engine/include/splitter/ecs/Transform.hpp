#pragma once

#include "splitter/core/Math3D.hpp"

namespace splitter {

class ComponentRegistry;

/// Position, rotation, and scale on the 2D XY plane (Y up, units are meters).
/// 2D games use this; 3D games use Transform3D. An entity has one or the other.
struct Transform2D {
    Vec2 position;
    /// Counter-clockwise, in radians. Data files store degrees.
    float rotation = 0.0f;
    Vec2 scale{1.0f, 1.0f};
};

/// Position, rotation, and scale in 3D (Y up, -Z forward, meters).
/// Scene files write the rotation as Euler angles in degrees:
/// `"rotation": {"x": pitch, "y": yaw, "z": roll}` (see Quat::fromEuler).
struct Transform3D {
    Vec3 position;
    Quat rotation;
    Vec3 scale{1.0f, 1.0f, 1.0f};

    /// The object-to-world matrix.
    [[nodiscard]] Mat4 matrix() const { return Mat4::trs(position, rotation, scale); }
    /// The direction the entity faces (its local -Z axis).
    [[nodiscard]] Vec3 forward() const { return rotate(rotation, kForward); }
    [[nodiscard]] Vec3 right() const { return rotate(rotation, kRight); }
    [[nodiscard]] Vec3 up() const { return rotate(rotation, kUp); }
};

/// Registers Name, Transform2D, and Transform3D. World does this automatically.
void registerCoreComponents(ComponentRegistry& registry);

} // namespace splitter
