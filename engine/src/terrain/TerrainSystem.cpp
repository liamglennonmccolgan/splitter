#include "splitter/terrain/TerrainSystem.hpp"

#include "splitter/assets/AssetManager.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/platform/FileSystem.hpp"
#include "splitter/spline/Spline.hpp"
#include "splitter/terrain/TerrainFile.hpp"
#include "terrain/TerrainDetail.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <utility>

namespace splitter {

// --- Shaping -----------------------------------------------------------------------------

namespace terrain {

namespace {

/// The nearest place on a path to a sample, seen from above.
struct Nearest {
    float distance = std::numeric_limits<float>::infinity();
    /// The path's surface there: its height, leaning with the path.
    float height = 0.0f;
    float width = 1.0f;
};

/// How much higher the path's right side is, per meter to the right.
float leanOf(const SplineSample& s) {
    const Vec3 right = s.right();
    const float across = std::hypot(right.x, right.z);
    return across > 1e-3f ? right.y / across : 0.0f;
}

bool insidePath(const std::vector<SplineSample>& path, float x, float z) {
    bool inside = false;
    for (std::size_t i = 0, j = path.size() - 1; i < path.size(); j = i++) {
        const Vec3 a = path[i].position;
        const Vec3 b = path[j].position;
        if ((a.z > z) != (b.z > z) && x < (b.x - a.x) * (z - a.z) / (b.z - a.z) + a.x) {
            inside = !inside;
        }
    }
    return inside;
}

} // namespace

void shape(TerrainData& data, const SplineTerrain& settings, const SplineCurve& path) {
    const std::vector<SplineSample>& samples = path.samples();
    if (samples.empty()) {
        return;
    }
    const float falloff = std::max(settings.falloff, 0.0f);
    const bool fill = settings.fill && path.closed() && samples.size() > 2;
    float widest = 0.0f;
    Aabb box;
    for (const SplineSample& s : samples) {
        widest = std::max(widest, std::abs(s.width));
        box.add(s.position);
    }
    // A cell more than asked for, so the surface between samples is level to the very edge.
    const float margin = data.cellSize();
    const float reach = std::abs(settings.width) * widest * 0.5f + falloff + margin;

    // The grid rectangle this can touch, and the nearest path place for each sample in it.
    const Vec2 low = data.toGrid(box.min.x - reach, box.min.z - reach);
    const Vec2 high = data.toGrid(box.max.x + reach, box.max.z + reach);
    const auto grid = [](float v, int max) {
        return static_cast<int>(clamp(v, -1.0f, static_cast<float>(max) + 1.0f));
    };
    const int x0 = std::max(grid(std::floor(low.x), data.cellsX()), 0);
    const int z0 = std::max(grid(std::floor(low.y), data.cellsZ()), 0);
    const int x1 = std::min(grid(std::ceil(high.x), data.cellsX()), data.cellsX());
    const int z1 = std::min(grid(std::ceil(high.y), data.cellsZ()), data.cellsZ());
    if (x0 > x1 || z0 > z1) {
        return;
    }
    const int columns = x1 - x0 + 1;
    std::vector<Nearest> nearest(static_cast<std::size_t>(columns) *
                                 static_cast<std::size_t>(z1 - z0 + 1));
    const auto at = [&](int x, int z) -> Nearest& {
        return nearest[static_cast<std::size_t>(z - z0) * static_cast<std::size_t>(columns) +
                       static_cast<std::size_t>(x - x0)];
    };
    // With `fill`, places far inside need the nearest edge too, however far it is.
    const float search = fill ? std::max(box.max.x - box.min.x, box.max.z - box.min.z) : reach;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const SplineSample& a = samples[i];
        const SplineSample& b = samples[std::min(i + 1, samples.size() - 1)];
        const Vec2 near = data.toGrid(std::min(a.position.x, b.position.x) - search,
                                      std::min(a.position.z, b.position.z) - search);
        const Vec2 far = data.toGrid(std::max(a.position.x, b.position.x) + search,
                                     std::max(a.position.z, b.position.z) + search);
        const float dx = b.position.x - a.position.x;
        const float dz = b.position.z - a.position.z;
        const float squared = dx * dx + dz * dz;
        const float leanA = leanOf(a);
        const float leanB = leanOf(b);
        const int zEnd = std::min(z1, grid(std::ceil(far.y), data.cellsZ()));
        const int xEnd = std::min(x1, grid(std::ceil(far.x), data.cellsX()));
        for (int z = std::max(z0, grid(std::floor(near.y), data.cellsZ())); z <= zEnd; ++z) {
            for (int x = std::max(x0, grid(std::floor(near.x), data.cellsX())); x <= xEnd; ++x) {
                const Vec3 p = data.position(x, z);
                const float px = p.x - a.position.x;
                const float pz = p.z - a.position.z;
                const float t =
                    squared > 1e-12f ? clamp((px * dx + pz * dz) / squared, 0.0f, 1.0f) : 0.0f;
                const float ox = px - dx * t;
                const float oz = pz - dz * t;
                const float distance = std::hypot(ox, oz);
                Nearest& n = at(x, z);
                if (distance >= n.distance) {
                    continue;
                }
                n.distance = distance;
                n.width = std::abs(lerp(a.width, b.width, t));
                // How far to the right of the path, which can lean, this is.
                const float half = std::abs(settings.width) * n.width * 0.5f;
                const Vec3 forward = a.direction;
                const float level = std::hypot(forward.x, forward.z);
                const float side =
                    level > 1e-3f ? (ox * -forward.z + oz * forward.x) / level : 0.0f;
                n.height = lerp(a.position.y, b.position.y, t) +
                           clamp(side, -half, half) * lerp(leanA, leanB, t);
            }
        }
    }

