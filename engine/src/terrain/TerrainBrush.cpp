#include "splitter/terrain/TerrainBrush.hpp"

#include "terrain/TerrainDetail.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace splitter {

float TerrainBrush::weight(float x, float z) const {
    const float d = std::hypot(x - center.x, z - center.y);
    if (radius <= 0.0f || d >= radius) {
        return 0.0f;
    }
    const float core = radius * clamp(hardness, 0.0f, 1.0f);
    if (d <= core) {
        return 1.0f;
    }
    const float t = (radius - d) / (radius - core);
    return t * t * (3.0f - 2.0f * t);
}

PlacedBrush placeBrush(const Transform3D& terrain, Vec3 point, float radius, float hardness) {
    PlacedBrush placed;
    placed.point = transformPoint(inverse(terrain.matrix()), point);
    placed.brush.center = {placed.point.x, placed.point.z};
    const float across = (std::abs(terrain.scale.x) + std::abs(terrain.scale.z)) * 0.5f;
    placed.brush.radius = radius / std::max(across, 1e-6f);
    placed.brush.hardness = hardness;
    placed.up = std::max(std::abs(terrain.scale.y), 1e-6f);
    return placed;
}

namespace terrain {

namespace {

/// Calls fn(x, z, weight) for every sample under the brush.
template <typename Fn> void under(const TerrainData& data, const TerrainBrush& brush, Fn fn) {
    const Vec2 low = data.toGrid(brush.center.x - brush.radius, brush.center.y - brush.radius);
    const Vec2 high = data.toGrid(brush.center.x + brush.radius, brush.center.y + brush.radius);
    const auto first = [](float v, int max) {
        return static_cast<int>(std::ceil(clamp(v, 0.0f, static_cast<float>(max) + 1.0f)));
    };
    const auto last = [](float v, int max) {
        return static_cast<int>(std::floor(clamp(v, -1.0f, static_cast<float>(max))));
    };
    for (int z = first(low.y, data.cellsZ()); z <= last(high.y, data.cellsZ()); ++z) {
        for (int x = first(low.x, data.cellsX()); x <= last(high.x, data.cellsX()); ++x) {
            const Vec3 p = data.position(x, z);
            if (const float w = brush.weight(p.x, p.z); w > 0.0f) {
                fn(x, z, w);
            }
        }
    }
}

/// Smooth noise in -1..1 with bumps about one unit apart.
float valueNoise(float x, float z, int seed) {
    const float fx = std::floor(x);
    const float fz = std::floor(z);
    const int ix = static_cast<int>(fx);
    const int iz = static_cast<int>(fz);
    const auto ease = [](float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const float tx = ease(x - fx);
    const float tz = ease(z - fz);
    const auto at = [&](int dx, int dz) { return detail::hashedRandom(ix + dx, iz + dz, seed, 9); };
    return lerp(lerp(at(0, 0), at(1, 0), tx), lerp(at(0, 1), at(1, 1), tx), tz) * 2.0f - 1.0f;
}

} // namespace

void raise(TerrainData& data, const TerrainBrush& brush, float amount) {
    under(data, brush,
          [&](int x, int z, float w) { data.setHeight(x, z, data.height(x, z) + amount * w); });
}

void level(TerrainData& data, const TerrainBrush& brush, float height, float strength) {
    under(data, brush, [&](int x, int z, float w) {
        data.setHeight(x, z,
                       lerp(data.height(x, z), height, w * clamp(strength, 0.0f, 1.0f)));
    });
}

void smooth(TerrainData& data, const TerrainBrush& brush, float strength) {
    const TerrainData before = data; // cheap: tiles are shared until written
    under(data, brush, [&](int x, int z, float w) {
        float sum = 0.0f;
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dx = -1; dx <= 1; ++dx) {
                sum += before.height(x + dx, z + dz);
            }
        }
        data.setHeight(x, z,
                       lerp(before.height(x, z), sum / 9.0f, w * clamp(strength, 0.0f, 1.0f)));
    });
}

void roughen(TerrainData& data, const TerrainBrush& brush, float amount, float size, int seed) {
    const float frequency = 1.0f / std::max(size, 0.01f);
    under(data, brush, [&](int x, int z, float w) {
        const Vec3 p = data.position(x, z);
        float sum = 0.0f;
        float share = 0.5f;
        float f = frequency;
        for (int octave = 0; octave < 4; ++octave) {
            sum += valueNoise(p.x * f, p.z * f, seed + octave * 101) * share;
            share *= 0.5f;
            f *= 2.0f;
        }
        data.setHeight(x, z, p.y + sum * amount * w);
    });
}

void paint(TerrainData& data, std::string_view mask, const TerrainBrush& brush, float value,
           float strength) {
    const int index = data.addMask(mask);
    under(data, brush, [&](int x, int z, float w) {
        const float now = data.mask(index, x, z);
        float next = lerp(now, value, w * clamp(strength, 0.0f, 1.0f));
        // Masks have 255 steps: always take at least one, or soft strokes would stall.
        constexpr float kStep = 1.0f / 255.0f;
        if (std::abs(next - now) < kStep && std::abs(value - now) > kStep * 0.5f &&
            w * strength > 0.02f) {
            next = now + (value > now ? kStep : -kStep);
        }
        data.setMask(index, x, z, next);
    });
}

} // namespace terrain
} // namespace splitter
