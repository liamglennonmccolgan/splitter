#include "splitter/render/Image.hpp"

#include "render/TextureData.hpp"

#include <basisu_transcoder.h>
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cstring>

namespace splitter {

namespace {

constexpr std::array<unsigned char, 12> kKtx2Magic = {0xAB, 'K',  'T',  'X',  ' ',  '2',
                                                      '0',  0xBB, '\r', '\n', 0x1A, '\n'};

/// Larger than any GPU accepts; keeps sizes from damaged files in check.
constexpr std::uint32_t kMaxTextureSize = 16384;

/// Opens a KTX2 file if it is one we can use: a single 2D image, not HDR.
bool open(basist::ktx2_transcoder& file, const void* data, std::size_t size) {
    static const bool ready = [] {
        basist::basisu_transcoder_init();
        return true;
    }();
    return ready && size <= 0xFFFFFFFFu && file.init(data, static_cast<std::uint32_t>(size)) &&
           !file.is_hdr() && file.get_faces() == 1 && file.get_layers() <= 1 &&
           file.get_width() <= kMaxTextureSize && file.get_height() <= kMaxTextureSize;
}

basist::transcoder_texture_format basisFormat(TextureFormat format) {
    switch (format) {
    case TextureFormat::Bc1:
        return basist::transcoder_texture_format::cTFBC1_RGB;
    case TextureFormat::Bc7:
        return basist::transcoder_texture_format::cTFBC7_RGBA;
    case TextureFormat::Astc4x4:
        return basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA;
    case TextureFormat::Rgba8:
        break;
    }
    return basist::transcoder_texture_format::cTFRGBA32;
}

TextureFormat pickFormat(const basist::ktx2_transcoder& file,
                         const detail::FormatSupport& supports) {
    // Direct3D 12 needs block-compressed textures to be whole blocks in size.
    if (file.get_width() % 4 != 0 || file.get_height() % 4 != 0) {
        return TextureFormat::Rgba8;
    }
    // ETC1S carries no more detail than BC1 can hold, at half the memory of BC7.
    if (file.is_etc1s() && file.get_has_alpha() == 0 && supports(TextureFormat::Bc1)) {
        return TextureFormat::Bc1;
    }
    for (const TextureFormat format : {TextureFormat::Bc7, TextureFormat::Astc4x4}) {
        if (supports(format)) {
            return format;
        }
    }
    return TextureFormat::Rgba8;
}

} // namespace

const char* textureFormatName(TextureFormat format) {
    switch (format) {
    case TextureFormat::Bc1:
        return "BC1";
    case TextureFormat::Bc7:
        return "BC7";
    case TextureFormat::Astc4x4:
        return "ASTC 4x4";
    case TextureFormat::Rgba8:
        break;
    }
    return "RGBA8";
}

std::size_t textureBytes(TextureFormat format, int width, int height) {
    const auto w = static_cast<std::size_t>(std::max(width, 0));
    const auto h = static_cast<std::size_t>(std::max(height, 0));
    if (format == TextureFormat::Rgba8) {
        return w * h * 4;
    }
    return ((w + 3) / 4) * ((h + 3) / 4) * (format == TextureFormat::Bc1 ? 8u : 16u);
}

std::optional<ImageData> loadImage(std::string_view bytes) {
    ImageData image;
    if (bytes.size() >= kKtx2Magic.size() &&
        std::memcmp(bytes.data(), kKtx2Magic.data(), kKtx2Magic.size()) == 0) {
        basist::ktx2_transcoder file;
        if (!open(file, bytes.data(), bytes.size())) {
            return std::nullopt;
        }
        image.width = static_cast<int>(file.get_width());
        image.height = static_cast<int>(file.get_height());
        image.ktx2.assign(bytes.begin(), bytes.end());
        return image;
    }
    int channels = 0;
    unsigned char* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                                                  static_cast<int>(bytes.size()), &image.width,
                                                  &image.height, &channels, 4);
    if (pixels == nullptr) {
        return std::nullopt;
    }
    image.rgba.assign(pixels,
                      pixels + textureBytes(TextureFormat::Rgba8, image.width, image.height));
    stbi_image_free(pixels);
    return image;
}

std::optional<ImageData> decodeImage(std::string_view bytes) {
    auto image = loadImage(bytes);
    if (image && !image->ktx2.empty()) {
        auto data = detail::transcode(*image, [](TextureFormat) { return false; });
        if (!data) {
            return std::nullopt;
        }
        image->rgba = std::move(data->levels.front());
        image->ktx2.clear();
    }
    return image;
}

namespace detail {

std::size_t TextureData::bytes() const {
    std::size_t total = 0;
    for (const auto& level : levels) {
        total += level.size();
    }
    return total;
}

std::optional<TextureData> transcode(const ImageData& image, const FormatSupport& supports) {
    basist::ktx2_transcoder file;
    if (!open(file, image.ktx2.data(), image.ktx2.size()) || !file.start_transcoding()) {
        return std::nullopt;
    }
    TextureData out;
    out.format = pickFormat(file, supports);
    out.width = static_cast<int>(file.get_width());
    out.height = static_cast<int>(file.get_height());
    const std::size_t unit = textureBytes(out.format, 1, 1); // one pixel, or one block
    for (std::uint32_t level = 0; level < file.get_levels(); ++level) {
        std::vector<std::uint8_t> texels(textureBytes(out.format, std::max(out.width >> level, 1),
                                                      std::max(out.height >> level, 1)));
        if (!file.transcode_image_level(level, 0, 0, texels.data(),
                                        static_cast<std::uint32_t>(texels.size() / unit),
                                        basisFormat(out.format))) {
            return std::nullopt;
        }
        out.levels.push_back(std::move(texels));
    }
    return out;
}

} // namespace detail
} // namespace splitter
