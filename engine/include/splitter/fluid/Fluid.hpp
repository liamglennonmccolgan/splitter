#pragma once
// Liquids, in 2D and 3D games. There are two kinds:
//
//   Fluid  free liquid, made of particles. It pours, splashes, fills whatever
//          holds it, and piles up if it is thick. For buckets, leaks, tanks,
//          lava, slime: up to some thousands of particles.
//   Water  a body of water with one surface. It has waves and currents, runs
//          downhill, floods and drains. For pools, lakes, rivers, and seas.
//
// Both flow around colliders and push, carry, and float rigid bodies. What a
// liquid looks like is up to a LiquidSurface on the same entity.
//
// Entities with a Transform2D work in the 2D world, others in the 3D one.
// Volumes are cubic meters, or square units in 2D.

#include "splitter/core/Math3D.hpp"

#include <string>

namespace splitter {

class ComponentRegistry;

/// Free liquid. It starts as a block of `size` around the entity, and more can
/// be added by a FluidSource or a script.
struct Fluid {
    /// How far apart its particles are: the finest detail it shows. Halving it
    /// takes eight times as many for the same volume (four in 2D).
    float spacing = 0.1f;
    /// The block it starts as. 0 on any side starts it empty.
    Vec3 size;
    /// How heavy it is, compared to water: things of less density float in it.
    /// Water is 1000 kg per cubic meter in 3D, and 1 per square unit (like a
    /// Collider2D) in 2D.
    float density = 1.0f;
    /// How thick it is: 0.02 water, 0.5 oil, 2 honey, 6 lava.
    float viscosity = 0.02f;
    /// How strongly it holds together in drops and strands, 0 to 1.
    float cohesion = 0.02f;
    /// How it clings to what it touches: 0 slides off, 1 sticks.
    float friction = 0.02f;
    float gravityScale = 1.0f;
    /// The oldest particles go when there would be more.
    int maxParticles = 4000;
    /// Seconds until a particle disappears. 0 is never.
    float lifetime = 0.0f;
    /// Particles farther than this from the entity are lost.
    float range = 100.0f;
    /// Whether it becomes part of a Water it falls into.
    bool joinsWater = true;
    /// Rounds of correction per step. More makes deep liquid less springy.
    int iterations = 4;
};

/// A body of water. The entity is at the middle of its surface.
struct Water {
    /// Along X and Z. In 2D only X counts.
    Vec2 size{10.0f, 10.0f};
    /// How far down it reaches. The ground is wherever terrain and colliders
    /// that do not move freely are, or this deep where there are none.
    float depth = 2.0f;
    /// How high above its surface the water may climb: it cannot flood ground
    /// higher than this. Bridges must be higher.
    float rise = 1.0f;
    float cellSize = 0.25f;
    /// How full it starts: 1 up to the entity, 0 empty.
    float filled = 1.0f;
    /// "walls" keep the water in, "open" lets it run off, and "level" has more
    /// water beyond the sides that keeps it at the entity's height, for a piece
    /// of a sea or a tide.
    std::string edges = "walls";
    /// Compared to water, as for Fluid.
    float density = 1.0f;
    /// How soon waves and currents die down.
    float damping = 0.1f;
    /// How strongly it slows down things that move through it.
    float drag = 0.5f;
    /// Swell: waves that never stop, on top of those that things make.
    float waveHeight = 0.0f;
    float waveLength = 4.0f;
    /// Where they go, in degrees from the entity's X axis toward its Z axis.
    float waveAngle = 0.0f;
};

/// A place that liquid flows out of: a tap, a spring, a fountain, a hose.
struct FluidSource {
    /// Name of the Fluid or Water it adds to. Empty is this entity's own, or its parent's.
    std::string fluid;
    float radius = 0.1f;
    /// Which way and how fast, turned with the entity. The flow is the speed
    /// times the opening.
    Vec3 velocity{0.0f, -2.0f, 0.0f};
    bool enabled = true;
};

/// A box that liquid disappears in.
struct FluidDrain {
    /// Name of the Fluid or Water it takes from. Empty is every one.
    std::string fluid;
    Vec3 size{1.0f, 1.0f, 1.0f};
    /// The most it takes, in volume per second. 0 is all that reaches it.
    float rate = 0.0f;
    bool enabled = true;
};

/// What a Fluid or Water looks like.
struct LiquidSurface {
    /// The color deep liquid has.
    Color color{0.05f, 0.24f, 0.3f, 1.0f};
    /// How many meters one can see into it. 0 is not at all.
    float clarity = 2.0f;
    float roughness = 0.06f;
    /// How much it bends what is behind it.
    float refraction = 1.0f;
    /// White water where it is shallow or fast.
    float foam = 0.5f;
    /// Size of the small ripples that move with the current. 0 is smooth.
    float ripples = 0.5f;
    /// Light it gives off (above 1 glows): lava, or slime in the dark.
    Color emissive{0.0f, 0.0f, 0.0f, 1.0f};
    float emissiveStrength = 1.0f;
    /// Fluid only: cells to a particle's width. More is smoother, and slower.
    float detail = 1.25f;
    /// 2D only: draw order, like Sprite::layer.
    int layer = 0;
    bool visible = true;
};

void registerFluidComponents(ComponentRegistry& registry);

} // namespace splitter
