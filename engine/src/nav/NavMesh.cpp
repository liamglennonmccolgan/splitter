#include "nav/NavMesh.hpp"

#include "splitter/core/Log.hpp"
#include "splitter/core/Parallel.hpp"
#include "splitter/core/Profiler.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/physics/Physics.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/render/SplineMesh.hpp"
#include "splitter/terrain/Terrain.hpp"
#include "terrain/TerrainDetail.hpp"

#include <DetourCommon.h>
#include <DetourNavMeshBuilder.h>
#include <Recast.h>

#include <algorithm>
#include <cmath>
#include <list>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace splitter::nav {

namespace {

constexpr unsigned short kWalkFlag = 1;
constexpr int kVertsPerPoly = 6;
constexpr int kQueryNodes = 4096;
/// Most memory for tiles that are out of use but may be needed again, in bytes.
constexpr std::size_t kSpareBytes = std::size_t{32} << 20;

/// Routes Recast's build errors to the engine log.
class BuildContext : public rcContext {
public:
    BuildContext() : rcContext(true) {}

protected:
    void doLog(const rcLogCategory category, const char* message, const int /*length*/) override {
        if (category == RC_LOG_ERROR) {
            log::warn("navmesh: {}", message);
        }
    }
};

/// The parts of a static collider that decide its triangles.
struct SourceKey {
    std::string shape;
    Vec3 size;
    float radius = 0.0f;
    float height = 0.0f;
    std::string mesh;
    Vec3 offset;
    Vec3 position;
    Quat rotation;
    Vec3 scale;
    std::uint64_t spline = 0; // splineMeshVersion
    std::uint64_t ground = 0; // of a terrain tile, or the foliage on it
    friend bool operator==(const SourceKey&, const SourceKey&) = default;
};

/// A static collider's triangles in world space.
struct Source {
    SourceKey key;
    std::vector<float> verts;
    std::vector<int> tris;
    Aabb bounds;
};

struct AreaKey {
    Vec3 size;
    float cost = 1.0f;
    bool blocked = false;
    Vec3 position;
    Quat rotation;
    Vec3 scale;
    friend bool operator==(const AreaKey&, const AreaKey&) = default;
};

/// A NavArea's footprint: a convex polygon on the XZ plane plus a height range.
struct Area {
    AreaKey key;
    std::vector<float> verts; // x, y, z per corner (y ignored by Recast)
    float hmin = 0.0f;
    float hmax = 0.0f;
    unsigned char areaId = RC_WALKABLE_AREA;
    Aabb bounds;
};

float cross2(Vec3 o, Vec3 a, Vec3 b) {
    return (a.x - o.x) * (b.z - o.z) - (a.z - o.z) * (b.x - o.x);
}

/// Convex hull of points on the XZ plane (monotone chain), counter-clockwise.
std::vector<Vec3> hullXZ(std::vector<Vec3> points) {
    std::sort(points.begin(), points.end(),
              [](Vec3 a, Vec3 b) { return a.x < b.x || (a.x == b.x && a.z < b.z); });
    if (points.size() < 3) {
        return points;
    }
    std::vector<Vec3> hull(points.size() * 2);
    std::size_t k = 0;
    for (const Vec3& p : points) {
        while (k >= 2 && cross2(hull[k - 2], hull[k - 1], p) <= 0.0f) {
            --k;
        }
        hull[k++] = p;
    }
    for (std::size_t i = points.size() - 1, lower = k + 1; i > 0; --i) {
        const Vec3& p = points[i - 1];
        while (k >= lower && cross2(hull[k - 2], hull[k - 1], p) <= 0.0f) {
            --k;
        }
        hull[k++] = p;
    }
    hull.resize(k - 1);
    return hull;
}

float randomFloat() {
    static std::mt19937 engine{std::random_device{}()};
    return std::uniform_real_distribution<float>(0.0f, 1.0f)(engine);
}

bool operator==(const NavMeshSettings& a, const NavMeshSettings& b) {
    return a.agentRadius == b.agentRadius && a.agentHeight == b.agentHeight &&
           a.maxClimb == b.maxClimb && a.maxSlope == b.maxSlope && a.cellSize == b.cellSize &&
           a.cellHeight == b.cellHeight && a.tileSize == b.tileSize;
}

struct NavMeshDeleter {
    void operator()(dtNavMesh* p) const { dtFreeNavMesh(p); }
};
struct QueryDeleter {
    void operator()(dtNavMeshQuery* p) const { dtFreeNavMeshQuery(p); }
};
struct DetourDeleter {
    void operator()(unsigned char* p) const { dtFree(p); }
};
struct RecastDeleter {
    void operator()(rcHeightfield* p) const { rcFreeHeightField(p); }
    void operator()(rcCompactHeightfield* p) const { rcFreeCompactHeightfield(p); }
    void operator()(rcContourSet* p) const { rcFreeContourSet(p); }
    void operator()(rcPolyMesh* p) const { rcFreePolyMesh(p); }
    void operator()(rcPolyMeshDetail* p) const { rcFreePolyMeshDetail(p); }
};
template <typename T> using RecastPtr = std::unique_ptr<T, RecastDeleter>;

/// A finished tile. `data` is null where nobody can walk.
struct Tile {
    std::uint64_t key = 0; ///< a hash of everything the tile was made from; 0 before it is made
    std::unique_ptr<unsigned char, DetourDeleter> data;
    int size = 0;
};

/// Tiles that were replaced, or whose scene was unloaded, by key. Loading the scene again or
/// closing a door again takes them from here instead of building them.
class SpareTiles {
public:
    void put(Tile tile) {
        if (tile.key == 0) {
            return;
        }
        take(tile.key);
        m_bytes += cost(tile);
        m_tiles.push_back(std::move(tile));
        m_byKey[m_tiles.back().key] = std::prev(m_tiles.end());
        while (m_bytes > kSpareBytes) {
            take(m_tiles.front().key); // the longest out of use
        }
    }

