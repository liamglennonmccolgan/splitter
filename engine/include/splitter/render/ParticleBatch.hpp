#pragma once
// Particles as ParticleSystem hands them to a renderer: where each one is, or,
// when the GPU simulates them, what happened since the last frame.

#include "splitter/core/Math3D.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace splitter {

struct ParticleEffect;

/// Names one emitter's particles on the GPU. The renderer makes buffers for it
/// when it first sees it and frees them once nobody holds it anymore.
class ParticleStorage {
public:
    ParticleStorage(std::uint32_t capacity, std::uint32_t seed);

    [[nodiscard]] std::uint64_t id() const { return m_id; }
    /// Most particles alive at once.
    [[nodiscard]] std::uint32_t capacity() const { return m_capacity; }
    [[nodiscard]] std::uint32_t seed() const { return m_seed; }

private:
    std::uint64_t m_id;
    std::uint32_t m_capacity;
    std::uint32_t m_seed;
};

/// Particles born, then time passing.
struct ParticleStep {
    /// Counts up from 1, so a frame drawn twice moves its particles once.
    std::uint64_t index = 0;
    /// Seconds; 0 only adds particles.
    float dt = 0.0f;
    std::uint32_t spawn = 0;
    /// Particles born before these, for their random numbers.
    std::uint32_t firstSerial = 0;
    /// No more than this many particles are alive after the birth.
    std::uint32_t bound = 0;
    /// Where the emitter was, and the velocity its particles inherit.
    Mat4 transform;
    Vec3 velocity;
};

/// One emitter's particles in a frame.
struct ParticleSimulation {
    std::shared_ptr<const ParticleStorage> storage;
    std::shared_ptr<const ParticleEffect> effect;
    /// Where the emitter is now, for effects in local space.
    Mat4 transform;
    bool twoD = false;
    /// About how many are alive, and the most there can be.
    std::uint32_t expected = 0;
    std::uint32_t bound = 0;
    /// Particles born so far.
    std::uint32_t nextSerial = 0;
    std::vector<ParticleStep> steps;
};

/// One particle as drawn: position, size, color, rotation, the axis it is
/// stretched along (zero to face the camera), and its flipbook frame.
struct ParticleInstance {
    Vec3 position;
    float size = 0.0f;
    Color color;
    /// Along this world-space vector the quad is `|stretch|` long (and `size`
    /// wide); zero draws a camera-facing square.
    Vec3 stretch;
    float rotation = 0.0f; ///< radians, about the view axis
    /// Texture rectangle in 0..1 (x, y, width, height), origin top-left.
    Vec4 frame{0.0f, 0.0f, 1.0f, 1.0f};
};

/// Particles sharing a texture and blending, drawn after transparent
/// surfaces without writing depth. Alpha-blended ones arrive sorted far to near.
struct ParticleBatch3D {
    std::uint32_t texture = 0;
    bool additive = false;
    /// Multiplies the color (above 1 blooms).
    float emissive = 1.0f;
    /// How far in front of solid things particles fade out, in particle sizes. 0
    /// cuts them off where they meet. The software backend always does.
    float softness = 0.5f;
    /// How much the scene's lights matter: 0 shows the colors as they are, 1 lights
    /// them like a surface.
    float lighting = 0.0f;
    std::vector<ParticleInstance> particles;
    /// Set instead of `particles` when the GPU simulates them; needs
    /// Renderer3D::simulatesParticles(). The GPU sorts these itself.
    std::optional<ParticleSimulation> simulation;
};

} // namespace splitter
