#pragma once
// Private: the interface between Renderer3D and its drawing backends.

#include "render/TextureData.hpp"
#include "splitter/render/Renderer3D.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct SDL_GPUDevice;
struct SDL_Renderer;

namespace splitter::detail {

class GpuTimer;

class Backend3D {
public:
    virtual ~Backend3D() = default;
    [[nodiscard]] virtual std::string name() const = 0;
    virtual bool createMesh(std::uint32_t id, std::shared_ptr<const MeshData> data) = 0;
    /// Replaces a mesh that has neither joints nor morph targets, before or after.
    virtual bool updateMesh(std::uint32_t id, std::shared_ptr<const MeshData> data) = 0;
    virtual void destroyMesh(std::uint32_t id) = 0;
    /// Whether createTexture() takes this format. Every backend takes RGBA8.
    [[nodiscard]] virtual bool supports(TextureFormat format) const = 0;
    virtual bool createTexture(std::uint32_t id, const TextureData& data) = 0;
    virtual void destroyTexture(std::uint32_t id) = 0;
    virtual bool createEnvironment(std::uint32_t id,
                                   std::shared_ptr<const EnvironmentData> data) = 0;
    virtual void destroyEnvironment(std::uint32_t id) = 0;
    virtual bool createInstances(std::uint32_t id,
                                 std::shared_ptr<const std::vector<Instance3D>> data) = 0;
    virtual void destroyInstances(std::uint32_t id) = 0;
    [[nodiscard]] virtual Vec2 outputSize() const = 0;
    /// The size 3D is drawn at, which is then stretched to outputSize().
    [[nodiscard]] virtual Vec2 sceneSize() const { return outputSize(); }
    virtual void setQuality(const Quality3D&) {}
    /// Pixels along the shorter side of the picture, at most; 0 for as many as the output has.
    virtual void setLines(int /*lines*/) {}
    /// With a timer, the backend times each pass with it.
    virtual void render(const Frame3D& frame, GpuTimer* timer = nullptr) = 0;
    /// Whether ParticleBatch3D::simulation works. May compile shaders on the first call.
    [[nodiscard]] virtual bool simulatesParticles() { return false; }
    [[nodiscard]] virtual std::vector<ParticleInstance> readParticles(const ParticleStorage&) {
        return {};
    }
    virtual std::optional<ImageData> readPixels() { return std::nullopt; }
};

/// Renders with the SDL GPU API. With `presentTo`, each frame is drawn into
/// that (GPU-backed) 2D renderer's current target; otherwise it renders off
/// screen at the given size. Takes ownership of `device` when `ownsDevice`.
/// Returns nullptr if pipelines cannot be created.
std::unique_ptr<Backend3D> createGpuBackend(SDL_GPUDevice* device, bool ownsDevice,
                                            SDL_Renderer* presentTo, int width, int height,
                                            const Quality3D& quality);

/// Renders with SDL_Renderer geometry (any SDL renderer, including software).
std::unique_ptr<Backend3D> createSoftwareBackend(SDL_Renderer* renderer);

} // namespace splitter::detail
