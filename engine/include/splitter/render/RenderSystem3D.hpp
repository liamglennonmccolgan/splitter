#pragma once
// Render extraction for 3D: reads cameras, lights, and MeshRenderers from the
// world and submits them to Renderer3D.

#include "splitter/assets/AssetCache.hpp"
#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"
#include "splitter/render/Renderer3D.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class World;
class AssetManager;
class HyperSystem;
struct AnimationGraph;
struct Environment;
namespace detail {
class TerrainScene;
}

/// Where an entity was before the latest simulation step, for smooth
/// rendering between steps (see PreviousTransform2D). Not registered.
struct PreviousTransform3D {
    Vec3 position;
    Quat rotation;
};

/// Records every entity's Transform3D into PreviousTransform3D. Call right
/// before each fixed simulation step.
void snapshotTransforms3D(World& world);

/// Turns the names used in MeshRenderer components into GPU models and
/// textures, loading each on first use. Model files and textures hot-reload.
class RenderAssets3D {
public:
    RenderAssets3D(Renderer3D& renderer, AssetManager& assets);
    ~RenderAssets3D();
    RenderAssets3D(const RenderAssets3D&) = delete;
    RenderAssets3D& operator=(const RenderAssets3D&) = delete;

    /// A built-in primitive ("cube", ...) or a .gltf / .glb asset path.
    /// nullptr if it cannot be loaded (the error is logged once).
    [[nodiscard]] const Model* model(std::string_view name);
    /// What a MeshRenderer draws: its model, or, with a SplineMesh, the shape
    /// that builds along its spline (rebuilt when it changes). nullptr if
    /// there is nothing to draw, and for terrain, its layers, and foliage.
    [[nodiscard]] const Model* model(World& world, Entity entity);
    /// Frees the shapes of SplineMeshes that are gone. Once per frame.
    void releaseUnusedSplineMeshes(World& world);
    [[nodiscard]] const Texture3D* texture(std::string_view assetPath);
    /// An animation graph file (AnimationStateMachine), or nullptr if it
    /// cannot be loaded. Reloading the file gives a new graph.
    [[nodiscard]] std::shared_ptr<const AnimationGraph> animationGraph(std::string_view assetPath);

    /// The sky for an Environment component: built from its gradient (with
    /// the sun of `sun`, if any) or its image, and rebuilt only when they
    /// change. nullptr for a "color" sky or an image that cannot be loaded.
    [[nodiscard]] const EnvironmentMap3D* environment(const Environment& environment,
                                                      const SunLight* sun);

    /// A mesh rebuilt by code (projected N-dimensional faces, for example),
    /// kept under `key` until replaced. Returns nullptr for empty data.
    const Mesh* dynamicMesh(std::uint64_t key, MeshData data);
    /// Frees every dynamic mesh whose key is not in `keep`.
    void keepDynamicMeshes(const std::vector<std::uint64_t>& keep);

    /// The meshes and copies made for terrain and foliage.
    [[nodiscard]] detail::TerrainScene& terrain() { return *m_terrain; }
    /// Seconds since the game started, paused or not: what the wind moves with.
    void setTime(double seconds) { m_time = seconds; }
    [[nodiscard]] double time() const { return m_time; }

private:
    Renderer3D& m_renderer;
    AssetManager& m_assets;
    std::map<std::string, Model, std::less<>> m_primitives;
    AssetCache<Model> m_models;
    AssetCache<Texture3D> m_textures;
    AssetCache<std::shared_ptr<const AnimationGraph>> m_graphs;
    AssetCache<std::shared_ptr<const SkyImage>> m_skyImages;
    EnvironmentMap3D m_environment;
    std::string m_environmentKey;
    std::map<std::uint64_t, Mesh> m_dynamic;
    /// A SplineMesh's model. Its parts use the textures of the bent model.
    struct SplineModel {
        Entity entity;
        std::uint64_t version = 0;
        /// The source model's first mesh, which changes when its file reloads.
        std::uint32_t source = 0;
        Model model;
    };
    std::map<std::uint64_t, SplineModel> m_splines;
    std::unique_ptr<detail::TerrainScene> m_terrain;
    double m_time = 0.0;
};

/// Submits one frame: the first Camera3D, the first Environment (and its sky),
/// PostProcess, and DirectionalLight, every PointLight and SpotLight, every
/// visible MeshRenderer, and terrain with its layers and foliage.
/// `alpha` blends transforms from the previous step (0) to the current one (1).
/// `view`, if given, replaces the Camera3D's view, projection, eye, and clear
/// color (an editor camera); the Environment still sets ambient light and fog.
/// Returns false if there is no camera (nothing is drawn but the clear color).
/// `hyper`, if given, draws the cells of its hyperspace (HyperStructure.showCells);
/// HyperShapes are drawn either way. `extra`, if given, runs before the frame
/// ends, to submit more (particles).
bool renderWorld3D(World& world, Renderer3D& renderer, RenderAssets3D& assets, float alpha,
                   const View3D* view = nullptr, const HyperSystem* hyper = nullptr,
                   const std::function<void(Renderer3D&)>& extra = {});

struct PostProcess;
/// The renderer's settings for a PostProcess component (names resolved, values clamped).
[[nodiscard]] PostProcess3D postProcess3D(const PostProcess& post);

/// Transform3D blended between the previous and current simulation step.
Mat4 blendedMatrix(World& world, Entity entity, float alpha);

} // namespace splitter
