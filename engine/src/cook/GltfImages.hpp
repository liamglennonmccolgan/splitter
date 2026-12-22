#pragma once
// Private: the images of a glTF model, for cooking.

#include "splitter/cook/Cook.hpp"
#include "json/Json.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter::cook {

/// A .gltf or .glb file taken apart so its images can be replaced.
class GltfFile {
public:
    struct Image {
        /// Index in the file's "images".
        std::size_t index = 0;
        /// What the materials use it for; nullopt if none does.
        std::optional<TextureUsage> usage;
        /// For an image in its own file: the path relative to the model.
        std::string uri;
        /// For an image stored inside the model: its PNG or JPEG file.
        std::string bytes;
    };

    /// nullopt if `file` is not glTF 2.0.
    static std::optional<GltfFile> parse(std::string_view file);

    [[nodiscard]] std::vector<Image> images() const;
    /// Swaps an image stored inside the model for a KTX2 file, and points its
    /// textures at it with KHR_texture_basisu.
    void replaceImage(std::size_t index, const std::vector<std::uint8_t>& ktx2);
    /// The file, in the form it was read (.gltf text or .glb).
    [[nodiscard]] std::string write() const;

private:
    [[nodiscard]] std::optional<std::string> bufferView(std::size_t index) const;
    void replaceBufferView(std::size_t index, std::string_view bytes);

    json::Value m_json;
    /// The binary chunk of a .glb: buffer 0.
    std::string m_bin;
    bool m_binary = false;
};

} // namespace splitter::cook
