#include "render/TerrainScene.hpp"

#include "splitter/ecs/World.hpp"
#include "splitter/physics/Physics.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/render/RenderSystem3D.hpp"
#include "terrain/TerrainDetail.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace splitter::detail {

namespace {

/// A cell may cover this many pixels before a tile is drawn finer.
constexpr float kCellPixels = 10.0f;
constexpr int kMaxStep = 16;

/// Calls fn for each of a terrain's descendants, parents and earlier siblings first.
template <typename Fn> void eachBelow(World& world, Entity entity, const Fn& fn) {
    for (const Entity child : world.childrenOf(entity)) {
        if (world.has<Terrain>(child)) {
            continue; // its layers are its own
        }
        fn(child);
        eachBelow(world, child, fn);
    }
}

float distanceTo(const Aabb& box, Vec3 point) {
    return length(max(max(box.min - point, point - box.max), Vec3{}));
}

/// The samples a tile's mesh uses along one axis: every `step`, and the last.
std::vector<int> stepsAlong(int first, int last, int step) {
    std::vector<int> at;
    for (int i = first; i < last; i += step) {
        at.push_back(i);
    }
    at.push_back(last);
    return at;
}

} // namespace

struct TerrainScene::View {
    Renderer3D& renderer;
    RenderAssets3D& assets;
    float alpha;
    float shadowDistance;
    Frustum frustum;
    Vec3 eye;
    /// Pixels a 1 m wide thing covers: at any distance, or 1 m away in perspective.
    float pixelsPerMeter;
    bool perspective;
    Vec3 wind;
};

bool drawnWithTerrain(const World& world, Entity entity) {
    return world.has<Terrain>(entity) || world.has<TerrainLayer>(entity) ||
           world.has<Foliage>(entity);
}

MeshData terrainTileMesh(const TerrainData& data, int holes, int tileX, int tileZ, int step,
                         const TerrainRule* rule) {
    const TerrainData::Cells cells = data.tileCells(tileX, tileZ);
    const std::vector<int> xs = stepsAlong(cells.x0, cells.x1, step);
    const std::vector<int> zs = stepsAlong(cells.z0, cells.z1, step);
    const std::size_t columns = xs.size();
    MeshData mesh;
    mesh.vertices.reserve(columns * zs.size() + 2 * (columns + zs.size()));
    for (const int z : zs) {
        for (const int x : xs) {
            Vertex3D v;
            v.position = data.position(x, z);
            v.normal = data.normal(x, z);
            v.uv.x = rule == nullptr
                         ? 1.0f
                         : rule->strength(rule->mask < 0 ? 1.0f : data.mask(rule->mask, x, z),
                                          v.normal, v.position.y);
            mesh.vertices.push_back(v);
        }
    }
    const auto index = [&](std::size_t x, std::size_t z) {
        return static_cast<std::uint32_t>(z * columns + x);
    };
    const auto solid = [&](std::size_t x, std::size_t z) {
        return data.mask(holes, xs[x], zs[z]) <= 0.5f;
    };
    // Where a layer does not show, drawing it would light every pixel for nothing.
    const auto shows = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        return mesh.vertices[a].uv.x > 0.0f || mesh.vertices[b].uv.x > 0.0f ||
               mesh.vertices[c].uv.x > 0.0f;
    };
    const auto add = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        if (shows(a, b, c)) {
            mesh.indices.insert(mesh.indices.end(), {a, b, c});
        }
    };
    for (std::size_t z = 0; z + 1 < zs.size(); ++z) {
        for (std::size_t x = 0; x + 1 < columns; ++x) {
            if (!solid(x, z) || !solid(x + 1, z + 1)) {
                continue;
            }
            // Split like TerrainData::heightAt.
            if (solid(x, z + 1)) {
                add(index(x, z), index(x, z + 1), index(x + 1, z + 1));
            }
            if (solid(x + 1, z)) {
                add(index(x, z), index(x + 1, z + 1), index(x + 1, z));
            }
        }
    }

    // The hanging edge: as deep as neighboring samples differ in height there,
    // which is more than a coarser neighbor can be off by.
    const auto skirt = [&](auto at, std::size_t count) {
        float depth = data.cellSize() * 0.1f;
        for (std::size_t i = 0; i + 1 < count; ++i) {
            depth = std::max(depth, std::abs(mesh.vertices[at(i)].position.y -
                                             mesh.vertices[at(i + 1)].position.y));
        }
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        for (std::size_t i = 0; i < count; ++i) {
            Vertex3D v = mesh.vertices[at(i)];
            v.position.y -= depth;
            mesh.vertices.push_back(v);
        }
        for (std::size_t i = 0; i + 1 < count; ++i) {
            const auto low = first + static_cast<std::uint32_t>(i);
            add(at(i), low, low + 1);
            add(at(i), low + 1, at(i + 1));
        }
    };
    if (!data.tileHasHoles(holes, tileX, tileZ)) {
        // Walked so that the outside of the tile is each wall's front.
        const std::size_t right = columns - 1;
        const std::size_t bottom = zs.size() - 1;
        skirt([&](std::size_t i) { return index(i, bottom); }, columns);
        skirt([&](std::size_t i) { return index(right - i, 0); }, columns);
        skirt([&](std::size_t i) { return index(right, bottom - i); }, zs.size());
        skirt([&](std::size_t i) { return index(0, i); }, zs.size());
    }
    mesh.computeBounds();
    return mesh;
}

