#pragma once

#include <string>

namespace splitter {

class ComponentRegistry;
class World;
class Input;

/// Optional genre kit for first-person games: walking, sprinting, and jumping
/// for a CharacterController, steered by a FirstPersonCamera. Nothing in the
/// core engine depends on it.
///
/// A typical player is two entities: a body with Transform3D,
/// CharacterController, and FpsController, and a camera with Transform3D,
/// Camera3D, and a FirstPersonCamera whose `follow` names the body.
namespace fps {

/// Turns move actions into CharacterController movement, relative to the
/// heading of the FirstPersonCamera named by `camera`. Speeds in meters per second.
struct FpsController {
    float walkSpeed = 4.5f;
    float sprintSpeed = 7.5f;
    /// How much steering works in mid-air, 0 (none) to 1 (full).
    float airControl = 0.3f;
    /// Name of the entity with the FirstPersonCamera. Empty uses the first one found.
    std::string camera;
    std::string forwardAction = "moveForward";
    std::string backAction = "moveBack";
    std::string leftAction = "moveLeft";
    std::string rightAction = "moveRight";
    std::string jumpAction = "jump";
    std::string sprintAction = "sprint";
};

void registerComponents(ComponentRegistry& registry);

/// Sets each FpsController's CharacterController `move` and `jump` from input.
/// Call once per fixed step, before physics.
void updateControllers(World& world, const Input& input, float dt);

} // namespace fps
} // namespace splitter