    std::optional<Tile> take(std::uint64_t key) {
        const auto it = m_byKey.find(key);
        if (it == m_byKey.end()) {
            return std::nullopt;
        }
        Tile tile = std::move(*it->second);
        m_tiles.erase(it->second);
        m_byKey.erase(it);
        m_bytes -= cost(tile);
        return tile;
    }

private:
    static std::size_t cost(const Tile& tile) {
        return static_cast<std::size_t>(tile.size) + 128; // empty ones take room too
    }

    std::list<Tile> m_tiles;
    std::unordered_map<std::uint64_t, std::list<Tile>::iterator> m_byKey;
    std::size_t m_bytes = 0;
};

/// What one tile is made from.
struct TileInput {
    /// Some of a source's triangles: those near the tile.
    struct Part {
        const Source* source = nullptr;
        std::vector<int> tris;
        std::uint64_t hash = 0;
    };
    int x = 0;
    int z = 0;
    std::vector<Part> parts;
    std::vector<const Area*> areas;
    std::uint64_t key = 0;
};

} // namespace

struct NavMesh::Impl {
    NavWorld::MeshSource meshSource;
    NavMeshSettings settings;
    bool haveMesh = false;
    /// The tiles of `navMesh`, which reads their data but does not own it.
    std::vector<Tile> tiles;
    SpareTiles spares;
    std::unique_ptr<dtNavMesh, NavMeshDeleter> navMesh;
    std::unique_ptr<dtNavMeshQuery, QueryDeleter> query;
    dtQueryFilter filter;
    /// Region the tile grid covers; geometry outside it forces a full rebuild.
    Aabb gridBounds;
    int tilesX = 0;
    int tilesZ = 0;
    int builds = 0;
    int version = 0;
    int generation = 0;

    /// By entity, and tile for terrain and its foliage (-1 for everything else).
    using SourceId = std::pair<std::uint64_t, int>;
    std::map<SourceId, Source> sources;
    std::unordered_map<std::uint64_t, Area> areas;
    std::map<float, unsigned char> areaIds;
    std::vector<Aabb> dirty;
    bool needFull = true;

    /// Lets go of the navmesh, but keeps its tiles for a while in case they are needed again.
    void dropMesh() {
        query.reset();
        navMesh.reset();
        for (Tile& tile : tiles) {
            spares.put(std::move(tile));
        }
        tiles.clear();
        haveMesh = false;
        tilesX = tilesZ = 0;
        ++generation; // crowds made for the old navmesh must be made again
    }

    void clear() {
        dropMesh();
        sources.clear();
        areas.clear();
        areaIds.clear();
        dirty.clear();
        needFull = true;
    }

    // --- Geometry -----------------------------------------------------------------------

    [[nodiscard]] std::vector<MeshData> loadMeshParts(World& world, Entity entity,
                                                      const Collider& c) const {
        std::string name = c.mesh;
        if (name.empty() && world.has<SplineMesh>(entity)) {
            return entitySplineMesh(world, entity, meshSource);
        }
        if (name.empty()) {
            if (const auto* renderer = world.get<MeshRenderer>(entity)) {
                name = renderer->mesh;
            }
        }
        std::vector<MeshData> parts;
        if (meshSource) {
            parts = meshSource(name);
        }
        if (parts.empty()) {
            if (auto primitive = primitives::byName(name)) {
                parts.push_back(std::move(*primitive));
            }
        }
        return parts;
    }

    [[nodiscard]] MeshData colliderMesh(World& world, Entity entity, const Collider& c) const {
        MeshData local;
        if (c.shape == "box") {
            local = primitives::box(c.size);
        } else if (c.shape == "sphere") {
            local = primitives::sphere(c.radius, 16, 10);
        } else if (c.shape == "capsule") {
            local = primitives::capsule(c.radius, c.height, 12);
        } else if (c.shape == "cylinder") {
            local = primitives::cylinder(c.radius, c.height, 16);
        } else if (c.shape == "mesh" || c.shape == "convex") {
            // A convex collider is walked on like its mesh; the difference only matters
            // for concave dents, which a navmesh rarely needs to see.
            for (const MeshData& part : loadMeshParts(world, entity, c)) {
                local.append(part);
            }
        }
        return local;
    }

    static void fillSource(const MeshData& local, Source& source) {
        const SourceKey& k = source.key;
        const Mat4 m = Mat4::trs(k.position, k.rotation, k.scale) * Mat4::translation(k.offset);
        source.verts.clear();
        source.tris.clear();
        source.bounds = Aabb{};
        source.verts.reserve(local.vertices.size() * 3);
        for (const Vertex3D& v : local.vertices) {
            const Vec3 p = transformPoint(m, v.position);
            source.verts.insert(source.verts.end(), {p.x, p.y, p.z});
            source.bounds.add(p);
        }
        // Recast takes the same winding as glTF (counter-clockwise from the front); a
        // mirroring scale turns triangles inside out, so swap them back.
        const bool mirrored = k.scale.x * k.scale.y * k.scale.z < 0.0f;
        source.tris.reserve(local.indices.size());
        for (std::size_t i = 0; i + 2 < local.indices.size(); i += 3) {
            const int a = static_cast<int>(local.indices[i]);
            const int b = static_cast<int>(local.indices[i + 1]);
            const int d = static_cast<int>(local.indices[i + 2]);
            if (mirrored) {
                source.tris.insert(source.tris.end(), {a, d, b});
            } else {
                source.tris.insert(source.tris.end(), {a, b, d});
            }
        }
    }