const Aabb& TerrainScene::boundsOf(Tile& tile, const TerrainData& data, int x, int z) {
    if (const std::uint64_t id = data.surfaceId(x, z); tile.boundsId != id) {
        tile.boundsId = id;
        tile.bounds = data.tileBounds(x, z);
    }
    return tile.bounds;
}

void TerrainScene::draw(World& world, Renderer3D& renderer, RenderAssets3D& assets, float alpha,
                        float shadowDistance) {
    const View3D& camera = renderer.view();
    const Mat4& projection = camera.projection;
    View view{renderer,
              assets,
              alpha,
              shadowDistance,
              Frustum::fromMatrix(renderer.viewProjection()),
              camera.eye,
              std::abs(projection.at(1, 1)) * renderer.outputSize().y * 0.5f,
              projection.at(3, 3) == 0.0f,
              {}};
    bool haveWind = false;
    world.each<Environment>([&](Entity, Environment& environment) {
        if (!haveWind) {
            view.wind = environment.wind;
            haveWind = true;
        }
    });
    if (!haveWind) {
        view.wind = Environment{}.wind;
    }
    for (auto& [id, tiles] : m_terrains) {
        for (Tile& tile : tiles) {
            tile.seen = false;
        }
    }
    for (auto& [id, tiles] : m_foliage) {
        for (auto& [index, plants] : tiles) {
            plants.seen = false;
        }
    }
    for (const Entity terrain : world.query<TerrainGround, Terrain, Transform3D>()) {
        drawGround(world, terrain, view);
        const auto plant = [&](Entity e) {
            if (world.has<Foliage>(e)) {
                drawFoliage(world, terrain, e, view);
            }
        };
        plant(terrain);
        eachBelow(world, terrain, plant);
    }
    // Let go of what was not drawn: gone, or too far away.
    std::erase_if(m_terrains, [](auto& item) {
        bool used = false;
        for (Tile& tile : item.second) {
            if (tile.seen) {
                used = true;
            } else {
                tile.surfaces.clear();
            }
        }
        return !used;
    });
    std::erase_if(m_foliage, [](auto& item) {
        std::erase_if(item.second, [](const auto& tile) { return !tile.second.seen; });
        return item.second.empty();
    });
}

