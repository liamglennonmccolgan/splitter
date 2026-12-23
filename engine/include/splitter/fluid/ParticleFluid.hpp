#pragma once
// Liquid made of particles, in 2D or 3D: it pours, splashes, fills any
// container, and pushes and floats what it touches.
//
// The method is position-based fluids (Macklin and Muller, 2013). Each step
// moves the particles, then nudges them apart until the liquid is nowhere
// denser than it should be. It stays stable whatever happens to it, at the cost
// of being slightly springy when deep.

#include "splitter/core/Math3D.hpp"
#include "splitter/fluid/FluidSolids.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace splitter {

/// What a liquid is like. See the Fluid component for what the fields mean.
struct ParticleFluidSettings {
    float spacing = 0.1f;
    /// Kilograms per cubic meter (per square unit in 2D).
    float density = 1000.0f;
    float viscosity = 0.02f;
    float cohesion = 0.02f;
    float friction = 0.02f;
    /// Times to correct the density each step: more is stiffer, and slower.
    int iterations = 4;
    int substeps = 1;
};

class ParticleFluid {
public:
    explicit ParticleFluid(bool twoD = false);

    /// Changing `spacing` keeps the particles, which then spread out or pull together.
    void configure(const ParticleFluidSettings& settings);
    [[nodiscard]] const ParticleFluidSettings& settings() const { return m_settings; }
    [[nodiscard]] bool twoD() const { return m_twoD; }

    void add(Vec3 position, Vec3 velocity, float age = 0.0f);
    void clear();
    [[nodiscard]] std::size_t size() const { return m_position.size(); }
    /// Liquid one particle stands for: cubic meters, or square units in 2D.
    [[nodiscard]] float particleVolume() const;
    [[nodiscard]] float particleMass() const { return particleVolume() * m_settings.density; }

    /// Particles are sorted by place every step, so an index is only good until
    /// the next step() or removeIf().
    [[nodiscard]] std::span<const Vec3> positions() const { return m_position; }
    /// Where each was before the last step, to draw in between.
    [[nodiscard]] std::span<const Vec3> previousPositions() const { return m_previous; }
    [[nodiscard]] std::span<const Vec3> velocities() const { return m_velocity; }
    [[nodiscard]] std::span<const float> ages() const { return m_age; }
    /// How tightly each is packed: 1 is the liquid's own density.
    [[nodiscard]] std::span<const float> packing() const { return m_packing; }

    /// Changes velocities: `change` gets each position and returns what to add.
    void push(const std::function<Vec3(Vec3 position, Vec3 velocity)>& change);
    /// Removes particles for which `gone(index)` is true. Returns how many.
    std::size_t removeIf(const std::function<bool(std::size_t index)>& gone);

    /// Moves the liquid. `solids` may be null for a world with nothing in it.
    void step(float dt, Vec3 gravity, FluidSolids* solids);
    /// The bodies the last step touched.
    [[nodiscard]] std::span<const FluidBody> touched() const { return m_bodies; }

private:
    void substep(float dt, Vec3 gravity, FluidSolids* solids);
    void sortByCell();
    void findNeighbors();
    void solveDensity(float dt);
    void applyPressure(float dt);
    void findContacts(FluidSolids* solids);
    void solveContacts(float dt);
    void stayInSight(float dt);
    void freeSwirls(float dt, float gravity);
    void smoothVelocities();
    /// Moves a body as if pushed at a point, and remembers the push.
    static void pushBody(FluidBody& body, Vec3 point, Vec3 impulse);
    static float pushability(const FluidBody& body, Vec3 point, Vec3 normal);

    /// What the liquid that a flat wall stands in for does to a particle.
    struct Wall {
        float weight = 0.0f; ///< density it adds
        float slope = 0.0f;  ///< how fast that falls with distance
        float hold = 0.0f;   ///< its share of what holds the particle up
    };
    /// The part of a particle's pressure that is not the same in all directions.
    struct Strain {
        float xx = 0.0f;
        float yy = 0.0f;
        float zz = 0.0f;
        float xy = 0.0f;
        float xz = 0.0f;
        float yz = 0.0f;
    };
    void makeKernels();
    [[nodiscard]] float weight(float distance) const;
    [[nodiscard]] float slope(float distance) const;
    [[nodiscard]] Wall wallAt(float gap) const;
    [[nodiscard]] float gapOf(const FluidContact& contact, float dt) const;

    ParticleFluidSettings m_settings;
    bool m_twoD;

    /// Range of a particle, and the scale of the kernels so that liquid at rest
    /// has a density of 1.
    float m_range = 0.2f;
    float m_weightScale = 1.0f;
    float m_slopeScale = 1.0f;
    float m_relaxation = 0.0f;
    /// How strongly liquid at rest around a particle would push it back per
    /// distance that it is out of place.
    float m_across = 1.0f;
    static constexpr std::size_t kWallSamples = 64;
    std::array<Wall, kWallSamples + 1> m_wall{};

    std::vector<Vec3> m_position;
    std::vector<Vec3> m_previous;
    std::vector<Vec3> m_velocity;
    std::vector<float> m_age;
    std::vector<float> m_packing;
    std::vector<float> m_pressure;
    std::vector<Vec3> m_stepStart;

    // Scratch for a step.
    std::vector<Vec3> m_moved; ///< where particles are going
    std::vector<Vec3> m_shift;
    std::vector<float> m_change;
    std::vector<Strain> m_strain;
    std::vector<std::uint32_t> m_cellStart;
    std::vector<std::uint64_t> m_cell;
    std::vector<std::uint32_t> m_order;
    std::vector<Vec3> m_sorted;
    std::vector<float> m_sortedValues;
    std::vector<std::uint32_t> m_neighbors;
    std::vector<std::uint32_t> m_neighborCount;
    std::vector<FluidContact> m_foundContacts;
    std::vector<FluidContact> m_contacts;
    std::vector<std::uint32_t> m_contactStart;
    std::vector<FluidBody> m_bodies;
    std::vector<FluidBody> m_stepBodies;
};

} // namespace splitter
