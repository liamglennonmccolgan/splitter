#include "splitter/render/Sky.hpp"

#include <stb_image.h>

#include <algorithm>
#include <cmath>

namespace splitter {

namespace {

float toLinear(float c) {
    return std::pow(std::max(c, 0.0f), 2.2f);
}

Vec3 linear(Color c) {
    return {toLinear(c.r), toLinear(c.g), toLinear(c.b)};
}

/// The 9 real spherical-harmonic basis functions (bands 0 to 2) at a unit direction.
std::array<float, 9> shBasis(Vec3 d) {
    return {0.282095f,
            0.488603f * d.y,
            0.488603f * d.z,
            0.488603f * d.x,
            1.092548f * d.x * d.y,
            1.092548f * d.y * d.z,
            0.315392f * (3.0f * d.z * d.z - 1.0f),
            1.092548f * d.x * d.z,
            0.546274f * (d.x * d.x - d.y * d.y)};
}

/// Half the width and height, averaging 2x2 blocks (odd edges are clamped).
SkyImage halve(const SkyImage& src) {
    SkyImage dst;
    dst.width = std::max(src.width / 2, 1);
    dst.height = std::max(src.height / 2, 1);
    dst.rgb.resize(static_cast<std::size_t>(dst.width) * static_cast<std::size_t>(dst.height) * 3);
    for (int y = 0; y < dst.height; ++y) {
        for (int x = 0; x < dst.width; ++x) {
            Vec3 sum;
            for (int dy = 0; dy < 2; ++dy) {
                for (int dx = 0; dx < 2; ++dx) {
                    sum += src.at(std::min(x * 2 + dx, src.width - 1),
                                  std::min(y * 2 + dy, src.height - 1));
                }
            }
            const std::size_t i =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(dst.width) +
                 static_cast<std::size_t>(x)) *
                3;
            dst.rgb[i] = sum.x * 0.25f;
            dst.rgb[i + 1] = sum.y * 0.25f;
            dst.rgb[i + 2] = sum.z * 0.25f;
        }
    }
    return dst;
}

/// Bilinear sample with u wrapping around and v clamped at the poles.
Vec3 bilinear(const SkyImage& image, Vec2 uv) {
    const float fx = uv.x * static_cast<float>(image.width) - 0.5f;
    const float fy = std::clamp(uv.y * static_cast<float>(image.height) - 0.5f, 0.0f,
                                static_cast<float>(image.height - 1));
    const float x0f = std::floor(fx);
    const float y0f = std::floor(fy);
    const float tx = fx - x0f;
    const float ty = fy - y0f;
    auto wrapX = [&](int x) { return ((x % image.width) + image.width) % image.width; };
    const int x0 = wrapX(static_cast<int>(x0f));
    const int x1 = wrapX(static_cast<int>(x0f) + 1);
    const int y0 = static_cast<int>(y0f);
    const int y1 = std::min(y0 + 1, image.height - 1);
    const Vec3 top = lerp(image.at(x0, y0), image.at(x1, y0), tx);
    const Vec3 bottom = lerp(image.at(x0, y1), image.at(x1, y1), tx);
    return lerp(top, bottom, ty);
}

/// Resamples to `width` x `width / 2`, shifted around the horizon by `turn` (0 to 1).
SkyImage resample(const SkyImage& src, int width, float turn) {
    SkyImage dst;
    dst.width = width;
    dst.height = std::max(width / 2, 1);
    dst.rgb.resize(static_cast<std::size_t>(dst.width) * static_cast<std::size_t>(dst.height) * 3);
    // Scaling down: average the source texels each destination texel covers.
    const int step = std::max(src.width / width, 1);
    SkyImage reduced = src;
    for (int s = step; s > 1; s /= 2) {
        reduced = halve(reduced);
    }
    for (int y = 0; y < dst.height; ++y) {
        for (int x = 0; x < dst.width; ++x) {
            const Vec2 uv{(static_cast<float>(x) + 0.5f) / static_cast<float>(dst.width) - turn,
                          (static_cast<float>(y) + 0.5f) / static_cast<float>(dst.height)};
            const Vec3 c = bilinear(reduced, {uv.x - std::floor(uv.x), uv.y});
            const std::size_t i =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(dst.width) +
                 static_cast<std::size_t>(x)) *
                3;
            dst.rgb[i] = c.x;
            dst.rgb[i + 1] = c.y;
            dst.rgb[i + 2] = c.z;
        }
    }
    return dst;
}

} // namespace

