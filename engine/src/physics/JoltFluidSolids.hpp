#pragma once
// How liquids see the 3D physics world (see fluid/FluidSolids.hpp).
// Include Jolt/Jolt.h first.

#include "physics/FluidProbes.hpp"
#include "splitter/fluid/FluidSolids.hpp"

#include <Jolt/Physics/PhysicsSystem.h>

#include <functional>

namespace splitter {

class JoltFluidSolids final : public FluidSolids {
public:
    struct Hooks {
        /// Velocity of a character, given the entity its body belongs to, or
        /// nothing for bodies that are not characters.
        std::function<std::optional<Vec3>(Entity entity)> characterVelocity;
        /// Nearest terrain straight below a point.
        std::function<std::optional<float>(Vec3 point, float distance)> terrainBelow;
    };

    JoltFluidSolids(JPH::PhysicsSystem& system, Hooks hooks)
        : m_system(system), m_hooks(std::move(hooks)) {}

    void findContacts(const FluidProbe& probe, std::vector<FluidContact>& contacts,
                      std::vector<FluidBody>& bodies) override;
    void applyImpulses(std::span<const FluidBody> bodies, float dt) override;
    std::vector<FloatingBody> bodiesIn(const Aabb& box) override;
    float applyBuoyancy(std::uint64_t id, const Buoyancy& water, float dt) override;
    std::optional<float> groundBelow(Vec3 point, float distance) override;
    std::optional<std::uint64_t> groundState(const Aabb& box) override;
    void endStep() override;

private:
    /// Whether water can lie on a body.
    [[nodiscard]] bool isGround(const JPH::Body& body) const;
    [[nodiscard]] FluidBody describe(const JPH::Body& body) const;

    JPH::PhysicsSystem& m_system;
    Hooks m_hooks;
    detail::SleepWatch m_sleep;
};

} // namespace splitter
