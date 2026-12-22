#include "render/TextureData.hpp"
#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <string_view>

namespace splitter::detail {

namespace {

/// Sampled as stored: shaders turn color textures into linear light themselves.
SDL_GPUTextureFormat sdlFormat(TextureFormat format) {
    switch (format) {
    case TextureFormat::Bc1:
        return SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM;
    case TextureFormat::Bc7:
        return SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM;
    case TextureFormat::Astc4x4:
        return SDL_GPU_TEXTUREFORMAT_ASTC_4x4_UNORM;
    case TextureFormat::Rgba8:
        break;
    }
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

/// Direct3D 12 copies from offsets that are multiples of this; SDL would
/// otherwise make an extra copy for every level.
constexpr std::size_t kLevelAlignment = 512;

std::size_t alignUp(std::size_t value) {
    return (value + kLevelAlignment - 1) / kLevelAlignment * kLevelAlignment;
}

} // namespace

bool gpuSupports(SDL_GPUDevice* device, TextureFormat format) {
    return SDL_GPUTextureSupportsFormat(device, sdlFormat(format), SDL_GPU_TEXTURETYPE_2D,
                                        SDL_GPU_TEXTUREUSAGE_SAMPLER);
}

SDL_GPUTexture* uploadGpuTexture(SDL_GPUDevice* device, const TextureData& data) {
    if (data.width <= 0 || data.height <= 0 || data.levels.empty()) {
        return nullptr;
    }
    const auto levelSize = [](int size, std::size_t level) { return std::max(size >> level, 1); };
    std::size_t total = 0;
    for (std::size_t i = 0; i < data.levels.size(); ++i) {
        const std::size_t needed =
            textureBytes(data.format, levelSize(data.width, i), levelSize(data.height, i));
        if (data.levels[i].size() < needed) {
            return nullptr;
        }
        total = alignUp(total) + needed;
    }

    const auto w = static_cast<std::uint32_t>(data.width);
    const auto h = static_cast<std::uint32_t>(data.height);
    const auto fullChain = static_cast<std::uint32_t>(std::bit_width(std::max(w, h)));
    const bool generate =
        data.format == TextureFormat::Rgba8 && data.levels.size() == 1 && fullChain > 1;
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = sdlFormat(data.format);
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    if (generate) {
        info.usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    }
    info.width = w;
    info.height = h;
    info.layer_count_or_depth = 1;
    info.num_levels = generate ? fullChain : static_cast<std::uint32_t>(data.levels.size());
    SDL_GPUTexture* texture = SDL_CreateGPUTexture(device, &info);
    if (texture == nullptr) {
        log::error("SDL_CreateGPUTexture failed: {}", SDL_GetError());
        return nullptr;
    }
    SDL_GPUTransferBufferCreateInfo tinfo{};
    tinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tinfo.size = static_cast<std::uint32_t>(total);
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &tinfo);
    if (transfer == nullptr) {
        SDL_ReleaseGPUTexture(device, texture);
        return nullptr;
    }

    // Direct3D 12 wants a level's copy size in whole 4x4 blocks, even where
    // the level itself is smaller; Vulkan and Metal want its true size.
    const char* driver = SDL_GetGPUDeviceDriver(device);
    const bool wholeBlocks = data.format != TextureFormat::Rgba8 && driver != nullptr &&
                             std::string_view(driver) == "direct3d12";
    const auto copySize = [&](int size, std::size_t level) {
        const int texels = levelSize(size, level);
        return static_cast<std::uint32_t>(wholeBlocks ? (texels + 3) / 4 * 4 : texels);
    };

    auto* mapped = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device, transfer, false));
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    std::size_t offset = 0;
    for (std::size_t i = 0; i < data.levels.size(); ++i) {
        offset = alignUp(offset);
        const std::size_t size =
            textureBytes(data.format, levelSize(data.width, i), levelSize(data.height, i));
        std::memcpy(mapped + offset, data.levels[i].data(), size);
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = transfer;
        src.offset = static_cast<std::uint32_t>(offset);
        SDL_GPUTextureRegion dst{};
        dst.texture = texture;
        dst.mip_level = static_cast<std::uint32_t>(i);
        dst.w = copySize(data.width, i);
        dst.h = copySize(data.height, i);
        dst.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
        offset += size;
    }
    SDL_UnmapGPUTransferBuffer(device, transfer);
    SDL_EndGPUCopyPass(copy);
    if (generate) {
        SDL_GenerateMipmapsForGPUTexture(cmd, texture);
    }
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    return texture;
}

} // namespace splitter::detail