    /// A terrain tile's triangles, in the terrain's own space.
    static MeshData tileSurface(const TerrainData& data, int holes, int tileX, int tileZ) {
        const TerrainData::Cells cells = data.tileCells(tileX, tileZ);
        MeshData mesh;
        const int columns = cells.x1 - cells.x0 + 1;
        for (int z = cells.z0; z <= cells.z1; ++z) {
            for (int x = cells.x0; x <= cells.x1; ++x) {
                mesh.vertices.push_back({data.position(x, z), {}, {}});
            }
        }
        const auto corner = [&](int x, int z) {
            return static_cast<std::uint32_t>((z - cells.z0) * columns + x - cells.x0);
        };
        const auto solid = [&](int x, int z) { return data.mask(holes, x, z) <= 0.5f; };
        for (int z = cells.z0; z < cells.z1; ++z) {
            for (int x = cells.x0; x < cells.x1; ++x) {
                if (!solid(x, z) || !solid(x + 1, z + 1)) {
                    continue;
                }
                if (solid(x, z + 1)) {
                    mesh.indices.insert(mesh.indices.end(),
                                        {corner(x, z), corner(x, z + 1), corner(x + 1, z + 1)});
                }
                if (solid(x + 1, z)) {
                    mesh.indices.insert(mesh.indices.end(),
                                        {corner(x, z), corner(x + 1, z + 1), corner(x + 1, z)});
                }
            }
        }
        return mesh;
    }

    /// Brings one source up to date, making its triangles with `make` if they changed.
    template <typename Make>
    void updateSource(const SourceId& id, SourceKey key, const Make& make) {
        auto it = sources.find(id);
        if (it != sources.end() && it->second.key == key) {
            return;
        }
        if (it != sources.end()) {
            dirty.push_back(it->second.bounds);
        } else {
            it = sources.emplace(id, Source{}).first;
        }
        it->second.key = std::move(key);
        fillSource(make(), it->second);
        if (!it->second.bounds.empty()) {
            dirty.push_back(it->second.bounds);
        }
    }

    /// A terrain, or solid foliage, tile by tile, so an edit rebuilds only what is near it.
    void collectGround(World& world, Entity entity, const Collider& c, SourceKey key,
                       std::set<SourceId>& seen) {
        const Entity terrain = terrainOf(world, entity);
        const auto* ground = world.get<TerrainGround>(terrain);
        const auto* place = world.get<Transform3D>(terrain);
        if (ground == nullptr || place == nullptr) {
            return;
        }
        const TerrainData& data = ground->data;
        const Foliage* foliage = world.get<Foliage>(entity);
        const int holes = data.maskIndex(world.get<Terrain>(terrain)->holes);
        key.position = place->position;
        key.rotation = place->rotation;
        key.scale = place->scale;
        if (foliage != nullptr) {
            key.offset = {}; // each copy's own, below
        }
        std::optional<MeshData> plant;
        for (int z = 0; z < data.tilesZ(); ++z) {
            for (int x = 0; x < data.tilesX(); ++x) {
                const SourceId id{entity.toBits(), z * data.tilesX() + x};
                seen.insert(id);
                if (foliage == nullptr) {
                    key.ground = detail::IdHash()
                                     .add(data.surfaceId(x, z))
                                     .add(data.maskId(holes, x, z))
                                     .value();
                    updateSource(id, key, [&] { return tileSurface(data, holes, x, z); });
                    continue;
                }
                key.ground = foliageId(data, *foliage, holes, x, z);
                updateSource(id, key, [&] {
                    MeshData all;
                    const Vec3 s = place->scale;
                    // Copies are not stretched with the terrain, so undo its scale.
                    const Mat4 unscale = Mat4::scaling({1.0f / s.x, 1.0f / s.y, 1.0f / s.z});
                    for (const FoliageCopy& copy : foliageOn(data, *foliage, holes, x, z)) {
                        if (!plant) {
                            plant = colliderMesh(world, entity, c);
                        }
                        MeshData one = *plant;
                        const Mat4 m = unscale * copyMatrix(copy, s) * Mat4::translation(c.offset);
                        for (Vertex3D& v : one.vertices) {
                            v.position = transformPoint(m, v.position);
                        }
                        all.append(one);
                    }
                    return all;
                });
            }
        }
    }

    unsigned char areaIdFor(float cost) {
        if (cost == 1.0f) {
            return RC_WALKABLE_AREA;
        }
        if (const auto it = areaIds.find(cost); it != areaIds.end()) {
            return it->second;
        }
        if (areaIds.size() >= static_cast<std::size_t>(RC_WALKABLE_AREA - 1)) {
            log::warn("Too many different NavArea costs; cost {} uses the closest one", cost);
            auto best = areaIds.begin();
            for (auto it = areaIds.begin(); it != areaIds.end(); ++it) {
                if (std::abs(it->first - cost) < std::abs(best->first - cost)) {
                    best = it;
                }
            }
            return best->second;
        }
        const auto id = static_cast<unsigned char>(areaIds.size() + 1);
        areaIds.emplace(cost, id);
        filter.setAreaCost(id, std::max(cost, 0.01f));
        return id;
    }

    void fillArea(const NavArea& a, Area& area) {
        const AreaKey& k = area.key;
        const Mat4 m = Mat4::trs(k.position, k.rotation, k.scale);
        // Blocked areas grow by the agent radius, as walls do, so agents walk around them.
        Vec3 half = a.size * 0.5f;
        if (a.blocked) {
            const float sx = std::max(std::abs(k.scale.x), 1e-4f);
            const float sz = std::max(std::abs(k.scale.z), 1e-4f);
            half.x += settings.agentRadius / sx;
            half.z += settings.agentRadius / sz;
        }
        std::vector<Vec3> corners;
        area.bounds = Aabb{};
        for (int i = 0; i < 8; ++i) {
            const Vec3 local{(i & 1) != 0 ? half.x : -half.x, (i & 2) != 0 ? half.y : -half.y,
                             (i & 4) != 0 ? half.z : -half.z};
            const Vec3 p = transformPoint(m, local);
            corners.push_back(p);
            area.bounds.add(p);
        }
        area.hmin = area.bounds.min.y;
        area.hmax = area.bounds.max.y;
        area.verts.clear();
        for (const Vec3& p : hullXZ(corners)) {
            area.verts.insert(area.verts.end(), {p.x, area.hmin, p.z});
        }
        area.areaId = a.blocked ? RC_NULL_AREA : areaIdFor(a.cost);
    }

