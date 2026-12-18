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

    friend bool operator==(const Transform2D&, const Transform2D&) = default;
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

    friend bool operator==(const Transform3D&, const Transform3D&) = default;
};

/// A child entity's place relative to its parent (see World::setParent).
/// Transform2D always holds the world transform, which is what every system
/// reads and writes; the engine keeps the two in step each fixed step:
/// - when the parent moves, the child's Transform2D follows from this;
/// - when something moves the child itself (a script, physics, the editor),
///   this is recomputed so the child stays where it was put.
/// Editing this moves the child relative to its parent. Scene files never
/// store it: a nested child's Transform2D there is already relative.
struct LocalTransform2D {
    Vec2 position;
    float rotation = 0.0f;
    Vec2 scale{1.0f, 1.0f};
};

/// The 3D twin of LocalTransform2D, for children with a Transform3D.
struct LocalTransform3D {
    Vec3 position;
    Quat rotation;
    Vec3 scale{1.0f, 1.0f, 1.0f};
};

/// Registers Name, Transform2D, Transform3D, and the local transforms. World
/// does this automatically.
void registerCoreComponents(ComponentRegistry& registry);

} // namespace splitter