void TerrainScene::drawGround(World& world, Entity entity, const View& view) {
    const Terrain& terrain = *world.get<Terrain>(entity);
    const TerrainData& data = world.get<TerrainGround>(entity)->data;
    const auto* own = world.get<MeshRenderer>(entity);
    if (own == nullptr || !own->visible) {
        return;
    }
    struct Layer {
        std::uint64_t key;
        bool ruled = false;
        TerrainRule rule;
        std::uint64_t ruleId = 0;
        Material3D material;
    };
    std::vector<Layer> layers{
        {entity.toBits(), false, {}, 0, materialOf(*own, nullptr, view.assets)}};
    eachBelow(world, entity, [&](Entity e) {
        const auto* layer = world.get<TerrainLayer>(e);
        const auto* look = world.get<MeshRenderer>(e);
        if (layer == nullptr || look == nullptr || !look->visible) {
            return;
        }
        const TerrainRule rule = ruleOf(*layer, data);
        if (rule.never) {
            return;
        }
        IdHash id;
        id.add(rule.mask).add(rule.minSlope).add(rule.maxSlope).add(rule.slopeFade);
        id.add(rule.minHeight).add(rule.maxHeight).add(rule.heightFade);
        layers.push_back(
            {e.toBits(), true, rule, id.value(), materialOf(*look, nullptr, view.assets)});
    });

    const Mat4 matrix = blendedMatrix(world, entity, view.alpha);
    const Vec3 scale = world.get<Transform3D>(entity)->scale;
    const float cell = data.cellSize() * std::max(std::abs(scale.x), std::abs(scale.z));
    const int holes = data.maskIndex(terrain.holes);
    std::vector<Tile>& tiles = m_terrains[entity.toBits()];
    const auto count =
        static_cast<std::size_t>(data.tilesX()) * static_cast<std::size_t>(data.tilesZ());
    if (tiles.size() != count) {
        tiles.clear();
        tiles.resize(count);
    }
    for (int z = 0; z < data.tilesZ(); ++z) {
        for (int x = 0; x < data.tilesX(); ++x) {
            Tile& tile =
                tiles[static_cast<std::size_t>(z) * static_cast<std::size_t>(data.tilesX()) +
                      static_cast<std::size_t>(x)];
            const Aabb box = transformAabb(matrix, boundsOf(tile, data, x, z));
            const float away = distanceTo(box, view.eye);
            if (!view.frustum.intersects(box)) {
                // Out of sight, but its shadow may not be; keep it a while longer in case.
                tile.seen = away < view.shadowDistance * 4.0f + 100.0f;
                if (away > view.shadowDistance * 2.0f + 50.0f) {
                    continue;
                }
            }
            tile.seen = true;

            int step = 1;
            if (!data.tileHasHoles(holes, x, z)) {
                const float pixels =
                    cell * view.pixelsPerMeter / (view.perspective ? std::max(away, 0.01f) : 1.0f);
                const float wanted = kCellPixels / std::max(terrain.detail, 0.01f);
                while (step < kMaxStep && pixels * static_cast<float>(step * 2) <= wanted) {
                    step *= 2;
                }
            }

            // Build what changed, and find the top layer that hides all below it.
            const std::uint64_t shape = data.surfaceId(x, z);
            std::size_t bottom = 0;
            std::vector<Surface*> surfaces;
            for (std::size_t i = 0; i < layers.size(); ++i) {
                const Layer& layer = layers[i];
                IdHash id;
                id.add(shape).add(step).add(data.maskId(holes, x, z));
                id.add(layer.ruleId).add(data.maskId(layer.rule.mask, x, z));
                Surface& surface = tile.surfaces[layer.key];
                if (surface.id != id.value()) {
                    surface.id = id.value();
                    MeshData mesh;
                    if (!layer.ruled || layer.rule.mask < 0 ||
                        !data.maskEmpty(layer.rule.mask, x, z)) {
                        mesh = terrainTileMesh(data, holes, x, z, step,
                                               layer.ruled ? &layer.rule : nullptr);
                    }
                    const auto shows = [](const Vertex3D& v) { return v.uv.x > 0.0f; };
                    const auto covers = [](const Vertex3D& v) { return v.uv.x >= 0.999f; };
                    surface.empty =
                        mesh.indices.empty() || std::ranges::none_of(mesh.vertices, shows);
                    surface.full = !surface.empty && std::ranges::all_of(mesh.vertices, covers);
                    surface.mesh = Mesh{};
                    if (!surface.empty) {
                        surface.mesh = view.renderer.createMesh(std::move(mesh));
                        ++m_meshesBuilt;
                    }
                }
                surface.seen = true;
                surfaces.push_back(&surface);
                if (surface.full) {
                    bottom = i;
                }
            }
            int order = 0;
            for (std::size_t i = bottom; i < layers.size(); ++i) {
                if (!surfaces[i]->empty) {
                    Material3D material = layers[i].material;
                    material.groundLayer = order;
                    material.groundSides = terrain.cliffTextures;
                    material.castShadows = own->castShadows && order == 0;
                    view.renderer.draw(surfaces[i]->mesh, matrix, material);
                    ++order;
                }
            }
            std::erase_if(tile.surfaces, [](auto& item) {
                return !std::exchange(item.second.seen, false); // a layer that was removed
            });
        }
    }
}

