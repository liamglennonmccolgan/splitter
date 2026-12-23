#pragma once
// What the fluid simulations ask of the solid world. PhysicsWorld and
// PhysicsWorld2D answer it; tests can answer it with a few lines of their own.
// In 2D games everything is on the XY plane, with z = 0 and turns around Z.

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace splitter {

/// A rigid body as a liquid sees it for one step. Things that liquid cannot
/// move have an `inverseMass` of 0.
struct FluidBody {
    std::uint64_t id = 0;
    Entity entity;
    /// Center of mass.
    Vec3 center;
    Vec3 velocity;
    Vec3 angularVelocity;
    float inverseMass = 0.0f;
    /// Columns of the inverse inertia tensor, in world space.
    std::array<Vec3, 3> inverseInertia{};
    /// How strongly gravity pulls it, as a multiple of the world's.
    float gravityScale = 1.0f;
    bool sleeping = false;

    /// Filled in by the liquid: what it did to the body, for applyImpulses().
    Vec3 impulse;
    Vec3 angularImpulse;
    /// How many of its particles were touching.
    std::uint32_t touching = 0;

    [[nodiscard]] Vec3 velocityAt(Vec3 point) const {
        return velocity + cross(angularVelocity, point - center);
    }
    [[nodiscard]] Vec3 turn(Vec3 torque) const {
        return inverseInertia[0] * torque.x + inverseInertia[1] * torque.y +
               inverseInertia[2] * torque.z;
    }
};

/// A solid surface near one particle.
struct FluidContact {
    std::uint32_t particle = 0;
    /// Index into the bodies found by the same search.
    std::uint32_t body = 0;
    /// The surface, facing out of the solid.
    Plane surface;
};

/// Which particles to find solids for.
struct FluidProbe {
    /// Where the particles are, and where they are going this step.
    std::span<const Vec3> from;
    std::span<const Vec3> to;
    /// Surfaces farther than this from `to` do not matter.
    float reach = 0.1f;
};

/// Something floating or moving in a body of water, found by bodiesIn().
struct FloatingBody {
    std::uint64_t id = 0;
    Entity entity;
    Aabb bounds;
    Vec3 center;
    Vec3 velocity;
    /// False for things the water cannot push, such as characters.
    bool dynamic = true;
};

/// How water acts on a body that floats in it.
struct Buoyancy {
    /// The water's surface at the body.
    Plane surface;
    Vec3 flow;
    /// Kilograms per cubic meter (or per square unit in 2D).
    float density = 1000.0f;
    float drag = 0.5f;
    float angularDrag = 0.5f;
    /// How soon bobbing up and down dies, per second: a body that does makes waves,
    /// which take its energy away.
    float bobbing = 0.0f;
};

class FluidSolids {
public:
    FluidSolids() = default;
    virtual ~FluidSolids() = default;
    FluidSolids(const FluidSolids&) = delete;
    FluidSolids& operator=(const FluidSolids&) = delete;

    /// Finds the solid surfaces around particles, adding to `contacts` (in any
    /// order) and `bodies`.
    virtual void findContacts(const FluidProbe& probe, std::vector<FluidContact>& contacts,
                              std::vector<FluidBody>& bodies) = 0;
    /// Pushes bodies by their `impulse` and `angularImpulse`.
    virtual void applyImpulses(std::span<const FluidBody> bodies, float dt) = 0;

    /// Dynamic bodies and characters that overlap a box.
    virtual std::vector<FloatingBody> bodiesIn(const Aabb& box) = 0;
    /// Pushes a body as water with a flat surface would, and returns how much
    /// of its volume is under it (its area, in 2D).
    virtual float applyBuoyancy(std::uint64_t id, const Buoyancy& water, float dt) = 0;
    /// Height of the first thing below a point that does not move on its own
    /// (static and kinematic bodies), or nothing within `distance`.
    virtual std::optional<float> groundBelow(Vec3 point, float distance) = 0;
    /// A number that changes whenever what groundBelow() finds in a box may have, so
    /// that nobody has to keep looking. Nothing if that is not known.
    virtual std::optional<std::uint64_t> groundState(const Aabb& /*box*/) { return std::nullopt; }
    /// Called when every liquid has had its turn this step.
    virtual void endStep() {}
};

} // namespace splitter