    /// Diffs the world's static colliders and areas against the last update,
    /// queueing the regions that changed.
    void collect(World& world) {
        NavMeshSettings wanted;
        world.each<NavMeshSettings>([&](Entity, NavMeshSettings& s) { wanted = s; });
        wanted.tileSize = std::clamp(wanted.tileSize, 8, 256);
        wanted.cellSize = std::max(wanted.cellSize, 0.01f);
        wanted.cellHeight = std::max(wanted.cellHeight, 0.01f);
        if (!(wanted == settings)) {
            settings = wanted;
            needFull = true;
            areas.clear(); // blocked footprints depend on the agent radius
        }

        std::set<SourceId> seenSources;
        world.each<Collider>([&](Entity e, Collider& c) {
            if (c.trigger || world.has<CharacterController>(e) || world.has<NavAgent>(e)) {
                return;
            }
            if (const auto* rb = world.get<RigidBody>(e); rb != nullptr && rb->motion != "static") {
                return;
            }
            SourceKey key{c.shape, c.size, c.radius, c.height, c.mesh, c.offset, {}, {}, {}};
            if (world.has<Foliage>(e) ||
                (world.has<Terrain>(e) && c.mesh.empty() && c.shape == "mesh")) {
                collectGround(world, e, c, std::move(key), seenSources);
                return;
            }
            const auto* t = world.get<Transform3D>(e);
            if (t == nullptr) {
                return;
            }
            key.position = t->position;
            key.rotation = t->rotation;
            key.scale = t->scale;
            if (c.mesh.empty() && (c.shape == "mesh" || c.shape == "convex")) {
                key.spline = splineMeshVersion(world, e);
            }
            const SourceId id{e.toBits(), -1};
            seenSources.insert(id);
            updateSource(id, std::move(key), [&] { return colliderMesh(world, e, c); });
        });
        for (auto it = sources.begin(); it != sources.end();) {
            if (seenSources.contains(it->first)) {
                ++it;
            } else {
                dirty.push_back(it->second.bounds);
                it = sources.erase(it);
            }
        }

        std::unordered_set<std::uint64_t> seen;
        world.each<NavArea, Transform3D>([&](Entity e, NavArea& a, Transform3D& t) {
            AreaKey key{a.size, a.cost, a.blocked, t.position, t.rotation, t.scale};
            const std::uint64_t id = e.toBits();
            seen.insert(id);
            auto it = areas.find(id);
            if (it != areas.end() && it->second.key == key) {
                return;
            }
            if (it != areas.end()) {
                dirty.push_back(it->second.bounds);
            } else {
                it = areas.emplace(id, Area{}).first;
            }
            it->second.key = key;
            fillArea(a, it->second);
            dirty.push_back(it->second.bounds);
        });
        for (auto it = areas.begin(); it != areas.end();) {
            if (seen.contains(it->first)) {
                ++it;
            } else {
                dirty.push_back(it->second.bounds);
                it = areas.erase(it);
            }
        }
    }

    // --- Building -------------------------------------------------------------------------

    [[nodiscard]] float tileWidth() const {
        return static_cast<float>(settings.tileSize) * settings.cellSize;
    }

    [[nodiscard]] bool insideGrid(const Aabb& box) const {
        return !gridBounds.empty() && box.min.x >= gridBounds.min.x &&
               box.min.z >= gridBounds.min.z && box.max.x <= gridBounds.max.x &&
               box.max.z <= gridBounds.max.z && box.min.y >= gridBounds.min.y &&
               box.max.y <= gridBounds.max.y;
    }

    void buildAll() {
        needFull = false;
        dirty.clear();
        dropMesh();

        Aabb bounds;
        for (const auto& [id, source] : sources) {
            if (!source.bounds.empty()) {
                bounds.add(source.bounds.min);
                bounds.add(source.bounds.max);
            }
        }
        if (bounds.empty()) {
            gridBounds = Aabb{};
            return;
        }
        // Leave room for the level to grow a little, so small additions rebuild one tile.
        const float margin = tileWidth();
        bounds.min = bounds.min - Vec3{margin, settings.agentHeight * 2.0f, margin};
        bounds.max = bounds.max + Vec3{margin, settings.agentHeight * 2.0f, margin};
        tilesX = static_cast<int>(std::ceil((bounds.max.x - bounds.min.x) / tileWidth()));
        tilesZ = static_cast<int>(std::ceil((bounds.max.z - bounds.min.z) / tileWidth()));
        bounds.max.x = bounds.min.x + static_cast<float>(tilesX) * tileWidth();
        bounds.max.z = bounds.min.z + static_cast<float>(tilesZ) * tileWidth();
        gridBounds = bounds;

        dtNavMeshParams params{};
        params.orig[0] = bounds.min.x;
        params.orig[1] = bounds.min.y;
        params.orig[2] = bounds.min.z;
        params.tileWidth = tileWidth();
        params.tileHeight = tileWidth();
        params.maxTiles = tilesX * tilesZ;
        params.maxPolys = 1 << 14;
        navMesh.reset(dtAllocNavMesh());
        query.reset(dtAllocNavMeshQuery());
        if (!navMesh || dtStatusFailed(navMesh->init(&params)) ||
            dtStatusFailed(query->init(navMesh.get(), kQueryNodes))) {
            log::error("Could not create the navmesh ({} x {} tiles)", tilesX, tilesZ);
            navMesh.reset();
            query.reset();
            return;
        }
        filter.setIncludeFlags(kWalkFlag);
        filter.setAreaCost(RC_WALKABLE_AREA, 1.0f);
        tiles.resize(static_cast<std::size_t>(tilesX) * static_cast<std::size_t>(tilesZ));
        std::vector<TileInput> all(tiles.size());
        for (std::size_t i = 0; i < all.size(); ++i) {
            all[i].x = static_cast<int>(i) % tilesX;
            all[i].z = static_cast<int>(i) / tilesX;
        }
        buildTiles(all);
    }

