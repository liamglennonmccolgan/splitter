#pragma once
// Geometry built along splines: roads, walls, tubes, and bent models in 3D, and ribbons and filled
// shapes in 2D. The same geometry is drawn, collided with, and walked on.

#include "splitter/assets/AssetCache.hpp"
#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"
#include "splitter/render/Mesh.hpp"
#include "splitter/spline/Spline.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace splitter {

class ComponentRegistry;
class World;
class Renderer2D;
class Texture;

/// Replaces the shape of the entity's MeshRenderer (which still gives the
/// material) with one built along a spline. A Collider of shape "mesh" with no
/// mesh of its own uses it too, and so does the navmesh.
struct SplineMesh {
    /// The spline to follow (see findSpline). Empty: this entity's own Spline,
    /// or its nearest parent's.
    std::string spline;
    /// "road": a box, `size.x` wide, with its top on the path and `size.y`
    ///     thick (0 for a flat strip). Raise it with `offset` for a wall.
    /// "tube": round, `size.x` wide and `size.y` high, centered on the path.
    /// "outline": the closed shape in `outline`, swept along the path.
    /// "bend": the MeshRenderer's model, repeated end to end along its Z axis
    ///     and bent to the path. It is cut finely enough to follow every curve,
    ///     so any model will do.
    /// For rows of separate things (posts, trees, lamps), see SplineCopies.
    std::string shape = "road";
    Vec2 size{4.0f, 0.2f};
    /// Points across the path for "outline": x to the right, y up.
    std::vector<Vec2> outline;
    /// Moves the shape across the path: x to the right, y up.
    Vec2 offset;
    /// "bend": meters each length of the model covers, adjusted a little so they
    /// fit the path evenly. 0 uses the model's own length.
    float spacing = 0.0f;
    /// "bend": scales the model first.
    Vec3 scale{1.0f, 1.0f, 1.0f};
    /// Closes the ends of an open path (not for "bend").
    bool caps = true;
    /// Most the path may turn between two cross-sections: smaller is rounder
    /// and has more triangles. Degrees in data files.
    float maxAngle = degreesToRadians(5.0f);
};

/// Draws a ribbon along a spline, and optionally fills the area inside it, in
/// 2D: ground, ropes, rivers, hills. A Collider2D of shape "spline" is solid
/// in the same places.
struct SplineShape2D {
    /// The spline to follow, as in SplineMesh.
    std::string spline;
    /// How wide the ribbon is, centered on the path. 0 draws none.
    float width = 0.5f;
    /// Repeats along the ribbon, its height across the ribbon's width.
    std::string texture;
    Color color;
    /// Fills the area the path encloses (an open path is closed with a straight line).
    bool filled = false;
    /// Repeats every `fillTextureSize` units.
    std::string fillTexture;
    float fillTextureSize = 1.0f;
    Color fillColor;
    int layer = 0;
};

/// Registers SplineMesh and SplineShape2D.
void registerSplineRenderComponents(ComponentRegistry& registry);

// --- 3D ------------------------------------------------------------------------------

/// Builds a SplineMesh's triangles along `curve`. "bend" returns one mesh per
/// entry of `source` (a model's parts); the others return one mesh and ignore
/// `source`.
[[nodiscard]] std::vector<MeshData>
buildSplineMesh(const SplineMesh& mesh, const SplineCurve& curve, std::span<const MeshData> source);

/// What a collider shaped by a SplineMesh is made of. It is the same whether
/// the body is static, kinematic, or dynamic.
struct SplineSolid {
    std::vector<MeshData> pieces;
    /// True: each piece is convex and solid (roads, tubes, outlines). False:
    /// the pieces' triangles themselves (bent models and flat strips).
    bool convex = false;
};
[[nodiscard]] SplineSolid buildSplineSolid(const SplineMesh& mesh, const SplineCurve& curve,
                                           std::span<const MeshData> source);

/// A number that changes whenever the mesh an entity's SplineMesh makes would
/// (except when a model file reloads). 0 if it makes none: no SplineMesh, or
/// no spline.
[[nodiscard]] std::uint64_t splineMeshVersion(World& world, Entity entity);

/// Turns a MeshRenderer's mesh name into a model's parts.
using ModelLoader = std::function<std::vector<MeshData>(std::string_view name)>;
/// The mesh for an entity's SplineMesh, in the entity's own space. Empty if it
/// makes none.
[[nodiscard]] std::vector<MeshData> entitySplineMesh(World& world, Entity entity,
                                                     const ModelLoader& load);
/// What its collider is made of, in the same space.
[[nodiscard]] SplineSolid entitySplineSolid(World& world, Entity entity, const ModelLoader& load);

// --- 2D ------------------------------------------------------------------------------

/// Triangles in 2D, with texture coordinates in world units: along the path
/// and across it (0 to 1) for a ribbon, x and -y for a fill.
struct Shape2D {
    std::vector<Vec2> points;
    std::vector<Vec2> uvs;
    std::vector<std::uint32_t> indices;
};

/// A ribbon `width` wide along a path.
[[nodiscard]] Shape2D buildRibbon(const SplineCurve& curve, float width);
/// The area a path encloses, grown by `grow` on every side.
[[nodiscard]] Shape2D buildFill(const SplineCurve& curve, float grow = 0.0f);

/// Like splineMeshVersion, for the shape of a SplineShape2D or of a Collider2D
/// on an entity with a Spline. 0 without a spline.
[[nodiscard]] std::uint64_t splineShapeVersion(World& world, Entity entity);

/// What a Collider2D of shape "spline" is solid in, in the entity's own space:
/// its SplineShape2D as drawn. Without one, the area inside a closed spline, or
/// a line `radius` thick on each side of an open one.
[[nodiscard]] Shape2D splineColliderShape(World& world, Entity entity, float radius);

/// Draws SplineShape2Ds, rebuilding their triangles only when they change.
class SplineShapes2D {
public:
    /// Call between Renderer2D::beginFrame and endFrame.
    void draw(World& world, Renderer2D& renderer, AssetCache<Texture>& textures, float alpha);

private:
    struct Built {
        std::uint64_t version = 0;
        Shape2D ribbon;
        Shape2D fill;
        bool seen = false;
    };
    std::unordered_map<std::uint64_t, Built> m_built;
};

} // namespace splitter
