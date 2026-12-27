#include "render/GpuDevice.hpp"

#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

namespace splitter::detail {

namespace {

constexpr const char* kNoDepthClamp = "splitter.gpu.no_depth_clamp";

SDL_GPUDevice* create(bool minimal) {
    const SDL_PropertiesID props = SDL_CreateProperties();
    // DXBC rather than DXIL first: our Direct3D shaders are compiled at run time by the
    // d3dcompiler that ships with Windows (see Renderer3D). SDL's own come as DXIL too.
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXBC_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false);
    if (minimal) {
        for (const char* feature :
             {SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN,
              SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN,
              SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN,
              SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN}) {
            SDL_SetBooleanProperty(props, feature, false);
        }
    }
    SDL_GPUDevice* device = SDL_CreateGPUDeviceWithProperties(props);
    SDL_DestroyProperties(props);
    if (device != nullptr && minimal) {
        SDL_SetBooleanProperty(SDL_GetGPUDeviceProperties(device), kNoDepthClamp, true);
    }
    return device;
}

} // namespace

SDL_GPUDevice* createGpuDevice() {
    if (!SDL_GetHintBoolean("SPLITTER_GPU_MINIMAL", false)) {
        if (SDL_GPUDevice* device = create(false)) {
            return device;
        }
    }
    SDL_GPUDevice* device = create(true);
    if (device != nullptr) {
        log::info("The GPU lacks some optional features; doing without them");
    }
    return device;
}

SDL_GPUGraphicsPipeline* createPipeline(SDL_GPUDevice* device,
                                        const SDL_GPUGraphicsPipelineCreateInfo& info) {
    SDL_GPUGraphicsPipelineCreateInfo adjusted = info;
    if (SDL_GetBooleanProperty(SDL_GetGPUDeviceProperties(device), kNoDepthClamp, false)) {
        adjusted.rasterizer_state.enable_depth_clip = true;
    }
    return SDL_CreateGPUGraphicsPipeline(device, &adjusted);
}

} // namespace splitter::detail
