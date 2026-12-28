#pragma once
// Loading 3D models from glTF 2.0 files into CPU-side data.

#include "splitter/core/Math.hpp"
#include "splitter/render/Image.hpp"
#include "splitter/render/Mesh.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

/// Physically based material values, as glTF defines them (metallic-roughness).
struct PbrFactors {
    /// 0 for dielectrics (plastic, wood, stone), 1 for bare metal.
    float metallic = 0.0f;
    /// 0 is mirror-smooth, 1 is fully rough.
    float roughness = 0.5f;
    /// Light the surface gives off, linear RGB (may exceed 1 for strong glows).
    Vec3 emissive;
    /// Strength of the normal map's bumps.
    float normalScale = 1.0f;
    /// How much the occlusion map darkens ambient light (0 to 1).
    float occlusionStrength = 1.0f;
    /// Cuts the surface away where its texture's alpha is below this (leaves,
    /// grass, wire fences). 0 cuts nothing.
    float alphaCutoff = 0.0f;
    /// Seen from both sides. Skinned parts are always one-sided.
    bool twoSided = false;
    /// The base color texture is one picture that ends at its edges instead of repeating,
    /// so nothing from its bottom shows along its top. Repeats anyway with a `uvScale`.
    bool clampTexture = false;

    friend bool operator==(const PbrFactors&, const PbrFactors&) = default;
};

/// One mesh of a model with a single material. A rigid part has its node's
/// rest transform applied, so it is in the model's own space; a skinned part
/// (`skin` >= 0) is in bind space and placed by its joints.
struct ModelPart {
    MeshData mesh;
    /// The material's base color factor (linear).
    Color color;
    /// Index into ModelData::images for the base color texture, or -1.
    int image = -1;
    PbrFactors pbr;
    /// Indices into ModelData::images, or -1: a tangent-space normal map, a
    /// metallic-roughness map (G: roughness, B: metallic), an occlusion map
    /// (R), and an emissive map.
    int normalImage = -1;
    int metallicRoughnessImage = -1;
    int occlusionImage = -1;
    int emissiveImage = -1;
    /// The node the part hangs from (index into ModelRig::nodes), so an
    /// animated node moves it.
    int node = -1;
    /// Index into ModelRig::skins for a skinned part, or -1.
    int skin = -1;
    /// For skinned parts: per joint, the bind-space box of the vertices it
    /// moves. Posed bounds are the union of these, moved by each joint.
    std::vector<Aabb> jointBounds;
};

/// One node of a model's hierarchy (a bone, or an object), at rest.
struct ModelNode {
    std::string name;
    /// Index of the parent node, or -1 for a root.
    int parent = -1;
    Vec3 translation;
    Quat rotation;
    Vec3 scale{1.0f, 1.0f, 1.0f};
    /// The morph targets of the node's mesh: a run of ModelRig::morphs.
    int firstMorph = 0;
    int morphCount = 0;
};

/// A morph target (blend shape) of one node's mesh, as animations and scripts
/// see it. Target i of the mesh is `ModelRig::morphs[firstMorph + i]`.
struct ModelMorph {
    /// As named in the model file ("smile"), or its number if it has no name.
    std::string name;
    int node = 0;
    /// Its weight at rest.
    float weight = 0.0f;
};

/// The joints a skinned mesh follows. Joint i is node `joints[i]`.
struct ModelSkin {
    std::vector<int> joints;
    /// Model space to each joint's space at bind time.
    std::vector<Mat4> inverseBind;
};

/// Keyframes for one property of one node.
struct AnimationChannel {
    enum class Path { Translation, Rotation, Scale, Weights };
    enum class Interpolation { Step, Linear, CubicSpline };
    int node = 0;
    Path path = Path::Translation;
    Interpolation interpolation = Interpolation::Linear;
    /// Key times in seconds, ascending.
    std::vector<float> times;
    /// 3 floats per key (4 for rotations, as x, y, z, w; one for each of the
    /// node's morph targets for weights). Cubic splines store
    /// in-tangent, value, out-tangent for each key.
    std::vector<float> values;
};

/// A named animation ("walk", "idle"): channels over `duration` seconds.
struct AnimationClip {
    std::string name;
    float duration = 0.0f;
    std::vector<AnimationChannel> channels;
};

/// Everything needed to pose a model: its nodes, skins, and clips. Shared by
/// every entity showing the model; each keeps only its own pose.
struct ModelRig {
    /// Parents come before their children.
    std::vector<ModelNode> nodes;
    std::vector<ModelSkin> skins;
    /// Every node's morph targets, node by node.
    std::vector<ModelMorph> morphs;
    std::vector<AnimationClip> clips;
    /// Each node's rest transform in model space, inverted: moves a rigid
    /// part from where it was baked to where its node is now.
    std::vector<Mat4> restInverse;

    [[nodiscard]] const AnimationClip* clip(std::string_view name) const;
    /// Index of the node named `name`, or -1.
    [[nodiscard]] int node(std::string_view name) const;
    [[nodiscard]] bool animated() const { return !clips.empty(); }
};

/// A whole model file: geometry, base-color materials, and its rig (nodes,
/// skins, and animation clips).
struct ModelData {
    std::vector<ModelPart> parts;
    std::vector<ImageData> images;
    /// At rest.
    Aabb bounds;
    ModelRig rig;
};

/// Reads a file next to the model, by path relative to the asset root.
using ModelFileReader = std::function<std::optional<std::string>(std::string_view assetPath)>;

/// Parses a `.gltf` (JSON plus `.bin` and image files) or `.glb` file.
/// `assetPath` is the model's own path, used to find files it refers to.
/// Returns nullopt and fills `error` on failure.
std::optional<ModelData> loadGltf(std::string_view bytes, std::string_view assetPath,
                                  const ModelFileReader& readFile, std::string* error = nullptr);

/// A model's name as data files write it: a file, and optionally one node in it
/// ("models/truck.glb#wheel-front-left").
struct ModelPath {
    std::string_view file;
    /// Empty for the whole file.
    std::string_view node;
};
ModelPath splitModelPath(std::string_view name);

/// One node of a model with everything below it, as a model of its own whose origin is the
/// node's: a wheel, a turret, a door, or one prop from a file full of them. It is still, with
/// no rig. Nodes with skinned meshes have no shape of their own, so they are left out.
/// Returns nullopt and fills `error` if there is no such node or nothing to draw in it.
std::optional<ModelData> modelNode(const ModelData& model, std::string_view node,
                                   std::string* error = nullptr);

} // namespace splitter
