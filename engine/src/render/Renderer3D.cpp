#include "splitter/render/Renderer3D.hpp"

#include "render/Backend3D.hpp"
#include "render/GpuTimer.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/render/Animation.hpp"
#include "splitter/render/Renderer2D.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <tuple>

namespace splitter {

// --- Mesh and Texture3D handles ---------------------------------------------------------

Mesh::~Mesh() {
    release();
}

Mesh::Mesh(Mesh&& other) noexcept
    : m_owner(std::exchange(other.m_owner, nullptr)), m_id(std::exchange(other.m_id, 0)),
      m_data(std::move(other.m_data)) {
    other.m_data = std::make_shared<MeshData>();
}

Mesh& Mesh::operator=(Mesh&& other) noexcept {
    if (this != &other) {
        release();
        m_owner = std::exchange(other.m_owner, nullptr);
        m_id = std::exchange(other.m_id, 0);
        m_data = std::move(other.m_data);
        other.m_data = std::make_shared<MeshData>();
    }
    return *this;
}

void Mesh::release() {
    if (m_owner != nullptr && m_id != 0) {
        m_owner->releaseMesh(m_id);
    }
    m_owner = nullptr;
    m_id = 0;
}

Texture3D::~Texture3D() {
    release();
}

Texture3D::Texture3D(Texture3D&& other) noexcept
    : m_owner(std::exchange(other.m_owner, nullptr)), m_id(std::exchange(other.m_id, 0)),
      m_width(other.m_width), m_height(other.m_height), m_format(other.m_format),
      m_bytes(other.m_bytes) {}

Texture3D& Texture3D::operator=(Texture3D&& other) noexcept {
    if (this != &other) {
        release();
        m_owner = std::exchange(other.m_owner, nullptr);
        m_id = std::exchange(other.m_id, 0);
        m_width = other.m_width;
        m_height = other.m_height;
        m_format = other.m_format;
        m_bytes = other.m_bytes;
    }
    return *this;
}

void Texture3D::release() {
    if (m_owner != nullptr && m_id != 0) {
        m_owner->releaseTexture(m_id);
    }
    m_owner = nullptr;
    m_id = 0;
}

EnvironmentMap3D::~EnvironmentMap3D() {
    release();
}

EnvironmentMap3D::EnvironmentMap3D(EnvironmentMap3D&& other) noexcept
    : m_owner(std::exchange(other.m_owner, nullptr)), m_id(std::exchange(other.m_id, 0)),
      m_data(other.m_data) {}

EnvironmentMap3D& EnvironmentMap3D::operator=(EnvironmentMap3D&& other) noexcept {
    if (this != &other) {
        release();
        m_owner = std::exchange(other.m_owner, nullptr);
        m_id = std::exchange(other.m_id, 0);
        m_data = other.m_data;
    }
    return *this;
}

void EnvironmentMap3D::release() {
    if (m_owner != nullptr && m_id != 0) {
        m_owner->releaseEnvironment(m_id);
    }
    m_owner = nullptr;
    m_id = 0;
}

Instances3D::~Instances3D() {
    release();
}

Instances3D::Instances3D(Instances3D&& other) noexcept
    : m_owner(std::exchange(other.m_owner, nullptr)), m_id(std::exchange(other.m_id, 0)),
      m_data(other.m_data), m_origins(other.m_origins), m_scale(other.m_scale) {}

Instances3D& Instances3D::operator=(Instances3D&& other) noexcept {
    if (this != &other) {
        release();
        m_owner = std::exchange(other.m_owner, nullptr);
        m_id = std::exchange(other.m_id, 0);
        m_data = other.m_data;
        m_origins = other.m_origins;
        m_scale = other.m_scale;
    }
    return *this;
}

void Instances3D::release() {
    if (m_owner != nullptr && m_id != 0) {
        m_owner->releaseInstances(m_id);
    }
    m_owner = nullptr;
    m_id = 0;
}

// --- Renderer3D ------------------------------------------------------------------------

Renderer3D::Renderer3D() = default;

Renderer3D::~Renderer3D() {
    shutdown();
}

bool Renderer3D::init(Renderer2D& output) {
    shutdown();
    m_output = &output;
    if (output.gpuDevice() != nullptr) {
        m_backend = detail::createGpuBackend(output.gpuDevice(), false, output.sdlRenderer(), 0, 0);
        if (m_backend) {
            m_backendKind = Backend::Gpu;
        }
    }
    if (!m_backend && output.sdlRenderer() != nullptr) {
        m_backend = detail::createSoftwareBackend(output.sdlRenderer());
        m_backendKind = Backend::Software;
    }
    log::info("Renderer3D using '{}'", backendName());
    return true;
}

bool Renderer3D::initOffscreen(int width, int height) {
    shutdown();
    m_offscreenSize = {static_cast<float>(width), static_cast<float>(height)};
    SDL_GPUDevice* device = SDL_CreateGPUDevice(
        SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXBC | SDL_GPU_SHADERFORMAT_MSL, false,
        nullptr);
    if (device == nullptr) {
        log::info("No GPU device for off-screen rendering: {}", SDL_GetError());
        return false;
    }
    m_backend = detail::createGpuBackend(device, true, nullptr, width, height);
    if (!m_backend) {
        return false;
    }
    m_backendKind = Backend::Gpu;
    m_offscreenDevice = device;
    return true;
}

void Renderer3D::shutdown() {
    m_timer.reset(); // before the device it watches
    m_offscreenDevice = nullptr;
    m_backend.reset();
    m_backendKind = Backend::None;
    m_output = nullptr;
}

std::string Renderer3D::backendName() const {
    return m_backend ? m_backend->name() : "none";
}

Mesh Renderer3D::createMesh(MeshData data) {
    if (data.bounds.empty()) {
        data.computeBounds();
    }
    Mesh mesh;
    mesh.m_owner = this;
    mesh.m_id = m_nextId++;
    mesh.m_data = std::make_shared<const MeshData>(std::move(data));
    if (m_backend && !m_backend->createMesh(mesh.m_id, mesh.m_data)) {
        log::error("Cannot upload mesh ({} vertices)", mesh.m_data->vertices.size());
    }
    return mesh;
}

Texture3D Renderer3D::createTexture(const ImageData& image) {
    Texture3D texture;
    texture.m_owner = this;
    texture.m_id = m_nextId++;
    texture.m_width = image.width;
    texture.m_height = image.height;
    if (!m_backend) {
        return texture;
    }
    std::optional<detail::TextureData> data;
    if (!image.ktx2.empty()) {
        data = detail::transcode(
            image, [this](TextureFormat format) { return m_backend->supports(format); });
        if (!data) {
            log::error("Cannot unpack compressed texture ({}x{})", image.width, image.height);
            return texture;
        }
    } else {
        data = detail::TextureData{TextureFormat::Rgba8, image.width, image.height, {image.rgba}};
    }
    if (!m_backend->createTexture(texture.m_id, *data)) {
        log::error("Cannot upload texture ({}x{})", image.width, image.height);
        return texture;
    }
    texture.m_format = data->format;
    texture.m_bytes = data->bytes();
    if (data->format == TextureFormat::Rgba8 && data->levels.size() == 1 &&
        m_backendKind == Backend::Gpu) {
        // The GPU made the smaller levels itself.
        for (int w = image.width, h = image.height; w > 1 || h > 1;) {
            w = std::max(w / 2, 1);
            h = std::max(h / 2, 1);
            texture.m_bytes += textureBytes(TextureFormat::Rgba8, w, h);
        }
    }
    return texture;
}

EnvironmentMap3D Renderer3D::createEnvironment(std::shared_ptr<const EnvironmentData> data) {
    EnvironmentMap3D environment;
    if (!data || data->levels.empty()) {
        return environment;
    }
    environment.m_owner = this;
    environment.m_id = m_nextId++;
    environment.m_data = std::move(data);
    if (m_backend && !m_backend->createEnvironment(environment.m_id, environment.m_data)) {
        log::error("Cannot upload environment map ({}x{})", environment.m_data->levels[0].width,
                   environment.m_data->levels[0].height);
    }
    return environment;
}

Instances3D Renderer3D::createInstances(std::vector<Instance3D> list) {
    Instances3D instances;
    if (list.empty()) {
        return instances;
    }
    for (const Instance3D& i : list) {
        instances.m_origins.add(transformPoint(i.world, {}));
        for (const Vec3 axis : {kRight, kUp, kForward}) {
            instances.m_scale =
                std::max(instances.m_scale, length(transformDirection(i.world, axis)));
        }
    }
    instances.m_owner = this;
    instances.m_id = m_nextId++;
    instances.m_data = std::make_shared<const std::vector<Instance3D>>(std::move(list));
    if (m_backend && !m_backend->createInstances(instances.m_id, instances.m_data)) {
        log::error("Cannot upload {} instances", instances.count());
    }
    return instances;
}

Model Renderer3D::createModel(const ModelData& data) {
    Model model;
    model.bounds = data.bounds;
    for (const ImageData& image : data.images) {
        model.textures.push_back(createTexture(image));
    }
    for (const ModelPart& part : data.parts) {
        Model::Part out;
        out.mesh = createMesh(part.mesh);
        out.color = part.color;
        out.texture = part.image;
        out.pbr = part.pbr;
        out.normalTexture = part.normalImage;
        out.metallicRoughnessTexture = part.metallicRoughnessImage;
        out.occlusionTexture = part.occlusionImage;
        out.emissiveTexture = part.emissiveImage;
        out.node = part.node;
        out.skin = part.skin;
        out.jointBounds = part.jointBounds;
        model.parts.push_back(std::move(out));
    }
    model.rig = std::make_shared<const ModelRig>(data.rig);
    ModelPose rest;
    computeWorld(*model.rig, rest);
    for (std::size_t s = 0; s < data.rig.skins.size(); ++s) {
        if (data.rig.skins[s].joints.size() > kMaxSkinJoints) {
            log::warn("A skin has {} joints; at most {} are supported, so it is drawn at rest",
                      data.rig.skins[s].joints.size(), kMaxSkinJoints);
        }
        model.restPalettes.emplace_back();
        skinMatrices(*model.rig, static_cast<int>(s), rest, model.restPalettes.back());
    }
    return model;
}

void Renderer3D::releaseMesh(std::uint32_t id) {
    if (m_backend) {
        m_backend->destroyMesh(id);
    }
}

void Renderer3D::releaseTexture(std::uint32_t id) {
    if (m_backend) {
        m_backend->destroyTexture(id);
    }
}

void Renderer3D::releaseEnvironment(std::uint32_t id) {
    if (m_backend) {
        m_backend->destroyEnvironment(id);
    }
}

void Renderer3D::releaseInstances(std::uint32_t id) {
    if (m_backend) {
        m_backend->destroyInstances(id);
    }
}

Vec2 Renderer3D::outputSize() const {
    // Between frames SDL's viewport is the whole window, so ask Renderer2D
    // whether it draws into a smaller rectangle (the editor's scene view).
    if (m_output != nullptr && m_output->viewport() && m_output->viewport()->w >= 1.0f &&
        m_output->viewport()->h >= 1.0f) {
        return {std::floor(m_output->viewport()->w), std::floor(m_output->viewport()->h)};
    }
    if (m_backend) {
        return m_backend->outputSize();
    }
    return m_output != nullptr ? m_output->outputSize() : m_offscreenSize;
}

void Renderer3D::beginFrame(const View3D& view) {
    m_frame.view = view;
    m_frame.sun = SunLight{};
    m_frame.sun.intensity = 0.0f; // no sun unless the scene has one
    m_frame.sun.shadows = false;
    m_frame.lights.clear();
    m_frame.localShadows.clear();
    m_frame.particles.clear();
    m_frame.clipRegions.clear();
    m_frame.scatters.clear();
    m_draws.clear();
    m_palettes.clear();
    m_morphs.clear();
}

std::uint32_t Renderer3D::addClipRegion(std::vector<Plane> planes) {
    if (planes.size() > kMaxClipPlanes) {
        planes.resize(kMaxClipPlanes);
    }
    m_frame.clipRegions.push_back({std::move(planes)});
    return static_cast<std::uint32_t>(m_frame.clipRegions.size());
}

void Renderer3D::setFog(Color color, float density) {
    m_frame.view.fogColor = color;
    m_frame.view.fogDensity = density;
}

void Renderer3D::setSun(const SunLight& sun) {
    m_frame.sun = sun;
    m_frame.sun.direction = normalize(sun.direction);
    if (lengthSquared(m_frame.sun.direction) == 0.0f) {
        m_frame.sun.direction = -kUp;
    }
}

void Renderer3D::addLight(const LocalLight3D& light) {
    m_frame.lights.push_back(light);
    LocalLight3D& added = m_frame.lights.back();
    added.shadowView = -1;
    added.direction = normalize(light.direction);
    if (lengthSquared(added.direction) == 0.0f) {
        added.direction = -kUp;
    }
    added.outerAngle = std::clamp(light.outerAngle, 0.0f, 89.0f);
    added.innerAngle = std::clamp(light.innerAngle, 0.0f, added.outerAngle);
}

void Renderer3D::drawParticles(ParticleBatch3D batch) {
    if (!batch.particles.empty() || batch.simulation) {
        m_frame.particles.push_back(std::move(batch));
    }
}

bool Renderer3D::simulatesParticles() {
    return m_backend && m_backend->simulatesParticles();
}

std::vector<ParticleInstance> Renderer3D::readParticles(const ParticleStorage& storage) {
    return m_backend ? m_backend->readParticles(storage) : std::vector<ParticleInstance>{};
}

bool Surface3D::operator<(const Surface3D& o) const {
    const auto key = [](const Surface3D& s) {
        return std::tie(s.texture, s.normalTexture, s.metallicRoughnessTexture, s.occlusionTexture,
                        s.emissiveTexture, s.unlit, s.specular, s.pbr.metallic, s.pbr.roughness,
                        s.pbr.emissive.x, s.pbr.emissive.y, s.pbr.emissive.z, s.pbr.normalScale,
                        s.pbr.occlusionStrength, s.pbr.alphaCutoff, s.pbr.twoSided,
                        s.pbr.clampTexture, s.uvScale.x, s.uvScale.y, s.groundLayer, s.groundSides,
                        s.liquid);
    };
    return key(*this) < key(o);
}

namespace {

std::uint32_t idOf(const Texture3D* texture) {
    return texture != nullptr ? texture->id() : 0;
}

/// The material's own surface, for meshes (and models that ignore their files' factors).
Surface3D surfaceOf(const Material3D& m) {
    Surface3D s;
    s.texture = idOf(m.texture);
    s.normalTexture = idOf(m.normalTexture);
    s.metallicRoughnessTexture = idOf(m.metallicRoughnessTexture);
    s.occlusionTexture = idOf(m.occlusionTexture);
    s.emissiveTexture = idOf(m.emissiveTexture);
    s.unlit = m.unlit;
    s.specular = m.specular;
    s.pbr.metallic = m.metallic;
    s.pbr.roughness = m.roughness;
    s.pbr.emissive = m.emissive;
    s.pbr.normalScale = m.normalScale;
    s.pbr.occlusionStrength = m.occlusionStrength;
    s.pbr.alphaCutoff = m.alphaCutoff;
    s.pbr.twoSided = m.twoSided;
    s.uvScale = m.uvScale;
    s.groundLayer = m.groundLayer;
    s.groundSides = m.groundSides;
    s.liquid = m.liquid;
    return s;
}

} // namespace

void Renderer3D::draw(const Mesh& mesh, const Mat4& world, const Material3D& material) {
    if (!mesh.valid()) {
        return;
    }
    addDraw(mesh.id(), mesh.bounds(), mesh.data().triangleCount(), world, material, Color{},
            surfaceOf(material));
}

Surface3D Renderer3D::partSurface(const Model& model, const Model::Part& part,
                                  const Material3D& material) {
    const std::vector<Texture3D>& textures =
        model.textureSource != nullptr ? model.textureSource->textures : model.textures;
    // The material's textures win; otherwise the part's own.
    const auto texture = [&](std::uint32_t override, int index) -> std::uint32_t {
        if (override != 0) {
            return override;
        }
        return index >= 0 && static_cast<std::size_t>(index) < textures.size()
                   ? textures[static_cast<std::size_t>(index)].id()
                   : 0;
    };
    Surface3D surface = surfaceOf(material);
    if (material.useModelFactors) {
        surface.pbr = part.pbr;
    }
    surface.texture = texture(surface.texture, part.texture);
    surface.normalTexture = texture(surface.normalTexture, part.normalTexture);
    surface.metallicRoughnessTexture =
        texture(surface.metallicRoughnessTexture, part.metallicRoughnessTexture);
    surface.occlusionTexture = texture(surface.occlusionTexture, part.occlusionTexture);
    surface.emissiveTexture = texture(surface.emissiveTexture, part.emissiveTexture);
    return surface;
}

void Renderer3D::drawScattered(const Model& model, const Instances3D& instances,
                               const Scatter3D& look, const Material3D& material) {
    if (instances.count() == 0) {
        return;
    }
    const float reach = instances.m_scale;
    for (const Model::Part& part : model.parts) {
        const Aabb& box = part.mesh.bounds();
        // However a copy is turned, it stays within its farthest corner's distance.
        const Vec3 corner = max(max(box.max, -box.min), Vec3{});
        const float radius = length(corner) * reach;
        const Vec3 grow = Vec3{radius, radius, radius} * (1.0f + 2.0f * length(look.sway));
        Aabb bounds = instances.m_origins;
        bounds.min -= grow;
        bounds.max += grow;
        addDraw(part.mesh.id(), bounds, part.mesh.data().triangleCount() * instances.count(),
                look.root, material, part.color, partSurface(model, part, material));
        Draw& draw = m_draws.back();
        draw.scatter = static_cast<int>(m_frame.scatters.size());
        m_frame.scatters.push_back({instances.id(), instances.m_data, look, draw.instance.color,
                                    draw.worldBounds.center()});
    }
}

namespace {

/// The weight of each morph target of a part, or none if they are all zero.
std::vector<float> morphWeights(const Model& model, const Model::Part& part,
                                const ModelPose* pose) {
    const std::size_t count = part.mesh.data().morphs.size();
    if (count == 0 || !model.rig || part.node < 0) {
        return {};
    }
    const std::vector<ModelMorph>& morphs = model.rig->morphs;
    const auto first =
        static_cast<std::size_t>(model.rig->nodes[static_cast<std::size_t>(part.node)].firstMorph);
    if (first + count > morphs.size()) {
        return {};
    }
    const bool posed = pose != nullptr && pose->morphs.size() == morphs.size();
    std::vector<float> weights(count);
    bool any = false;
    for (std::size_t t = 0; t < count; ++t) {
        weights[t] = posed ? pose->morphs[first + t] : morphs[first + t].weight;
        any = any || weights[t] != 0.0f;
    }
    return any ? weights : std::vector<float>{};
}

/// A box with room for a mesh's vertices to move as far as its morph targets take them.
Aabb grown(Aabb box, float reach) {
    box.min -= Vec3{reach, reach, reach};
    box.max += Vec3{reach, reach, reach};
    return box;
}

} // namespace

void Renderer3D::draw(const Model& model, const Mat4& world, const Material3D& material,
                      const ModelPose* pose) {
    const bool posed =
        pose != nullptr && model.rig && pose->world.size() == model.rig->nodes.size();
    for (const Model::Part& part : model.parts) {
        const Surface3D surface = partSurface(model, part, material);
        const auto triangles = part.mesh.data().triangleCount();
        std::vector<float> morphs = morphWeights(model, part, posed ? pose : nullptr);
        float reach = 0.0f;
        for (std::size_t t = 0; t < morphs.size(); ++t) {
            reach += std::abs(morphs[t]) * part.mesh.data().morphs[t].reach;
        }
        if (part.skin >= 0 && static_cast<std::size_t>(part.skin) < model.restPalettes.size()) {
            const auto skin = static_cast<std::size_t>(part.skin);
            std::vector<Mat4> palette;
            if (posed && model.rig->skins[skin].joints.size() <= kMaxSkinJoints) {
                skinMatrices(*model.rig, part.skin, *pose, palette);
            } else {
                palette = model.restPalettes[skin];
            }
            // Posed bounds: each joint's share of the mesh, moved by that joint.
            Aabb bounds;
            for (std::size_t j = 0; j < palette.size() && j < part.jointBounds.size(); ++j) {
                if (!part.jointBounds[j].empty()) {
                    const Aabb moved = transformAabb(palette[j], grown(part.jointBounds[j], reach));
                    bounds.add(moved.min);
                    bounds.add(moved.max);
                }
            }
            if (bounds.empty()) {
                bounds = grown(part.mesh.bounds(), reach);
            }
            if (palette.size() > kMaxSkinJoints) {
                palette.assign(kMaxSkinJoints, Mat4::identity());
            }
            m_palettes.push_back(std::move(palette));
            m_morphs.push_back(std::move(morphs));
            addDraw(part.mesh.id(), bounds, triangles, world, material, part.color, surface,
                    static_cast<int>(m_palettes.size() - 1));
            continue;
        }
        Mat4 partWorld = world;
        if (posed && part.node >= 0) {
            // Rigid parts are baked at rest: move them by how far their node moved.
            const auto n = static_cast<std::size_t>(part.node);
            partWorld = world * pose->world[n] * model.rig->restInverse[n];
        }
        int palette = -1;
        if (!morphs.empty()) {
            // Bent meshes are drawn like skinned ones, here with a joint that does nothing.
            palette = static_cast<int>(m_palettes.size());
            m_palettes.push_back({Mat4::identity()});
            m_morphs.push_back(std::move(morphs));
        }
        addDraw(part.mesh.id(), grown(part.mesh.bounds(), reach), triangles, partWorld, material,
                part.color, surface, palette);
    }
}

void Renderer3D::addDraw(std::uint32_t mesh, const Aabb& bounds, std::size_t triangles,
                         const Mat4& world, const Material3D& material, Color tint,
                         const Surface3D& surface, int palette) {
    Draw d;
    d.palette = palette;
    d.mesh = mesh;
    d.surface = surface;
    d.worldBounds = transformAabb(world, bounds);
    d.triangles = triangles;
    d.instance.world = world;
    d.instance.color = {material.color.r * tint.r, material.color.g * tint.g,
                        material.color.b * tint.b, material.color.a * tint.a};
    d.castShadows = material.castShadows;
    d.clipRegion = material.clipRegion <= m_frame.clipRegions.size() ? material.clipRegion : 0;
    d.castShadows = d.castShadows && d.clipRegion == 0;
    m_draws.push_back(d);
}

Mat4 Renderer3D::viewProjection() const {
    return m_frame.view.projection * m_frame.view.view;
}

Ray Renderer3D::screenRay(Vec2 pixel) const {
    return splitter::screenRay(inverse(viewProjection()), pixel, outputSize());
}

Mat4 Renderer3D::fitSunShadow() const {
    const View3D& v = m_frame.view;
    const Mat4 viewProj = v.projection * v.view;
    const Mat4 invViewProj = inverse(viewProj);
    // Depth (in NDC) of the point `shadowDistance` in front of the camera.
    const Mat4 invView = inverse(v.view);
    const Vec3 forward = normalize(transformDirection(invView, kForward));
    const Vec3 farPoint = v.eye + forward * m_frame.sun.shadowDistance;
    const Vec4 clip = viewProj * Vec4{farPoint.x, farPoint.y, farPoint.z, 1.0f};
    const float farNdc = clamp(clip.w != 0.0f ? clip.z / clip.w : 1.0f, 0.0f, 1.0f);

    // Bounding sphere of the visible slice: stable as the camera turns.
    Vec3 corners[8];
    Vec3 center;
    int i = 0;
    for (const float z : {0.0f, farNdc}) {
        for (const float y : {-1.0f, 1.0f}) {
            for (const float x : {-1.0f, 1.0f}) {
                corners[i] = transformPoint(invViewProj, {x, y, z});
                center += corners[i];
                ++i;
            }
        }
    }
    center = center / 8.0f;
    float radius = 1.0f;
    for (const Vec3& c : corners) {
        radius = std::max(radius, distance(c, center));
    }
    radius = std::ceil(radius);

    const Vec3 dir = m_frame.sun.direction;
    const Vec3 up = std::abs(dir.y) > 0.99f ? kRight : kUp;
    const Mat4 lightView = Mat4::lookAt({}, dir, up);
    Vec3 c = transformPoint(lightView, center);
    // Snap to whole shadow texels so shadows do not shimmer as the camera moves.
    const float texel = 2.0f * radius / static_cast<float>(detail::kShadowMapSize);
    c.x = std::floor(c.x / texel) * texel;
    c.y = std::floor(c.y / texel) * texel;
    // Reach well toward the sun so tall casters outside the view still cast.
    const float behind = radius + 100.0f;
    const Mat4 projection = Mat4::orthographic(c.x - radius, c.x + radius, c.y - radius,
                                               c.y + radius, -c.z - behind, -c.z + radius);
    return projection * lightView;
}

namespace {
bool overlaps(const Aabb& a, const Aabb& b) {
    return a.min.x <= b.max.x && b.min.x <= a.max.x && a.min.y <= b.max.y && b.min.y <= a.max.y &&
           a.min.z <= b.max.z && b.min.z <= a.max.z;
}

/// True when the box lies entirely on the negative side of one of the planes.
bool outsideRegion(const ClipRegion3D& region, const Aabb& box) {
    for (const Plane& p : region.planes) {
        // The corner farthest along the plane's normal.
        const Vec3 corner{p.normal.x >= 0.0f ? box.max.x : box.min.x,
                          p.normal.y >= 0.0f ? box.max.y : box.min.y,
                          p.normal.z >= 0.0f ? box.max.z : box.min.z};
        if (p.distanceTo(corner) < 0.0f) {
            return true;
        }
    }
    return false;
}
} // namespace

Batch3D Renderer3D::shadowBatch(const Draw& draw) {
    Batch3D batch;
    batch.mesh = draw.mesh;
    batch.scatter = draw.scatter;
    if (draw.surface.pbr.alphaCutoff > 0.0f) {
        batch.surface.texture = draw.surface.texture;
        batch.surface.uvScale = draw.surface.uvScale;
        batch.surface.pbr.alphaCutoff = draw.surface.pbr.alphaCutoff;
        batch.surface.pbr.clampTexture = draw.surface.pbr.clampTexture;
    }
    return batch;
}

void Renderer3D::endFrame() {
    m_stats = {};
    m_stats.submitted = m_draws.size();
    m_frame.batches.clear();
    m_frame.shadowBatches.clear();

    const Frustum view = Frustum::fromMatrix(viewProjection());

    // Point and spot lights: cull by their sphere, keep the nearest to the camera.
    auto& lights = m_frame.lights;
    m_frame.localShadows.clear();
    std::erase_if(lights, [&](const LocalLight3D& l) {
        const Vec3 r{l.range, l.range, l.range};
        return l.range <= 0.0f || !view.intersects({l.position - r, l.position + r});
    });
    std::sort(lights.begin(), lights.end(), [&](const LocalLight3D& a, const LocalLight3D& b) {
        return lengthSquared(a.position - m_frame.view.eye) <
               lengthSquared(b.position - m_frame.view.eye);
    });
    if (lights.size() > kMaxLights) {
        lights.resize(kMaxLights);
    }
    m_stats.lights = lights.size();
    for (const ParticleBatch3D& batch : m_frame.particles) {
        m_stats.particles += batch.simulation ? batch.simulation->expected : batch.particles.size();
    }

    // Main pass: visible draws grouped by mesh and material.
    // Skinned draws carry their own joints, so each is a batch (the palette is in the key).
    m_frame.palettes.clear();
    m_frame.morphs.clear();
    std::map<int, int> paletteIndex; // draw palette -> frame palette
    auto framePalette = [&](int palette) {
        if (palette < 0) {
            return -1;
        }
        auto [it, added] =
            paletteIndex.try_emplace(palette, static_cast<int>(m_frame.palettes.size()));
        if (added) {
            m_frame.palettes.push_back(m_palettes[static_cast<std::size_t>(palette)]);
            m_frame.morphs.push_back(m_morphs[static_cast<std::size_t>(palette)]);
        }
        return it->second;
    };
    using Key = std::tuple<bool, std::uint32_t, std::uint32_t, Surface3D, int, int>;
    std::map<Key, std::size_t> batchIndex;
    for (const Draw& d : m_draws) {
        if (!view.intersects(d.worldBounds)) {
            continue;
        }
        if (d.clipRegion != 0 &&
            outsideRegion(m_frame.clipRegions[d.clipRegion - 1], d.worldBounds)) {
            continue;
        }
        ++m_stats.visible;
        m_stats.triangles += d.triangles;
        const bool transparent = d.instance.color.a < 0.999f && !d.surface.liquid;
        const Key key{transparent, d.clipRegion, d.mesh, d.surface, d.palette, d.scatter};
        auto [it, added] = batchIndex.try_emplace(key, m_frame.batches.size());
        if (added) {
            Batch3D batch;
            batch.mesh = d.mesh;
            batch.palette = framePalette(d.palette);
            batch.surface = d.surface;
            batch.transparent = transparent;
            batch.clipRegion = d.clipRegion;
            batch.scatter = d.scatter;
            m_frame.batches.push_back(std::move(batch));
        }
        if (d.scatter >= 0) {
            m_stats.scattered +=
                m_frame.scatters[static_cast<std::size_t>(d.scatter)].copies->size();
        } else {
            m_frame.batches[it->second].instances.push_back(d.instance);
        }
    }
    // Batches were appended in first-seen order. Opaque ones come first, then the
    // ground's upper layers (from the bottom up), then liquids, then transparent ones.
    const auto rank = [](const Batch3D& b) {
        constexpr int kLast = std::numeric_limits<int>::max();
        return b.transparent ? kLast : b.liquid() ? kLast - 1 : std::max(b.surface.groundLayer, 0);
    };
    std::stable_sort(m_frame.batches.begin(), m_frame.batches.end(),
                     [&](const Batch3D& a, const Batch3D& b) { return rank(a) < rank(b); });
    m_stats.batches = m_frame.batches.size();

    // Shadows need only the shape: draws share a batch whatever their colors,
    // unless a texture cuts holes in them.
    using ShadowKey = std::tuple<std::uint32_t, int, int, float, std::uint32_t, float, float>;
    const auto shadowKey = [](const Draw& d) {
        const Surface3D s = shadowBatch(d).surface;
        return ShadowKey{d.mesh,    d.palette,   d.scatter,  s.pbr.alphaCutoff,
                         s.texture, s.uvScale.x, s.uvScale.y};
    };

    // Shadow pass: casters inside the sun's view, whether or not the camera sees them.
    if (m_frame.sun.shadows && m_frame.sun.intensity > 0.0f) {
        m_frame.lightViewProjection = fitSunShadow();
        const Frustum light = Frustum::fromMatrix(m_frame.lightViewProjection);
        std::map<ShadowKey, std::size_t> shadowIndex;
        for (const Draw& d : m_draws) {
            if (!d.castsShadow() || !light.intersects(d.worldBounds)) {
                continue;
            }
            ++m_stats.shadowCasters;
            auto [it, added] = shadowIndex.try_emplace(shadowKey(d), m_frame.shadowBatches.size());
            if (added) {
                Batch3D batch = shadowBatch(d);
                batch.palette = framePalette(d.palette);
                m_frame.shadowBatches.push_back(std::move(batch));
            }
            if (d.scatter < 0) {
                m_frame.shadowBatches[it->second].instances.push_back(d.instance);
            }
        }
    } else {
        m_frame.lightViewProjection = Mat4::identity();
    }

    // Point and spot light shadows: tiles go to the nearest lights first.
    int nextTile = 0;
    constexpr int kTiles = kShadowAtlasTiles * kShadowAtlasTiles;
    for (LocalLight3D& light : lights) {
        light.shadowView = -1;
        const int need = light.spot() ? 1 : 6;
        if (!light.shadows || light.intensity <= 0.0f || nextTile + need > kTiles) {
            continue;
        }
        light.shadowView = static_cast<int>(m_frame.localShadows.size());
        const float nearZ = std::max(0.05f, light.range * 0.002f);
        std::vector<Mat4> views;
        if (light.spot()) {
            const Vec3 up = std::abs(light.direction.y) > 0.99f ? Vec3{0.0f, 0.0f, 1.0f} : kUp;
            // A little wider than the cone so filtering at its edge stays inside.
            const float fov = std::min((light.outerAngle + 2.0f) * 2.0f, 179.0f) * kPi / 180.0f;
            views.push_back(Mat4::perspective(fov, 1.0f, nearZ, light.range) *
                            Mat4::lookAt(light.position, light.position + light.direction, up));
        } else {
            static const Vec3 kFaces[6][2] = {
                {{1, 0, 0}, {0, -1, 0}},  {{-1, 0, 0}, {0, -1, 0}}, {{0, 1, 0}, {0, 0, 1}},
                {{0, -1, 0}, {0, 0, -1}}, {{0, 0, 1}, {0, -1, 0}},  {{0, 0, -1}, {0, -1, 0}},
            };
            const Mat4 projection = Mat4::perspective(kPi * 0.5f, 1.0f, nearZ, light.range);
            for (const auto& face : kFaces) {
                views.push_back(projection *
                                Mat4::lookAt(light.position, light.position + face[0], face[1]));
            }
        }
        const Vec3 r{light.range, light.range, light.range};
        const Aabb reach{light.position - r, light.position + r};
        for (const Mat4& vp : views) {
            ShadowView3D shadow;
            shadow.viewProjection = vp;
            shadow.tile = nextTile++;
            const Frustum frustum = Frustum::fromMatrix(vp);
            std::map<ShadowKey, std::size_t> index;
            for (const Draw& d : m_draws) {
                if (!d.castsShadow() || d.clipRegion != 0 || !overlaps(reach, d.worldBounds) ||
                    !frustum.intersects(d.worldBounds)) {
                    continue;
                }
                auto [it, added] = index.try_emplace(shadowKey(d), shadow.batches.size());
                if (added) {
                    Batch3D batch = shadowBatch(d);
                    batch.palette = framePalette(d.palette);
                    shadow.batches.push_back(std::move(batch));
                }
                if (d.scatter < 0) {
                    shadow.batches[it->second].instances.push_back(d.instance);
                }
            }
            m_frame.localShadows.push_back(std::move(shadow));
        }
    }
    m_stats.shadowViews = m_frame.localShadows.size();
}

void Renderer3D::render() {
    if (m_backend) {
        m_backend->render(m_frame, m_output != nullptr ? m_output->gpuTimer() : m_timer.get());
        if (m_timer) {
            m_timer->endFrame();
        }
    }
}

void Renderer3D::setGpuTiming(bool on) {
    if (!on) {
        m_timer.reset();
    } else if (!m_timer && m_offscreenDevice != nullptr) {
        m_timer = std::make_unique<detail::GpuTimer>(m_offscreenDevice);
    }
}

std::vector<std::vector<GpuPassTime>> Renderer3D::takeGpuTimes(bool wait) {
    if (!m_timer) {
        return {};
    }
    if (wait) {
        m_timer->finish();
    }
    return m_timer->take();
}

std::optional<ImageData> Renderer3D::readPixels() {
    return m_backend ? m_backend->readPixels() : std::nullopt;
}

} // namespace splitter
