#pragma once
// Loading 3D models from glTF 2.0 files into CPU-side data.

#include "splitter/core/Math.hpp"
#include "splitter/render/Mesh.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

/// Decoded RGBA8 pixels, rows top to bottom.
struct ImageData {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
};

/// One mesh of a model with a single material. Node transforms are already
/// applied, so every part is in the model's own space.
struct ModelPart {
    MeshData mesh;
    /// The material's base color factor (linear).
    Color color;
    /// Index into ModelData::images for the base color texture, or -1.
    int image = -1;
};

/// A whole model file: static geometry and base-color materials.
/// Skinning and animation are not read yet.
struct ModelData {
    std::vector<ModelPart> parts;
    std::vector<ImageData> images;
    Aabb bounds;
};

/// Reads a file next to the model, by path relative to the asset root.
using ModelFileReader = std::function<std::optional<std::string>(std::string_view assetPath)>;

/// Parses a `.gltf` (JSON plus `.bin` and image files) or `.glb` file.
/// `assetPath` is the model's own path, used to find files it refers to.
/// Returns nullopt and fills `error` on failure.
std::optional<ModelData> loadGltf(std::string_view bytes, std::string_view assetPath,
                                  const ModelFileReader& readFile, std::string* error = nullptr);

/// Decodes a PNG or JPEG into RGBA8. nullopt if it is not a supported image.
std::optional<ImageData> decodeImage(std::string_view bytes);

} // namespace splitter
