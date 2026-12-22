#pragma once
// Private: textures unpacked for upload, shared by the 2D and 3D renderers.

#include "splitter/render/Image.hpp"

#include <functional>
#include <optional>
#include <vector>

struct SDL_GPUDevice;
struct SDL_GPUTexture;

namespace splitter::detail {

/// Texels ready to upload, in a format the GPU samples directly.
struct TextureData {
    TextureFormat format = TextureFormat::Rgba8;
    int width = 0;
    int height = 0;
    /// Largest first, each half the size of the one before. A single RGBA8
    /// level gets its smaller levels generated on the GPU.
    std::vector<std::vector<std::uint8_t>> levels;

    /// Total size of `levels`.
    [[nodiscard]] std::size_t bytes() const;
};

using FormatSupport = std::function<bool(TextureFormat)>;

/// Unpacks a KTX2 image into the best format `supports` accepts, falling back
/// to RGBA8. nullopt if the file is damaged.
std::optional<TextureData> transcode(const ImageData& image, const FormatSupport& supports);

/// Whether the GPU can sample this format.
bool gpuSupports(SDL_GPUDevice* device, TextureFormat format);

/// Creates a texture and uploads every level. nullptr on failure.
SDL_GPUTexture* uploadGpuTexture(SDL_GPUDevice* device, const TextureData& data);

} // namespace splitter::detail
