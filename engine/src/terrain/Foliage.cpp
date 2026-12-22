// Where foliage grows: a jittered grid of candidate places, thinned by the
// foliage's mask and rules. Every place is decided on its own from its grid
// coordinates, so the arrangement never depends on what is around it.
#include "splitter/terrain/Terrain.hpp"
#include "terrain/TerrainDetail.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

using detail::hashedRandom;

namespace {

/// Closest candidates may be, so a mistyped density cannot hang the game.
constexpr float kMinSpacing = 0.05f;

} // namespace

std::vector<FoliageCopy> foliageOn(const TerrainData& data, const Foliage& foliage, int holes,
                                   int tileX, int tileZ) {
    std::vector<FoliageCopy> copies;
    const TerrainRule rule = ruleOf(foliage, data);
    if (foliage.density <= 0.0f || rule.never ||
        (rule.mask >= 0 && data.maskEmpty(rule.mask, tileX, tileZ))) {
        return copies;
    }
    std::vector<int> avoided;
    for (const std::string& name : foliage.avoid) {
        if (const int mask = data.maskIndex(name); mask >= 0) {
            avoided.push_back(mask);
        }
    }
    const float spacing = std::max(1.0f / std::sqrt(foliage.density), kMinSpacing);
    const TerrainData::Cells cells = data.tileCells(tileX, tileZ);
    const Vec3 low = data.position(cells.x0, cells.z0);
    const Vec3 high = data.position(cells.x1, cells.z1);
    // A copy belongs to the tile it lands in, so look one candidate past each edge.
    const int x0 = static_cast<int>(std::floor(low.x / spacing)) - 1;
    const int z0 = static_cast<int>(std::floor(low.z / spacing)) - 1;
    const int x1 = static_cast<int>(std::ceil(high.x / spacing)) + 1;
    const int z1 = static_cast<int>(std::ceil(high.z / spacing)) + 1;
    const int seed = foliage.seed;
    for (int gz = z0; gz <= z1; ++gz) {
        for (int gx = x0; gx <= x1; ++gx) {
            const float x = (static_cast<float>(gx) + hashedRandom(gx, gz, seed, 1)) * spacing;
            const float z = (static_cast<float>(gz) + hashedRandom(gx, gz, seed, 2)) * spacing;
            if (x < low.x || z < low.z || x >= high.x || z >= high.z) {
                continue;
            }
            const float height = data.heightAt(x, z);
            const Vec3 normal = data.normalAt(x, z);
            float strength =
                rule.strength(rule.mask < 0 ? 1.0f : data.maskAt(rule.mask, x, z), normal, height);
            for (const int mask : avoided) {
                strength *= 1.0f - data.maskAt(mask, x, z);
            }
            if (hashedRandom(gx, gz, seed, 3) >= strength || detail::isHole(data, holes, x, z)) {
                continue;
            }
            FoliageCopy copy;
            const float turn =
                foliage.randomTurn ? hashedRandom(gx, gz, seed, 4) * 2.0f * kPi : 0.0f;
            copy.rotation = Quat::axisAngle(kUp, turn);
            Vec3 up = kUp;
            if (foliage.align != 0.0f) {
                up = normalize(lerp(kUp, normal, clamp(foliage.align, 0.0f, 1.0f)));
                const Vec3 axis = cross(kUp, up);
                if (lengthSquared(axis) > 1e-10f) {
                    const float angle = std::acos(clamp(up.y, -1.0f, 1.0f));
                    copy.rotation = Quat::axisAngle(normalize(axis), angle) * copy.rotation;
                }
            }
            copy.position = Vec3{x, height, z} + up * foliage.offset;
            copy.scale = lerp(foliage.scale.x, foliage.scale.y, hashedRandom(gx, gz, seed, 5));
            copy.random = hashedRandom(gx, gz, seed, 6);
            copies.push_back(copy);
        }
    }
    return copies;
}

std::uint64_t foliageId(const TerrainData& data, const Foliage& f, int holes, int tileX,
                        int tileZ) {
    detail::IdHash hash;
    hash.add(data.surfaceId(tileX, tileZ)).add(data.maskId(holes, tileX, tileZ));
    hash.add(!f.mask.empty() && data.maskIndex(f.mask) < 0);
    hash.add(data.maskId(f.mask.empty() ? -1 : data.maskIndex(f.mask), tileX, tileZ));
    for (const std::string& name : f.avoid) {
        hash.add(data.maskId(data.maskIndex(name), tileX, tileZ));
    }
    hash.add(f.density).add(f.scale).add(f.randomTurn).add(f.align).add(f.offset);
    hash.add(f.minSlope).add(f.maxSlope).add(f.slopeFade);
    hash.add(f.minHeight).add(f.maxHeight).add(f.heightFade).add(f.seed);
    return hash.value();
}

Mat4 copyMatrix(const FoliageCopy& copy, Vec3 terrainScale) {
    return Mat4::trs(mul(copy.position, terrainScale), copy.rotation,
                     {copy.scale, copy.scale, copy.scale});
}

Mat4 foliageRoot(const Transform3D& terrain) {
    return Mat4::trs(terrain.position, terrain.rotation, {1.0f, 1.0f, 1.0f});
}

} // namespace splitter
