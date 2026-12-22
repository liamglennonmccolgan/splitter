#pragma once
// Private: grayscale PNGs, 8 or 16 bits deep, for heights and masks.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter::detail {

struct GrayImage {
    int width = 0;
    int height = 0;
    /// Rows top to bottom, 0 to 65535 whatever the file's depth.
    std::vector<std::uint16_t> pixels;
};

/// Reads a PNG or JPEG of any depth (color becomes gray).
std::optional<GrayImage> readGray(std::string_view bytes);
/// Writes a PNG with 16 or 8 bits a pixel.
std::string writeGray(const GrayImage& image, int bits);

} // namespace splitter::detail
