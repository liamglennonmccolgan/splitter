#pragma once
// Private: a shader compiled for every GPU API (see tools/compile_shaders.py),
// and picking the version a device takes.

#include <SDL3/SDL_gpu.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace splitter::detail {

struct ShaderSource {
    const unsigned char* spirv;
    std::size_t spirvSize;
    const unsigned char* msl;
    const unsigned char* hlsl;
    std::size_t hlslSize;
};

/// The arrays `name##Spirv`, `name##Msl`, and `name##Hlsl` of a generated file.
#define SPLITTER_SHADER(name)                                                                      \
    ::splitter::detail::ShaderSource {                                                             \
        name##Spirv, sizeof(name##Spirv), name##Msl, name##Hlsl, sizeof(name##Hlsl) - 1            \
    }

/// A shader in the form one device takes. `code` points into the source or `compiled`.
struct ShaderCode {
    SDL_GPUShaderFormat format = SDL_GPU_SHADERFORMAT_INVALID;
    const std::uint8_t* code = nullptr;
    std::size_t size = 0;
    const char* entrypoint = "main";
    std::vector<std::uint8_t> compiled;
};

/// `hlslTarget` is "vs_5_1", "ps_5_1", or "cs_5_1". Logs and returns nullopt on failure.
std::optional<ShaderCode> shaderCode(SDL_GPUDevice* device, const ShaderSource& source,
                                     const char* hlslTarget);

/// A vertex or fragment shader; nullptr (and a log) on failure.
SDL_GPUShader* makeShader(SDL_GPUDevice* device, const ShaderSource& source,
                          SDL_GPUShaderStage stage, std::uint32_t samplers, std::uint32_t uniforms,
                          std::uint32_t storageBuffers = 0);

} // namespace splitter::detail