    void buildDirty() {
        if (dirty.empty()) {
            return;
        }
        for (const Aabb& box : dirty) {
            if (!box.empty() && !insideGrid(box)) {
                buildAll();
                return;
            }
        }
        if (!navMesh) {
            dirty.clear();
            return;
        }
        std::set<int> changed;
        for (const Aabb& box : dirty) {
            if (!box.empty()) {
                eachTileNear(box.min, box.max, [&](int t) { changed.insert(t); });
            }
        }
        dirty.clear();
        std::vector<TileInput> inputs;
        for (const int t : changed) {
            TileInput& input = inputs.emplace_back();
            input.x = t % tilesX;
            input.z = t / tilesX;
        }
        buildTiles(inputs);
    }

    /// Calls `visit` with the index of each tile that a box matters to. Tiles also see
    /// what is in a border around them.
    template <typename Visit> void eachTileNear(Vec3 min, Vec3 max, const Visit& visit) const {
        const float border = static_cast<float>(borderCells()) * settings.cellSize;
        const float perMeter = 1.0f / tileWidth();
        const auto tileAt = [&](float meters) {
            return static_cast<int>(std::floor(meters * perMeter));
        };
        const int x0 = std::max(0, tileAt(min.x - border - gridBounds.min.x));
        const int z0 = std::max(0, tileAt(min.z - border - gridBounds.min.z));
        const int x1 = std::min(tilesX - 1, tileAt(max.x + border - gridBounds.min.x));
        const int z1 = std::min(tilesZ - 1, tileAt(max.z + border - gridBounds.min.z));
        for (int z = z0; z <= z1; ++z) {
            for (int x = x0; x <= x1; ++x) {
                visit(z * tilesX + x);
            }
        }
    }

    [[nodiscard]] int borderCells() const {
        return static_cast<int>(std::ceil(settings.agentRadius / settings.cellSize)) + 3;
    }