    const bool raises = settings.mode != "lower" && settings.mode != "none";
    const bool lowers = settings.mode != "raise" && settings.mode != "none";
    std::vector<std::pair<int, float>> masks; // mask and the value it moves to
    for (const std::string& name : settings.clear) {
        if (const int mask = data.maskIndex(name); mask >= 0) {
            masks.emplace_back(mask, 0.0f);
        }
    }
    for (const std::string& name : settings.paint) {
        masks.emplace_back(data.addMask(name), 1.0f);
    }
    for (int z = z0; z <= z1; ++z) {
        for (int x = x0; x <= x1; ++x) {
            const Nearest& n = at(x, z);
            const Vec3 p = data.position(x, z);
            float past = n.distance - std::abs(settings.width) * n.width * 0.5f;
            if (past > 0.0f && fill && insidePath(samples, p.x, p.z)) {
                past = 0.0f;
            }
            if (past > falloff + margin) {
                continue;
            }
            float strength = 1.0f;
            if (past > margin) {
                const float t = falloff > 1e-6f ? 1.0f - (past - margin) / falloff : 0.0f;
                strength = t * t * (3.0f - 2.0f * t);
            }
            const float target = n.height + settings.offset;
            if (target > p.y ? raises : lowers) {
                data.setHeight(x, z, lerp(p.y, target, strength));
            }
            // Paint keeps to the path itself, with an edge about a cell wide.
            const float edge = clamp(1.0f - past / data.cellSize(), 0.0f, 1.0f);
            for (const auto& [mask, value] : masks) {
                data.setMask(mask, x, z, lerp(data.mask(mask, x, z), value, edge));
            }
        }
    }
}

} // namespace terrain

// --- TerrainSystem -------------------------------------------------------------------------

TerrainSystem::TerrainSystem(AssetManager& assets, bool watch) : m_assets(assets), m_watch(watch) {}

TerrainSystem::~TerrainSystem() {
    for (auto& [path, file] : m_files) {
        unwatch(file);
    }
}

void TerrainSystem::unwatch(File& file) {
    for (const std::uint32_t id : file.watches) {
        m_assets.unwatch(id);
    }
    file.watches.clear();
}

void TerrainSystem::read(const std::string& path, File& file) {
    std::string error;
    std::vector<std::string> files;
    auto data = loadTerrain(
        path, [this](std::string_view p) { return m_assets.readText(p); }, &error, &files);
    file.loaded = true;
    if (data) {
        if (file.data) {
            data->shareWith(*file.data); // rebuild only what changed
        }
        file.data = std::move(data);
    } else {
        log::error("{}: {}", path, error); // keeps the last good version, if any
    }
    unwatch(file);
    if (m_watch) {
        for (const std::string& used : files) {
            file.watches.push_back(m_assets.watch(used, [this, path] {
                if (const auto it = m_files.find(path); it != m_files.end()) {
                    read(path, it->second);
                }
            }));
        }
    }
}

TerrainSystem::File& TerrainSystem::load(std::string_view assetPath) {
    auto it = m_files.find(assetPath);
    if (it == m_files.end()) {
        it = m_files.emplace(std::string(assetPath), File{}).first;
    }
    if (!it->second.loaded) {
        read(it->first, it->second);
    }
    return it->second;
}

const TerrainData* TerrainSystem::file(std::string_view assetPath) {
    if (assetPath.empty()) {
        return nullptr;
    }
    const File& file = load(assetPath);
    return file.data ? &*file.data : nullptr;
}

void TerrainSystem::setFile(std::string_view assetPath, TerrainData data) {
    auto it = m_files.find(assetPath);
    if (it == m_files.end()) {
        it = m_files.emplace(std::string(assetPath), File{}).first;
    }
    it->second.loaded = true;
    it->second.data = std::move(data);
}

