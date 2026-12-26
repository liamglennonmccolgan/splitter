#include "render/ParticleLayers2D.hpp"

#include "render/GpuTimer.hpp"
#include "render/ShaderSource.hpp"
#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

namespace splitter::detail {

namespace {

#include "render/shaders/generated/particle_frag.inl"
#include "render/shaders/generated/particle_vert.inl"

constexpr SDL_GPUTextureFormat kLayerFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

bool createPipelines(SDL_GPUDevice* device, ParticlePipelines& pipelines) {
    SDL_GPUShader* vertex =
        makeShader(device, SPLITTER_SHADER(kParticleVert), SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    SDL_GPUShader* fragment =
        makeShader(device, SPLITTER_SHADER(kParticleFrag), SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 0);
    const bool ok =
        pipelines.create(device, vertex, fragment, kLayerFormat, SDL_GPU_TEXTUREFORMAT_INVALID);
    for (SDL_GPUShader* shader : {vertex, fragment}) {
        if (shader != nullptr) {
            SDL_ReleaseGPUShader(device, shader);
        }
    }
    return ok;
}

} // namespace

std::unique_ptr<ParticleLayers2D> ParticleLayers2D::create(SDL_GPUDevice* device,
                                                           SDL_Renderer* renderer) {
    std::unique_ptr<ParticleLayers2D> layers(new ParticleLayers2D(device, renderer));
    layers->m_simulator = GpuParticles::create(device);
    if (!layers->m_simulator || !createPipelines(device, layers->m_pipelines)) {
        return nullptr;
    }
    // Nearest, like every 2D texture.
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = SDL_GPU_FILTER_NEAREST;
    info.mag_filter = SDL_GPU_FILTER_NEAREST;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    layers->m_sampler = SDL_CreateGPUSampler(device, &info);
    return layers->m_sampler != nullptr ? std::move(layers) : nullptr;
}

ParticleLayers2D::~ParticleLayers2D() {
    for (Layer& layer : m_layers) {
        release(layer);
    }
    m_pipelines.release(m_device);
    if (m_sampler != nullptr) {
        SDL_ReleaseGPUSampler(m_device, m_sampler);
    }
}

void ParticleLayers2D::release(Layer& layer) {
    if (layer.wrapped != nullptr) {
        SDL_DestroyTexture(layer.wrapped);
    }
    if (layer.target != nullptr) {
        SDL_ReleaseGPUTexture(m_device, layer.target);
    }
    layer = {};
}

bool ParticleLayers2D::resize(Layer& layer, Vec2 size) {
    if (layer.wrapped != nullptr && layer.size.x == size.x && layer.size.y == size.y) {
        return true;
    }
    release(layer);
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = kLayerFormat;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = static_cast<std::uint32_t>(size.x);
    info.height = static_cast<std::uint32_t>(size.y);
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    layer.target = SDL_CreateGPUTexture(m_device, &info);
    if (layer.target != nullptr) {
        const SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER, layer.target);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,
                              SDL_PIXELFORMAT_ABGR8888);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER,
                              SDL_TEXTUREACCESS_STATIC);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, info.width);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, info.height);
        layer.wrapped = SDL_CreateTextureWithProperties(m_renderer, props);
        SDL_DestroyProperties(props);
    }
    if (layer.wrapped == nullptr) {
        log::error("Cannot make a 2D particle layer: {}", SDL_GetError());
        release(layer);
        return false;
    }
    SDL_SetTextureScaleMode(layer.wrapped, SDL_SCALEMODE_NEAREST);
    layer.size = size;
    return true;
}

void ParticleLayers2D::beginFrame() {
    // Free the pictures the last frame did not need.
    while (m_layers.size() > m_used) {
        release(m_layers.back());
        m_layers.pop_back();
    }
    m_used = 0;
    m_simulator->collect();
}

void ParticleLayers2D::draw(const ParticleBatch3D& batch, SDL_Texture* image,
                            const CameraView& camera, Vec2 size, GpuTimer* timer) {
    if (!batch.simulation || size.x < 1.0f || size.y < 1.0f) {
        return;
    }
    if (m_used == m_layers.size()) {
        m_layers.emplace_back();
    }
    Layer& layer = m_layers[m_used];
    SDL_GPUTexture* texels = nullptr;
    if (image != nullptr) {
        texels = static_cast<SDL_GPUTexture*>(SDL_GetPointerProperty(
            SDL_GetTextureProperties(image), SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr));
    }
    if (texels == nullptr || !resize(layer, size)) {
        return;
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    if (cmd == nullptr) {
        log::error("SDL_AcquireGPUCommandBuffer failed: {}", SDL_GetError());
        return;
    }
    const auto submit = [cmd, timer] {
        if (timer != nullptr) {
            timer->submit(cmd, "Particles");
        } else {
            SDL_SubmitGPUCommandBuffer(cmd);
        }
    };
    m_simulator->simulate(cmd, *batch.simulation,
                          batch.additive ? ParticleOrder::Any : ParticleOrder::Age, {}, nullptr);
    if (m_images.insert(texels).second) {
        // SDL_Renderer uploads a new image after this runs: draw it from the next frame on.
        submit();
        return;
    }

    SDL_GPUColorTargetInfo color{};
    color.texture = layer.target;
    color.load_op = SDL_GPU_LOADOP_CLEAR; // to nothing, see-through
    color.store_op = SDL_GPU_STOREOP_STORE;
    color.cycle = true;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, batch.additive ? m_pipelines.additive : m_pipelines.alpha);
    const SDL_GPUTextureSamplerBinding sampler{texels, m_sampler};
    SDL_BindGPUFragmentSamplers(pass, 0, &sampler, 1);
    const float halfHeight = camera.viewHeight * 0.5f;
    const float halfWidth = halfHeight * size.x / size.y;
    ParticleFrameUniforms frame{};
    frame.viewProjection.at(0, 0) = 1.0f / halfWidth;
    frame.viewProjection.at(1, 1) = 1.0f / halfHeight;
    frame.viewProjection.at(2, 2) = 0.0f; // everything at the same depth, inside the clip range
    frame.viewProjection.at(0, 3) = -camera.center.x / halfWidth;
    frame.viewProjection.at(1, 3) = -camera.center.y / halfHeight;
    frame.viewProjection.at(2, 3) = 0.5f;
    frame.cameraRight = {1.0f, 0.0f, 0.0f, 0.0f};
    frame.cameraUp = {0.0f, 1.0f, 0.0f, 1.0f};
    // Far in front, so streaks face it squarely.
    frame.cameraPosition = {camera.center.x, camera.center.y, 1e6f, 1.0f};
    SDL_PushGPUVertexUniformData(cmd, 0, &frame, sizeof(frame));
    m_simulator->draw(pass, *batch.simulation);
    SDL_EndGPURenderPass(pass);
    submit();

    ++m_used;
    // Blending multiplied the colors by their alpha already.
    SDL_SetTextureBlendMode(layer.wrapped, batch.additive ? SDL_BLENDMODE_ADD_PREMULTIPLIED
                                                          : SDL_BLENDMODE_BLEND_PREMULTIPLIED);
    const SDL_FRect area{0.0f, 0.0f, size.x, size.y};
    SDL_RenderTexture(m_renderer, layer.wrapped, nullptr, &area);
}

} // namespace splitter::detail
