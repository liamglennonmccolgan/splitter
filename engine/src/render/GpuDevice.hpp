#pragma once
// Creating the GPU device, on phones too.

struct SDL_GPUDevice;
struct SDL_GPUGraphicsPipeline;
struct SDL_GPUGraphicsPipelineCreateInfo;

namespace splitter::detail {

/// Opens the GPU device with every feature the engine likes to have, or if there is no such
/// device (many phones), with only those it cannot do without. nullptr on failure. Setting the
/// environment variable (or SDL hint) SPLITTER_GPU_MINIMAL to 1 always opens the second kind, to
/// see on a desktop what such a phone shows.
SDL_GPUDevice* createGpuDevice();

/// SDL_CreateGPUGraphicsPipeline, minding what the device lacks: without depth clamping,
/// what is in front of the near plane is cut off instead (it matters to shadow casters that
/// are behind the light's view).
SDL_GPUGraphicsPipeline* createPipeline(SDL_GPUDevice* device,
                                        const SDL_GPUGraphicsPipelineCreateInfo& info);

} // namespace splitter::detail
