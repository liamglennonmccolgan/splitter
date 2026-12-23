#pragma once
// Private: what a FluidSystem keeps for each liquid.

#include "splitter/fluid/FluidSystem.hpp"

namespace splitter {

/// An entity's transform, in either world.
struct FluidPlace {
    Vec3 position;
    Quat rotation;
    Vec3 scale{1.0f, 1.0f, 1.0f};
    bool twoD = false;

    friend bool operator==(const FluidPlace&, const FluidPlace&) = default;
};

/// The particles of one Fluid.
struct FluidSystem::Pool {
    explicit Pool(bool twoD) : particles(twoD) {}

    /// What the block it starts as depends on.
    struct Key {
        FluidPlace place;
        Vec3 size;
        float spacing = 0.0f;
        int maxParticles = 0;
        friend bool operator==(const Key&, const Key&) = default;
    };

    void trim(const Fluid& fluid, Vec3 center);

    ParticleFluid particles;
    Key key;
    /// It has moved, so changes to where it started no longer matter.
    bool started = false;
    bool seen = true;
};

/// The grid of one Water.
struct FluidSystem::Body {
    struct Key {
        FluidPlace place;
        Vec2 size;
        float depth = 0.0f;
        float cellSize = 0.0f;
        float filled = 0.0f;
        friend bool operator==(const Key&, const Key&) = default;
    };

    /// Follows the entity while running. With `level`, its height is a tide's.
    void move(const FluidPlace& place, bool level);

    WaterBody water;
    Key key;
    /// The cell to look for ground under next, and how many are left to look at.
    std::size_t nextGround = 0;
    std::size_t groundLeft = 0;
    /// The solids that the ground was found on (see FluidSolids::groundState), and the
    /// height it was looked for from.
    std::optional<std::uint64_t> groundState;
    float groundTop = 0.0f;
    /// It knows its ground, and has moved.
    bool started = false;
    /// It is as its component says, rather than as a saved game left it.
    bool fresh = true;
    bool seen = true;
};

/// Something in a liquid.
struct FluidSystem::Touch {
    float age = 0.0f; ///< seconds since it was last seen there
    float speed = 0.0f;
    Vec3 point;
};

} // namespace splitter