Vec3 SkyImage::at(int x, int y) const {
    const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                           static_cast<std::size_t>(x)) *
                          3;
    return {rgb[i], rgb[i + 1], rgb[i + 2]};
}

Vec2 skyUv(Vec3 direction) {
    const Vec3 d = normalize(direction);
    // u = 0.5 looks down -Z (the default camera's forward); u grows toward +X.
    const float u = std::atan2(d.x, -d.z) / (2.0f * kPi) + 0.5f;
    const float v = std::acos(std::clamp(d.y, -1.0f, 1.0f)) / kPi;
    return {u, v};
}

Vec3 skyDirection(Vec2 uv) {
    const float phi = (uv.x - 0.5f) * 2.0f * kPi;
    const float theta = uv.y * kPi;
    const float s = std::sin(theta);
    return {s * std::sin(phi), std::cos(theta), -s * std::cos(phi)};
}

SkyImage makeGradientSky(const SkyGradient& sky, int width) {
    SkyImage image;
    image.width = std::max(width, 8);
    image.height = image.width / 2;
    image.rgb.resize(static_cast<std::size_t>(image.width) *
                     static_cast<std::size_t>(image.height) * 3);
    const Vec3 zenith = linear(sky.zenith) * sky.intensity;
    const Vec3 horizon = linear(sky.horizon) * sky.intensity;
    const Vec3 ground = linear(sky.ground) * sky.intensity;
    const bool hasSun = lengthSquared(sky.sunDirection) > 0.0f;
    const Vec3 toSun = hasSun ? -normalize(sky.sunDirection) : Vec3{};
    const float radius = sky.sunSize * 0.5f * kPi / 180.0f;
    // Soften the disk's edge over about one texel so it does not shimmer.
    const float texel = kPi / static_cast<float>(image.height);
    const float cosInner = std::cos(std::max(radius - texel * 0.5f, 0.0f));
    const float cosOuter = std::cos(radius + texel * 0.5f);
    const Vec3 sunColor{sky.sunColor.r, sky.sunColor.g, sky.sunColor.b};
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Vec3 d =
                skyDirection({(static_cast<float>(x) + 0.5f) / static_cast<float>(image.width),
                              (static_cast<float>(y) + 0.5f) / static_cast<float>(image.height)});
            Vec3 c;
            if (d.y >= 0.0f) {
                c = lerp(horizon, zenith, std::pow(d.y, 0.5f));
            } else {
                const float t = std::clamp(-d.y / 0.12f, 0.0f, 1.0f);
                c = lerp(horizon, ground, t * t * (3.0f - 2.0f * t));
            }
            if (hasSun) {
                const float cosAngle = dot(d, toSun);
                // A soft glow around the sun, then the disk itself.
                c += sunColor * (0.6f * std::pow(std::max(cosAngle, 0.0f), 256.0f) * sky.intensity);
                if (cosAngle > cosOuter) {
                    const float edge =
                        cosInner > cosOuter
                            ? std::clamp((cosAngle - cosOuter) / (cosInner - cosOuter), 0.0f, 1.0f)
                            : 1.0f;
                    c = lerp(c, sunColor * sky.sunIntensity, edge);
                }
            }
            const std::size_t i =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) +
                 static_cast<std::size_t>(x)) *
                3;
            image.rgb[i] = c.x;
            image.rgb[i + 1] = c.y;
            image.rgb[i + 2] = c.z;
        }
    }
    return image;
}

