#pragma once
// Private: drawing terrain, its layers, and foliage.
//
// The ground is drawn tile by tile. A tile has a mesh for its shape, as coarse
// as its distance allows, and one more per layer that shows on it, blended over
// the ones below. Foliage is uploaded tile by tile, too. Everything is kept
// until the ground under it changes.

#include "splitter/ecs/Entity.hpp"
#include "splitter/render/Renderer3D.hpp"
#include "splitter/terrain/Terrain.hpp"

#include <cstdint>
#include <map>
#include <unordered_map>
#include <vector>

namespace splitter {

class RenderAssets3D;
class World;
struct MeshRenderer;

namespace detail {

/// What a MeshRenderer's fields make its surface look like. `model` may be null.
Material3D materialOf(const MeshRenderer& renderer, const Model* model, RenderAssets3D& assets);

/// Whether an entity's MeshRenderer is a material (or plant) for a terrain
/// rather than something to draw at the entity.
bool drawnWithTerrain(const World& world, Entity entity);

/// One tile's surface, sampled every `step` cells. The texture coordinate's u is
/// the strength of `rule` (1 without one). Edges hang down a little, to hide
/// gaps next to tiles with another step.
MeshData terrainTileMesh(const TerrainData& data, int holes, int tileX, int tileZ, int step,
                         const TerrainRule* rule);

class TerrainScene {
public:
    /// Submits every terrain. Call between beginFrame and endFrame. Tiles out of
    /// sight are kept up to `shadowDistance` away, for the shadows they cast.
    void draw(World& world, Renderer3D& renderer, RenderAssets3D& assets, float alpha,
              float shadowDistance);

    /// Tile meshes and foliage tiles made so far, for tests and tuning.
    [[nodiscard]] std::size_t meshesBuilt() const { return m_meshesBuilt; }
    [[nodiscard]] std::size_t foliageBuilt() const { return m_foliageBuilt; }

private:
    struct Surface {
        std::uint64_t id = 0;
        Mesh mesh;
        bool empty = true;
        /// At full strength everywhere, so nothing below shows.
        bool full = false;
        bool seen = false;
    };
    struct Tile {
        Tile() = default;
        // Only movable: said outright because MSVC's maps may throw when moved,
        // which would make a growing vector try to copy them instead.
        Tile(Tile&&) = default;
        Tile& operator=(Tile&&) = default;

        std::uint64_t boundsId = 0;
        Aabb bounds;
        /// By layer entity; the ground itself is under the terrain's entity.
        std::unordered_map<std::uint64_t, Surface> surfaces;
        bool seen = false;
    };
    struct Plants {
        std::uint64_t id = 0;
        Instances3D copies;
        bool seen = false;
    };
    struct View;

    void drawGround(World& world, Entity entity, const View& view);
    void drawFoliage(World& world, Entity terrain, Entity entity, const View& view);
    const Aabb& boundsOf(Tile& tile, const TerrainData& data, int x, int z);

    std::unordered_map<std::uint64_t, std::vector<Tile>> m_terrains;
    /// By foliage entity, then tile.
    std::unordered_map<std::uint64_t, std::unordered_map<int, Plants>> m_foliage;
    std::size_t m_meshesBuilt = 0;
    std::size_t m_foliageBuilt = 0;
};

} // namespace detail
} // namespace splitter
