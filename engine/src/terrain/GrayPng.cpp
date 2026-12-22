#include "terrain/GrayPng.hpp"

#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cstdlib>

// stb_image_write declares this only next to its implementation.
extern "C" unsigned char* stbi_zlib_compress(unsigned char* data, int size, int* outSize,
                                             int quality);

namespace splitter::detail {

namespace {

void put32(std::string& out, std::uint32_t v) {
    for (const int shift : {24, 16, 8, 0}) {
        out.push_back(static_cast<char>((v >> shift) & 0xFFu));
    }
}

std::uint32_t crc(std::string_view bytes) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t n = 0; n < 256; ++n) {
            std::uint32_t c = n;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            t[n] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFu;
    for (const char b : bytes) {
        c = table[(c ^ static_cast<std::uint8_t>(b)) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

void chunk(std::string& out, std::string_view type, std::string_view data) {
    put32(out, static_cast<std::uint32_t>(data.size()));
    std::string body(type);
    body += data;
    out += body;
    put32(out, crc(body));
}

} // namespace

std::optional<GrayImage> readGray(std::string_view bytes) {
    GrayImage image;
    int channels = 0;
    stbi_us* pixels = stbi_load_16_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                                               static_cast<int>(bytes.size()), &image.width,
                                               &image.height, &channels, 1);
    if (pixels == nullptr) {
        return std::nullopt;
    }
    image.pixels.assign(pixels, pixels + static_cast<std::size_t>(image.width) *
                                             static_cast<std::size_t>(image.height));
    stbi_image_free(pixels);
    return image;
}

std::string writeGray(const GrayImage& image, int bits) {
    const auto width = static_cast<std::size_t>(image.width);
    const auto height = static_cast<std::size_t>(image.height);
    const std::size_t depth = bits == 16 ? 2 : 1;
    const std::size_t stride = width * depth;
    std::vector<std::uint8_t> row(stride);
    std::vector<std::uint8_t> above(stride);
    std::vector<std::uint8_t> raw;
    raw.reserve((stride + 1) * height);
    for (std::size_t y = 0; y < height; ++y) {
        for (std::size_t x = 0; x < width; ++x) {
            const std::uint16_t v = image.pixels[y * width + x];
            row[x * depth] = static_cast<std::uint8_t>(v >> 8);
            if (depth == 2) {
                row[x * depth + 1] = static_cast<std::uint8_t>(v & 0xFFu);
            }
        }
        // Filter 4 (Paeth) stores differences from the neighbors, which pack well.
        raw.push_back(4);
        for (std::size_t i = 0; i < stride; ++i) {
            const int a = i >= depth ? row[i - depth] : 0;
            const int b = above[i];
            const int c = i >= depth ? above[i - depth] : 0;
            const int p = a + b - c;
            const int pa = std::abs(p - a);
            const int pb = std::abs(p - b);
            const int pc = std::abs(p - c);
            const int guess = pa <= pb && pa <= pc ? a : (pb <= pc ? b : c);
            raw.push_back(static_cast<std::uint8_t>(row[i] - guess));
        }
        std::swap(row, above);
    }

    std::string out = "\x89PNG\r\n\x1a\n";
    std::string header;
    put32(header, static_cast<std::uint32_t>(image.width));
    put32(header, static_cast<std::uint32_t>(image.height));
    header.push_back(static_cast<char>(bits == 16 ? 16 : 8));
    header.append(4, '\0'); // grayscale, deflate, standard filters, not interlaced
    chunk(out, "IHDR", header);
    int size = 0;
    unsigned char* packed = stbi_zlib_compress(raw.data(), static_cast<int>(raw.size()), &size, 8);
    if (packed != nullptr) {
        chunk(out, "IDAT", {reinterpret_cast<const char*>(packed), static_cast<std::size_t>(size)});
        std::free(packed);
    }
    chunk(out, "IEND", {});
    return out;
}

} // namespace splitter::detail
