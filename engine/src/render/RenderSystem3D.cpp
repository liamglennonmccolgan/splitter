#include "splitter/render/RenderSystem3D.hpp"

#include "splitter/core/Log.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/render/Animation.hpp"
#include "splitter/render/AnimationGraph.hpp"
#include "splitter/render/Components3D.hpp"

#include "render/HyperRender.hpp"

#include <algorithm>

namespace splitter {

namespace {

Transform3D blended(World& world, Entity e, const Transform3D& now, float alpha) {
    Transform3D t = now;
    if (const auto* prev = world.get<PreviousTransform3D>(e)) {
        t.position = lerp(prev->position, now.position, alpha);
        t.rotation = nlerp(prev->rotation, now.rotation, alpha);
    }
    return t;
}

bool isModelPath(std::string_view name) {
    auto endsWith = [&](std::string_view suffix) {
        return name.size() >= suffix.size() &&
               name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    return endsWith(".gltf") || endsWith(".glb");
}

} // namespace

void snapshotTransforms3D(World& world) {
    world.each<Transform3D>([&](Entity e, Transform3D& t) {
        world.add<PreviousTransform3D>(e, PreviousTransform3D{t.position, t.rotation});
    });
}

Mat4 blendedMatrix(World& world, Entity entity, float alpha) {
    const auto* t = world.get<Transform3D>(entity);
    return t == nullptr ? Mat4::identity() : blended(world, entity, *t, alpha).matrix();
}

// --- RenderAssets3D ------------------------------------------------------------------

RenderAssets3D::RenderAssets3D(Renderer3D& renderer, AssetManager& assets)
    : m_renderer(renderer), m_assets(assets),
      m_models(assets,
               [this](const std::string& path) -> std::optional<Model> {
                   const auto bytes = m_assets.readText(path);
                   if (!bytes) {
                       return std::nullopt;
                   }
                   std::string error;
                   const auto data = loadGltf(
                       *bytes, path, [this](std::string_view p) { return m_assets.readText(p); },
                       &error);
                   if (!data) {
                       log::error("{}: {}", path, error);
                       return std::nullopt;
                   }
                   return m_renderer.createModel(*data);
               }),
      m_textures(assets,
                 [this](const std::string& path) -> std::optional<Texture3D> {
                     const auto bytes = m_assets.readText(path);
                     if (!bytes) {
                         return std::nullopt;
                     }
                     const auto image = decodeImage(*bytes);
                     if (!image) {
                         log::error("{}: not a PNG or JPEG image", path);
                         return std::nullopt;
                     }
                     return m_renderer.createTexture(*image);
                 }),
      m_graphs(
          assets,
          [this](const std::string& path) -> std::optional<std::shared_ptr<const AnimationGraph>> {
              const auto text = m_assets.readText(path);
              if (!text) {
                  log::error("Cannot read animation graph '{}'", path);
                  return std::nullopt;
              }
              std::string error;
              auto graph = parseAnimationGraph(*text, &error);
              if (!graph) {
                  log::error("{}: {}", path, error);
                  return std::nullopt;
              }
              return std::make_shared<const AnimationGraph>(std::move(*graph));
          }) {}

const Model* RenderAssets3D::model(std::string_view name) {
    if (isModelPath(name)) {
        return m_models.get(name);
    }
    if (const auto it = m_primitives.find(name); it != m_primitives.end()) {
        return it->second.parts.empty() ? nullptr : &it->second;
    }
    Model model;
    if (auto mesh = primitives::byName(name)) {
        model.bounds = mesh->bounds;
        Model::Part part;
        part.mesh = m_renderer.createMesh(std::move(*mesh));
        model.parts.push_back(std::move(part));
    } else {
        log::error("Unknown mesh '{}': use a built-in shape or a .gltf/.glb file", name);
    }
    // Cache failures too, so the error is logged once rather than every frame.
    const auto [it, added] = m_primitives.emplace(std::string(name), std::move(model));
    return it->second.parts.empty() ? nullptr : &it->second;
}

const Texture3D* RenderAssets3D::texture(std::string_view assetPath) {
    return m_textures.get(assetPath);
}

std::shared_ptr<const AnimationGraph> RenderAssets3D::animationGraph(std::string_view assetPath) {
    if (assetPath.empty()) {
        return nullptr;
    }
    const auto* graph = m_graphs.get(assetPath);
    return graph != nullptr ? *graph : nullptr;
}

const Mesh* RenderAssets3D::dynamicMesh(std::uint64_t key, MeshData data) {
    if (data.indices.empty()) {
        m_dynamic.erase(key);
        return nullptr;
    }
    data.computeBounds();
    Mesh& mesh = m_dynamic[key];
    mesh = m_renderer.createMesh(std::move(data));
    return &mesh;
}

void RenderAssets3D::keepDynamicMeshes(const std::vector<std::uint64_t>& keep) {
    for (auto it = m_dynamic.begin(); it != m_dynamic.end();) {
        if (std::find(keep.begin(), keep.end(), it->first) == keep.end()) {
            it = m_dynamic.erase(it);
        } else {
            ++it;
        }
    }
}

// --- Extraction ------------------------------------------------------------------------

bool renderWorld3D(World& world, Renderer3D& renderer, RenderAssets3D& assets, float alpha,
                   const View3D* viewOverride, const HyperSystem* hyper) {
    const Vec2 size = renderer.outputSize();
    View3D view;
    bool haveCamera = viewOverride != nullptr;
    if (viewOverride != nullptr) {
        view = *viewOverride;
    }
    world.each<Camera3D, Transform3D>([&](Entity e, Camera3D& cam, Transform3D& now) {
        if (haveCamera) {
            return;
        }
        const Transform3D t = blended(world, e, now, alpha);
        view.view = viewMatrix(t);
        view.projection = projectionMatrix(cam, size.x / size.y);
        view.eye = t.position;
        view.clearColor = cam.clearColor;
        haveCamera = true;
    });
    world.each<Environment>([&](Entity, Environment& env) {
        view.ambient = env.ambient;
        view.fogColor = env.fogColor;
        view.fogDensity = env.fogDensity;
    });
    renderer.beginFrame(view);

    bool haveSun = false;
    world.each<DirectionalLight, Transform3D>([&](Entity, DirectionalLight& light, Transform3D& t) {
        if (haveSun) {
            return;
        }
        SunLight sun;
        sun.direction = t.forward();
        sun.color = light.color;
        sun.intensity = light.intensity;
        sun.shadows = light.shadows;
        sun.shadowDistance = light.shadowDistance;
        renderer.setSun(sun);
        haveSun = true;
    });
    world.each<PointLight, Transform3D>([&](Entity e, PointLight& light, Transform3D& now) {
        renderer.addPointLight(
            {blended(world, e, now, alpha).position, light.color, light.intensity, light.range});
    });

    ModelPose pose;
    HyperFrame hyperFrame(world, renderer, hyper);
    world.each<MeshRenderer, Transform3D>([&](Entity e, MeshRenderer& mr, Transform3D& now) {
        if (!mr.visible) {
            return;
        }
        const Model* model = assets.model(mr.mesh);
        if (model == nullptr) {
            return;
        }
        Material3D material;
        material.color = mr.color;
        material.texture = mr.texture.empty() ? nullptr : assets.texture(mr.texture);
        material.unlit = mr.unlit;
        material.castShadows = mr.castShadows;
        material.specular = mr.specular;
        material.metallic = mr.metallic;
        material.roughness = mr.roughness;
        material.emissive = Vec3{mr.emissive.r, mr.emissive.g, mr.emissive.b} * mr.emissiveStrength;
        auto map = [&](const std::string& path) {
            return path.empty() ? nullptr : assets.texture(path);
        };
        material.normalTexture = map(mr.normalMap);
        material.metallicRoughnessTexture = map(mr.metallicRoughnessMap);
        material.occlusionTexture = map(mr.occlusionMap);
        material.emissiveTexture = map(mr.emissiveMap);
        material.uvScale = mr.uvScale;
        // Built-in shapes have no file materials (and no rig).
        material.useModelFactors = mr.useModelMaterials && model->rig != nullptr;
        Mat4 matrix = blended(world, e, now, alpha).matrix();
        if (lengthSquared(mr.offset) > 0.0f) {
            matrix = matrix * Mat4::translation(mr.offset);
        }
        const bool posed = model->rig &&
                           (world.has<Animator>(e) || world.has<AnimationStateMachine>(e)) &&
                           animatedPose(world, e, *model->rig, alpha, pose);
        hyperFrame.draw(e, *model, matrix, material, posed ? &pose : nullptr);
    });
    drawHyperGeometry(world, renderer, assets, alpha, hyperFrame);

    renderer.endFrame();
    return haveCamera;
}

} // namespace splitter