std::optional<SkyImage> decodeSkyImage(std::span<const char> bytes) {
    if (bytes.empty()) {
        return std::nullopt;
    }
    const auto* data = reinterpret_cast<const stbi_uc*>(bytes.data());
    const int size = static_cast<int>(bytes.size());
    int w = 0;
    int h = 0;
    int channels = 0;
    SkyImage image;
    if (stbi_is_hdr_from_memory(data, size) != 0) {
        float* pixels = stbi_loadf_from_memory(data, size, &w, &h, &channels, 3);
        if (pixels == nullptr) {
            return std::nullopt;
        }
        image.rgb.assign(pixels,
                         pixels + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3);
        stbi_image_free(pixels);
    } else {
        stbi_uc* pixels = stbi_load_from_memory(data, size, &w, &h, &channels, 3);
        if (pixels == nullptr) {
            return std::nullopt;
        }
        const std::size_t count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3;
        image.rgb.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            image.rgb[i] = toLinear(static_cast<float>(pixels[i]) / 255.0f);
        }
        stbi_image_free(pixels);
    }
    image.width = w;
    image.height = h;
    return image;
}

EnvironmentData buildEnvironment(const SkyImage& sky, float rotationDegrees, int maxWidth) {
    EnvironmentData env;
    if (!sky.valid()) {
        return env;
    }
    // A power-of-two width keeps every level's texels lined up.
    int width = 8;
    while (width * 2 <= std::min(sky.width, std::max(maxWidth, 8))) {
        width *= 2;
    }
    env.levels.push_back(resample(sky, width, rotationDegrees / 360.0f));
    while (env.levels.back().width > 8) {
        env.levels.push_back(halve(env.levels.back()));
    }

    // Project a small level onto spherical harmonics, weighting texels by the
    // solid angle they cover, then convolve with a cosine lobe (Ramamoorthi
    // and Hanrahan): band factors pi, 2pi/3, pi/4, divided by pi.
    const SkyImage& small = env.levels[std::min<std::size_t>(env.levels.size() - 1, 2)];
    std::array<Vec3, 9> sh{};
    const float dPhi = 2.0f * kPi / static_cast<float>(small.width);
    const float dTheta = kPi / static_cast<float>(small.height);
    for (int y = 0; y < small.height; ++y) {
        const float theta = (static_cast<float>(y) + 0.5f) * dTheta;
        const float solidAngle = dPhi * dTheta * std::sin(theta);
        for (int x = 0; x < small.width; ++x) {
            const Vec3 d =
                skyDirection({(static_cast<float>(x) + 0.5f) / static_cast<float>(small.width),
                              (static_cast<float>(y) + 0.5f) / static_cast<float>(small.height)});
            const auto basis = shBasis(d);
            const Vec3 radiance = small.at(x, y);
            for (std::size_t i = 0; i < 9; ++i) {
                sh[i] += radiance * (basis[i] * solidAngle);
            }
        }
    }
    constexpr std::array<float, 9> kBand{1.0f,  2.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f, 0.25f,
                                         0.25f, 0.25f,       0.25f,       0.25f};
    for (std::size_t i = 0; i < 9; ++i) {
        env.irradiance[i] = sh[i] * kBand[i];
    }
    return env;
}

Vec3 irradianceAt(const std::array<Vec3, 9>& irradiance, Vec3 normal) {
    const auto basis = shBasis(normalize(normal));
    Vec3 sum;
    for (std::size_t i = 0; i < 9; ++i) {
        sum += irradiance[i] * basis[i];
    }
    return max(sum, Vec3{});
}

Vec3 sampleEnvironment(const EnvironmentData& environment, Vec3 direction, float level) {
    if (environment.levels.empty()) {
        return {};
    }
    const float top = static_cast<float>(environment.levels.size() - 1);
    const float l = std::clamp(level, 0.0f, top);
    const auto lo = static_cast<std::size_t>(std::floor(l));
    const std::size_t hi = std::min(lo + 1, environment.levels.size() - 1);
    const Vec2 uv = skyUv(direction);
    const Vec3 a = bilinear(environment.levels[lo], uv);
    if (hi == lo) {
        return a;
    }
    return lerp(a, bilinear(environment.levels[hi], uv), l - static_cast<float>(lo));
}

std::array<Vec3, 9> hemisphereIrradiance(Color ambient) {
    // ambient * (0.65 + 0.35 y): a constant and a linear term in y.
    const Vec3 a{ambient.r, ambient.g, ambient.b};
    std::array<Vec3, 9> sh{};
    sh[0] = a * (0.65f / 0.282095f);
    sh[1] = a * (0.35f / 0.488603f);
    return sh;
}

} // namespace splitter