    /// Hands each tile the triangles and areas near it.
    void fillInputs(std::vector<TileInput>& inputs) const {
        std::vector<int> inputOf(tiles.size(), -1);
        Aabb region; // around all of the tiles and their borders
        const float border = static_cast<float>(borderCells() + 1) * settings.cellSize;
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const TileInput& input = inputs[i];
            inputOf[static_cast<std::size_t>(input.z * tilesX + input.x)] = static_cast<int>(i);
            const Vec3 corner =
                gridBounds.min + Vec3{static_cast<float>(input.x) * tileWidth(), 0.0f,
                                      static_cast<float>(input.z) * tileWidth()};
            region.add(corner - Vec3{border, 0.0f, border});
            region.add(corner + Vec3{tileWidth() + border, 0.0f, tileWidth() + border});
        }
        const auto outside = [&](const Aabb& b) {
            return b.empty() || b.max.x < region.min.x || b.min.x > region.max.x ||
                   b.max.z < region.min.z || b.min.z > region.max.z;
        };
        for (const auto& [id, source] : sources) {
            if (outside(source.bounds)) {
                continue;
            }
            const float* verts = source.verts.data();
            for (std::size_t i = 0; i + 2 < source.tris.size(); i += 3) {
                const int* tri = &source.tris[i];
                const Vec3 a = toVec3(verts + tri[0] * 3);
                const Vec3 b = toVec3(verts + tri[1] * 3);
                const Vec3 c = toVec3(verts + tri[2] * 3);
                const Vec3 min{std::min({a.x, b.x, c.x}), 0.0f, std::min({a.z, b.z, c.z})};
                const Vec3 max{std::max({a.x, b.x, c.x}), 0.0f, std::max({a.z, b.z, c.z})};
                eachTileNear(min, max, [&](int t) {
                    const int index = inputOf[static_cast<std::size_t>(t)];
                    if (index < 0) {
                        return;
                    }
                    auto& parts = inputs[static_cast<std::size_t>(index)].parts;
                    if (parts.empty() || parts.back().source != &source) {
                        parts.emplace_back().source = &source;
                    }
                    parts.back().tris.insert(parts.back().tris.end(), tri, tri + 3);
                });
            }
        }
        for (const auto& entry : areas) {
            const Area& area = entry.second;
            if (outside(area.bounds) || area.verts.size() < 9 || area.areaId == RC_WALKABLE_AREA) {
                continue;
            }
            eachTileNear(area.bounds.min, area.bounds.max, [&](int t) {
                if (const int index = inputOf[static_cast<std::size_t>(t)]; index >= 0) {
                    inputs[static_cast<std::size_t>(index)].areas.push_back(&area);
                }
            });
        }
    }

    /// Puts what a tile is made from in an order that does not depend on entity numbers, which
    /// differ each time a scene loads, and hashes it.
    void finishInput(TileInput& input) const {
        for (TileInput::Part& part : input.parts) {
            detail::IdHash hash;
            for (const int v : part.tris) {
                hash.add(toVec3(&part.source->verts[static_cast<std::size_t>(v) * 3]));
            }
            part.hash = hash.value();
        }
        std::sort(input.parts.begin(), input.parts.end(),
                  [](const auto& a, const auto& b) { return a.hash < b.hash; });
        // Where areas overlap the last one counts: the costliest, or any that blocks.
        std::sort(input.areas.begin(), input.areas.end(), [](const Area* a, const Area* b) {
            return std::pair(a->key.blocked, a->key.cost) < std::pair(b->key.blocked, b->key.cost);
        });
        detail::IdHash hash;
        hash.add(settings.agentRadius).add(settings.agentHeight).add(settings.maxClimb);
        hash.add(settings.maxSlope).add(settings.cellSize).add(settings.cellHeight);
        // The top of the grid is above everything, so how far above makes no difference.
        hash.add(settings.tileSize).add(gridBounds.min).add(input.x).add(input.z);
        for (const TileInput::Part& part : input.parts) {
            hash.add(part.hash);
        }
        for (const Area* area : input.areas) {
            hash.add(area->areaId).add(area->hmin).add(area->hmax).add(area->verts.size());
            for (const float v : area->verts) {
                hash.add(v);
            }
        }
        input.key = hash.value();
    }

    /// Brings these tiles up to date. Those that were made from the same things before are
    /// used again; the rest are built on all cores.
    void buildTiles(std::vector<TileInput>& inputs) {
        const ProfileScope scope("Navmesh");
        fillInputs(inputs);
        parallelFor(inputs.size(), 16, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                finishInput(inputs[i]);
            }
        });
        struct Change {
            const TileInput* input;
            Tile tile;
        };
        std::vector<Change> changes;
        std::vector<std::size_t> missing;
        for (const TileInput& input : inputs) {
            if (tileOf(input).key == input.key) {
                continue; // something moved nearby, but not in this tile
            }
            if (auto spare = spares.take(input.key)) {
                changes.push_back({&input, std::move(*spare)});
            } else {
                missing.push_back(changes.size());
                changes.push_back({&input, Tile{}});
            }
        }
        parallelFor(missing.size(), 1, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                Change& change = changes[missing[i]];
                change.tile = makeTile(*change.input);
            }
        });
        builds += static_cast<int>(missing.size());
        for (Change& change : changes) {
            install(*change.input, std::move(change.tile));
        }
    }

    [[nodiscard]] Tile& tileOf(const TileInput& input) {
        return tiles[static_cast<std::size_t>(input.z * tilesX + input.x)];
    }

    /// Puts a tile in the navmesh, in place of the one that is there.
    void install(const TileInput& input, Tile tile) {
        ++version;
        Tile& place = tileOf(input);
        if (place.data) {
            navMesh->removeTile(navMesh->getTileRefAt(input.x, input.z, 0), nullptr, nullptr);
        }
        spares.put(std::move(place));
        place = std::move(tile);
        if (!place.data) {
            return;
        }
        if (dtStatusFailed(navMesh->addTile(place.data.get(), place.size, 0, 0, nullptr))) {
            place = Tile{};
            return;
        }
        haveMesh = true;
    }

    /// Runs Recast on one tile. Called from several threads.
    [[nodiscard]] Tile makeTile(const TileInput& input) const {
        Tile tile;
        tile.key = input.key;
        if (input.parts.empty()) {
            return tile;
        }
        rcConfig cfg{};
        cfg.cs = settings.cellSize;
        cfg.ch = settings.cellHeight;
        cfg.walkableSlopeAngle = radiansToDegrees(settings.maxSlope);
        cfg.walkableHeight = static_cast<int>(std::ceil(settings.agentHeight / cfg.ch));
        cfg.walkableClimb = static_cast<int>(std::floor(settings.maxClimb / cfg.ch));
        cfg.walkableRadius = static_cast<int>(std::ceil(settings.agentRadius / cfg.cs));
        cfg.maxEdgeLen = static_cast<int>(12.0f / cfg.cs);
        cfg.maxSimplificationError = 1.3f;
        cfg.minRegionArea = 8 * 8;
        cfg.mergeRegionArea = 20 * 20;
        cfg.maxVertsPerPoly = kVertsPerPoly;
        cfg.tileSize = settings.tileSize;
        cfg.borderSize = borderCells();
        cfg.width = cfg.tileSize + cfg.borderSize * 2;
        cfg.height = cfg.tileSize + cfg.borderSize * 2;
        cfg.detailSampleDist = cfg.cs * 6.0f;
        cfg.detailSampleMaxError = cfg.ch * 1.0f;

        const float tw = tileWidth();
        const float pad = static_cast<float>(cfg.borderSize) * cfg.cs;
        cfg.bmin[0] = gridBounds.min.x + static_cast<float>(input.x) * tw - pad;
        cfg.bmin[1] = gridBounds.min.y;
        cfg.bmin[2] = gridBounds.min.z + static_cast<float>(input.z) * tw - pad;
        cfg.bmax[0] = gridBounds.min.x + static_cast<float>(input.x + 1) * tw + pad;
        cfg.bmax[1] = gridBounds.max.y;
        cfg.bmax[2] = gridBounds.min.z + static_cast<float>(input.z + 1) * tw + pad;

        BuildContext ctx;
        const RecastPtr<rcHeightfield> solid(rcAllocHeightfield());
        if (!solid || !rcCreateHeightfield(&ctx, *solid, cfg.width, cfg.height, cfg.bmin, cfg.bmax,
                                           cfg.cs, cfg.ch)) {
            return tile;
        }
        std::vector<unsigned char> triAreas;
        for (const TileInput::Part& part : input.parts) {
            const std::vector<float>& verts = part.source->verts;
            const int vertCount = static_cast<int>(verts.size() / 3);
            const int triCount = static_cast<int>(part.tris.size() / 3);
            triAreas.assign(static_cast<std::size_t>(triCount), 0);
            rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle, verts.data(), vertCount,
                                    part.tris.data(), triCount, triAreas.data());
            if (!rcRasterizeTriangles(&ctx, verts.data(), vertCount, part.tris.data(),
                                      triAreas.data(), triCount, *solid, cfg.walkableClimb)) {
                return tile;
            }
        }
        rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *solid);
        rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid);
        rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *solid);

        const RecastPtr<rcCompactHeightfield> chf(rcAllocCompactHeightfield());
        if (!chf ||
            !rcBuildCompactHeightfield(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid, *chf) ||
            !rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf)) {
            return tile;
        }
        for (const Area* area : input.areas) {
            rcMarkConvexPolyArea(&ctx, area->verts.data(), static_cast<int>(area->verts.size() / 3),
                                 area->hmin, area->hmax, area->areaId, *chf);
        }
        // Monotone partitioning keeps narrow corridors and builds fast; good for tiles.
        if (!rcBuildRegionsMonotone(&ctx, *chf, cfg.borderSize, cfg.minRegionArea,
                                    cfg.mergeRegionArea)) {
            return tile;
        }
        const RecastPtr<rcContourSet> cset(rcAllocContourSet());
        if (!cset ||
            !rcBuildContours(&ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset) ||
            cset->nconts == 0) {
            return tile;
        }
        const RecastPtr<rcPolyMesh> pmesh(rcAllocPolyMesh());
        const RecastPtr<rcPolyMeshDetail> dmesh(rcAllocPolyMeshDetail());
        if (!pmesh || !dmesh || !rcBuildPolyMesh(&ctx, *cset, cfg.maxVertsPerPoly, *pmesh) ||
            !rcBuildPolyMeshDetail(&ctx, *pmesh, *chf, cfg.detailSampleDist,
                                   cfg.detailSampleMaxError, *dmesh) ||
            pmesh->npolys == 0 || pmesh->nverts >= 0xffff) {
            return tile;
        }
        for (int i = 0; i < pmesh->npolys; ++i) {
            pmesh->flags[i] = pmesh->areas[i] != RC_NULL_AREA ? kWalkFlag : 0;
        }
        dtNavMeshCreateParams params{};
        params.verts = pmesh->verts;
        params.vertCount = pmesh->nverts;
        params.polys = pmesh->polys;
        params.polyAreas = pmesh->areas;
        params.polyFlags = pmesh->flags;
        params.polyCount = pmesh->npolys;
        params.nvp = pmesh->nvp;
        params.detailMeshes = dmesh->meshes;
        params.detailVerts = dmesh->verts;
        params.detailVertsCount = dmesh->nverts;
        params.detailTris = dmesh->tris;
        params.detailTriCount = dmesh->ntris;
        params.walkableHeight = settings.agentHeight;
        params.walkableRadius = settings.agentRadius;
        params.walkableClimb = settings.maxClimb;
        params.tileX = input.x;
        params.tileY = input.z;
        params.tileLayer = 0;
        rcVcopy(params.bmin, pmesh->bmin);
        rcVcopy(params.bmax, pmesh->bmax);
        params.cs = cfg.cs;
        params.ch = cfg.ch;
        params.buildBvTree = true;
        unsigned char* data = nullptr;
        if (dtCreateNavMeshData(&params, &data, &tile.size)) {
            tile.data.reset(data);
        }
        return tile;
    }

    void update(World& world) {
        collect(world);
        if (needFull) {
            buildAll();
        } else {
            buildDirty();
        }
    }

    // --- Queries ------------------------------------------------------------------------

    [[nodiscard]] dtPolyRef nearest(Vec3 point, float range, Vec3* snapped) const {
        if (!query || !haveMesh) {
            return 0;
        }
        const float extents[3] = {range, std::max(range, kSnapVertical), range};
        const float p[3] = {point.x, point.y, point.z};
        float result[3];
        dtPolyRef ref = 0;
        if (dtStatusFailed(query->findNearestPoly(p, extents, &filter, &ref, result)) || ref == 0) {
            return 0;
        }
        if (snapped != nullptr) {
            *snapped = toVec3(result);
        }
        return ref;
    }

    [[nodiscard]] std::optional<std::vector<Vec3>> findPath(Vec3 from, Vec3 to) const {
        Vec3 start;
        Vec3 end;
        const dtPolyRef startRef = nearest(from, kSnapSideways, &start);
        const dtPolyRef endRef = nearest(to, kSnapSideways, &end);
        if (startRef == 0 || endRef == 0) {
            return std::nullopt;
        }
        std::vector<dtPolyRef> polys(kMaxPath);
        int polyCount = 0;
        const float s[3] = {start.x, start.y, start.z};
        const float e[3] = {end.x, end.y, end.z};
        if (dtStatusFailed(query->findPath(startRef, endRef, s, e, &filter, polys.data(),
                                           &polyCount, kMaxPath)) ||
            polyCount == 0) {
            return std::nullopt;
        }
        // A partial path ends on the polygon closest to the goal; aim at the closest point on it.
        float goal[3] = {end.x, end.y, end.z};
        if (polys[static_cast<std::size_t>(polyCount - 1)] != endRef) {
            query->closestPointOnPoly(polys[static_cast<std::size_t>(polyCount - 1)], e, goal,
                                      nullptr);
        }
        std::vector<float> corners(kMaxPath * 3);
        int cornerCount = 0;
        if (dtStatusFailed(query->findStraightPath(s, goal, polys.data(), polyCount, corners.data(),
                                                   nullptr, nullptr, &cornerCount, kMaxPath))) {
            return std::nullopt;
        }
        std::vector<Vec3> path;
        path.reserve(static_cast<std::size_t>(cornerCount));
        for (int i = 0; i < cornerCount; ++i) {
            path.push_back(toVec3(&corners[static_cast<std::size_t>(i) * 3]));
        }
        return path;
    }

    [[nodiscard]] std::optional<Vec3> randomPoint(Vec3 center, float radius) const {
        if (!query || !haveMesh) {
            return std::nullopt;
        }
        dtPolyRef ref = 0;
        float point[3];
        if (radius <= 0.0f) {
            if (dtStatusFailed(query->findRandomPoint(&filter, randomFloat, &ref, point))) {
                return std::nullopt;
            }
            return toVec3(point);
        }
        Vec3 start;
        const dtPolyRef startRef = nearest(center, kSnapSideways, &start);
        if (startRef == 0) {
            return std::nullopt;
        }
        // Detour picks a random polygon the circle touches, then a point anywhere in
        // it, which can be far outside the circle on big polygons. Instead, try
        // points in the circle and keep the first one that can be walked to.
        const float s[3] = {start.x, start.y, start.z};
        std::vector<dtPolyRef> polys(kMaxPath);
        for (int attempt = 0; attempt < 32; ++attempt) {
            const float angle = randomFloat() * 2.0f * kPi;
            const float r = radius * std::sqrt(randomFloat());
            const Vec3 sample{start.x + std::cos(angle) * r, start.y,
                              start.z + std::sin(angle) * r};
            Vec3 snapped;
            const dtPolyRef sampleRef = nearest(sample, 0.25f, &snapped);
            if (sampleRef == 0 || flatDistance(snapped, start) > radius) {
                continue;
            }
            int count = 0;
            const float e[3] = {snapped.x, snapped.y, snapped.z};
            query->findPath(startRef, sampleRef, s, e, &filter, polys.data(), &count, kMaxPath);
            if (count > 0 && polys[static_cast<std::size_t>(count - 1)] == sampleRef) {
                return snapped;
            }
        }
        return start;
    }

    [[nodiscard]] MeshData debugMesh() const {
        MeshData mesh;
        if (!navMesh) {
            return mesh;
        }
        const dtNavMesh& nav = *navMesh;
        for (int i = 0; i < nav.getMaxTiles(); ++i) {
            const dtMeshTile* tile = nav.getTile(i);
            if (tile == nullptr || tile->header == nullptr) {
                continue;
            }
            for (int p = 0; p < tile->header->polyCount; ++p) {
                const dtPoly& poly = tile->polys[p];
                if (poly.getType() != DT_POLYTYPE_GROUND) {
                    continue;
                }
                const dtPolyDetail& detail = tile->detailMeshes[p];
                for (int j = 0; j < detail.triCount; ++j) {
                    const unsigned char* tri =
                        &tile->detailTris[(detail.triBase + static_cast<unsigned>(j)) * 4];
                    for (int k = 0; k < 3; ++k) {
                        const float* v =
                            tri[k] < poly.vertCount
                                ? &tile->verts[poly.verts[tri[k]] * 3]
                                : &tile->detailVerts[(detail.vertBase + tri[k] - poly.vertCount) *
                                                     3];
                        Vertex3D vertex;
                        vertex.position = toVec3(v);
                        mesh.indices.push_back(static_cast<std::uint32_t>(mesh.vertices.size()));
                        mesh.vertices.push_back(vertex);
                    }
                    // Face up (counter-clockwise from above), whatever order Detour stored.
                    const std::size_t n = mesh.vertices.size();
                    const Vec3 a = mesh.vertices[n - 3].position;
                    const Vec3 b = mesh.vertices[n - 2].position;
                    const Vec3 c = mesh.vertices[n - 1].position;
                    if (cross(b - a, c - a).y < 0.0f) {
                        std::swap(mesh.indices[mesh.indices.size() - 1],
                                  mesh.indices[mesh.indices.size() - 2]);
                    }
                }
            }
        }
        mesh.computeBounds();
        return mesh;
    }

    [[nodiscard]] int tileCount() const {
        if (!navMesh) {
            return 0;
        }
        int count = 0;
        const dtNavMesh& nav = *navMesh;
        for (int i = 0; i < nav.getMaxTiles(); ++i) {
            const dtMeshTile* tile = nav.getTile(i);
            if (tile != nullptr && tile->header != nullptr && tile->header->polyCount > 0) {
                ++count;
            }
        }
        return count;
    }
};

