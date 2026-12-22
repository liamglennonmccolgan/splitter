#include "splitter/terrain/Terrain.hpp"

#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/World.hpp"
#include "terrain/TerrainDetail.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

void registerTerrainComponents(ComponentRegistry& registry) {
    registry.add<Terrain>("Terrain")
        .field("file", &Terrain::file)
        .field("holes", &Terrain::holes)
        .field("detail", &Terrain::detail);
    registry.add<TerrainLayer>("TerrainLayer")
        .field("mask", &TerrainLayer::mask)
        .angle("minSlope", &TerrainLayer::minSlope)
        .angle("maxSlope", &TerrainLayer::maxSlope)
        .angle("slopeFade", &TerrainLayer::slopeFade)
        .field("minHeight", &TerrainLayer::minHeight)
        .field("maxHeight", &TerrainLayer::maxHeight)
        .field("heightFade", &TerrainLayer::heightFade);
    registry.add<Foliage>("Foliage")
        .field("mask", &Foliage::mask)
        .field("avoid", &Foliage::avoid)
        .field("density", &Foliage::density)
        .field("scale", &Foliage::scale)
        .field("randomTurn", &Foliage::randomTurn)
        .field("align", &Foliage::align)
        .field("offset", &Foliage::offset)
        .angle("minSlope", &Foliage::minSlope)
        .angle("maxSlope", &Foliage::maxSlope)
        .angle("slopeFade", &Foliage::slopeFade)
        .field("minHeight", &Foliage::minHeight)
        .field("maxHeight", &Foliage::maxHeight)
        .field("heightFade", &Foliage::heightFade)
        .field("drawDistance", &Foliage::drawDistance)
        .field("sway", &Foliage::sway)
        .field("colorVariation", &Foliage::colorVariation)
        .field("seed", &Foliage::seed);
    registry.add<SplineTerrain>("SplineTerrain")
        .field("spline", &SplineTerrain::spline)
        .field("width", &SplineTerrain::width)
        .field("falloff", &SplineTerrain::falloff)
        .field("offset", &SplineTerrain::offset)
        .field("mode", &SplineTerrain::mode)
        .field("fill", &SplineTerrain::fill)
        .field("paint", &SplineTerrain::paint)
        .field("clear", &SplineTerrain::clear);
}

Entity terrainOf(World& world, Entity entity) {
    for (Entity e = entity; e.valid(); e = world.parentOf(e)) {
        if (world.has<Terrain>(e)) {
            return e;
        }
    }
    return kNullEntity;
}

namespace {

/// 1 between `low` and `high`, fading to 0 over `fade` outside them.
float band(float value, float low, float high, float fade) {
    if (value >= low && value <= high) {
        return 1.0f;
    }
    const float outside = value < low ? low - value : value - high;
    return fade > 1e-6f ? std::max(1.0f - outside / fade, 0.0f) : 0.0f;
}

template <typename Component> TerrainRule makeRule(const Component& c, const TerrainData& data) {
    TerrainRule rule;
    rule.mask = data.maskIndex(c.mask);
    rule.never = !c.mask.empty() && rule.mask < 0;
    rule.minSlope = c.minSlope;
    rule.maxSlope = c.maxSlope;
    rule.slopeFade = c.slopeFade;
    rule.minHeight = c.minHeight;
    rule.maxHeight = c.maxHeight;
    rule.heightFade = c.heightFade;
    return rule;
}

} // namespace

float TerrainRule::strength(float maskValue, Vec3 normal, float height) const {
    if (never || maskValue <= 0.0f) {
        return 0.0f;
    }
    const float slope = std::acos(clamp(normal.y, 0.0f, 1.0f));
    return maskValue * band(slope, minSlope, maxSlope, slopeFade) *
           band(height, minHeight, maxHeight, heightFade);
}

float TerrainRule::at(const TerrainData& data, int x, int z) const {
    return strength(mask < 0 ? 1.0f : data.mask(mask, x, z), data.normal(x, z), data.height(x, z));
}

TerrainRule ruleOf(const TerrainLayer& layer, const TerrainData& data) {
    return makeRule(layer, data);
}

TerrainRule ruleOf(const Foliage& foliage, const TerrainData& data) {
    return makeRule(foliage, data);
}

// --- Asking about the ground ---------------------------------------------------------------

