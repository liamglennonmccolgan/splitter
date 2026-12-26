#pragma once
// Private: particles simulated by compute shaders, for the 2D and 3D renderers.
//
// Each emitter has two state buffers. A step copies the particles still alive
// from one to the other, so live ones are always packed at the front, and new
// ones are added behind them. Every frame the live ones are sorted (if they
// blend) and turned into the same instances the CPU simulation uploads.

#include "splitter/render/ParticleBatch.hpp"
#include "splitter/render/Renderer3D.hpp"

#include <SDL3/SDL_gpu.h>

#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace splitter::detail {

/// A camera's depth buffer, for particles to collide with.
struct ParticleDepth {
    SDL_GPUTexture* texture = nullptr;
    Mat4 viewProjection;
    Vec3 eye;
    Vec3 forward;
};

/// The draw pipelines for ParticleInstance quads.
struct ParticlePipelines {
    SDL_GPUGraphicsPipeline* alpha = nullptr;
    SDL_GPUGraphicsPipeline* additive = nullptr;

    /// From particle.vert and a fragment shader. `depth` INVALID draws without a
    /// depth buffer. False (and a log) on failure.
    bool create(SDL_GPUDevice* device, SDL_GPUShader* vertex, SDL_GPUShader* fragment,
                SDL_GPUTextureFormat color, SDL_GPUTextureFormat depth,
                SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1);
    void release(SDL_GPUDevice* device);
};

/// Vertex uniforms of particle.vert (std140).
struct ParticleFrameUniforms {
    Mat4 viewProjection;
    Vec4 cameraRight;
    Vec4 cameraUp;
    Vec4 cameraPosition;
    Mat4 lightViewProjection;
};

/// How to order an emitter's particles for drawing.
enum class ParticleOrder {
    Any,      ///< additive ones
    Distance, ///< farthest first
    Age,      ///< oldest first
};

class GpuParticles {
public:
    /// nullptr (and a log) if the device cannot run the shaders.
    static std::unique_ptr<GpuParticles> create(SDL_GPUDevice* device);
    ~GpuParticles();
    GpuParticles(const GpuParticles&) = delete;
    GpuParticles& operator=(const GpuParticles&) = delete;

    /// Call once per frame: frees the buffers of emitters that are gone.
    void collect();
    /// Runs the steps a batch brings and prepares its instances for drawing.
    /// Call outside any pass. `eye` is for ordering by distance.
    void simulate(SDL_GPUCommandBuffer* cmd, const ParticleSimulation& batch, ParticleOrder order,
                  Vec3 eye, const ParticleDepth* depth);
    /// Draws what simulate() prepared, with a particle pipeline bound.
    void draw(SDL_GPURenderPass* pass, const ParticleSimulation& batch) const;
    /// Copies the last prepared instances back. Slow: for tests and tools.
    [[nodiscard]] std::vector<ParticleInstance> read(const ParticleStorage& storage) const;

private:
    struct Buffers {
        std::uint32_t capacity = 0;
        SDL_GPUBuffer* state[2] = {};
        SDL_GPUBuffer* count[2] = {};
        SDL_GPUBuffer* instances = nullptr;
        SDL_GPUBuffer* drawCall = nullptr;
        /// For sorting; made for the first sort.
        SDL_GPUBuffer* pairs = nullptr;
    };
    struct Emitter {
        std::weak_ptr<const ParticleStorage> storage;
        Buffers buffers;
        int current = 0;
        std::uint64_t lastStep = 0;
        /// The effect whose curves are in `keys`.
        std::shared_ptr<const ParticleEffect> effect;
        SDL_GPUBuffer* keys = nullptr;
    };
    struct Spare {
        Buffers buffers;
        int frames = 0;
    };

    explicit GpuParticles(SDL_GPUDevice* device) : m_device(device) {}
    bool createPipelines();
    SDL_GPUBuffer* makeBuffer(SDL_GPUBufferUsageFlags usage, std::uint64_t bytes) const;
    std::optional<Buffers> takeBuffers(std::uint32_t capacity);
    void release(Buffers& buffers) const;
    Emitter* emitterFor(SDL_GPUCommandBuffer* cmd, const ParticleSimulation& batch);
    bool uploadKeys(SDL_GPUCommandBuffer* cmd, Emitter& emitter,
                    std::shared_ptr<const ParticleEffect> effect);
    void clearCount(SDL_GPUCommandBuffer* cmd, SDL_GPUBuffer* count) const;
    void spawn(SDL_GPUCommandBuffer* cmd, const Emitter& emitter, const ParticleSimulation& batch,
               const ParticleStep& step) const;
    void advance(SDL_GPUCommandBuffer* cmd, Emitter& emitter, const ParticleSimulation& batch,
                 const ParticleStep& step, const ParticleDepth* depth) const;
    void sort(SDL_GPUCommandBuffer* cmd, const Emitter& emitter, const ParticleSimulation& batch,
              ParticleOrder order, Vec3 eye) const;
    void build(SDL_GPUCommandBuffer* cmd, const Emitter& emitter, const ParticleSimulation& batch,
               bool sorted) const;

    SDL_GPUDevice* m_device;
    SDL_GPUComputePipeline* m_spawn = nullptr;
    SDL_GPUComputePipeline* m_step = nullptr;
    SDL_GPUComputePipeline* m_keys = nullptr;
    SDL_GPUComputePipeline* m_sort = nullptr;
    SDL_GPUComputePipeline* m_build = nullptr;
    SDL_GPUBuffer* m_zero = nullptr;
    SDL_GPUTexture* m_noDepth = nullptr;
    SDL_GPUSampler* m_sampler = nullptr;
    bool m_zeroed = false;
    std::unordered_map<std::uint64_t, Emitter> m_emitters;
    std::vector<Spare> m_spares;
};

} // namespace splitter::detail
