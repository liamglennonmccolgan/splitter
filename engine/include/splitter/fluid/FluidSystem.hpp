#pragma once
// Runs the liquids of a world: Fluid, Water, FluidSource, and FluidDrain.

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"
#include "splitter/fluid/Fluid.hpp"
#include "splitter/fluid/FluidSolids.hpp"
#include "splitter/fluid/ParticleFluid.hpp"
#include "splitter/fluid/WaterGrid.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace splitter {

class World;

/// A Water's grid and where it is.
struct WaterBody {
    WaterGrid grid;
    /// The corner of the grid that x = z = 0 is at, at the height of the surface.
    Vec3 corner;
    /// Directions of the grid's X and Z, both level.
    Vec3 axisX = kRight;
    Vec3 axisZ{0.0f, 0.0f, 1.0f};
    bool twoD = false;
    /// The swell (see Water), and how far along it is.
    float waveHeight = 0.0f;
    float waveLength = 1.0f;
    float waveAngle = 0.0f;
    double time = 0.0;

    /// Grid coordinates (x, z) of a point.
    [[nodiscard]] Vec2 toGrid(Vec3 point) const {
        const Vec3 d = point - corner;
        return {dot(d, axisX), dot(d, axisZ)};
    }
    /// The point at grid coordinates and a height.
    [[nodiscard]] Vec3 toWorld(float x, float z, float height) const {
        Vec3 p = corner + axisX * x + axisZ * z;
        p.y = height;
        return p;
    }
    /// How far the swell lifts the surface there. `ahead` is in seconds.
    [[nodiscard]] float swell(float x, float z, float depth, float ahead = 0.0f) const;
};

/// Liquid at a point.
struct FluidAt {
    Entity fluid;
    /// How far the point is below the surface.
    float depth = 0.0f;
    /// Height of the surface above it.
    float surface = 0.0f;
    Vec3 velocity;
};

/// Where a ray meets liquid.
struct FluidHit {
    Entity fluid;
    Vec3 point;
    float distance = 0.0f;
};

/// The shape a liquid has taken, and how it moves.
struct FluidShape {
    /// Cubic meters (or square units in 2D), as FluidSystem::volume says.
    double volume = 0.0;
    /// Around all of it. Empty if there is none.
    Aabb bounds;
    /// The middle of it.
    Vec3 center;
    /// Heights of a Water's surface: how far apart they are is how far it is from
    /// lying still. For a Fluid, its lowest and highest particle.
    float lowest = 0.0f;
    float highest = 0.0f;
    /// Meters per second. A Water's swell does not count.
    float averageSpeed = 0.0f;
    float topSpeed = 0.0f;
    /// Of a Fluid. 0 for a Water.
    std::size_t particles = 0;
};

/// Something went into a liquid, or came out.
struct FluidEvent {
    Entity body;
    Entity fluid;
    bool entered = true;
    /// How fast it moved through the liquid.
    float speed = 0.0f;
    Vec3 point;
};

/// The solids that liquids meet, and the gravity on them. Without solids there
/// is no such world, and liquids in it do not move.
struct FluidWorlds {
    FluidSolids* solids3D = nullptr;
    Vec3 gravity3D{0.0f, -9.81f, 0.0f};
    FluidSolids* solids2D = nullptr;
    Vec2 gravity2D{0.0f, -9.81f};
};

class FluidSystem {
public:
    FluidSystem();
    ~FluidSystem();
    FluidSystem(const FluidSystem&) = delete;
    FluidSystem& operator=(const FluidSystem&) = delete;

    /// Makes the liquid of new components, and drops that of removed ones. Liquid
    /// that has not moved yet follows changes to its components, so an editor can
    /// show it by calling this alone.
    void sync(World& world);
    /// Moves everything. Call after physics.
    void step(World& world, const FluidWorlds& worlds, float dt);
    /// What went in and out of liquids during the last step.
    [[nodiscard]] const std::vector<FluidEvent>& events() const { return m_events; }
    /// Forgets everything, for a new scene.
    void reset();

    // --- Questions ---

    /// The liquid at a point, in the 2D or the 3D world.
    [[nodiscard]] std::optional<FluidAt> at(Vec3 point, bool twoD) const;
    /// How much liquid an entity has. With a box, how much of it is inside. A
    /// null entity asks about all liquids.
    [[nodiscard]] double volume(Entity fluid, const Aabb* box = nullptr) const;

    /// The first liquid along a ray. `direction` is unit length.
    [[nodiscard]] std::optional<FluidHit> raycast(Vec3 origin, Vec3 direction, float distance,
                                                  bool twoD) const;
    /// The shape of one liquid, or nothing if the entity has none.
    [[nodiscard]] std::optional<FluidShape> shape(Entity fluid) const;

    // --- Changes ---

    /// Adds liquid in a ball around a point (in Water: spread around it). Returns
    /// how much, which can be less: free liquid comes in whole particles.
    float add(World& world, Entity fluid, Vec3 point, float volume, Vec3 velocity = {});
    /// Removes liquid within a distance of a point, and returns how much.
    float remove(Entity fluid, Vec3 point, float radius);
    /// Speeds up all liquid around a point: a splash, an explosion, a paddle.
    void push(Vec3 point, float radius, Vec3 velocity, bool twoD);
    /// Speeds up liquid around a point away from it.
    void burst(Vec3 point, float radius, float speed, bool twoD);
    /// Empties a liquid.
    void clear(Entity fluid);

    // --- For drawing and tests. Null if the entity has none. ---

    [[nodiscard]] const ParticleFluid* particles(Entity entity) const;
    [[nodiscard]] const WaterBody* water(Entity entity) const;

    // --- Saved games ---

    /// A liquid's state as text, or "" if the entity has none.
    [[nodiscard]] std::string save(Entity entity) const;
    /// False if it does not fit the entity's liquid (any more).
    bool restore(World& world, Entity entity, std::string_view state);

private:
    struct Pool;
    struct Body;
    struct Touch;

    void stepSources(World& world, bool twoD, float dt);
    void stepDrains(World& world, bool twoD, float dt);
    void joinWater(World& world);
    void floatBodies(World& world, Entity entity, Body& body, FluidSolids& solids, float gravity,
                     float dt);
    void findGround(Body& body, FluidSolids& solids, float rise, bool all);
    void touch(Entity body, Entity fluid, float speed, Vec3 point);
    void endTouches(World& world, float dt);

    /// In order of creation, so that every run is the same.
    std::map<std::uint64_t, std::unique_ptr<Pool>> m_pools;
    std::map<std::uint64_t, std::unique_ptr<Body>> m_waters;
    std::map<std::pair<std::uint64_t, std::uint64_t>, Touch> m_touches;
    std::vector<FluidEvent> m_events;
    /// Progress of each FluidSource, and volume each FluidDrain may still take.
    std::map<std::uint64_t, float> m_sources;
    std::map<std::uint64_t, float> m_drains;
};

} // namespace splitter
