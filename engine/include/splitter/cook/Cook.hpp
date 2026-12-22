#pragma once
// Cooking: turning a game's source assets into the smaller, faster files a
// released game ships with. Used by the splitter_cook program; its own library
// (Splitter::Cook), so games never link the texture encoder.

#include "splitter/render/Image.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter::cook {

/// What a texture's numbers mean, which decides how it is compressed.
enum class TextureUsage {
    Color,  ///< looked at: judged by how it appears to the eye, blended in linear light
    Normal, ///< a tangent-space normal map: kept precise, smaller levels re-normalized
    Data,   ///< separate values per channel, such as roughness and metallic
};

enum class TextureQuality {
    /// UASTC: close to the source; 8 bits per pixel on the GPU.
    High,
    /// ETC1S: files several times smaller and, for opaque images, 4 bits per
    /// pixel on the GPU, with visible loss up close. Normal maps ignore this
    /// and stay High, because ETC1S breaks up their lighting.
    Small,
};

struct TextureSettings {
    TextureUsage usage = TextureUsage::Color;
    TextureQuality quality = TextureQuality::High;
    /// Store smaller versions for use at a distance.
    bool mipmaps = true;
    /// Shrinks images whose longer side is larger than this. 0 for no limit.
    int maxSize = 0;
};

/// Compresses RGBA8 pixels into a KTX2 file. Sizes are rounded to a multiple
/// of 4, which GPUs require. nullopt (and `error`) on failure.
std::optional<std::vector<std::uint8_t>> encodeTexture(const ImageData& image,
                                                       const TextureSettings& settings,
                                                       std::string* error = nullptr);

struct CookReport {
    struct Texture {
        /// Asset path, with "#<image index>" for an image inside a model.
        std::string path;
        TextureSettings settings;
        std::size_t sourceBytes = 0;
        std::size_t cookedBytes = 0;
    };
    /// Textures compressed by this run (unchanged ones are not repeated).
    std::vector<Texture> textures;
    std::size_t copied = 0;
    /// Files whose cooked version was already up to date.
    std::size_t unchanged = 0;
    /// Outputs deleted because their source is gone.
    std::size_t removed = 0;
};

/// Writes a copy of the assets folder `source` to `output` with its 3D
/// textures compressed: images used by a MeshRenderer or a glTF material,
/// including those stored inside .glb and .gltf files. "wall.png" becomes
/// "wall.png.ktx2", which the engine finds under its original name, so data
/// files are copied unchanged. Sprites, UI images, and anything only named by
/// scripts are copied as they are unless `cook.json` says otherwise.
///
/// `cook.json`, in the source folder, is optional. Its rules apply in order,
/// later ones winning; `*` matches any run of characters:
///
///     {
///       "textures": [
///         {"match": "textures/props/*", "quality": "small", "maxSize": 1024},
///         {"match": "backgrounds/*.png", "compress": true, "mipmaps": false},
///         {"match": "textures/lut.png", "compress": false}
///       ]
///     }
///
/// Fields: "compress", "usage" ("color", "normal", "data"), "quality" ("high",
/// "small"), "mipmaps", and "maxSize".
///
/// Cooking again only redoes what changed. `output` must be a new or empty
/// folder, or an earlier cook's; nothing else is ever overwritten.
std::optional<CookReport> cookAssets(const std::string& source, const std::string& output,
                                     std::string* error = nullptr);

} // namespace splitter::cook
