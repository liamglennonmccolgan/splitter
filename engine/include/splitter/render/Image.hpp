#pragma once
// Images on the CPU, before a renderer uploads them: PNG and JPEG pixels, or
// a compressed KTX2 file that becomes whatever format the GPU samples.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace splitter {

/// An image: either decoded RGBA8 pixels (rows top to bottom), or a compressed
/// file that a renderer unpacks for its GPU.
struct ImageData {
    int width = 0;
    int height = 0;
    /// Empty when `ktx2` holds the image instead.
    std::vector<std::uint8_t> rgba;
    /// A Basis Universal KTX2 file. Kept packed until upload, because the
    /// right GPU format is only known then.
    std::vector<std::uint8_t> ktx2 = {};
};

/// How a texture is stored on the GPU.
enum class TextureFormat {
    Rgba8,   ///< uncompressed, 32 bits per pixel
    Bc1,     ///< 4 bits per pixel, opaque (desktop)
    Bc7,     ///< 8 bits per pixel, high quality, with alpha (desktop)
    Astc4x4, ///< 8 bits per pixel, high quality, with alpha (mobile, Apple)
};

/// "RGBA8", "BC1", "BC7", or "ASTC 4x4".
[[nodiscard]] const char* textureFormatName(TextureFormat format);

/// Memory taken by one image of this size, without smaller mip levels.
[[nodiscard]] std::size_t textureBytes(TextureFormat format, int width, int height);

/// Reads a PNG, JPEG, or KTX2 file, keeping a KTX2 file compressed (`ktx2`).
/// nullopt if it is not a supported image. KTX2 files must hold one 2D image
/// in a Basis Universal format (UASTC, ETC1S), as splitter_cook writes.
std::optional<ImageData> loadImage(std::string_view bytes);

/// Like loadImage(), but always decodes to RGBA8 pixels.
std::optional<ImageData> decodeImage(std::string_view bytes);

} // namespace splitter
