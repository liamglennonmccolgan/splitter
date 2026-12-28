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
class FluidSolids;
class World;

/// The 2D shape of a solid entity, centered on its Transform2D (plus `offset`)
/// and scaled by the transform's scale.
struct Collider2D {
    /// "box", "circle", "capsule" (upright), "tilemap" (every solid tile of
    /// the entity's Tilemap, see Tilemap::solid), or "spline" (the entity's
    /// SplineShape2D; without one, the inside of its closed Spline, or a line
    /// `radius` thick on each side of an open one).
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
    /// How fast it spins, in radians per second (counter-clockwise is positive). Read it or
    /// write it like `velocity`.
    float angularVelocity = 0.0f;
    float linearDamping = 0.0f;
    float angularDamping = 0.05f;
    float gravityScale = 1.0f;
    /// Never rotate (characters, most platformer bodies).
    bool lockRotation = false;
    /// Extra collision checks for small, fast bodies so they never pass through others.
    bool bullet = false;
};

/// A walking body for 2D players and NPCs: an upright capsule centered on the
/// entity's Transform2D that slides along walls, climbs small steps, stands on
/// slopes up to `maxSlope`, rides moving platforms, and pushes dynamic bodies.
/// It uses Box2D's geometric mover (not a simulated body), so it never bounces
/// or tips over. A Collider2D on the same entity is ignored.
///
/// Each step, set `velocity.x` to walk and `jump` to jump (or set `velocity`
/// yourself, e.g. from a kit); the controller adds gravity, stops at surfaces,
/// and reports what it touches. Characters pass through each other.
struct CharacterController2D {
    float radius = 0.35f;
    /// Total height, including the rounded ends.
    float height = 0.9f;
    /// Steepest walkable slope. Degrees in data files.
    float maxSlope = degreesToRadians(50.0f);
    /// Tallest step it walks up without jumping; also how far it sticks to
    /// the ground when walking down slopes and stairs.
    float stepHeight = 0.2f;
    /// Upward speed of a jump, in units per second.
    float jumpSpeed = 8.0f;
    /// 0 when another system (such as the platformer kit) applies gravity itself.
    float gravityScale = 1.0f;
    /// How hard it shoves dynamic bodies, 0 (not at all) to 1 (as if it had infinite mass).
    float pushStrength = 1.0f;
    /// Current velocity. Read it, or write it to move.
    Vec2 velocity;
    /// Set to jump this step. Ignored unless on the ground; cleared every step.
    bool jump = false;
    /// True while standing on something walkable (read only).
    bool onGround = false;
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
    /// Puts bodies where the world's components are without simulating, so that
    /// raycasts find them in a paused world.
    void sync(World& world);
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
    /// Number of bodies (including characters).
    [[nodiscard]] std::size_t bodyCount() const;

    /// This world as liquids see it: what they flow around, and float.
    [[nodiscard]] FluidSolids& fluidSolids();

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace splitter