std::map<std::string, TerrainData> TerrainSystem::files() const {
    std::map<std::string, TerrainData> all;
    for (const auto& [path, file] : m_files) {
        if (file.data) {
            all.emplace(path, *file.data);
        }
    }
    return all;
}

bool TerrainSystem::saveFile(std::string_view assetPath, std::string* error) {
    const auto it = m_files.find(assetPath);
    if (it == m_files.end() || !it->second.data) {
        if (error != nullptr) {
            *error = "no terrain loaded from " + std::string(assetPath);
        }
        return false;
    }
    std::vector<TerrainFileOutput> files = saveTerrain(*it->second.data, assetPath);
    // Images first, so the JSON never names one that is not there yet.
    std::rotate(files.begin(), files.begin() + 1, files.end());
    for (const TerrainFileOutput& file : files) {
        const std::string target = m_assets.resolve(file.assetPath);
        std::error_code ignored;
        std::filesystem::create_directories(std::filesystem::path(target).parent_path(), ignored);
        if (!fs::writeFile(target, file.bytes)) {
            if (error != nullptr) {
                *error = "cannot write " + target;
            }
            return false;
        }
    }
    read(it->first, it->second);
    return true;
}

void TerrainSystem::update(World& world) {
    // Files.
    for (const Entity e : world.query<TerrainGround>()) {
        const Terrain* terrain = world.get<Terrain>(e);
        if (terrain == nullptr || terrain->file != world.get<TerrainGround>(e)->file) {
            world.remove<TerrainGround>(e);
        }
    }
    const std::vector<Entity> terrains = world.query<Terrain, Transform3D>();
    for (const Entity e : terrains) {
        const std::string path = world.get<Terrain>(e)->file;
        const TerrainData* contents = file(path);
        TerrainGround* ground = world.get<TerrainGround>(e);
        if (contents == nullptr) {
            world.remove<TerrainGround>(e);
        } else if (ground == nullptr) {
            world.add<TerrainGround>(e, {path, contents->version(), *contents, *contents, 0});
        } else if (ground->source != contents->version()) {
            ground->source = contents->version();
            ground->base = *contents;
        }
    }

    // Splines.
    struct Shaper {
        const SplineTerrain* settings;
        Entity path;
    };
    std::vector<Shaper> shapers;
    for (const Entity e : world.query<SplineTerrain>()) {
        const SplineTerrain* settings = world.get<SplineTerrain>(e);
        if (const Entity path = findSpline(world, e, settings->spline); path.valid()) {
            shapers.push_back({settings, path});
        }
    }
    for (const Entity e : terrains) {
        TerrainGround* ground = world.get<TerrainGround>(e);
        if (ground == nullptr) {
            continue;
        }
        const Mat4 toLocal = inverse(world.get<Transform3D>(e)->matrix());
        std::vector<SplineCurve> paths;
        detail::IdHash hash;
        hash.add(ground->base.version());
        for (const Shaper& shaper : shapers) {
            // Built in the terrain's own space, where the shaping happens.
            paths.emplace_back(*world.get<Spline>(shaper.path),
                               toLocal * worldTransform3D(world, shaper.path).matrix());
            const SplineTerrain& s = *shaper.settings;
            hash.add(s.width).add(s.falloff).add(s.offset).add(s.mode).add(s.fill);
            for (const auto* names : {&s.paint, &s.clear}) {
                hash.add(names->size());
                for (const std::string& name : *names) {
                    hash.add(name);
                }
            }
            for (const SplineSample& p : paths.back().samples()) {
                // To a tenth of a millimeter, so a ship carrying both does not reshape it.
                const auto rounded = [](float v) { return std::lround(v * 10000.0f); };
                hash.add(rounded(p.position.x)).add(rounded(p.position.y));
                hash.add(rounded(p.position.z)).add(rounded(p.width));
                hash.add(rounded(p.up.x)).add(rounded(p.up.y)).add(rounded(p.up.z));
            }
        }
        if (ground->shapedFrom == hash.value()) {
            continue;
        }
        ground->shapedFrom = hash.value();
        TerrainData shaped = ground->base;
        for (std::size_t i = 0; i < shapers.size(); ++i) {
            terrain::shape(shaped, *shapers[i].settings, paths[i]);
        }
        // Tiles that come out as they were keep their ids, so nothing rebuilds them.
        shaped.shareWith(ground->data);
        ground->data = std::move(shaped);
    }
}

bool TerrainSystem::edit(World& world, Entity terrain,
                         const std::function<void(TerrainData&)>& change) {
    TerrainGround* ground = world.get<TerrainGround>(terrain);
    if (ground == nullptr) {
        return false;
    }
    change(ground->base);
    return true;
}

} // namespace splitter