std::optional<TerrainHit> raycastTerrain(World& world, const Ray& ray, float maxDistance) {
    std::optional<TerrainHit> best;
    const Vec3 direction = normalize(ray.direction);
    world.each<TerrainGround, Terrain, Transform3D>(
        [&](Entity e, TerrainGround& ground, Terrain& terrain, Transform3D& t) {
            const Mat4 toWorld = t.matrix();
            const Mat4 toLocal = inverse(toWorld);
            // The local direction is not normalized, so distances stay in world meters.
            const Ray local{transformPoint(toLocal, ray.origin),
                            transformDirection(toLocal, direction)};
            const auto hit = ground.data.raycast(local, best ? best->distance : maxDistance,
                                                 ground.data.maskIndex(terrain.holes));
            if (!hit) {
                return;
            }
            const Vec3 at = local.at(*hit);
            best = TerrainHit{e, transformPoint(toWorld, at),
                              normalize(transformDirection(transpose(toLocal),
                                                           ground.data.normalAt(at.x, at.z))),
                              *hit};
        });
    return best;
}

std::optional<TerrainHit> terrainAt(World& world, Vec3 point) {
    std::optional<TerrainHit> best;
    const auto keep = [&](const TerrainHit& hit) {
        if (!best || hit.position.y > best->position.y) {
            best = hit;
            best->distance = std::abs(point.y - hit.position.y);
        }
    };
    std::vector<Entity> tilted;
    world.each<TerrainGround, Terrain, Transform3D>(
        [&](Entity e, TerrainGround& ground, Terrain& terrain, Transform3D& t) {
            if (rotate(t.rotation, kUp).y < 0.99999f) {
                tilted.push_back(e);
                return;
            }
            // Upright: look it up directly.
            const Mat4 toWorld = t.matrix();
            const Mat4 toLocal = inverse(toWorld);
            const Vec3 p = transformPoint(toLocal, point);
            const TerrainData& data = ground.data;
            if (!data.covers(p.x, p.z) ||
                detail::isHole(data, data.maskIndex(terrain.holes), p.x, p.z)) {
                return;
            }
            keep({e, transformPoint(toWorld, {p.x, data.heightAt(p.x, p.z), p.z}),
                  normalize(transformDirection(transpose(toLocal), data.normalAt(p.x, p.z)))});
        });
    for (const Entity e : tilted) {
        const Terrain& terrain = *world.get<Terrain>(e);
        const TerrainData& data = world.get<TerrainGround>(e)->data;
        const Mat4 toWorld = world.get<Transform3D>(e)->matrix();
        const Mat4 toLocal = inverse(toWorld);
        const Aabb box = transformAabb(toWorld, detail::groundBounds(data));
        const Ray down{transformPoint(toLocal, {point.x, box.max.y + 1.0f, point.z}),
                       transformDirection(toLocal, -kUp)};
        if (const auto hit = data.raycast(down, box.max.y - box.min.y + 2.0f,
                                          data.maskIndex(terrain.holes))) {
            const Vec3 at = down.at(*hit);
            keep({e, transformPoint(toWorld, at),
                  normalize(transformDirection(transpose(toLocal), data.normalAt(at.x, at.z)))});
        }
    }
    return best;
}

namespace detail {

Aabb groundBounds(const TerrainData& data) {
    Aabb box;
    for (int z = 0; z < data.tilesZ(); ++z) {
        for (int x = 0; x < data.tilesX(); ++x) {
            const Aabb tile = data.tileBounds(x, z);
            box.add(tile.min);
            box.add(tile.max);
        }
    }
    return box;
}

bool isHole(const TerrainData& data, int holes, float x, float z) {
    if (holes < 0) {
        return false;
    }
    const Vec2 grid = data.toGrid(x, z);
    const int cx = std::clamp(static_cast<int>(grid.x), 0, data.cellsX() - 1);
    const int cz = std::clamp(static_cast<int>(grid.y), 0, data.cellsZ() - 1);
    // The third corner of the triangle this place is in (see TerrainData::heightAt).
    const bool upper = grid.y - static_cast<float>(cz) >= grid.x - static_cast<float>(cx);
    return data.mask(holes, cx, cz) > 0.5f || data.mask(holes, cx + 1, cz + 1) > 0.5f ||
           data.mask(holes, cx + (upper ? 0 : 1), cz + (upper ? 1 : 0)) > 0.5f;
}

} // namespace detail
} // namespace splitter