void TerrainScene::drawFoliage(World& world, Entity terrainEntity, Entity entity,
                               const View& view) {
    const Foliage& foliage = *world.get<Foliage>(entity);
    const auto* look = world.get<MeshRenderer>(entity);
    if (look == nullptr || !look->visible || foliage.density <= 0.0f) {
        return;
    }
    const Model* model = view.assets.model(look->mesh);
    if (model == nullptr) {
        return;
    }
    const TerrainData& data = world.get<TerrainGround>(terrainEntity)->data;
    Transform3D place = *world.get<Transform3D>(terrainEntity);
    const Mat4 matrix = blendedMatrix(world, terrainEntity, view.alpha);
    decompose(matrix, place.position, place.rotation, place.scale);
    const Vec3 scale = world.get<Transform3D>(terrainEntity)->scale;
    const int holes = data.maskIndex(world.get<Terrain>(terrainEntity)->holes);
    const Material3D material = materialOf(*look, model, view.assets);
    Scatter3D scatter;
    scatter.root = Mat4::trs(place.position, place.rotation, {1.0f, 1.0f, 1.0f});
    scatter.sway = view.wind * (foliage.sway / 10.0f);
    // The shader needs only fractions of the gusts, so keep the number small.
    scatter.time =
        static_cast<float>(std::fmod(view.assets.time(), 20.0 * 3.14159265358979 * 10.0));
    scatter.fadeEnd = std::max(foliage.drawDistance, 0.0f);
    scatter.fadeStart = scatter.fadeEnd * 0.8f;
    if (scatter.fadeEnd <= 0.0f) {
        return;
    }

    // Plants that nothing runs into may be thinned out.
    const float share =
        world.has<Collider>(entity) ? 1.0f : clamp(view.renderer.quality().foliage, 0.0f, 1.0f);

    std::vector<Tile>& tiles = m_terrains[terrainEntity.toBits()];
    tiles.resize(static_cast<std::size_t>(data.tilesX()) * static_cast<std::size_t>(data.tilesZ()));
    auto& mine = m_foliage[entity.toBits()];
    for (int z = 0; z < data.tilesZ(); ++z) {
        for (int x = 0; x < data.tilesX(); ++x) {
            const int index = z * data.tilesX() + x;
            Tile& tile = tiles[static_cast<std::size_t>(index)];
            const Aabb box = transformAabb(matrix, boundsOf(tile, data, x, z));
            const float away = distanceTo(box, view.eye);
            const auto known = mine.find(index);
            if (away >= scatter.fadeEnd) {
                if (known != mine.end()) {
                    known->second.seen = away < scatter.fadeEnd * 1.25f; // for the way back
                }
                continue;
            }
            Plants& plants = known != mine.end() ? known->second : mine[index];
            plants.seen = true;
            tile.seen = true;
            IdHash id;
            id.add(foliageId(data, foliage, holes, x, z)).add(scale).add(look->offset);
            id.add(foliage.colorVariation).add(share);
            if (plants.id != id.value()) {
                plants.id = id.value();
                std::vector<Instance3D> copies;
                for (const FoliageCopy& copy : foliageOn(data, foliage, holes, x, z)) {
                    // Any digits of `random` will do but the first, which pick the shade.
                    if (share < 1.0f && std::fmod(copy.random * 61.0f, 1.0f) >= share) {
                        continue;
                    }
                    const float shade =
                        std::max(1.0f + (copy.random * 2.0f - 1.0f) * foliage.colorVariation, 0.0f);
                    copies.push_back({copyMatrix(copy, scale) * Mat4::translation(look->offset),
                                      {shade, shade, shade, 1.0f}});
                }
                plants.copies = view.renderer.createInstances(std::move(copies));
                ++m_foliageBuilt;
            }
            view.renderer.drawScattered(*model, plants.copies, scatter, material);
        }
    }
}

} // namespace splitter::detail
