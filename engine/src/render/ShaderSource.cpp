#include "render/ShaderSource.hpp"

#include "render/ShaderCompilerD3D.hpp"
#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

#include <cstring>

namespace splitter::detail {

std::optional<ShaderCode> shaderCode(SDL_GPUDevice* device, const ShaderSource& source,
                                     const char* hlslTarget) {
    ShaderCode out;
    const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
    if ((formats & SDL_GPU_SHADERFORMAT_SPIRV) != 0) {
        out.format = SDL_GPU_SHADERFORMAT_SPIRV;
        out.code = source.spirv;
        out.size = source.spirvSize;
    } else if ((formats & SDL_GPU_SHADERFORMAT_MSL) != 0) {
        out.format = SDL_GPU_SHADERFORMAT_MSL;
        out.code = source.msl;
        out.size = std::strlen(reinterpret_cast<const char*>(source.msl));
        out.entrypoint = "main0";
    } else if ((formats & SDL_GPU_SHADERFORMAT_DXBC) != 0) {
        auto compiled = compileHlslToDxbc(
            {reinterpret_cast<const char*>(source.hlsl), source.hlslSize}, hlslTarget);
        if (!compiled) {
            return std::nullopt;
        }
        out.compiled = std::move(*compiled);
        out.format = SDL_GPU_SHADERFORMAT_DXBC;
        out.code = out.compiled.data();
        out.size = out.compiled.size();
    } else {
        log::error("GPU driver '{}' accepts no shader format we ship",
                   SDL_GetGPUDeviceDriver(device));
        return std::nullopt;
    }
    return out;
}

SDL_GPUShader* makeShader(SDL_GPUDevice* device, const ShaderSource& source,
                          SDL_GPUShaderStage stage, std::uint32_t samplers, std::uint32_t uniforms,
                          std::uint32_t storageBuffers) {
    const auto code =
        shaderCode(device, source, stage == SDL_GPU_SHADERSTAGE_VERTEX ? "vs_5_1" : "ps_5_1");
    if (!code) {
        return nullptr;
    }
    SDL_GPUShaderCreateInfo info{};
    info.stage = stage;
    info.num_samplers = samplers;
    info.num_uniform_buffers = uniforms;
    info.num_storage_buffers = storageBuffers;
    info.format = code->format;
    info.code = code->code;
    info.code_size = code->size;
    info.entrypoint = code->entrypoint;
    SDL_GPUShader* shader = SDL_CreateGPUShader(device, &info);
    if (shader == nullptr) {
        log::error("SDL_CreateGPUShader failed: {}", SDL_GetError());
    }
    return shader;
}

} // namespace splitter::detail