NavMesh::NavMesh() : m_impl(std::make_unique<Impl>()) {}
NavMesh::~NavMesh() = default;

void NavMesh::setMeshSource(NavWorld::MeshSource source) {
    m_impl->meshSource = std::move(source);
}
void NavMesh::update(World& world) {
    m_impl->update(world);
}
void NavMesh::clear() {
    m_impl->clear();
}
bool NavMesh::ready() const {
    return m_impl->haveMesh;
}
dtNavMesh* NavMesh::detour() const {
    return m_impl->navMesh.get();
}
dtNavMeshQuery* NavMesh::query() const {
    return m_impl->query.get();
}
const dtQueryFilter& NavMesh::filter() const {
    return m_impl->filter;
}
int NavMesh::version() const {
    return m_impl->version;
}
int NavMesh::generation() const {
    return m_impl->generation;
}
int NavMesh::tileBuilds() const {
    return m_impl->builds;
}
int NavMesh::tileCount() const {
    return m_impl->tileCount();
}
dtPolyRef NavMesh::nearest(Vec3 point, float range, Vec3* snapped) const {
    return m_impl->nearest(point, range, snapped);
}
std::optional<std::vector<Vec3>> NavMesh::findPath(Vec3 from, Vec3 to) const {
    return m_impl->findPath(from, to);
}
std::optional<Vec3> NavMesh::randomPoint(Vec3 center, float radius) const {
    return m_impl->randomPoint(center, radius);
}
MeshData NavMesh::debugMesh() const {
    return m_impl->debugMesh();
}

} // namespace splitter::nav
