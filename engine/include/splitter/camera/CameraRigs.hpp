#pragma once
// Camera rigs: components that move a camera entity the way a genre expects.
// Put one next to a Camera3D and a Transform3D; the runtime updates it every
// fixed step, after game systems and scripts.
//
//   FirstPersonCamera  mouse/stick look, optional free flight (FPS, editors)
//   OrbitCamera        circles a target at a fixed angle (isometric CRPG, third person)
//   RtsCamera          pans over a map, zooms, rotates (strategy, city builders)
//
// Rigs read named input actions, so controls are rebindable in the input map.

#include "splitter/core/Math3D.hpp"

#include <string>

namespace splitter {

class ComponentRegistry;
class World;
class Input;

/// Looks around with the mouse (and the "lookLeft"/"lookRight"/"lookUp"/
/// "lookDown" actions, e.g. a right stick). With `flySpeed` above 0 it also
/// flies with "moveForward"/"moveBack"/"moveLeft"/"moveRight"/"moveUp"/"moveDown".
struct FirstPersonCamera {
    /// Current heading and look angle. Degrees in data files.
    float yaw = 0.0f;
    float pitch = 0.0f;
    /// Radians turned per pixel of mouse movement.
    float mouseSensitivity = 0.0025f;
    /// Radians per second at full stick deflection.
    float stickSpeed = 3.0f;
    float pitchLimit = degreesToRadians(89.0f);
    bool invertY = false;
    /// Meters per second when flying; 0 leaves movement to other systems.
    float flySpeed = 0.0f;
    /// Name of an entity (usually the player's body) to stay attached to.
    /// Empty leaves the camera where it is (or flying).
    std::string follow;
    /// Added to the followed entity's position: the eye height.
    Vec3 offset{0.0f, 1.6f, 0.0f};
};

/// Circles a target at a fixed angle, the classic isometric or third-person view.
/// Zooms with the mouse wheel; turns with "rotateLeft"/"rotateRight". On touch screens two
/// fingers do both.
struct OrbitCamera {
    /// Name of the entity to follow. Empty (or not found) orbits `focus`.
    std::string target;
    Vec3 focus;
    /// Added to the target's position, e.g. to look at a character's chest.
    Vec3 offset;
    /// Heading around the target; 45 degrees gives the diagonal isometric look.
    float yaw = degreesToRadians(45.0f);
    /// Angle below the horizon. 35.264 degrees is true isometric; 30 is the
    /// common 2:1 pixel-art look.
    float pitch = degreesToRadians(35.264f);
    float distance = 20.0f;
    float minDistance = 5.0f;
    float maxDistance = 60.0f;
    /// Fraction of the distance changed per wheel step.
    float zoomStep = 0.1f;
    /// Radians per second for the rotate actions.
    float rotateSpeed = 2.0f;
    /// How quickly the focus catches up with the target (per second); 0 snaps.
    float followSharpness = 10.0f;
};

/// A strategy-game camera: pans with "panLeft"/"panRight"/"panForward"/
/// "panBack" and at the screen edges, zooms with the wheel, turns with
/// "rotateLeft"/"rotateRight". On touch screens two fingers drag the ground, pinch, and turn.
/// It looks at `focus` on the ground.
struct RtsCamera {
    Vec3 focus;
    float yaw = 0.0f;
    float pitch = degreesToRadians(55.0f);
    float distance = 30.0f;
    float minDistance = 10.0f;
    float maxDistance = 80.0f;
    float zoomStep = 0.1f;
    /// Meters per second at the current zoom when distance is 30; scales with zoom.
    float panSpeed = 25.0f;
    float rotateSpeed = 2.0f;
    /// Pan when the mouse is within `edgeMargin` pixels of the window edge.
    bool edgeScroll = true;
    float edgeMargin = 8.0f;
    /// Where the focus may go on the ground (x, y = min X and min Z). Zero size: anywhere.
    Rect bounds;
};

/// What rigs need to know about the window this step.
struct CameraRigContext {
    /// Its size, in the pixels that Input's positions are measured in.
    Vec2 viewport{1280.0f, 720.0f};
    /// True when the mouse pointer is over the window (enables edge scrolling).
    bool pointerInside = false;
};

/// Registers FirstPersonCamera, OrbitCamera, and RtsCamera.
void registerCameraComponents(ComponentRegistry& registry);

/// Updates every rig and writes its entity's Transform3D (and, for
/// orthographic cameras, zooms by changing Camera3D::viewHeight).
void updateCameraRigs(World& world, const Input& input, const CameraRigContext& context, float dt);

} // namespace splitter
