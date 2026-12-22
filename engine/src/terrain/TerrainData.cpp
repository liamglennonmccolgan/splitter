#include "splitter/terrain/TerrainData.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

namespace splitter {

namespace {

std::uint64_t nextId() {
    static std::atomic<std::uint64_t> last{0};
    return ++last;
}

std::uint64_t mix(std::uint64_t hash, std::uint64_t value) {
    hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
    return hash * 0xFF51AFD7ED558CCDull;
}

int tilesFor(int count) {
    return (count + TerrainData::kTileCells - 1) / TerrainData::kTileCells;
}

} // namespace

TerrainData::TerrainData(int cellsX, int cellsZ, float cellSize)
    : m_cellsX(std::clamp(cellsX, 1, kMaxCells)), m_cellsZ(std::clamp(cellsZ, 1, kMaxCells)),
      m_cellSize(std::max(cellSize, 0.001f)), m_tilesX(tilesFor(m_cellsX)),
      m_tilesZ(tilesFor(m_cellsZ)), m_storeX(tilesFor(m_cellsX + 1)),
      m_storeZ(tilesFor(m_cellsZ + 1)), m_version(nextId()),
      m_heights(static_cast<std::size_t>(m_storeX) * static_cast<std::size_t>(m_storeZ)) {}

// --- Samples -----------------------------------------------------------------------------

template <typename T> T TerrainData::read(const Tiles<T>& tiles, int x, int z) const {
    x = std::clamp(x, 0, m_cellsX);
    z = std::clamp(z, 0, m_cellsZ);
    const auto& tile = tiles[tileOf(x, z)];
    return tile ? tile->samples[inTile(x, z)] : T{};
}

template <typename T> void TerrainData::write(Tiles<T>& tiles, int x, int z, T value) {
    if (x < 0 || z < 0 || x > m_cellsX || z > m_cellsZ) {
        return;
    }
    auto& tile = tiles[tileOf(x, z)];
    if ((tile ? tile->samples[inTile(x, z)] : T{}) == value) {
        return;
    }
    if (!tile) {
        tile = std::make_shared<Tile<T>>();
    } else if (tile.use_count() > 1) {
        tile = std::make_shared<Tile<T>>(*tile); // another terrain still has the old one
    }
    tile->id = nextId();
    tile->samples[inTile(x, z)] = value;
    const int column = x % kTileCells;
    const int row = z % kTileCells;
    const auto touch = [&](Side side, bool touched) {
        if (touched) {
            tile->sides[side] = tile->id;
        }
    };
    touch(kLowX, column <= 1);
    touch(kHighX, column == kTileCells - 1);
    touch(kLowZ, row <= 1);
    touch(kHighZ, row == kTileCells - 1);
    m_version = tile->id;
}

template <typename T>
std::uint64_t TerrainData::idOf(const Tiles<T>& tiles, int tileX, int tileZ,
                                std::optional<Side> side) const {
    if (tileX < 0 || tileZ < 0 || tileX >= m_storeX || tileZ >= m_storeZ) {
        return 0;
    }
    const auto& tile = tiles[tileOf(tileX * kTileCells, tileZ * kTileCells)];
    if (!tile) {
        return 0;
    }
    return side ? tile->sides[*side] : tile->id;
}

float TerrainData::height(int x, int z) const {
    return read(m_heights, x, z);
}

void TerrainData::setHeight(int x, int z, float height) {
    if (std::isfinite(height)) {
        write(m_heights, x, z, height);
    }
}

int TerrainData::maskIndex(std::string_view name) const {
    const auto it = std::find(m_maskNames.begin(), m_maskNames.end(), name);
    return it == m_maskNames.end() ? -1 : static_cast<int>(it - m_maskNames.begin());
}

int TerrainData::addMask(std::string_view name) {
    if (const int index = maskIndex(name); index >= 0) {
        return index;
    }
    m_maskNames.emplace_back(name);
    m_masks.emplace_back(m_heights.size());
    m_version = nextId();
    return static_cast<int>(m_maskNames.size()) - 1;
}

void TerrainData::removeMask(std::string_view name) {
    if (const int index = maskIndex(name); index >= 0) {
        m_maskNames.erase(m_maskNames.begin() + index);
        m_masks.erase(m_masks.begin() + index);
        m_version = nextId();
    }
}

float TerrainData::mask(int mask, int x, int z) const {
    if (mask < 0 || static_cast<std::size_t>(mask) >= m_masks.size()) {
        return 0.0f;
    }
    return static_cast<float>(read(m_masks[static_cast<std::size_t>(mask)], x, z)) / 255.0f;
}

void TerrainData::setMask(int mask, int x, int z, float value) {
    if (mask >= 0 && static_cast<std::size_t>(mask) < m_masks.size()) {
        write(m_masks[static_cast<std::size_t>(mask)], x, z,
              static_cast<std::uint8_t>(std::lround(clamp(value, 0.0f, 1.0f) * 255.0f)));
    }
}

Vec3 TerrainData::position(int x, int z) const {
    const Vec2 half = size() * 0.5f;
    return {static_cast<float>(x) * m_cellSize - half.x, height(x, z),
            static_cast<float>(z) * m_cellSize - half.y};
}

Vec3 TerrainData::normal(int x, int z) const {
    // One-sided at the borders, where one neighbor is the sample itself.
    const float runX =
        static_cast<float>(std::min(x + 1, m_cellsX) - std::max(x - 1, 0)) * m_cellSize;
    const float runZ =
        static_cast<float>(std::min(z + 1, m_cellsZ) - std::max(z - 1, 0)) * m_cellSize;
    return normalize(Vec3{(height(x - 1, z) - height(x + 1, z)) / runX, 1.0f,
                          (height(x, z - 1) - height(x, z + 1)) / runZ});
}

// --- Anywhere ----------------------------------------------------------------------------

Vec2 TerrainData::toGrid(float x, float z) const {
    const Vec2 half = size() * 0.5f;
    return {(x + half.x) / m_cellSize, (z + half.y) / m_cellSize};
}

bool TerrainData::covers(float x, float z) const {
    const Vec2 g = toGrid(x, z);
    return g.x >= 0.0f && g.y >= 0.0f && g.x <= static_cast<float>(m_cellsX) &&
           g.y <= static_cast<float>(m_cellsZ);
}

namespace {

/// The cell a grid position is in, and how far across it.
struct InCell {
    int x = 0;
    int z = 0;
    float fx = 0.0f;
    float fz = 0.0f;
};

InCell inCell(const TerrainData& data, Vec2 grid) {
    const float gx = clamp(grid.x, 0.0f, static_cast<float>(data.cellsX()));
    const float gz = clamp(grid.y, 0.0f, static_cast<float>(data.cellsZ()));
    InCell c;
    c.x = std::min(static_cast<int>(gx), data.cellsX() - 1);
    c.z = std::min(static_cast<int>(gz), data.cellsZ() - 1);
    c.fx = gx - static_cast<float>(c.x);
    c.fz = gz - static_cast<float>(c.z);
    return c;
}

} // namespace

float TerrainData::heightAt(float x, float z) const {
    const InCell c = inCell(*this, toGrid(x, z));
    const float h00 = height(c.x, c.z);
    const float h11 = height(c.x + 1, c.z + 1);
    // Each cell is split from its (0, 0) corner to its (1, 1) corner.
    if (c.fz >= c.fx) {
        const float h01 = height(c.x, c.z + 1);
        return h00 + (h01 - h00) * c.fz + (h11 - h01) * c.fx;
    }
    const float h10 = height(c.x + 1, c.z);
    return h00 + (h10 - h00) * c.fx + (h11 - h10) * c.fz;
}

Vec3 TerrainData::normalAt(float x, float z) const {
    const InCell c = inCell(*this, toGrid(x, z));
    const Vec3 near = lerp(normal(c.x, c.z), normal(c.x + 1, c.z), c.fx);
    const Vec3 far = lerp(normal(c.x, c.z + 1), normal(c.x + 1, c.z + 1), c.fx);
    return normalize(lerp(near, far, c.fz));
}

float TerrainData::maskAt(int index, float x, float z) const {
    const InCell c = inCell(*this, toGrid(x, z));
    const float near = lerp(mask(index, c.x, c.z), mask(index, c.x + 1, c.z), c.fx);
    const float far = lerp(mask(index, c.x, c.z + 1), mask(index, c.x + 1, c.z + 1), c.fx);
    return lerp(near, far, c.fz);
}

std::optional<float> TerrainData::raycast(const Ray& ray, float maxDistance, int holes) const {
    // Clip the ray to the grid's square, then walk the cells it crosses.
    const Vec2 half = size() * 0.5f;
    float t0 = 0.0f;
    float t1 = maxDistance;
    const auto slab = [&](float origin, float direction, float extent) {
        if (std::abs(direction) < 1e-12f) {
            return std::abs(origin) <= extent;
        }
        float a = (-extent - origin) / direction;
        float b = (extent - origin) / direction;
        if (a > b) {
            std::swap(a, b);
        }
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
        return t0 <= t1;
    };
    if (!slab(ray.origin.x, ray.direction.x, half.x) ||
        !slab(ray.origin.z, ray.direction.z, half.y)) {
        return std::nullopt;
    }
    const Vec3 start = ray.at(t0);
    const InCell c = inCell(*this, toGrid(start.x, start.z));
    int x = c.x;
    int z = c.z;
    const int stepX = ray.direction.x >= 0.0f ? 1 : -1;
    const int stepZ = ray.direction.z >= 0.0f ? 1 : -1;
    constexpr float kNever = std::numeric_limits<float>::infinity();
    // Distance along the ray at which it leaves the cell on each axis.
    const auto leave = [&](int cell, int step, float origin, float direction, float extent) {
        if (std::abs(direction) < 1e-12f) {
            return kNever;
        }
        const float edge = static_cast<float>(cell + (step > 0 ? 1 : 0)) * m_cellSize - extent;
        return (edge - origin) / direction;
    };
    // Rays a hair outside a triangle still hit it, so none slip through seams.
    constexpr float kSlack = -1e-4f;
    while (x >= 0 && z >= 0 && x < m_cellsX && z < m_cellsZ) {
        std::optional<float> best;
        const Vec3 p00 = position(x, z);
        const Vec3 p01 = position(x, z + 1);
        const Vec3 p11 = position(x + 1, z + 1);
        const Vec3 p10 = position(x + 1, z);
        const bool open00 = mask(holes, x, z) > 0.5f || mask(holes, x + 1, z + 1) > 0.5f;
        const auto hit = [&](Vec3 a, Vec3 b, Vec3 d) {
            const Vec3 ab = b - a;
            const Vec3 ad = d - a;
            const Vec3 n = cross(ab, ad);
            const float facing = -dot(ray.direction, n);
            if (facing <= 1e-12f) {
                return;
            }
            const Vec3 from = ray.origin - a;
            const Vec3 turned = cross(from, ray.direction);
            const float u = dot(ad, turned) / facing;
            const float v = -dot(ab, turned) / facing;
            const float t = dot(from, n) / facing;
            if (u >= kSlack && v >= kSlack && u + v <= 1.0f - kSlack && t >= 0.0f &&
                t <= maxDistance && (!best || t < *best)) {
                best = t;
            }
        };
        if (!open00 && mask(holes, x, z + 1) <= 0.5f) {
            hit(p00, p01, p11);
        }
        if (!open00 && mask(holes, x + 1, z) <= 0.5f) {
            hit(p00, p11, p10);
        }
        if (best) {
            return best;
        }
        const float leaveX = leave(x, stepX, ray.origin.x, ray.direction.x, half.x);
        const float leaveZ = leave(z, stepZ, ray.origin.z, ray.direction.z, half.y);
        if (std::min(leaveX, leaveZ) > t1) {
            return std::nullopt;
        }
        (leaveX < leaveZ ? x : z) += leaveX < leaveZ ? stepX : stepZ;
    }
    return std::nullopt;
}

// --- Tiles -------------------------------------------------------------------------------

TerrainData::Cells TerrainData::tileCells(int tileX, int tileZ) const {
    const int x0 = tileX * kTileCells;
    const int z0 = tileZ * kTileCells;
    return {x0, z0, std::min(x0 + kTileCells, m_cellsX), std::min(z0 + kTileCells, m_cellsZ)};
}

std::uint64_t TerrainData::surfaceId(int tileX, int tileZ) const {
    // The far edges are the next tiles' first samples, and normals along every
    // edge look one sample past it.
    std::uint64_t hash = mix(1, idOf(m_heights, tileX, tileZ));
    hash = mix(hash, idOf(m_heights, tileX - 1, tileZ, kHighX));
    hash = mix(hash, idOf(m_heights, tileX + 1, tileZ, kLowX));
    hash = mix(hash, idOf(m_heights, tileX, tileZ - 1, kHighZ));
    hash = mix(hash, idOf(m_heights, tileX, tileZ + 1, kLowZ));
    hash = mix(hash, idOf(m_heights, tileX - 1, tileZ + 1, kHighX));
    hash = mix(hash, idOf(m_heights, tileX + 1, tileZ - 1, kHighZ));
    return mix(hash, idOf(m_heights, tileX + 1, tileZ + 1, kLowX));
}

std::uint64_t TerrainData::maskId(int mask, int tileX, int tileZ) const {
    if (mask < 0 || static_cast<std::size_t>(mask) >= m_masks.size()) {
        return 0;
    }
    const auto& tiles = m_masks[static_cast<std::size_t>(mask)];
    std::uint64_t hash = mix(1, idOf(tiles, tileX, tileZ));
    hash = mix(hash, idOf(tiles, tileX + 1, tileZ, kLowX));
    hash = mix(hash, idOf(tiles, tileX, tileZ + 1, kLowZ));
    return mix(hash, idOf(tiles, tileX + 1, tileZ + 1, kLowX));
}

bool TerrainData::maskEmpty(int index, int tileX, int tileZ) const {
    if (index < 0 || static_cast<std::size_t>(index) >= m_masks.size()) {
        return true;
    }
    const Cells c = tileCells(tileX, tileZ);
    for (int z = c.z0; z <= c.z1; ++z) {
        for (int x = c.x0; x <= c.x1; ++x) {
            if (mask(index, x, z) > 0.0f) {
                return false;
            }
        }
    }
    return true;
}

bool TerrainData::tileHasHoles(int holes, int tileX, int tileZ) const {
    if (holes < 0) {
        return false;
    }
    const Cells c = tileCells(tileX, tileZ);
    for (int z = c.z0; z <= c.z1; ++z) {
        for (int x = c.x0; x <= c.x1; ++x) {
            if (mask(holes, x, z) > 0.5f) {
                return true;
            }
        }
    }
    return false;
}

Aabb TerrainData::tileBounds(int tileX, int tileZ) const {
    const Cells c = tileCells(tileX, tileZ);
    Aabb box;
    for (int z = c.z0; z <= c.z1; ++z) {
        for (int x = c.x0; x <= c.x1; ++x) {
            box.add(position(x, z));
        }
    }
    return box;
}

bool TerrainData::sameAs(const TerrainData& other) const {
    if (m_version == other.m_version) {
        return true;
    }
    if (m_cellsX != other.m_cellsX || m_cellsZ != other.m_cellsZ ||
        m_cellSize != other.m_cellSize || m_maskNames != other.m_maskNames) {
        return false;
    }
    const auto same = []<typename T>(const Tiles<T>& a, const Tiles<T>& b) {
        static const Tile<T> kZero{};
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (a[i] != b[i] && (a[i] ? *a[i] : kZero).samples != (b[i] ? *b[i] : kZero).samples) {
                return false;
            }
        }
        return true;
    };
    if (!same(m_heights, other.m_heights)) {
        return false;
    }
    for (std::size_t i = 0; i < m_masks.size(); ++i) {
        if (!same(m_masks[i], other.m_masks[i])) {
            return false;
        }
    }
    return true;
}

void TerrainData::shareWith(const TerrainData& other) {
    if (m_cellsX != other.m_cellsX || m_cellsZ != other.m_cellsZ ||
        m_cellSize != other.m_cellSize) {
        return;
    }
    const auto share = []<typename T>(Tiles<T>& mine, const Tiles<T>& theirs) {
        static const Tile<T> kZero{};
        for (std::size_t i = 0; i < mine.size(); ++i) {
            if (mine[i] != theirs[i] && (mine[i] ? *mine[i] : kZero).samples ==
                                            (theirs[i] ? *theirs[i] : kZero).samples) {
                mine[i] = theirs[i];
            }
        }
    };
    share(m_heights, other.m_heights);
    for (std::size_t i = 0; i < m_masks.size(); ++i) {
        if (const int j = other.maskIndex(m_maskNames[i]); j >= 0) {
            share(m_masks[i], other.m_masks[static_cast<std::size_t>(j)]);
        }
    }
    if (sameAs(other)) {
        m_version = other.m_version;
    }
}

} // namespace splitter
