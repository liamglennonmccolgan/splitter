#pragma once
// Terrain components: the ground, the layers that cover it, the plants that
// grow on it, and the splines that shape it.
//
//     ground                 Transform3D, Terrain, MeshRenderer, Collider "mesh"
//       rock                 TerrainLayer, MeshRenderer (its material)
//       path                 TerrainLayer, MeshRenderer
//       grass                Foliage, MeshRenderer (its model and material)
//       trees                Foliage, MeshRenderer, Collider
//
// Layers and foliage are children of the terrain, so there can be any number of
// them and each is edited, saved, and scripted like any other entity.

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/terrain/TerrainData.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace splitter {

class ComponentRegistry;
class World;

/// Ground made from a grid of heights. The entity's MeshRenderer gives the
/// material that covers all of it (its mesh is not used; textures repeat every
/// meter, times `uvScale`), a Collider of shape "mesh" with no mesh of its own
/// makes it solid, and the navmesh covers it.
struct Terrain {
    /// The heights and masks: a `.terrain.json` file (see terrain/TerrainFile.hpp).
    std::string file;
    /// The mask that cuts holes, for caves and cellars: ground is missing around
    /// every sample where it is over one half.
    std::string holes = "holes";
    /// How fine distant ground is. 2 keeps full detail about twice as far away.
    float detail = 1.0f;
    /// Lays textures on steep ground from the side. Off, all are laid on from
    /// above, which stretches them down cliffs.
    bool cliffTextures = true;
};

/// Covers part of a terrain with the material of this entity's MeshRenderer.
/// Layers are drawn over each other in the order they are listed under the
/// terrain. Where a layer shows is its mask, times its slope and height rules.
struct TerrainLayer {
    /// The painted mask that places it. Empty: everywhere the rules allow.
    std::string mask;
    /// Ground this steep is covered (0 is level, 90 a cliff). Degrees in data files.
    float minSlope = 0.0f;
    float maxSlope = degreesToRadians(90.0f);
    /// How gradually it fades in and out at those slopes.
    float slopeFade = degreesToRadians(8.0f);
    /// Heights it covers, in the terrain's own space.
    float minHeight = -10000.0f;
    float maxHeight = 10000.0f;
    float heightFade = 1.0f;
};

/// Scatters copies of this entity's MeshRenderer model over a terrain: grass,
/// flowers, stones, whole forests. Copies are drawn, not entities, so there can
/// be hundreds of thousands. With a Collider on the entity every copy is solid.
/// For things with scripts or lives of their own, place prefabs instead (the
/// editor's Scatter brush does).
struct Foliage {
    /// Where it grows: denser where the mask is stronger. Empty: everywhere.
    std::string mask;
    /// Masks that keep it away (paths, mud).
    std::vector<std::string> avoid;
    /// Copies per square meter at full strength.
    float density = 1.0f;
    /// Smallest and largest size.
    Vec2 scale{0.8f, 1.2f};
    /// Turns each copy at random.
    bool randomTurn = true;
    /// 0 grows straight up, 1 stands square to the ground.
    float align = 0.0f;
    /// Moves copies along their up side, in meters: below 0 sinks them in.
    float offset = 0.0f;
    float minSlope = 0.0f;
    float maxSlope = degreesToRadians(35.0f);
    float slopeFade = degreesToRadians(8.0f);
    float minHeight = -10000.0f;
    float maxHeight = 10000.0f;
    float heightFade = 1.0f;
    /// Copies farther from the camera shrink away over the last fifth. Solid
    /// ones stay solid at any distance. 0 draws none.
    float drawDistance = 60.0f;
    /// How far the wind (Environment.wind) bends the top of a 1 m tall copy, in
    /// meters per 10 m/s. 0 stands still.
    float sway = 0.0f;
    /// How much lighter or darker copies are than each other: 0.1 is up to 10% either way.
    float colorVariation = 0.0f;
    /// Another number gives another arrangement.
    int seed = 0;
};

/// Shapes the terrain under a spline, for roads, riverbeds, ditches, dams, and
/// level building ground. The painted heights stay as they are underneath, so
/// moving the spline or removing this puts the ground back.
struct SplineTerrain {
    /// The spline to follow, as in SplineMesh.
    std::string spline;
    /// Meters across that take the spline's height, times its widths.
    float width = 4.0f;
    /// Meters over which the ground blends back on each side.
    float falloff = 3.0f;
    /// Moves the ground up or down from the spline.
    float offset = 0.0f;
    /// "level" cuts and fills, "raise" only fills, "lower" only cuts, "none"
    /// leaves the heights alone (to only paint).
    std::string mode = "level";
    /// Also shapes everything inside a closed spline.
    bool fill = false;
    /// Masks painted to full strength along it, and masks wiped.
    std::vector<std::string> paint;
    std::vector<std::string> clear;
};

/// The ground of a loaded Terrain, kept by TerrainSystem. Everything that
/// draws, collides with, or walks on a terrain reads `data`. Not registered.
struct TerrainGround {
    std::string file;
    /// Version of the file's contents `base` came from.
    std::uint64_t source = 0;
    /// Without what splines do to it. Games change this one (through TerrainSystem::edit).
    TerrainData base;
    TerrainData data;
    /// What `data` was made from.
    std::uint64_t shapedFrom = 0;
};

/// Registers Terrain, TerrainLayer, Foliage, and SplineTerrain.
void registerTerrainComponents(ComponentRegistry& registry);

/// The terrain a TerrainLayer or Foliage belongs to: itself or its nearest
/// parent with a Terrain. kNullEntity if there is none.
[[nodiscard]] Entity terrainOf(World& world, Entity entity);

/// Where something shows on a terrain: a mask, slopes, and heights.
struct TerrainRule {
    int mask = -1;
    /// True: nowhere (its mask does not exist).
    bool never = false;
    float minSlope = 0.0f;
    float maxSlope = 0.0f;
    float slopeFade = 0.0f;
    float minHeight = 0.0f;
    float maxHeight = 0.0f;
    float heightFade = 0.0f;

    /// 0 to 1 at a place with this mask value, normal, and height.
    [[nodiscard]] float strength(float maskValue, Vec3 normal, float height) const;
    /// 0 to 1 at a sample.
    [[nodiscard]] float at(const TerrainData& data, int x, int z) const;
};
[[nodiscard]] TerrainRule ruleOf(const TerrainLayer& layer, const TerrainData& data);
[[nodiscard]] TerrainRule ruleOf(const Foliage& foliage, const TerrainData& data);

// --- Geometry -----------------------------------------------------------------------------

/// One plant: where it stands in the terrain's own space (not scaled by the
/// terrain's transform), and its size.
struct FoliageCopy {
    Vec3 position;
    Quat rotation;
    float scale = 1.0f;
    /// 0 to 1, for telling copies apart (Foliage::colorVariation).
    float random = 0.0f;
};

/// The copies that grow on one tile. Always the same for the same ground,
/// and changing one spot leaves the copies elsewhere alone. `holes` is the
/// index of the terrain's hole mask, or -1.
[[nodiscard]] std::vector<FoliageCopy> foliageOn(const TerrainData& data, const Foliage& foliage,
                                                 int holes, int tileX, int tileZ);
/// A number that changes whenever foliageOn would return something else.
[[nodiscard]] std::uint64_t foliageId(const TerrainData& data, const Foliage& foliage, int holes,
                                      int tileX, int tileZ);

/// A copy's matrix, relative to its terrain's position and rotation
/// (foliageRoot). Copies keep their own size and shape on a scaled terrain.
[[nodiscard]] Mat4 copyMatrix(const FoliageCopy& copy, Vec3 terrainScale);
[[nodiscard]] Mat4 foliageRoot(const Transform3D& terrain);

// --- Asking about the ground ---------------------------------------------------------------

struct TerrainHit {
    Entity terrain;
    Vec3 position;
    Vec3 normal;
    float distance = 0.0f;
};

/// The first terrain surface along a ray (in world space).
[[nodiscard]] std::optional<TerrainHit> raycastTerrain(World& world, const Ray& ray,
                                                       float maxDistance);
/// The highest ground straight above or below a point.
[[nodiscard]] std::optional<TerrainHit> terrainAt(World& world, Vec3 point);

} // namespace splitter
