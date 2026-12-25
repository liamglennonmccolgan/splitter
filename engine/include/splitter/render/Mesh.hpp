#pragma once
// CPU-side 3D geometry: vertices, indices, and built-in primitive shapes.
// Renderer3D uploads a MeshData to the GPU; physics and navigation read the
// same data, so a level's collision and navmesh can come from its render meshes.

#include "splitter/core/Math3D.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

/// One vertex: position and normal in model space, plus a texture coordinate
/// (origin at the image's top-left, as in glTF).
struct Vertex3D {
    Vec3 position;
    Vec3 normal{0.0f, 1.0f, 0.0f};
    Vec2 uv;
};

/// Which joints move a vertex of a skinned mesh, and how much (weights sum to 1).
struct SkinWeights {
    std::array<std::uint16_t, 4> joints{};
    std::array<float, 4> weights{1.0f, 0.0f, 0.0f, 0.0f};
};

/// One morph target (blend shape) of a mesh: how far each vertex moves at
/// weight 1, in the same space as the mesh's vertices.
struct MorphTarget {
    std::vector<Vec3> positions;
    /// Changes to the normals; empty if the target leaves them alone.
    std::vector<Vec3> normals;
    /// The farthest any vertex moves.
    float reach = 0.0f;
};

/// An indexed triangle list. Triangles wind counter-clockwise when seen from
/// the front, as in glTF.
struct MeshData {
    std::vector<Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    Aabb bounds;
    /// For skinned meshes, one entry per vertex (indices into the model skin's
    /// joints); empty for rigid meshes. Skinned vertices are in bind space.
    std::vector<SkinWeights> skin;
    /// Shapes the mesh can be bent toward, by weights set when it is drawn.
    std::vector<MorphTarget> morphs;

    /// Recomputes `bounds` from the vertices.
    void computeBounds();
    /// Appends another mesh, transformed by `transform`. Skin weights and
    /// morph targets are dropped.
    void append(const MeshData& other, const Mat4& transform = Mat4::identity());
    [[nodiscard]] std::size_t triangleCount() const { return indices.size() / 3; }
};

/// Built-in shapes, centered on the origin unless noted, sized in meters.
namespace primitives {

/// A box. Each face maps the whole texture.
MeshData box(Vec3 size = {1.0f, 1.0f, 1.0f});
/// A flat square on the XZ plane facing +Y. Texture coordinates are in
/// meters, so a texture repeats once per meter.
MeshData plane(Vec2 size = {10.0f, 10.0f});
MeshData sphere(float radius = 0.5f, int segments = 24, int rings = 16);
/// Upright (along Y), with caps.
MeshData cylinder(float radius = 0.5f, float height = 1.0f, int segments = 24);
/// Upright capsule of total `height` (including both hemispheres), the usual
/// shape of a character.
MeshData capsule(float radius = 0.5f, float height = 2.0f, int segments = 16);
/// Upright cone with its base on y = -height/2.
MeshData cone(float radius = 0.5f, float height = 1.0f, int segments = 24);

/// The default-sized primitive for a name used in data files: "cube",
/// "plane", "sphere", "cylinder", "capsule", or "cone". nullopt for any other name.
std::optional<MeshData> byName(std::string_view name);

} // namespace primitives

} // namespace splitter
