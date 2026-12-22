#pragma once
// The ground itself: a grid of heights, plus named painted maps ("masks").
//
// Heights and masks are stored in square tiles that copies share until one of
// them changes, so copying a whole terrain is cheap (undo keeps copies), and
// comparing tile ids tells exactly which parts changed (only those are drawn,
// collided with, and walked on anew).

#include "splitter/core/Math3D.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

/// Heights and masks on a grid. The grid lies on the XZ plane of the terrain's
/// own space, centered on its origin, `cellSize` meters between samples.
///
/// A sample is a grid corner: a terrain of 4 x 4 cells has 5 x 5 samples.
/// Sample (0, 0) is the corner at the lowest x and z.
class TerrainData {
public:
    /// Cells along a tile's side.
    static constexpr int kTileCells = 32;
    /// Most cells along a side.
    static constexpr int kMaxCells = 8192;

    TerrainData() : TerrainData(1, 1, 1.0f) {}
    /// Flat ground at height 0, without masks. Sizes are clamped to 1..kMaxCells.
    TerrainData(int cellsX, int cellsZ, float cellSize);

    [[nodiscard]] int cellsX() const { return m_cellsX; }
    [[nodiscard]] int cellsZ() const { return m_cellsZ; }
    [[nodiscard]] float cellSize() const { return m_cellSize; }
    /// Meters along x and z.
    [[nodiscard]] Vec2 size() const {
        return {static_cast<float>(m_cellsX) * m_cellSize,
                static_cast<float>(m_cellsZ) * m_cellSize};
    }

    // --- Samples. Coordinates off the grid read the nearest sample and write nothing. ---

    [[nodiscard]] float height(int x, int z) const;
    void setHeight(int x, int z, float height);

    /// Mask names, in the order they were added.
    [[nodiscard]] const std::vector<std::string>& masks() const { return m_maskNames; }
    /// Index of a mask, or -1.
    [[nodiscard]] int maskIndex(std::string_view name) const;
    /// Index of a mask, added (all 0) if missing.
    int addMask(std::string_view name);
    void removeMask(std::string_view name);
    /// 0 to 1, stored in 255 steps. 0 for a mask of -1.
    [[nodiscard]] float mask(int mask, int x, int z) const;
    void setMask(int mask, int x, int z, float value);

    [[nodiscard]] Vec3 position(int x, int z) const;
    /// The slope at a sample, from its neighbors.
    [[nodiscard]] Vec3 normal(int x, int z) const;

    // --- Anywhere, in the terrain's own space. ---

    /// Where a point is on the grid: (0, 0) is the first sample, (1, 0) the next along x.
    [[nodiscard]] Vec2 toGrid(float x, float z) const;
    /// Whether a point is above or below the grid.
    [[nodiscard]] bool covers(float x, float z) const;
    /// The surface's height, on the same triangles that are drawn and collided with.
    [[nodiscard]] float heightAt(float x, float z) const;
    /// The surface's direction, smoothed between samples as it is lit.
    [[nodiscard]] Vec3 normalAt(float x, float z) const;
    [[nodiscard]] float maskAt(int mask, float x, float z) const;
    /// Distance along `ray` (whose direction need not have length 1) to the
    /// surface seen from above. Passes through cells touching a sample where
    /// `holes` is over one half.
    [[nodiscard]] std::optional<float> raycast(const Ray& ray, float maxDistance,
                                               int holes = -1) const;

    // --- Tiles ---

    [[nodiscard]] int tilesX() const { return m_tilesX; }
    [[nodiscard]] int tilesZ() const { return m_tilesZ; }
    /// Cells a tile covers: from (x0, z0) up to (x1, z1).
    struct Cells {
        int x0 = 0;
        int z0 = 0;
        int x1 = 0;
        int z1 = 0;
    };
    [[nodiscard]] Cells tileCells(int tileX, int tileZ) const;
    /// A number that changes when anything a tile's surface depends on does:
    /// its heights, and those next to it.
    [[nodiscard]] std::uint64_t surfaceId(int tileX, int tileZ) const;
    /// The same for a mask within a tile (up to and including its far edges).
    [[nodiscard]] std::uint64_t maskId(int mask, int tileX, int tileZ) const;
    /// Whether a mask is 0 all over a tile and its edges.
    [[nodiscard]] bool maskEmpty(int mask, int tileX, int tileZ) const;
    /// Whether any cell of a tile touches a hole.
    [[nodiscard]] bool tileHasHoles(int holes, int tileX, int tileZ) const;
    [[nodiscard]] Aabb tileBounds(int tileX, int tileZ) const;

    /// Changes whenever anything changes. Copies keep the number.
    [[nodiscard]] std::uint64_t version() const { return m_version; }
    /// Whether the size, heights, and masks are the same.
    [[nodiscard]] bool sameAs(const TerrainData& other) const;
    /// Shares every tile that has the same contents in `other`, taking over its
    /// ids, so what was built from `other` is still good for those tiles.
    void shareWith(const TerrainData& other);

private:
    static constexpr std::size_t kTileSamples =
        static_cast<std::size_t>(kTileCells) * static_cast<std::size_t>(kTileCells);
    template <typename T> struct Tile {
        std::uint64_t id = 0;
        /// Like `id`, for changes within the samples along one side that the
        /// next tile's surface depends on (see Side).
        std::array<std::uint64_t, 4> sides{};
        std::array<T, kTileSamples> samples{};
    };
    /// The first two columns, the last column, the first two rows, and the last row.
    enum Side : std::uint8_t { kLowX, kHighX, kLowZ, kHighZ };
    /// Null means all zero.
    template <typename T> using Tiles = std::vector<std::shared_ptr<Tile<T>>>;

    [[nodiscard]] std::size_t tileOf(int x, int z) const {
        return static_cast<std::size_t>(z / kTileCells) * static_cast<std::size_t>(m_storeX) +
               static_cast<std::size_t>(x / kTileCells);
    }
    static std::size_t inTile(int x, int z) {
        return static_cast<std::size_t>(z % kTileCells) * static_cast<std::size_t>(kTileCells) +
               static_cast<std::size_t>(x % kTileCells);
    }
    template <typename T> T read(const Tiles<T>& tiles, int x, int z) const;
    template <typename T> void write(Tiles<T>& tiles, int x, int z, T value);
    /// The id of a stored tile, or of one side of it. 0 off the grid.
    template <typename T>
    [[nodiscard]] std::uint64_t idOf(const Tiles<T>& tiles, int tileX, int tileZ,
                                     std::optional<Side> side = std::nullopt) const;

    int m_cellsX = 1;
    int m_cellsZ = 1;
    float m_cellSize = 1.0f;
    int m_tilesX = 1;
    int m_tilesZ = 1;
    /// Stored tiles along x and z: one more than drawn when the last column of
    /// samples starts a new tile.
    int m_storeX = 1;
    int m_storeZ = 1;
    std::uint64_t m_version = 0;
    Tiles<float> m_heights;
    std::vector<std::string> m_maskNames;
    std::vector<Tiles<std::uint8_t>> m_masks;
};

} // namespace splitter
