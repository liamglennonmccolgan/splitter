#pragma once
// Private: GPU particles in 2D. SDL_Renderer cannot draw from a GPU buffer, so
// each emitter is drawn into a picture of its own, and SDL_Renderer lays that
// over the frame at the emitter's layer.

#include "render/GpuParticles.hpp"
#include "splitter/render/Renderer2D.hpp"

#include <memory>
#include <unordered_set>
#include <vector>

namespace splitter::detail {

class GpuTimer;

class ParticleLayers2D {
public:
    /// nullptr if the device cannot simulate particles.
    static std::unique_ptr<ParticleLayers2D> create(SDL_GPUDevice* device, SDL_Renderer* renderer);
    ~ParticleLayers2D();
    ParticleLayers2D(const ParticleLayers2D&) = delete;
    ParticleLayers2D& operator=(const ParticleLayers2D&) = delete;

    /// Call before the first draw() of a frame.
    void beginFrame();
    /// Simulates a batch and draws it over `size` pixels of the current viewport.
    void draw(const ParticleBatch3D& batch, SDL_Texture* image, const CameraView& camera, Vec2 size,
              GpuTimer* timer);
    [[nodiscard]] std::vector<ParticleInstance> read(const ParticleStorage& storage) const {
        return m_simulator->read(storage);
    }

private:
    struct Layer {
        SDL_GPUTexture* target = nullptr;
        SDL_Texture* wrapped = nullptr;
        Vec2 size;
    };

    ParticleLayers2D(SDL_GPUDevice* device, SDL_Renderer* renderer)
        : m_device(device), m_renderer(renderer) {}
    void release(Layer& layer);
    bool resize(Layer& layer, Vec2 size);

    SDL_GPUDevice* m_device;
    SDL_Renderer* m_renderer;
    std::unique_ptr<GpuParticles> m_simulator;
    ParticlePipelines m_pipelines;
    SDL_GPUSampler* m_sampler = nullptr;
    /// One per batch drawn in a frame, reused by the next frame.
    std::vector<Layer> m_layers;
    std::size_t m_used = 0;
    /// Images seen in an earlier frame.
    std::unordered_set<SDL_GPUTexture*> m_images;
};

} // namespace splitter::detail
