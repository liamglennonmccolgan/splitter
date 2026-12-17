#pragma once
// 2D physics on Box2D: rigid bodies, tilemap collision, ray casts, and triggers.
//
// The 2D twin of physics/Physics.hpp, with the same rules: add a Collider2D to
// an entity with a Transform2D and it becomes solid; add a RigidBody2D to make
// it move (dynamic) or be moved by code (kinematic). PhysicsWorld2D::step()
// runs once per fixed step, syncs bodies with the components, simulates, and
// writes the results back. Box2D never appears in public headers.
//
// Units are whatever the game uses (Box2D is tuned for meters, so objects
// from about 0.1 to 10 units across behave best). Y is up.

#include "splitter/core/Math.hpp"
#include "splitter/ecs/Entity.hpp"
#include "splitter/physics/Contacts.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace splitter {

class ComponentRegistry;
class World;

/// The 2D shape of a solid entity, centered on its Transform2D (plus `offset`)
/// and scaled by the transform's scale.
struct Collider2D {
    /// "box", "circle", "capsule" (upright), or "tilemap" (every solid tile of
    /// the entity's Tilemap, see Tilemap::solid).
    std::string shape = "box";
    /// Box width and height.
    Vec2 size{1.0f, 1.0f};
    /// Circle and capsule radius.
    float radius = 0.5f;
    /// Capsule total height, including its rounded ends.
    float height = 2.0f;
    Vec2 offset;
    float friction = 0.6f;
    /// Bounciness, 0 to 1.
    float restitution = 0.0f;
    /// Kilograms per square unit, for bodies without a set mass.
    float density = 1.0f;
    /// Triggers detect overlaps (see PhysicsWorld2D::contacts) but do not collide.
    bool trigger = false;
};

/// Makes a Collider2D move. Without one, a Collider2D is static.
struct RigidBody2D {
    /// "dynamic" (simulated), "kinematic" (moved by code, pushes others), or "static".
    std::string motion = "dynamic";
    /// Kilograms. 0 computes it from the shape's area and density.
    float mass = 0.0f;
    /// Units per second. Read it to see the current velocity; write it to set one.
    Vec2 velocity;
    float linearDamping = 0.0f;
    float angularDamping = 0.05f;
    float gravityScale = 1.0f;
    /// Never rotate (characters, most platformer bodies).
    bool lockRotation = false;
    /// Extra collision checks for small, fast bodies so they never pass through others.
    bool bullet = false;
};

void registerPhysics2DComponents(ComponentRegistry& registry);

struct RayHit2D {
    Entity entity;
    Vec2 point;
    Vec2 normal;
    float distance = 0.0f;
};

class PhysicsWorld2D {
public:
    PhysicsWorld2D();
    ~PhysicsWorld2D();
    PhysicsWorld2D(const PhysicsWorld2D&) = delete;
    PhysicsWorld2D& operator=(const PhysicsWorld2D&) = delete;

    /// Default (0, -9.81).
    void setGravity(Vec2 gravity);
    [[nodiscard]] Vec2 gravity() const;

    /// Syncs bodies with the world's components, simulates `dt` seconds, and
    /// writes positions and velocities back.
    void step(World& world, float dt);
    /// Removes every body (call when the world is cleared, e.g. on scene load).
    void clear();

    /// Closest hit along a ray within `maxDistance`, skipping triggers and `ignore`.
    [[nodiscard]] std::optional<RayHit2D> raycast(Vec2 origin, Vec2 direction, float maxDistance,
                                                  Entity ignore = kNullEntity) const;
    /// Entities whose colliders overlap a circle.
    [[nodiscard]] std::vector<Entity> overlapCircle(Vec2 center, float radius) const;
    /// Pushes a dynamic body (a change in velocity times mass).
    void addImpulse(Entity entity, Vec2 impulse, std::optional<Vec2> atPoint = std::nullopt);
    /// Contacts that began during the last step.
    [[nodiscard]] const std::vector<ContactEvent>& contacts() const;
    [[nodiscard]] std::size_t bodyCount() const;

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace splitter
