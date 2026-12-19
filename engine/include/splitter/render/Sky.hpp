#pragma once
// Skies and image-based lighting: an image wrapped around the scene that is
// drawn behind everything and lights it (diffuse light from every direction,
// and the reflections in shiny surfaces).
//
// A sky is an equirectangular image in linear light: u runs once around the
// horizon, v from straight up (0) to straight down (1). It comes from a file
// (Radiance .hdr for real HDR skies, or PNG/JPEG treated as sRGB) or from a
// procedural gradient with a sun disk. buildEnvironment() turns it into what
// the renderer needs: a chain of blurred copies for rough reflections and
// spherical-harmonic coefficients for diffuse light.

#include "splitter/core/Math3D.hpp"

#include <array>
#include <optional>
#include <span>
#include <vector>

namespace splitter {

/// A linear-light RGB image, row by row from the top, three floats a texel.
struct SkyImage {
    int width = 0;
    int height = 0;
    std::vector<float> rgb;

    [[nodiscard]] bool valid() const {
        return width > 0 && height > 0 &&
               rgb.size() >= static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3;
    }
    [[nodiscard]] Vec3 at(int x, int y) const;
};

/// A sky ready for lighting: blurred levels and diffuse light.
struct EnvironmentData {
    /// Level 0 is the sky itself; each next level is half the size and
    /// blurrier. Reflections pick a level by surface roughness.
    std::vector<SkyImage> levels;
    /// Diffuse light as 9 spherical-harmonic coefficients (bands 0 to 2), already
    /// convolved with a cosine lobe and divided by pi: irradianceAt() of a
    /// uniformly white sky gives 1, so a white matte surface shows the sky's color.
    std::array<Vec3, 9> irradiance{};
};

/// A procedural sky: zenith to horizon above, horizon to ground below, and a sun disk.
struct SkyGradient {
    Color zenith{0.2f, 0.38f, 0.75f, 1.0f};
    Color horizon{0.6f, 0.7f, 0.82f, 1.0f};
    Color ground{0.25f, 0.23f, 0.2f, 1.0f};
    /// Multiplies the sky colors (the sun disk has its own intensity).
    float intensity = 1.0f;
    /// The direction sunlight travels (from the sun toward the ground), as on
    /// SunLight. A zero vector draws no sun.
    Vec3 sunDirection;
    Color sunColor{1.0f, 0.95f, 0.85f, 1.0f};
    /// Brightness of the disk itself, far above the sky's so it blooms.
    float sunIntensity = 40.0f;
    /// Angular diameter of the disk in degrees (the real sun is about 0.5).
    float sunSize = 2.5f;
};

/// Direction (need not be normalized) to equirectangular texture coordinates.
[[nodiscard]] Vec2 skyUv(Vec3 direction);
/// Texture coordinates back to a unit direction.
[[nodiscard]] Vec3 skyDirection(Vec2 uv);

/// Renders a gradient sky into an equirectangular image `width` wide (and half as tall).
[[nodiscard]] SkyImage makeGradientSky(const SkyGradient& sky, int width = 256);

/// Decodes a Radiance .hdr (linear) or a PNG/JPEG (sRGB, converted to linear).
[[nodiscard]] std::optional<SkyImage> decodeSkyImage(std::span<const char> bytes);

/// Blurred levels and diffuse light for a sky, turned `rotationDegrees` about
/// the vertical axis (positive turns the sky counter-clockwise seen from above).
/// Images wider than `maxWidth` are scaled down first.
[[nodiscard]] EnvironmentData buildEnvironment(const SkyImage& sky, float rotationDegrees = 0.0f,
                                               int maxWidth = 1024);

/// Diffuse light arriving at a surface facing `normal` (see EnvironmentData::irradiance).
[[nodiscard]] Vec3 irradianceAt(const std::array<Vec3, 9>& irradiance, Vec3 normal);

/// The sky seen along `direction` at blur level `level` (fractional levels blend).
[[nodiscard]] Vec3 sampleEnvironment(const EnvironmentData& environment, Vec3 direction,
                                     float level);

/// Spherical harmonics of the hemisphere ambient used when a scene has no sky
/// image: `ambient` from above fading to 30% below, so ambient light and shiny
/// surfaces behave the same with or without one.
[[nodiscard]] std::array<Vec3, 9> hemisphereIrradiance(Color ambient);

} // namespace splitter
