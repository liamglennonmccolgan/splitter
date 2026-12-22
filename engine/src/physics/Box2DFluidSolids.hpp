#pragma once
// How liquids see the 2D physics world (see fluid/FluidSolids.hpp).

#include "physics/FluidProbes.hpp"
#include "splitter/fluid/FluidSolids.hpp"

#include <box2d/box2d.h>

#include <functional>

namespace splitter {

class Box2DFluidSolids final : public FluidSolids {
public:
    struct Hooks {
        b2WorldId world{};
        /// Shapes that liquid touches: solid ones and characters.
        b2QueryFilter filter{};
        std::function<Entity(b2ShapeId shape)> entityOf;
        /// Velocity of a character, or nothing for bodies that are not characters.
        std::function<std::optional<Vec2>(Entity entity)> characterVelocity;
        /// Whether a side of a shape facing `normal` is part of its body's
        /// surface, rather than a seam between two pieces.
        std::function<bool(b2ShapeId shape, b2Vec2 normal)> onSurface;
    };

    explicit Box2DFluidSolids(Hooks hooks) : m_hooks(std::move(hooks)) {}

    void findContacts(const FluidProbe& probe, std::vector<FluidContact>& contacts,
                      std::vector<FluidBody>& bodies) override;
    void applyImpulses(std::span<const FluidBody> bodies, float dt) override;
    std::vector<FloatingBody> bodiesIn(const Aabb& box) override;
    float applyBuoyancy(std::uint64_t id, const Buoyancy& water, float dt) override;
    std::optional<float> groundBelow(Vec3 point, float distance) override;
    void endStep() override;

private:
    /// Shapes near a box, in the order they were made.
    [[nodiscard]] std::vector<b2ShapeId> shapesIn(const Aabb& box) const;
    [[nodiscard]] FluidBody describe(b2ShapeId shape) const;

    Hooks m_hooks;
    detail::SleepWatch m_sleep;
};

} // namespace splitter
