#include "splitter/render/RenderSystem3D.hpp"

#include "splitter/core/Log.hpp"
#include "splitter/core/Parallel.hpp"
#include "splitter/core/Profiler.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/render/Animation.hpp"
#include "splitter/render/AnimationGraph.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/render/SplineMesh.hpp"
#include "splitter/terrain/Terrain.hpp"

#include "render/HyperRender.hpp"
#include "render/TerrainScene.hpp"

#include <algorithm>
#include <format>
#include <functional>
#include <span>

namespace splitter {

namespace {

Transform3D blended(World& world, Entity e, const Transform3D& now, float alpha) {
    Transform3D t = now;
    if (const auto* prev = world.get<PreviousTransform3D>(e)) {
        t.position = lerp(prev->position, now.position, alpha);
        if (!(prev->rotation == now.rotation)) {
            t.rotation = nlerp(prev->rotation, now.rotation, alpha);
        }
    }
    return t;
}

bool isModelPath(std::string_view name) {
    auto endsWith = [&](std::string_view suffix) {
        return name.size() >= suffix.size() &&
               name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    name = splitModelPath(name).file;
    return endsWith(".gltf") || endsWith(".glb");
}

} // namespace

PostProcess3D postProcess3D(const PostProcess& post) {
    PostProcess3D out;
    out.exposure = std::max(post.exposure, 0.0f);
    using Tonemap = PostProcess3D::Tonemap;
    if (post.tonemap == "none") {
        out.tonemap = Tonemap::None;
    } else if (post.tonemap == "aces") {
        out.tonemap = Tonemap::Aces;
    } else if (post.tonemap == "reinhard") {
        out.tonemap = Tonemap::Reinhard;
    } else {
        if (post.tonemap != "neutral") {
            log::warn("Unknown tonemap '{}': use neutral, aces, reinhard, or none", post.tonemap);
        }
        out.tonemap = Tonemap::Neutral;
    }
    out.bloom = std::max(post.bloom, 0.0f);
    out.bloomThreshold = std::max(post.bloomThreshold, 0.0f);
    out.ambientOcclusion = std::clamp(post.ambientOcclusion, 0.0f, 1.0f);
    out.aoRadius = std::max(post.aoRadius, 0.01f);
    out.antialiasing = post.antialiasing == "none" ? PostProcess3D::Antialiasing::None
                                                   : PostProcess3D::Antialiasing::Fxaa;
    out.msaa = std::clamp(post.msaa, 1, 8);
    return out;
}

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
      m_models(
          assets,
          [this](const std::string& name) -> std::optional<Model> {
              const auto [file, node] = splitModelPath(name);
              const std::string path(file);
              const auto bytes = m_assets.readText(path);
              if (!bytes) {
                  return std::nullopt;
              }
              std::string error;
              auto data = loadGltf(
                  *bytes, path, [this](std::string_view p) { return m_assets.readImage(p); },
                  &error);
              if (data && !node.empty()) {
                  data = modelNode(*data, node, &error);
              }
              if (!data) {
                  log::error("{}: {}", path, error);
                  return std::nullopt;
              }
              return m_renderer.createModel(*data);
          },
          [](std::string_view name) { return std::string(splitModelPath(name).file); }),
      m_textures(assets,
                 [this](const std::string& path) -> std::optional<Texture3D> {
                     const auto bytes = m_assets.readImage(path);
                     if (!bytes) {
                         return std::nullopt;
                     }
                     const auto image = loadImage(*bytes);
                     if (!image) {
                         log::error("{}: not a PNG, JPEG, or Basis Universal KTX2 image", path);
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
          }),
      m_skyImages(
          assets,
          [this](const std::string& path) -> std::optional<std::shared_ptr<const SkyImage>> {
              const auto bytes = m_assets.readText(path);
              if (!bytes) {
                  log::error("Cannot read sky image '{}'", path);
                  return std::nullopt;
              }
              auto image = decodeSkyImage(*bytes);
              if (!image) {
                  log::error("{}: not a Radiance .hdr, PNG, or JPEG image", path);
                  return std::nullopt;
              }
              return std::make_shared<const SkyImage>(std::move(*image));
          }),
      m_terrain(std::make_unique<detail::TerrainScene>()) {}

RenderAssets3D::~RenderAssets3D() = default;

const EnvironmentMap3D* RenderAssets3D::environment(const Environment& env, const SunLight* sun) {
    std::string key;
    std::function<SkyImage()> make;
    if (env.sky == "gradient") {
        SkyGradient gradient;
        gradient.zenith = env.skyZenith;
        gradient.horizon = env.skyHorizon;
        gradient.ground = env.skyGround;
        gradient.sunSize = env.sunSize;
        gradient.sunIntensity = env.sunIntensity;
        if (sun != nullptr && sun->intensity > 0.0f) {
            gradient.sunDirection = sun->direction;
            gradient.sunColor = sun->color;
        }
        key = std::format("gradient {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {}",
                          gradient.zenith.r, gradient.zenith.g, gradient.zenith.b,
                          gradient.horizon.r, gradient.horizon.g, gradient.horizon.b,
                          gradient.ground.r, gradient.ground.g, gradient.ground.b,
                          gradient.sunDirection.x, gradient.sunDirection.y, gradient.sunDirection.z,
                          gradient.sunColor.r, gradient.sunColor.g, gradient.sunColor.b,
                          gradient.sunSize, gradient.sunIntensity, env.skyRotation);
        make = [gradient] { return makeGradientSky(gradient, 512); };
    } else if (env.sky == "image" && !env.skyImage.empty()) {
        const auto* image = m_skyImages.get(env.skyImage);
        if (image == nullptr || !*image) {
            return nullptr;
        }
        const std::shared_ptr<const SkyImage> sky = *image;
        key = std::format("image {} {}", static_cast<const void*>(sky.get()), env.skyRotation);
        make = [sky] { return *sky; };
    } else {
        return nullptr;
    }
    if (key != m_environmentKey || m_environment.id() == 0) {
        m_environment = m_renderer.createEnvironment(
            std::make_shared<const EnvironmentData>(buildEnvironment(make(), env.skyRotation)));
        m_environmentKey = key;
    }
    return m_environment.id() != 0 ? &m_environment : nullptr;
}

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

const Model* RenderAssets3D::model(World& world, Entity entity) {
    const auto* renderer = world.get<MeshRenderer>(entity);
    if (renderer == nullptr || detail::drawnWithTerrain(world, entity)) {
        return nullptr;
    }
    const auto* mesh = world.get<SplineMesh>(entity);
    if (mesh == nullptr) {
        return model(renderer->mesh);
    }
    const std::uint64_t version = splineMeshVersion(world, entity);
    if (version == 0) {
        return nullptr; // no spline to follow (yet)
    }
    const bool copies = mesh->shape == "bend";
    const Model* source = copies ? model(renderer->mesh) : nullptr;
    if (copies && source == nullptr) {
        return nullptr;
    }
    const std::uint32_t sourceId = source != nullptr ? source->parts.front().mesh.id() : 0;
    SplineModel& built = m_splines[entity.toBits()];
    built.model.textureSource = source;
    if (built.version == version && built.source == sourceId) {
        return built.model.parts.empty() ? nullptr : &built.model;
    }
    built.entity = entity;
    built.version = version;
    built.source = sourceId;
    built.model.parts.clear();
    built.model.bounds = Aabb{};
    std::vector<MeshData> parts = entitySplineMesh(world, entity, [source](std::string_view) {
        std::vector<MeshData> data;
        for (const Model::Part& part : source->parts) {
            data.push_back(part.mesh.data());
        }
        return data;
    });
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (parts[i].indices.empty()) {
            continue;
        }
        built.model.bounds.add(parts[i].bounds.min);
        built.model.bounds.add(parts[i].bounds.max);
        Model::Part part;
        if (source != nullptr) {
            const Model::Part& from = source->parts[i];
            part.color = from.color;
            part.texture = from.texture;
            part.pbr = from.pbr;
            part.normalTexture = from.normalTexture;
            part.metallicRoughnessTexture = from.metallicRoughnessTexture;
            part.occlusionTexture = from.occlusionTexture;
            part.emissiveTexture = from.emissiveTexture;
        }
        part.mesh = m_renderer.createMesh(std::move(parts[i]));
        built.model.parts.push_back(std::move(part));
    }
    return built.model.parts.empty() ? nullptr : &built.model;
}

void RenderAssets3D::releaseUnusedSplineMeshes(World& world) {
    std::erase_if(m_splines, [&](const auto& item) {
        return !world.has<SplineMesh>(item.second.entity) ||
               !world.has<MeshRenderer>(item.second.entity);
    });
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
    m_renderer.updateMesh(mesh, data);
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

namespace detail {

Material3D materialOf(const MeshRenderer& mr, const Model* model, RenderAssets3D& assets) {
    const auto map = [&](const std::string& path) {
        return path.empty() ? nullptr : assets.texture(path);
    };
    Material3D material;
    material.color = mr.color;
    material.texture = map(mr.texture);
    material.unlit = mr.unlit;
    material.castShadows = mr.castShadows;
    material.specular = mr.specular;
    material.metallic = mr.metallic;
    material.roughness = mr.roughness;
    material.emissive = Vec3{mr.emissive.r, mr.emissive.g, mr.emissive.b} * mr.emissiveStrength;
    material.normalTexture = map(mr.normalMap);
    material.metallicRoughnessTexture = map(mr.metallicRoughnessMap);
    material.occlusionTexture = map(mr.occlusionMap);
    material.emissiveTexture = map(mr.emissiveMap);
    material.uvScale = mr.uvScale;
    material.alphaCutoff = mr.alphaCutoff;
    material.twoSided = mr.twoSided;
    // Built-in shapes have no file materials (and no rig).
    const Model* materials =
        model != nullptr && model->textureSource != nullptr ? model->textureSource : model;
    material.useModelFactors =
        mr.useModelMaterials && materials != nullptr && materials->rig != nullptr;
    return material;
}

} // namespace detail

// --- Extraction ------------------------------------------------------------------------

bool renderWorld3D(World& world, Renderer3D& renderer, RenderAssets3D& assets, float alpha,
                   const View3D* viewOverride, const HyperSystem* hyper,
                   const std::function<void(Renderer3D&)>& extra) {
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
    bool haveSun = false;
    SunLight sun;
    world.each<DirectionalLight, Transform3D>([&](Entity, DirectionalLight& light, Transform3D& t) {
        if (haveSun) {
            return;
        }
        sun.direction = t.forward();
        sun.color = light.color;
        sun.intensity = light.intensity;
        sun.shadows = light.shadows;
        sun.shadowDistance = light.shadowDistance;
        haveSun = true;
    });
    bool haveEnvironment = false;
    world.each<Environment>([&](Entity, Environment& env) {
        if (haveEnvironment) {
            return;
        }
        haveEnvironment = true;
        view.ambient = env.ambient;
        view.fogColor = env.fogColor;
        view.fogDensity = env.fogDensity;
        if (const EnvironmentMap3D* map = assets.environment(env, haveSun ? &sun : nullptr)) {
            view.environment = map->id();
            view.environmentIntensity = env.skyIntensity;
            view.showSky = env.showSky;
        }
    });
    bool havePost = false;
    world.each<PostProcess>([&](Entity, PostProcess& post) {
        if (havePost) {
            return;
        }
        havePost = true;
        view.post = postProcess3D(post);
    });
    renderer.beginFrame(view);
    if (haveSun) {
        renderer.setSun(sun);
    }
    world.each<PointLight, Transform3D>([&](Entity e, PointLight& light, Transform3D& now) {
        LocalLight3D l;
        l.position = blended(world, e, now, alpha).position;
        l.color = light.color;
        l.intensity = light.intensity;
        l.range = light.range;
        l.shadows = light.shadows;
        renderer.addLight(l);
    });
    world.each<SpotLight, Transform3D>([&](Entity e, SpotLight& light, Transform3D& now) {
        const Transform3D t = blended(world, e, now, alpha);
        LocalLight3D l;
        l.position = t.position;
        l.direction = t.forward();
        l.color = light.color;
        l.intensity = light.intensity;
        l.range = light.range;
        l.innerAngle = light.innerAngle;
        l.outerAngle = std::max(light.outerAngle, 0.1f);
        l.shadows = light.shadows;
        renderer.addLight(l);
    });

    HyperFrame hyperFrame(world, renderer, hyper);
    {
        const ProfileScope scope("Models");
        struct Animated {
            Entity entity;
            const Model* model;
            Mat4 matrix;
            Material3D material;
            bool posed;
            ModelPose pose;
        };
        std::vector<Animated> animated;
        world.each<MeshRenderer, Transform3D>([&](Entity e, MeshRenderer& mr, Transform3D& now) {
            if (!mr.visible) {
                return;
            }
            const Model* model = assets.model(world, e);
            if (model == nullptr) {
                return;
            }
            const Material3D material = detail::materialOf(mr, model, assets);
            Mat4 matrix = blended(world, e, now, alpha).matrix();
            if (lengthSquared(mr.offset) > 0.0f) {
                matrix = matrix * Mat4::translation(mr.offset);
            }
            if (model->rig && (world.has<Animator>(e) || world.has<AnimationStateMachine>(e) ||
                               world.has<MorphTargets>(e))) {
                animated.push_back({e, model, matrix, material, false, {}});
            } else {
                hyperFrame.draw(e, *model, matrix, material);
            }
        });
        // Posing a character takes a while, and only reads the world.
        parallelFor(animated.size(), 8, [&](std::size_t begin, std::size_t end) {
            for (Animated& a : std::span(animated).subspan(begin, end - begin)) {
                a.posed = animatedPose(world, a.entity, *a.model->rig, alpha, a.pose);
            }
        });
        for (const Animated& a : animated) {
            hyperFrame.draw(a.entity, *a.model, a.matrix, a.material, a.posed ? &a.pose : nullptr);
        }
        drawHyperGeometry(world, renderer, assets, alpha, hyperFrame);
    }
    {
        const ProfileScope scope("Terrain and foliage");
        assets.terrain().draw(world, renderer, assets, alpha, haveSun ? sun.shadowDistance : 0.0f);
    }
    if (extra) {
        extra(renderer);
    }

    {
        const ProfileScope scope("Cull and batch");
        renderer.endFrame();
    }
    assets.releaseUnusedSplineMeshes(world);
    return haveCamera;
}

} // namespace splitter
