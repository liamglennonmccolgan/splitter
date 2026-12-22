#include "splitter/editor/Picking.hpp"

#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/fluid/Fluid.hpp"
#include "splitter/render/Components.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/render/SplineMesh.hpp"
#include "splitter/terrain/Terrain.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace splitter {

namespace {

bool contains(const Rect& r, Vec2 p) {
    return p.x >= r.x && p.x <= r.x + r.w && p.y >= r.y && p.y <= r.y + r.h;
}

/// The space a Water, the block of a Fluid, or a FluidDrain takes up around its entity.
std::optional<Aabb> liquidBox(World& world, Entity entity) {
    if (const auto* water = world.get<Water>(entity)) {
        const Vec2 half = water->size * 0.5f;
        return Aabb{{-half.x, -water->depth, -half.y}, {half.x, 0.0f, half.y}};
    }
    Vec3 size;
    if (const auto* fluid = world.get<Fluid>(entity)) {
        size = fluid->size;
    } else if (const auto* drain = world.get<FluidDrain>(entity)) {
        size = drain->size;
    }
    if (size.x <= 0.0f || size.y <= 0.0f) {
        return std::nullopt;
    }
    return Aabb{size * -0.5f, size * 0.5f};
}

Rect marker2D(Vec2 position, float size) {
    return {position.x - size * 0.5f, position.y - size * 0.5f, size, size};
}

} // namespace

std::optional<Rect> bounds2D(World& world, Entity entity, float markerSize) {
    const auto* t = world.get<Transform2D>(entity);
    if (t == nullptr) {
        return std::nullopt;
    }
    if (const auto* sprite = world.get<Sprite>(entity)) {
        const Vec2 size{sprite->size.x * std::abs(t->scale.x),
                        sprite->size.y * std::abs(t->scale.y)};
        return Rect{t->position.x - size.x * sprite->pivot.x,
                    t->position.y - size.y * sprite->pivot.y, size.x, size.y};
    }
    if (const auto* map = world.get<Tilemap>(entity)) {
        std::size_t columns = 0;
        for (const auto& row : map->rows) {
            columns = std::max(columns, row.size());
        }
        const float w = static_cast<float>(columns) * map->tileSize;
        const float h = static_cast<float>(map->rows.size()) * map->tileSize;
        // The transform is the map's top-left corner.
        return Rect{t->position.x, t->position.y - h, w, h};
    }
    if (const auto box = liquidBox(world, entity)) {
        const Vec2 scale{std::abs(t->scale.x), std::abs(t->scale.y)};
        return Rect{t->position.x + box->min.x * scale.x, t->position.y + box->min.y * scale.y,
                    (box->max.x - box->min.x) * scale.x, (box->max.y - box->min.y) * scale.y};
    }
    return marker2D(t->position, markerSize);
}

Entity pick2D(World& world, Vec2 point, float markerSize) {
    Entity best = kNullEntity;
    // Markers rank above everything, then sprites and tilemaps by layer; ties go
    // to the later entity, which draws on top.
    auto bestRank = std::numeric_limits<long long>::min();
    for (const Entity e : world.entities()) {
        const auto bounds = bounds2D(world, e, markerSize);
        if (!bounds || !contains(*bounds, point)) {
            continue;
        }
        if (const auto* map = world.get<Tilemap>(e); map != nullptr && map->tileSize > 0.0f) {
            // Only solid tiles count, so the sky inside a level's rectangle stays clickable.
            const int column = static_cast<int>(std::floor((point.x - bounds->x) / map->tileSize));
            const int row =
                static_cast<int>(std::floor((bounds->y + bounds->h - point.y) / map->tileSize));
            if (tileAt(*map, column, row) < 0) {
                continue;
            }
        }
        long long rank = std::numeric_limits<int>::max();
        if (const auto* sprite = world.get<Sprite>(e)) {
            rank = sprite->layer;
        } else if (const auto* map = world.get<Tilemap>(e)) {
            rank = map->layer;
        } else if (const auto* liquid = world.get<LiquidSurface>(e)) {
            // What floats in it or stands behind it is easier to reach than its outline.
            rank = std::numeric_limits<int>::min() + static_cast<long long>(liquid->layer);
        }
        if (rank >= bestRank) {
            bestRank = rank;
            best = e;
        }
    }
    return best;
}

std::optional<Aabb> bounds3D(World& world, Entity entity, const ModelBounds& modelBounds,
                             float markerSize) {
    const auto* t = world.get<Transform3D>(entity);
    if (t == nullptr) {
        return std::nullopt;
    }
    if (const auto* ground = world.get<TerrainGround>(entity)) {
        // Close enough for an outline, and quick on wide terrain.
        constexpr int kSamples = 128;
        const TerrainData& data = ground->data;
        Aabb box;
        for (int z = 0; z <= kSamples; ++z) {
            for (int x = 0; x <= kSamples; ++x) {
                box.add(data.position(data.cellsX() * x / kSamples, data.cellsZ() * z / kSamples));
            }
        }
        return transformAabb(t->matrix(), box);
    }
    if (const auto* mr = world.get<MeshRenderer>(entity)) {
        if (const auto local = modelBounds ? modelBounds(entity) : std::nullopt) {
            Mat4 matrix = t->matrix();
            if (lengthSquared(mr->offset) > 0.0f) {
                matrix = matrix * Mat4::translation(mr->offset);
            }
            return transformAabb(matrix, *local);
        }
    }
    if (const auto box = liquidBox(world, entity)) {
        return transformAabb(t->matrix(), *box);
    }
    const Vec3 half{markerSize * 0.5f, markerSize * 0.5f, markerSize * 0.5f};
    return Aabb{t->position - half, t->position + half};
}

Entity pick3D(World& world, const Ray& ray, const ModelBounds& modelBounds, float markerSize,
              const ExactPick& exact) {
    Entity best = kNullEntity;
    float bestDistance = std::numeric_limits<float>::max();
    if (const auto hit = raycastTerrain(world, ray, bestDistance)) {
        bestDistance = hit->distance;
        best = hit->terrain;
    }
    for (const Entity e : world.entities()) {
        if (world.has<TerrainGround>(e) || world.has<TerrainLayer>(e) || world.has<Foliage>(e)) {
            continue; // picked by the ground's surface, above
        }
        if (world.has<SplineMesh>(e) && world.has<MeshRenderer>(e)) {
            if (const auto hit = exact ? exact(e, ray) : std::nullopt; hit && *hit < bestDistance) {
                bestDistance = *hit;
                best = e;
            }
            continue;
        }
        auto box = bounds3D(world, e, modelBounds, markerSize);
        if (box && world.has<Water>(e) && !world.has<MeshRenderer>(e)) {
            box->min.y = box->max.y - 0.01f; // the surface, so that what is in it can be picked
        }
        if (!box || box->contains(ray.origin)) {
            // Skip boxes around the eye (a ground plane the camera sits inside).
            continue;
        }
        if (const auto hit = intersect(ray, *box); hit && *hit < bestDistance) {
            bestDistance = *hit;
            best = e;
        }
    }
    return best;
}

} // namespace splitter
