#pragma once
// 3D physics on Jolt: rigid bodies, characters, ray casts, and triggers.
//
// Add a Collider to an entity with a Transform3D and it becomes solid. Add a
// RigidBody too to make it move (dynamic) or be moved by code (kinematic);
// without one it is static scenery. Add a CharacterController for a player
// or NPC that walks, climbs steps, and slides along walls.
//
// PhysicsWorld::step() runs once per fixed step: it creates bodies for new
// entities, removes bodies whose entities are gone, simulates, and writes the
// results back into each Transform3D. Jolt never appears in public headers.

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"
#include "splitter/physics/Contacts.hpp"
#include "splitter/render/Mesh.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class ComponentRegistry;
class FluidSolids;
class World;

/// The shape of a solid entity, centered on its Transform3D (plus `offset`)
/// and scaled by the transform's scale.
struct Collider {
    /// "box", "sphere", "capsule" (upright), "cylinder" (upright), "mesh", or
    /// "convex" (the smallest convex shape around a mesh: cheap, and fine for
    /// rocks, crates, and props).
    std::string shape = "box";
    /// Box size in meters (full width, height, depth).
    Vec3 size{1.0f, 1.0f, 1.0f};
    /// Sphere, capsule, and cylinder radius.
    float radius = 0.5f;
    /// Capsule and cylinder total height, including a capsule's rounded ends.
    float height = 2.0f;
    /// For "mesh" and "convex": a built-in shape or a .gltf/.glb file, or one node of
    /// it ("models/truck.glb#body"). Empty
    /// uses the entity's SplineMesh, which is the same shape however the body
    /// moves, or its MeshRenderer mesh. A static or kinematic "mesh" of a model
    /// uses the exact triangles. A dynamic one becomes one convex hull per model
    /// part, because simulated bodies need convex pieces: split a model into
    /// parts (meshes in the glTF) to make its collision fit concave shapes.
    std::string mesh;
    Vec3 offset;
    float friction = 0.5f;
    /// Bounciness, 0 to 1.
    float restitution = 0.0f;
    /// Triggers detect overlaps (see PhysicsWorld::contacts) but do not collide.
    bool trigger = false;
};

/// Makes a Collider move. Without one, a Collider is static.
struct RigidBody {
    /// "dynamic" (simulated), "kinematic" (moved by code, pushes others), or "static".
    std::string motion = "dynamic";
    /// Kilograms. 0 computes it from the shape with the density of water.
    float mass = 0.0f;
    /// Meters per second. Read it to see the current velocity; write it to set one.
    Vec3 velocity;
    /// How fast it spins: radians per second around each world axis. Read it or write it
    /// like `velocity` (a rolling ball, a flywheel, a thrown axe).
    Vec3 angularVelocity;
    float linearDamping = 0.05f;
    float angularDamping = 0.05f;
    float gravityScale = 1.0f;
    /// Keep the body upright (characters, vehicles that must not tip over).
    bool lockRotation = false;
};

/// A walking body for players and NPCs: an upright capsule that slides along
/// walls, climbs steps, stands on slopes, and rides moving platforms. Its
/// Transform3D position is at its feet.
///
/// Each step, set `move` (the wanted horizontal velocity) and, to jump, set
/// `jump`; the controller applies gravity and reports `onGround`. A Collider
/// on the same entity is ignored: the controller's capsule is its body.
struct CharacterController {
    float radius = 0.4f;
    float height = 1.8f;
    /// Steepest walkable slope. Degrees in data files.
    float maxSlope = degreesToRadians(50.0f);
    /// Tallest step it walks up without jumping.
    float stepHeight = 0.35f;
    /// Upward speed of a jump, in meters per second.
    float jumpSpeed = 5.0f;
    float gravityScale = 1.0f;
    /// Wanted horizontal velocity this step (meters per second; Y is ignored).
    Vec3 move;
    /// Set to jump this step. Ignored unless on the ground; cleared every step.
    bool jump = false;
    /// Current velocity (read only).
    Vec3 velocity;
    /// True while standing on something walkable (read only).
    bool onGround = false;
};

void registerPhysicsComponents(ComponentRegistry& registry);

struct RayHit {
    Entity entity;
    Vec3 point;
    Vec3 normal;
    float distance = 0.0f;
};

class PhysicsWorld {
public:
    /// Turns a "mesh" collider's name into triangles, one MeshData per model
    /// part, e.g. by loading the model. Empty if it cannot be loaded.
    using MeshSource = std::function<std::vector<MeshData>(std::string_view name)>;

    PhysicsWorld();
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    /// Defaults to built-in primitives only.
    void setMeshSource(MeshSource source) { m_meshSource = std::move(source); }
    void setGravity(Vec3 gravity);
    [[nodiscard]] Vec3 gravity() const;

    /// Syncs bodies with the world's components, simulates `dt` seconds, and
    /// writes positions and velocities back.
    void step(World& world, float dt);
    /// Puts bodies where the world's components are without simulating, so that
    /// raycasts find them in a paused world.
    void sync(World& world);
    /// Removes every body (call when the world is cleared, e.g. on scene load).
    void clear();

    /// Closest hit along a ray within `maxDistance`, skipping triggers and `ignore`.
    [[nodiscard]] std::optional<RayHit> raycast(Vec3 origin, Vec3 direction, float maxDistance,
                                                Entity ignore = kNullEntity) const;
    /// Entities whose colliders overlap a sphere.
    [[nodiscard]] std::vector<Entity> overlapSphere(Vec3 center, float radius) const;
    /// Pushes a dynamic body (newton-seconds: a change in velocity times mass).
    void addImpulse(Entity entity, Vec3 impulse, std::optional<Vec3> atPoint = std::nullopt);
    /// Contacts that began during the last step.
    [[nodiscard]] const std::vector<ContactEvent>& contacts() const;
    /// Number of bodies (including characters).
    [[nodiscard]] std::size_t bodyCount() const;

    /// This world as liquids see it: what they flow around, and float.
    [[nodiscard]] FluidSolids& fluidSolids();

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
    MeshSource m_meshSource;
};

} // namespace splitter
