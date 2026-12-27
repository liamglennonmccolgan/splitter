// The SDL GPU backend for Renderer3D: Vulkan, Direct3D 12, or Metal.
//
// Each frame: upload every instance (model matrix + color) into one buffer,
// render the sun's shadow map and the point and spot light shadow atlas,
// optionally a depth prepass for ambient occlusion, then the sky and the
// scene into an HDR target, multisampled if asked for. Liquids come after everything opaque, drawn
// over a copy of it that they refract and mirror, and particles last. Post-processing (bloom, tone
// mapping, FXAA) turns that into the final 8-bit color target. In a window, that target is wrapped
// as an SDL_Texture and drawn by the 2D renderer underneath sprites and UI.
#include "render/Backend3D.hpp"
#include "render/GpuDevice.hpp"
#include "render/GpuParticles.hpp"
#include "render/GpuTimer.hpp"
#include "render/ShaderSource.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/render/Animation.hpp"
#include "splitter/render/Particles.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <unordered_map>
#include <utility>

namespace splitter::detail {

namespace {

#include "render/shaders/generated/ao_blur_frag.inl"
#include "render/shaders/generated/bloom_down_frag.inl"
#include "render/shaders/generated/bloom_up_frag.inl"
#include "render/shaders/generated/depth_visible_frag.inl"
#include "render/shaders/generated/fullscreen_vert.inl"
#include "render/shaders/generated/fxaa_frag.inl"
#include "render/shaders/generated/ground_frag.inl"
#include "render/shaders/generated/ground_vert.inl"
#include "render/shaders/generated/liquid_frag.inl"
#include "render/shaders/generated/mesh_frag.inl"
#include "render/shaders/generated/mesh_morphed_vert.inl"
#include "render/shaders/generated/mesh_skinned_vert.inl"
#include "render/shaders/generated/mesh_vert.inl"
#include "render/shaders/generated/particle_scene_frag.inl"
#include "render/shaders/generated/particle_vert.inl"
#include "render/shaders/generated/post_frag.inl"
#include "render/shaders/generated/scatter_vert.inl"
#include "render/shaders/generated/scene_depth_frag.inl"
#include "render/shaders/generated/shadow_cutout_frag.inl"
#include "render/shaders/generated/shadow_frag.inl"
#include "render/shaders/generated/shadow_morphed_vert.inl"
#include "render/shaders/generated/shadow_scatter_vert.inl"
#include "render/shaders/generated/shadow_skinned_vert.inl"
#include "render/shaders/generated/shadow_vert.inl"
#include "render/shaders/generated/sky_frag.inl"
#include "render/shaders/generated/ssao_frag.inl"

static_assert(sizeof(Vertex3D) == 32, "vertex layout must match mesh.vert");
static_assert(sizeof(Instance3D) == 80, "instance layout must match mesh.vert");
static_assert(sizeof(SkinWeights) == 24, "skin layout must match mesh_skinned.vert");

constexpr std::size_t kMaxShadowViews =
    static_cast<std::size_t>(Renderer3D::kShadowAtlasTiles * Renderer3D::kShadowAtlasTiles);

/// Vertex uniforms (morph.glsl `Morph`), std140.
struct MorphUniforms {
    /// How many targets are active, and the vertices per target.
    std::uint32_t count = 0;
    std::uint32_t vertices = 0;
    std::uint32_t unused[2] = {};
    /// Two targets each: number, weight, number, weight.
    Vec4 targets[kMaxActiveMorphs / 2];
};

/// Vertex uniforms (mesh.vert and shadow.vert `Frame`), std140.
struct FrameUniforms {
    Mat4 viewProjection;
    Mat4 lightViewProjection;
};

/// Vertex uniforms (scatter.glsl `Scatter`), std140.
struct ScatterUniforms {
    Mat4 root;
    Vec4 tint;
    Vec4 sway;
    Vec4 fade;
    Vec4 eye;
};

/// Fragment uniforms (mesh.frag `Lighting`), std140: every member is a vec4.
struct LightingUniforms {
    Vec4 sunDirection;
    Vec4 sunColor;
    Vec4 ambient;
    Vec4 fog;
    Vec4 cameraPosition;
    Vec4 shadowParams;
    Vec4 material;
    Vec4 surface;
    Vec4 emissive;
    Vec4 sky;
    Vec4 counts;
    Vec4 environment;
    Vec4 screen;
    Vec4 irradiance[9];
    Vec4 lightPosition[Renderer3D::kMaxLights];
    Vec4 lightColor[Renderer3D::kMaxLights];
    Vec4 lightSpot[Renderer3D::kMaxLights];
    Vec4 lightCone[Renderer3D::kMaxLights];
    Mat4 shadowViews[kMaxShadowViews];
    Vec4 clipPlanes[Renderer3D::kMaxClipPlanes];
};

/// Fragment uniforms (liquid.frag `Liquid`), std140.
struct LiquidUniforms {
    Mat4 viewProjection;
    Mat4 lightViewProjection;
    Vec4 forward;
    Vec4 look;
    Vec4 foam;
};

/// Fragment uniforms (depth_visible.frag `Visible`), std140.
struct VisibleUniforms {
    Vec4 params;
    Vec4 clipPlanes[Renderer3D::kMaxClipPlanes];
};

/// Fragment uniforms (particle_scene.frag `Look`), std140.
struct ParticleLookUniforms {
    Vec4 params;
    Vec4 forward;
};

/// Uniforms of the sky, SSAO, and post-processing passes (std140).
struct SkyUniforms {
    Mat4 inverseViewProjection;
    Vec4 params;
};
struct AoUniforms {
    Mat4 projection;
    Mat4 inverseProjection;
    Vec4 params;
};
struct PassUniforms {
    Vec4 params;
};
struct SceneDepthUniforms {
    Mat4 inverseProjection;
    Vec4 params;
};

constexpr SDL_GPUTextureFormat kColorFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
/// The scene is lit into this (see Quality3D::compactColor), then tone mapped into kColorFormat.
constexpr SDL_GPUTextureFormat kHdrFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
constexpr SDL_GPUTextureFormat kCompactFormat = SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT;
/// How far opaque things are, for liquids.
constexpr SDL_GPUTextureFormat kDistanceFormat = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
/// Bloom halves the image this many times at most.
constexpr std::size_t kMaxBloomLevels = 6;

/// IEEE half-precision bits of a float (round toward zero, clamped to the finite range).
std::uint16_t toHalf(float value) {
    const auto bits = std::bit_cast<std::uint32_t>(value);
    const auto sign = static_cast<std::uint16_t>((bits >> 16) & 0x8000u);
    const float magnitude = std::fabs(value);
    if (!(magnitude == magnitude)) {
        return static_cast<std::uint16_t>(sign | 0x7E00u); // NaN
    }
    if (magnitude >= 65504.0f) {
        return static_cast<std::uint16_t>(sign | 0x7BFFu);
    }
    if (magnitude < 6.1035156e-05f) {
        // Subnormal: magnitude / 2^-24.
        return static_cast<std::uint16_t>(sign |
                                          static_cast<std::uint16_t>(magnitude * 16777216.0f));
    }
    const std::uint32_t exponent = ((bits >> 23) & 0xFFu) - 127u + 15u;
    const std::uint32_t mantissa = (bits >> 13) & 0x3FFu;
    return static_cast<std::uint16_t>(sign | (exponent << 10) | mantissa);
}

struct GpuEnvironment {
    SDL_GPUTexture* texture = nullptr;
    std::uint32_t levels = 0;
    std::array<Vec3, 9> irradiance{};
};

/// A mesh's morph targets as morph.glsl reads them.
std::vector<float> packMorphs(const MeshData& mesh) {
    std::vector<float> out;
    out.reserve(mesh.morphs.size() * mesh.vertices.size() * 6);
    for (const MorphTarget& target : mesh.morphs) {
        for (std::size_t v = 0; v < mesh.vertices.size(); ++v) {
            const Vec3 p = v < target.positions.size() ? target.positions[v] : Vec3{};
            const Vec3 n = v < target.normals.size() ? target.normals[v] : Vec3{};
            out.insert(out.end(), {p.x, p.y, p.z, n.x, n.y, n.z});
        }
    }
    return out;
}

struct GpuMesh {
    SDL_GPUBuffer* vertices = nullptr;
    /// Joint indices and weights, for skinned and morphed meshes only.
    SDL_GPUBuffer* skin = nullptr;
    /// Six floats (position and normal change) per vertex, target after target.
    SDL_GPUBuffer* morphs = nullptr;
    std::uint32_t vertexCount = 0;
    /// The farthest each morph target moves a vertex.
    std::vector<float> morphReach;
    SDL_GPUBuffer* indices = nullptr;
    std::uint32_t indexCount = 0;
    /// For meshes that change often (updateMesh): what they are uploaded through, and
    /// the size of their buffers in bytes.
    SDL_GPUTransferBuffer* transfer = nullptr;
    std::uint32_t vertexCapacity = 0;
    std::uint32_t indexCapacity = 0;
};

class GpuBackend final : public Backend3D {
public:
    GpuBackend(SDL_GPUDevice* device, bool ownsDevice, SDL_Renderer* presentTo, int width,
               int height, const Quality3D& quality)
        : m_quality(quality), m_device(device), m_ownsDevice(ownsDevice), m_present(presentTo),
          m_width(static_cast<std::uint32_t>(std::max(width, 1))),
          m_height(static_cast<std::uint32_t>(std::max(height, 1))) {}

    ~GpuBackend() override {
        SDL_WaitForGPUIdle(m_device);
        m_simulator.reset();
        for (auto& [id, mesh] : m_meshes) {
            release(mesh);
        }
        for (auto& [id, texture] : m_textures) {
            SDL_ReleaseGPUTexture(m_device, texture);
        }
        for (auto& [id, environment] : m_environments) {
            SDL_ReleaseGPUTexture(m_device, environment.texture);
        }
        destroyTargets();
        releaseIf(m_white);
        releaseIf(m_flatNormal);
        releaseIf(m_blackEnvironment);
        releaseIf(m_shadowMap);
        releaseIf(m_shadowAtlas);
        release(m_instances);
        release(m_joints);
        release(m_particles);
        for (auto& [id, set] : m_instanceSets) {
            SDL_ReleaseGPUBuffer(m_device, set.buffer);
        }
        std::vector<SDL_GPUGraphicsPipeline*> pipelines{m_ssao, m_aoBlur, m_bloomDown, m_bloomUp,
                                                        m_post, m_fxaa,   m_sceneDepth};
        for (const DepthPipelines& set : m_depthPipelines) {
            pipelines.insert(pipelines.end(), {set.shadow, set.camera, set.visible});
        }
        for (SDL_GPUGraphicsPipeline* p : pipelines) {
            if (p != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(m_device, p);
            }
        }
        for (ScenePipelines& set : m_scenePipelines) {
            release(set);
        }
        for (SDL_GPUShader* shader : m_shaders) {
            SDL_ReleaseGPUShader(m_device, shader);
        }
        for (SDL_GPUSampler* s : {m_linearSampler, m_pictureSampler, m_shadowSampler,
                                  m_clampSampler, m_environmentSampler}) {
            if (s != nullptr) {
                SDL_ReleaseGPUSampler(m_device, s);
            }
        }
        if (m_ownsDevice) {
            SDL_DestroyGPUDevice(m_device);
        }
    }

    bool init() {
        m_depthFormat = pickDepthFormat();
        if (m_depthFormat == SDL_GPU_TEXTUREFORMAT_INVALID) {
            log::error("GPU has no usable depth format");
            return false;
        }
        if (m_quality.compactColor &&
            SDL_GPUTextureSupportsFormat(m_device, kCompactFormat, SDL_GPU_TEXTURETYPE_2D,
                                         SDL_GPU_TEXTUREUSAGE_COLOR_TARGET |
                                             SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
            m_sceneFormat = kCompactFormat;
        }
        if (!createPipelines() || !createSamplers()) {
            return false;
        }
        const TextureData white{TextureFormat::Rgba8, 1, 1, {{255, 255, 255, 255}}};
        m_white = uploadGpuTexture(m_device, white);
        // A normal map that changes nothing.
        const TextureData flat{TextureFormat::Rgba8, 1, 1, {{128, 128, 255, 255}}};
        m_flatNormal = uploadGpuTexture(m_device, flat);
        EnvironmentData black;
        black.levels.push_back(SkyImage{1, 1, {0.0f, 0.0f, 0.0f}});
        m_blackEnvironment = uploadEnvironment(black).texture;
        return m_white != nullptr && m_flatNormal != nullptr && m_blackEnvironment != nullptr &&
               createShadowMaps();
    }

    void setQuality(const Quality3D& quality) override {
        const bool resized = quality.sunShadowSize != m_quality.sunShadowSize ||
                             quality.lightShadowSize != m_quality.lightShadowSize;
        const Quality3D before = std::exchange(m_quality, quality);
        if (resized && !createShadowMaps()) {
            m_quality.sunShadowSize = before.sunShadowSize;
            m_quality.lightShadowSize = before.lightShadowSize;
        }
    }

    void setLines(int lines) override { m_lines = lines; }

    [[nodiscard]] Vec2 sceneSize() const override {
        const Vec2 size = outputSize();
        const float shorter = std::min(size.x, size.y);
        const auto lines = static_cast<float>(m_lines);
        if (m_lines <= 0 || lines >= shorter) {
            return size;
        }
        return {std::round(size.x * lines / shorter), std::round(size.y * lines / shorter)};
    }

    [[nodiscard]] std::string name() const override { return SDL_GetGPUDeviceDriver(m_device); }

    bool createMesh(std::uint32_t id, std::shared_ptr<const MeshData> data) override {
        if (data->vertices.empty() || data->indices.empty()) {
            m_meshes[id] = GpuMesh{};
            return true;
        }
        const auto vbSize = static_cast<std::uint32_t>(data->vertices.size() * sizeof(Vertex3D));
        const auto ibSize =
            static_cast<std::uint32_t>(data->indices.size() * sizeof(std::uint32_t));
        const bool morphed = !data->morphs.empty();
        // Morphed meshes are drawn as skinned ones; a rigid one follows a single joint.
        std::vector<SkinWeights> skin = data->skin;
        if (morphed && skin.size() != data->vertices.size()) {
            skin.assign(data->vertices.size(), SkinWeights{});
        }
        const bool skinned = skin.size() == data->vertices.size();
        const auto skinSize =
            skinned ? static_cast<std::uint32_t>(skin.size() * sizeof(SkinWeights)) : 0u;
        const std::vector<float> morphs = packMorphs(*data);
        const auto morphSize = static_cast<std::uint32_t>(morphs.size() * sizeof(float));
        GpuMesh mesh;
        if (skinned) {
            mesh.skin = makeBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, skinSize);
            if (mesh.skin == nullptr) {
                return false;
            }
        }
        if (morphed) {
            mesh.morphs = makeBuffer(SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ, morphSize);
            if (mesh.morphs == nullptr) {
                return false;
            }
            for (const MorphTarget& target : data->morphs) {
                mesh.morphReach.push_back(target.reach);
            }
        }
        mesh.vertexCount = static_cast<std::uint32_t>(data->vertices.size());
        mesh.vertices = makeBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, vbSize);
        mesh.indices = makeBuffer(SDL_GPU_BUFFERUSAGE_INDEX, ibSize);
        mesh.indexCount = static_cast<std::uint32_t>(data->indices.size());
        if (mesh.vertices == nullptr || mesh.indices == nullptr) {
            return false;
        }
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = vbSize + ibSize + skinSize + morphSize;
        SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
        if (transfer == nullptr) {
            return false;
        }
        auto* mapped =
            static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(m_device, transfer, false));
        std::memcpy(mapped, data->vertices.data(), vbSize);
        std::memcpy(mapped + vbSize, data->indices.data(), ibSize);
        if (skinned) {
            std::memcpy(mapped + vbSize + ibSize, skin.data(), skinSize);
        }
        if (morphed) {
            std::memcpy(mapped + vbSize + ibSize + skinSize, morphs.data(), morphSize);
        }
        SDL_UnmapGPUTransferBuffer(m_device, transfer);

        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation src{transfer, 0};
        SDL_GPUBufferRegion dst{mesh.vertices, 0, vbSize};
        SDL_UploadToGPUBuffer(copy, &src, &dst, false);
        src.offset = vbSize;
        dst = {mesh.indices, 0, ibSize};
        SDL_UploadToGPUBuffer(copy, &src, &dst, false);
        if (skinned) {
            src.offset = vbSize + ibSize;
            dst = {mesh.skin, 0, skinSize};
            SDL_UploadToGPUBuffer(copy, &src, &dst, false);
        }
        if (morphed) {
            src.offset = vbSize + ibSize + skinSize;
            dst = {mesh.morphs, 0, morphSize};
            SDL_UploadToGPUBuffer(copy, &src, &dst, false);
        }
        SDL_EndGPUCopyPass(copy);
        SDL_SubmitGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(m_device, transfer);
        m_meshes[id] = mesh;
        return true;
    }

    bool updateMesh(std::uint32_t id, std::shared_ptr<const MeshData> data) override {
        const auto vertices = static_cast<std::uint32_t>(data->vertices.size() * sizeof(Vertex3D));
        const auto indices =
            static_cast<std::uint32_t>(data->indices.size() * sizeof(std::uint32_t));
        if (vertices == 0 || indices == 0) {
            destroyMesh(id);
            return true;
        }
        GpuMesh& mesh = m_meshes[id];
        if (mesh.transfer == nullptr || vertices > mesh.vertexCapacity ||
            indices > mesh.indexCapacity) {
            // Room to grow, so that a spreading puddle does not come here every frame.
            const std::uint32_t vertexCapacity = vertices + vertices / 2;
            const std::uint32_t indexCapacity = indices + indices / 2;
            destroyMesh(id);
            GpuMesh fresh;
            fresh.vertices = makeBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, vertexCapacity);
            fresh.indices = makeBuffer(SDL_GPU_BUFFERUSAGE_INDEX, indexCapacity);
            SDL_GPUTransferBufferCreateInfo info{};
            info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            info.size = vertexCapacity + indexCapacity;
            fresh.transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
            fresh.vertexCapacity = vertexCapacity;
            fresh.indexCapacity = indexCapacity;
            m_meshes[id] = fresh;
            if (fresh.vertices == nullptr || fresh.indices == nullptr ||
                fresh.transfer == nullptr) {
                destroyMesh(id);
                return false;
            }
        }
        GpuMesh& target = m_meshes[id];
        // Cycling leaves what the GPU may still be reading alone.
        auto* mapped =
            static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(m_device, target.transfer, true));
        if (mapped == nullptr) {
            return false;
        }
        std::memcpy(mapped, data->vertices.data(), vertices);
        std::memcpy(mapped + vertices, data->indices.data(), indices);
        SDL_UnmapGPUTransferBuffer(m_device, target.transfer);
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation src{target.transfer, 0};
        SDL_GPUBufferRegion dst{target.vertices, 0, vertices};
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
        src.offset = vertices;
        dst = {target.indices, 0, indices};
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
        SDL_EndGPUCopyPass(copy);
        SDL_SubmitGPUCommandBuffer(cmd);
        target.vertexCount = static_cast<std::uint32_t>(data->vertices.size());
        target.indexCount = static_cast<std::uint32_t>(data->indices.size());
        return true;
    }

    void destroyMesh(std::uint32_t id) override {
        const auto it = m_meshes.find(id);
        if (it == m_meshes.end()) {
            return;
        }
        release(it->second);
        m_meshes.erase(it);
    }

    [[nodiscard]] bool supports(TextureFormat format) const override {
        return gpuSupports(m_device, format);
    }

    bool createTexture(std::uint32_t id, const TextureData& data) override {
        SDL_GPUTexture* texture = uploadGpuTexture(m_device, data);
        if (texture == nullptr) {
            return false;
        }
        m_textures[id] = texture;
        return true;
    }

    void destroyTexture(std::uint32_t id) override {
        const auto it = m_textures.find(id);
        if (it != m_textures.end()) {
            SDL_ReleaseGPUTexture(m_device, it->second);
            m_textures.erase(it);
        }
    }

    bool createEnvironment(std::uint32_t id, std::shared_ptr<const EnvironmentData> data) override {
        const GpuEnvironment environment = uploadEnvironment(*data);
        if (environment.texture == nullptr) {
            return false;
        }
        destroyEnvironment(id);
        m_environments[id] = environment;
        return true;
    }

    void destroyEnvironment(std::uint32_t id) override {
        const auto it = m_environments.find(id);
        if (it != m_environments.end()) {
            SDL_ReleaseGPUTexture(m_device, it->second.texture);
            m_environments.erase(it);
        }
    }

    bool createInstances(std::uint32_t id,
                         std::shared_ptr<const std::vector<Instance3D>> data) override {
        const auto size = static_cast<std::uint32_t>(data->size() * sizeof(Instance3D));
        SDL_GPUBuffer* buffer = makeBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, size);
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = size;
        SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
        if (buffer == nullptr || transfer == nullptr) {
            if (buffer != nullptr) {
                SDL_ReleaseGPUBuffer(m_device, buffer);
            }
            if (transfer != nullptr) {
                SDL_ReleaseGPUTransferBuffer(m_device, transfer);
            }
            return false;
        }
        std::memcpy(SDL_MapGPUTransferBuffer(m_device, transfer, false), data->data(), size);
        SDL_UnmapGPUTransferBuffer(m_device, transfer);
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTransferBufferLocation src{transfer, 0};
        const SDL_GPUBufferRegion dst{buffer, 0, size};
        SDL_UploadToGPUBuffer(copy, &src, &dst, false);
        SDL_EndGPUCopyPass(copy);
        SDL_SubmitGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(m_device, transfer);
        m_instanceSets[id] = {buffer, static_cast<std::uint32_t>(data->size())};
        return true;
    }

    void destroyInstances(std::uint32_t id) override {
        if (const auto it = m_instanceSets.find(id); it != m_instanceSets.end()) {
            SDL_ReleaseGPUBuffer(m_device, it->second.buffer);
            m_instanceSets.erase(it);
        }
    }

    [[nodiscard]] Vec2 outputSize() const override {
        if (m_present != nullptr) {
            // The viewport, which is the whole output unless Renderer2D narrowed it.
            SDL_Rect area{};
            if (SDL_GetRenderViewport(m_present, &area) && area.w > 0 && area.h > 0) {
                return {static_cast<float>(area.w), static_cast<float>(area.h)};
            }
        }
        return {static_cast<float>(m_width), static_cast<float>(m_height)};
    }

    void render(const Frame3D& frame, GpuTimer* timer) override {
        const Vec2 size = sceneSize();
        const auto width = static_cast<std::uint32_t>(size.x);
        const auto height = static_cast<std::uint32_t>(size.y);
        const SDL_GPUSampleCount samples =
            usableSamples(std::min(frame.view.post.msaa, m_quality.msaa));
        if (!ensureTargets(width, height, samples)) {
            if (samples == SDL_GPU_SAMPLECOUNT_1) {
                return;
            }
            log::warn("Not enough GPU memory for multisampling; drawing without it");
            m_mostSamples = SDL_GPU_SAMPLECOUNT_1;
            if (!ensureTargets(width, height, m_mostSamples)) {
                return;
            }
        }
        m_scene = &scenePipelines(m_samples);
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
        if (cmd == nullptr) {
            log::error("SDL_AcquireGPUCommandBuffer failed: {}", SDL_GetError());
            return;
        }
        m_timed = timer != nullptr;
        uploadJoints(cmd, frame);
        const std::vector<std::size_t> offsets = uploadInstances(cmd, frame);
        uploadParticles(cmd, frame);
        cmd = passDone(cmd, "Uploads");
        if (simulateParticles(cmd, frame)) {
            cmd = passDone(cmd, "Particle simulation");
        }
        const Mat4 viewProjection = frame.view.projection * frame.view.view;

        const FrameUniforms uniforms{viewProjection, frame.lightViewProjection};
        const bool shadows = frame.sun.shadows && frame.sun.intensity > 0.0f;
        if (shadows) {
            SDL_PushGPUVertexUniformData(cmd, 0, &uniforms, sizeof(uniforms));
            renderShadows(cmd, frame, offsets);
            cmd = passDone(cmd, "Sun shadows");
        }
        if (!frame.localShadows.empty()) {
            renderLocalShadows(cmd, frame, offsets);
            cmd = passDone(cmd, "Point and spot shadows");
        }
        const PostProcess3D& post = frame.view.post;
        const bool ao = m_quality.ambientOcclusion && post.ambientOcclusion > 0.0f &&
                        renderOcclusion(cmd, frame, offsets);
        if (ao) {
            cmd = passDone(cmd, "Ambient occlusion");
        }
        renderScene(cmd, frame, offsets, uniforms, shadows, ao);
        const std::size_t bloomLevels = post.bloom > 0.0f ? renderBloom(cmd, post) : 0;
        if (bloomLevels > 0) {
            cmd = passDone(cmd, "Bloom");
        }
        const bool fxaa = post.antialiasing == PostProcess3D::Antialiasing::Fxaa;
        composite(cmd, post, bloomLevels, fxaa ? m_ldr : m_color);
        if (fxaa) {
            fullscreen(cmd, m_fxaa, m_color, {{m_ldr, m_clampSampler}},
                       PassUniforms{{1.0f / static_cast<float>(m_targetWidth),
                                     1.0f / static_cast<float>(m_targetHeight), 0.0f, 0.0f}});
        }
        if (timer != nullptr) {
            // All at once, so that the GPU never waits for the next one to be recorded.
            for (auto& [commands, name] : m_passes) {
                timer->submit(commands, name);
            }
            m_passes.clear();
            timer->submit(cmd, "Tone mapping and FXAA");
        } else {
            SDL_SubmitGPUCommandBuffer(cmd);
        }

        if (m_present != nullptr && m_presentTexture != nullptr) {
            const Vec2 output = outputSize();
            const bool exact = size.x == output.x && size.y == output.y;
            SDL_SetTextureScaleMode(m_presentTexture,
                                    exact ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
            SDL_RenderTexture(m_present, m_presentTexture, nullptr, nullptr);
        }
    }

    [[nodiscard]] bool simulatesParticles() override {
        if (!m_simulatorTried) {
            m_simulatorTried = true;
            m_simulator = GpuParticles::create(m_device);
        }
        return m_simulator != nullptr;
    }

    [[nodiscard]] std::vector<ParticleInstance>
    readParticles(const ParticleStorage& storage) override {
        return m_simulator ? m_simulator->read(storage) : std::vector<ParticleInstance>{};
    }

    std::optional<ImageData> readPixels() override {
        if (m_color == nullptr) {
            return std::nullopt;
        }
        const std::uint32_t bytes = m_targetWidth * m_targetHeight * 4;
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        info.size = bytes;
        SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
        if (transfer == nullptr) {
            return std::nullopt;
        }
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureRegion region{};
        region.texture = m_color;
        region.w = m_targetWidth;
        region.h = m_targetHeight;
        region.d = 1;
        SDL_GPUTextureTransferInfo dst{};
        dst.transfer_buffer = transfer;
        SDL_DownloadFromGPUTexture(copy, &region, &dst);
        SDL_EndGPUCopyPass(copy);
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        SDL_WaitForGPUFences(m_device, true, &fence, 1);
        SDL_ReleaseGPUFence(m_device, fence);

        ImageData image;
        image.width = static_cast<int>(m_targetWidth);
        image.height = static_cast<int>(m_targetHeight);
        const auto* mapped =
            static_cast<const std::uint8_t*>(SDL_MapGPUTransferBuffer(m_device, transfer, false));
        image.rgba.assign(mapped, mapped + bytes);
        SDL_UnmapGPUTransferBuffer(m_device, transfer);
        SDL_ReleaseGPUTransferBuffer(m_device, transfer);
        return image;
    }

private:
    // --- Setup -------------------------------------------------------------------------

    SDL_GPUTextureFormat pickDepthFormat() const {
        for (const SDL_GPUTextureFormat f :
             {SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTUREFORMAT_D24_UNORM,
              SDL_GPU_TEXTUREFORMAT_D16_UNORM}) {
            if (SDL_GPUTextureSupportsFormat(m_device, f, SDL_GPU_TEXTURETYPE_2D,
                                             SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET |
                                                 SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
                return f;
            }
        }
        return SDL_GPU_TEXTUREFORMAT_INVALID;
    }

    SDL_GPUShader* makeShader(const ShaderSource& source, SDL_GPUShaderStage stage,
                              std::uint32_t samplers, std::uint32_t uniforms,
                              std::uint32_t storageBuffers = 0) {
        return detail::makeShader(m_device, source, stage, samplers, uniforms, storageBuffers);
    }

    /// Rigid: mesh.vert. Skinned: with joints. Morphed: with joints and morph
    /// targets. Scattered: foliage, two-sided
    /// meshes, and textures with holes. Ground: terrain, whose blended pipeline
    /// lays one layer over another.
    enum class Kind { Rigid, Skinned, Morphed, Scattered, Ground };
    static constexpr std::size_t kKinds = 5;

    /// The pipelines that draw one kind of mesh into depth buffers.
    struct DepthPipelines {
        SDL_GPUGraphicsPipeline* shadow = nullptr;
        /// What the camera sees.
        SDL_GPUGraphicsPipeline* camera = nullptr;
        /// The same for draws with clip planes.
        SDL_GPUGraphicsPipeline* visible = nullptr;
    };
    /// The pipelines of the scene pass, which depend on its samples per pixel.
    struct ScenePipelines {
        struct Mesh {
            SDL_GPUGraphicsPipeline* opaque = nullptr;
            SDL_GPUGraphicsPipeline* blended = nullptr;
        };
        std::array<Mesh, kKinds> meshes;
        SDL_GPUGraphicsPipeline* sky = nullptr;
        SDL_GPUGraphicsPipeline* liquid = nullptr;
        ParticlePipelines particles;

        [[nodiscard]] bool has(Kind kind) const {
            const Mesh& mesh = meshes[static_cast<std::size_t>(kind)];
            return mesh.opaque != nullptr && mesh.blended != nullptr;
        }
        [[nodiscard]] bool complete() const {
            return has(Kind::Rigid) && has(Kind::Scattered) && has(Kind::Ground) &&
                   sky != nullptr && liquid != nullptr && particles.additive != nullptr;
        }
    };

    void release(ScenePipelines& set) {
        std::vector<SDL_GPUGraphicsPipeline*> all{set.sky, set.liquid};
        for (const ScenePipelines::Mesh& mesh : set.meshes) {
            all.insert(all.end(), {mesh.opaque, mesh.blended});
        }
        for (SDL_GPUGraphicsPipeline* p : all) {
            if (p != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(m_device, p);
            }
        }
        set.particles.release(m_device);
        set = {};
    }

    /// What a mesh's vertices are made of.
    struct VertexLayout {
        // Slot 0: per-vertex mesh data. Slot 1: per-instance matrix and color.
        // Slot 2 (skinned only): per-vertex joints and weights.
        std::vector<SDL_GPUVertexBufferDescription> buffers{
            {0, sizeof(Vertex3D), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
            {1, sizeof(Instance3D), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0},
        };
        std::vector<SDL_GPUVertexAttribute> attributes;

        [[nodiscard]] SDL_GPUVertexInputState state() const {
            return {buffers.data(), static_cast<std::uint32_t>(buffers.size()), attributes.data(),
                    static_cast<std::uint32_t>(attributes.size())};
        }
    };

    /// All of it, or only what the shadow shaders read: the position, the matrix,
    /// and the joints or (for holes) the texture coordinates.
    static VertexLayout layoutOf(Kind kind, bool depthOnly) {
        const SDL_GPUVertexAttribute position{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0};
        const SDL_GPUVertexAttribute normal{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 12};
        const SDL_GPUVertexAttribute uv{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 24};
        VertexLayout layout;
        layout.attributes = {position,
                             {3, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0},
                             {4, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 16},
                             {5, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 32},
                             {6, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 48}};
        if (!depthOnly) {
            const SDL_GPUVertexAttribute color{7, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 64};
            layout.attributes.insert(layout.attributes.end(), {normal, uv, color});
        } else if (kind == Kind::Scattered) {
            layout.attributes.push_back(uv);
        }
        if (kind == Kind::Skinned || kind == Kind::Morphed) {
            layout.buffers.push_back({2, sizeof(SkinWeights), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
            layout.attributes.push_back({8, 2, SDL_GPU_VERTEXELEMENTFORMAT_USHORT4, 0});
            layout.attributes.push_back({9, 2, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 8});
        }
        return layout;
    }

    static SDL_GPUCullMode cullOf(Kind kind) {
        return kind == Kind::Scattered ? SDL_GPU_CULLMODE_NONE : SDL_GPU_CULLMODE_BACK;
    }

    /// False (and a log) if one of them cannot be made.
    bool createDepthPipelines(Kind kind, SDL_GPUShader* meshVertex, SDL_GPUShader* shadowVertex,
                              SDL_GPUShader* shadowFragment, SDL_GPUShader* visibleFragment) {
        if (meshVertex == nullptr || shadowVertex == nullptr || shadowFragment == nullptr ||
            visibleFragment == nullptr) {
            return false;
        }
        DepthPipelines& set = m_depthPipelines[static_cast<std::size_t>(kind)];
        const VertexLayout layout = layoutOf(kind, true);
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = shadowVertex;
        info.fragment_shader = shadowFragment;
        info.vertex_input_state = layout.state();
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        // No culling: thin walls and planes must cast from both sides.
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        info.rasterizer_state.enable_depth_bias = true;
        info.rasterizer_state.depth_bias_constant_factor = 1.0f;
        info.rasterizer_state.depth_bias_slope_factor = 1.5f;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = true;
        info.target_info.depth_stencil_format = m_depthFormat;
        info.target_info.has_depth_stencil_target = true;
        set.shadow = createPipeline(m_device, info);

        info.rasterizer_state.cull_mode = cullOf(kind);
        info.rasterizer_state.enable_depth_bias = false;
        set.camera = createPipeline(m_device, info);

        const VertexLayout full = layoutOf(kind, false);
        info.vertex_shader = meshVertex;
        info.fragment_shader = visibleFragment;
        info.vertex_input_state = full.state();
        set.visible = createPipeline(m_device, info);
        if (set.shadow == nullptr || set.camera == nullptr || set.visible == nullptr) {
            log::error("SDL_CreateGPUGraphicsPipeline (depth) failed: {}", SDL_GetError());
            return false;
        }
        return true;
    }

    /// The scene pass's part of `info`, drawing into `color`.
    void aimAtScene(SDL_GPUGraphicsPipelineCreateInfo& info,
                    const SDL_GPUColorTargetDescription& color, SDL_GPUSampleCount samples) const {
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.multisample_state.sample_count = samples;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        info.target_info.depth_stencil_format = m_depthFormat;
        info.target_info.has_depth_stencil_target = true;
    }

    ScenePipelines::Mesh createMeshPipelines(Kind kind, SDL_GPUSampleCount samples) {
        ScenePipelines::Mesh out;
        SDL_GPUShader* vertex = m_meshVertex[static_cast<std::size_t>(kind)];
        SDL_GPUShader* fragment = kind == Kind::Ground ? m_groundFragment : m_meshFragment;
        if (vertex == nullptr || fragment == nullptr) {
            return out;
        }
        const VertexLayout layout = layoutOf(kind, false);
        SDL_GPUColorTargetDescription color{};
        color.format = m_sceneFormat;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        aimAtScene(info, color, samples);
        info.vertex_shader = vertex;
        info.fragment_shader = fragment;
        info.vertex_input_state = layout.state();
        info.rasterizer_state.cull_mode = cullOf(kind);
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = true;
        // Multisampling smooths the edges of triangles; this smooths those of holes.
        info.multisample_state.enable_alpha_to_coverage = coversByAlpha(kind, samples);
        out.opaque = createPipeline(m_device, info);

        // Transparent: blended, tested against depth but not writing it, both sides.
        info.multisample_state.enable_alpha_to_coverage = false;
        color.blend_state.enable_blend = true;
        color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        info.depth_stencil_state.enable_depth_write = false;
        info.rasterizer_state.cull_mode =
            kind == Kind::Ground ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_NONE;
        out.blended = createPipeline(m_device, info);
        return out;
    }

    static bool coversByAlpha(Kind kind, SDL_GPUSampleCount samples) {
        return kind == Kind::Scattered && samples != SDL_GPU_SAMPLECOUNT_1;
    }

    ScenePipelines createScenePipelines(SDL_GPUSampleCount samples) {
        ScenePipelines set;
        for (std::size_t kind = 0; kind < kKinds; ++kind) {
            set.meshes[kind] = createMeshPipelines(static_cast<Kind>(kind), samples);
        }
        set.liquid = createLiquidPipeline(samples);
        set.sky = fullscreenPipeline(m_fullscreenVertex, m_skyFragment, m_sceneFormat, false, true,
                                     samples);
        set.particles.create(m_device, m_particleVertex, m_particleFragment, m_sceneFormat,
                             m_depthFormat, samples);
        if (!set.complete()) {
            log::error("Cannot make the scene pipelines: {}", SDL_GetError());
        }
        return set;
    }

    /// Those for `samples`, which usableSamples() returned.
    ScenePipelines& scenePipelines(SDL_GPUSampleCount samples) {
        return m_scenePipelines[static_cast<std::size_t>(samples)];
    }

    /// The most samples per pixel up to `wanted` that the GPU can draw with. Makes
    /// their pipelines the first time.
    SDL_GPUSampleCount usableSamples(int wanted) {
        for (const auto& [count, samples] : {std::pair{8, SDL_GPU_SAMPLECOUNT_8},
                                             {4, SDL_GPU_SAMPLECOUNT_4},
                                             {2, SDL_GPU_SAMPLECOUNT_2}}) {
            if (wanted < count || samples > m_mostSamples ||
                !SDL_GPUTextureSupportsSampleCount(m_device, m_sceneFormat, samples) ||
                !SDL_GPUTextureSupportsSampleCount(m_device, m_depthFormat, samples)) {
                continue;
            }
            ScenePipelines& set = scenePipelines(samples);
            if (set.complete()) {
                return samples;
            }
            set = createScenePipelines(samples);
            if (set.complete()) {
                return samples;
            }
            release(set);
            m_mostSamples = static_cast<SDL_GPUSampleCount>(samples - 1); // do not try again
        }
        return SDL_GPU_SAMPLECOUNT_1;
    }

    /// A pipeline that draws one full-screen triangle with `fragment`.
    SDL_GPUGraphicsPipeline*
    fullscreenPipeline(SDL_GPUShader* vertex, SDL_GPUShader* fragment, SDL_GPUTextureFormat format,
                       bool additive, bool sceneDepth,
                       SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1) {
        if (vertex == nullptr || fragment == nullptr) {
            return nullptr;
        }
        SDL_GPUColorTargetDescription color{};
        color.format = format;
        if (additive) {
            color.blend_state.enable_blend = true;
            color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
            color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        }
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = vertex;
        info.fragment_shader = fragment;
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.multisample_state.sample_count = samples;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        if (sceneDepth) {
            // Drawn inside the scene pass (the sky): the pass has depth, unused here.
            info.target_info.depth_stencil_format = m_depthFormat;
            info.target_info.has_depth_stencil_target = true;
        }
        SDL_GPUGraphicsPipeline* pipeline = createPipeline(m_device, info);
        if (pipeline == nullptr) {
            log::error("SDL_CreateGPUGraphicsPipeline (full screen) failed: {}", SDL_GetError());
        }
        return pipeline;
    }

    bool createPipelines() {
        // Kept until the end: pipelines for other sample counts are made when needed.
        const auto kept = [this](SDL_GPUShader* shader) {
            if (shader != nullptr) {
                m_shaders.push_back(shader);
            }
            return shader;
        };
        const auto vertex = [&](const ShaderSource& source, std::uint32_t uniforms,
                                std::uint32_t storageBuffers = 0) {
            return kept(
                makeShader(source, SDL_GPU_SHADERSTAGE_VERTEX, 0, uniforms, storageBuffers));
        };
        const auto fragment = [&](const ShaderSource& source, std::uint32_t samplers,
                                  std::uint32_t uniforms) {
            return kept(makeShader(source, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, uniforms));
        };
        m_meshVertex = {
            vertex(SPLITTER_SHADER(kMeshVert), 1), vertex(SPLITTER_SHADER(kMeshSkinnedVert), 1, 1),
            vertex(SPLITTER_SHADER(kMeshMorphedVert), 2, 2),
            vertex(SPLITTER_SHADER(kScatterVert), 2), vertex(SPLITTER_SHADER(kGroundVert), 1)};
        m_meshFragment = fragment(SPLITTER_SHADER(kMeshFrag), 9, 1);
        m_groundFragment = fragment(SPLITTER_SHADER(kGroundFrag), 9, 1);
        m_liquidFragment = fragment(SPLITTER_SHADER(kLiquidFrag), 11, 2);
        m_fullscreenVertex = vertex(SPLITTER_SHADER(kFullscreenVert), 0);
        m_skyFragment = fragment(SPLITTER_SHADER(kSkyFrag), 1, 1);
        m_particleVertex = vertex(SPLITTER_SHADER(kParticleVert), 1);
        m_particleFragment = fragment(SPLITTER_SHADER(kParticleSceneFrag), 10, 2);

        SDL_GPUShader* shadow = vertex(SPLITTER_SHADER(kShadowVert), 1);
        SDL_GPUShader* skinnedShadow = vertex(SPLITTER_SHADER(kShadowSkinnedVert), 1, 1);
        SDL_GPUShader* morphedShadow = vertex(SPLITTER_SHADER(kShadowMorphedVert), 2, 2);
        SDL_GPUShader* scatterShadow = vertex(SPLITTER_SHADER(kShadowScatterVert), 2);
        SDL_GPUShader* solid = fragment(SPLITTER_SHADER(kShadowFrag), 0, 0);
        SDL_GPUShader* cutout = fragment(SPLITTER_SHADER(kShadowCutoutFrag), 1, 1);
        SDL_GPUShader* visible = fragment(SPLITTER_SHADER(kDepthVisibleFrag), 1, 1);
        const auto depth = [&](Kind kind, SDL_GPUShader* shadowVertex, SDL_GPUShader* pixels) {
            SDL_GPUShader*& mesh = m_meshVertex[static_cast<std::size_t>(kind)];
            if (!createDepthPipelines(kind, mesh, shadowVertex, pixels, visible)) {
                mesh = nullptr; // no scene pipelines either
                return false;
            }
            return true;
        };
        if (!depth(Kind::Rigid, shadow, solid) || !depth(Kind::Scattered, scatterShadow, cutout) ||
            !depth(Kind::Ground, shadow, solid)) {
            return false;
        }
        depth(Kind::Skinned, skinnedShadow, solid);
        depth(Kind::Morphed, morphedShadow, solid);
        ScenePipelines& single = scenePipelines(SDL_GPU_SAMPLECOUNT_1);
        single = createScenePipelines(SDL_GPU_SAMPLECOUNT_1);
        // Skinned meshes are optional: without these pipelines they draw at rest.
        if (!single.has(Kind::Skinned)) {
            log::warn("Skinned mesh pipelines unavailable; skinned models draw at rest");
        }
        if (!single.has(Kind::Morphed)) {
            log::warn("Morphed mesh pipelines unavailable; morph targets have no effect");
        }
        return single.complete() && createPostPipelines();
    }

    /// Rigid meshes seen from both sides, over a copy of the scene.
    SDL_GPUGraphicsPipeline* createLiquidPipeline(SDL_GPUSampleCount samples) {
        SDL_GPUShader* vertex = m_meshVertex[static_cast<std::size_t>(Kind::Rigid)];
        if (vertex == nullptr || m_liquidFragment == nullptr) {
            return nullptr;
        }
        const VertexLayout layout = layoutOf(Kind::Rigid, false);
        SDL_GPUColorTargetDescription color{};
        color.format = m_sceneFormat;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        aimAtScene(info, color, samples);
        info.vertex_shader = vertex;
        info.fragment_shader = m_liquidFragment;
        info.vertex_input_state = layout.state();
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = true;
        return createPipeline(m_device, info);
    }

    bool createPostPipelines() {
        const auto frag = [&](const ShaderSource& src, std::uint32_t samplers) {
            return makeShader(src, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, 1);
        };
        SDL_GPUShader* vertex = m_fullscreenVertex;
        SDL_GPUShader* ssao = frag(SPLITTER_SHADER(kSsaoFrag), 1);
        SDL_GPUShader* aoBlur = frag(SPLITTER_SHADER(kAoBlurFrag), 1);
        SDL_GPUShader* down = frag(SPLITTER_SHADER(kBloomDownFrag), 1);
        SDL_GPUShader* up = frag(SPLITTER_SHADER(kBloomUpFrag), 1);
        SDL_GPUShader* post = frag(SPLITTER_SHADER(kPostFrag), 2);
        SDL_GPUShader* fxaa = frag(SPLITTER_SHADER(kFxaaFrag), 1);
        SDL_GPUShader* sceneDepth = frag(SPLITTER_SHADER(kSceneDepthFrag), 1);
        m_sceneDepth = fullscreenPipeline(vertex, sceneDepth, kDistanceFormat, false, false);
        m_ssao = fullscreenPipeline(vertex, ssao, kColorFormat, false, false);
        m_aoBlur = fullscreenPipeline(vertex, aoBlur, kColorFormat, false, false);
        m_bloomDown = fullscreenPipeline(vertex, down, m_sceneFormat, false, false);
        m_bloomUp = fullscreenPipeline(vertex, up, m_sceneFormat, true, false);
        m_post = fullscreenPipeline(vertex, post, kColorFormat, false, false);
        m_fxaa = fullscreenPipeline(vertex, fxaa, kColorFormat, false, false);
        for (SDL_GPUShader* sh : {ssao, aoBlur, down, up, post, fxaa, sceneDepth}) {
            if (sh != nullptr) {
                SDL_ReleaseGPUShader(m_device, sh);
            }
        }
        return m_ssao != nullptr && m_aoBlur != nullptr && m_bloomDown != nullptr &&
               m_bloomUp != nullptr && m_post != nullptr && m_fxaa != nullptr &&
               m_sceneDepth != nullptr;
    }

    bool createSamplers() {
        SDL_GPUSamplerCreateInfo linear{};
        linear.min_filter = SDL_GPU_FILTER_LINEAR;
        linear.mag_filter = SDL_GPU_FILTER_LINEAR;
        linear.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
        linear.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        linear.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        linear.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        linear.max_lod = 1000.0f;
        m_linearSampler = SDL_CreateGPUSampler(m_device, &linear);

        SDL_GPUSamplerCreateInfo shadow{};
        shadow.min_filter = SDL_GPU_FILTER_LINEAR;
        shadow.mag_filter = SDL_GPU_FILTER_LINEAR;
        shadow.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        shadow.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        shadow.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        shadow.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        shadow.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        shadow.enable_compare = true;
        m_shadowSampler = SDL_CreateGPUSampler(m_device, &shadow);

        SDL_GPUSamplerCreateInfo clamped = linear;
        clamped.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        clamped.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        clamped.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        clamped.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        m_clampSampler = SDL_CreateGPUSampler(m_device, &clamped);

        clamped.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
        m_pictureSampler = SDL_CreateGPUSampler(m_device, &clamped);

        // Around the horizon the sky wraps; at the poles it stops.
        SDL_GPUSamplerCreateInfo sky = linear;
        sky.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        m_environmentSampler = SDL_CreateGPUSampler(m_device, &sky);
        if (m_linearSampler == nullptr || m_pictureSampler == nullptr ||
            m_shadowSampler == nullptr || m_clampSampler == nullptr ||
            m_environmentSampler == nullptr) {
            log::error("SDL_CreateGPUSampler failed: {}", SDL_GetError());
            return false;
        }
        return true;
    }

    // --- Resources ---------------------------------------------------------------------

    SDL_GPUBuffer* makeBuffer(SDL_GPUBufferUsageFlags usage, std::uint32_t size) {
        SDL_GPUBufferCreateInfo info{};
        info.usage = usage;
        info.size = size;
        SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(m_device, &info);
        if (buffer == nullptr) {
            log::error("SDL_CreateGPUBuffer failed: {}", SDL_GetError());
        }
        return buffer;
    }

    /// A render target: color, or depth (with an INVALID `color`). Multisampled ones
    /// cannot be read by shaders.
    SDL_GPUTexture* createTexture(SDL_GPUTextureFormat color, std::uint32_t w, std::uint32_t h,
                                  SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1) {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.width = w;
        info.height = h;
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        info.sample_count = samples;
        const bool isColor = color != SDL_GPU_TEXTUREFORMAT_INVALID;
        info.format = isColor ? color : m_depthFormat;
        info.usage =
            isColor ? SDL_GPU_TEXTUREUSAGE_COLOR_TARGET : SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        if (samples == SDL_GPU_SAMPLECOUNT_1) {
            info.usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
        }
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(m_device, &info);
        if (texture == nullptr) {
            log::error("SDL_CreateGPUTexture failed: {}", SDL_GetError());
        }
        return texture;
    }

    /// Uploads an environment's levels as one RGBA16F texture with a mip each.
    GpuEnvironment uploadEnvironment(const EnvironmentData& data) {
        GpuEnvironment out;
        if (data.levels.empty() || !data.levels[0].valid()) {
            return out;
        }
        const auto w = static_cast<std::uint32_t>(data.levels[0].width);
        const auto h = static_cast<std::uint32_t>(data.levels[0].height);
        // Only as many levels as a full chain from this size allows.
        const auto maxLevels = static_cast<std::uint32_t>(std::bit_width(std::max(w, h)));
        const auto levels = std::min(static_cast<std::uint32_t>(data.levels.size()), maxLevels);
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = kHdrFormat;
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = w;
        info.height = h;
        info.layer_count_or_depth = 1;
        info.num_levels = levels;
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(m_device, &info);
        if (texture == nullptr) {
            log::error("SDL_CreateGPUTexture (environment) failed: {}", SDL_GetError());
            return out;
        }
        std::uint32_t bytes = 0;
        for (std::uint32_t l = 0; l < levels; ++l) {
            bytes += std::max(w >> l, 1u) * std::max(h >> l, 1u) * 8u;
        }
        SDL_GPUTransferBufferCreateInfo tinfo{};
        tinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        tinfo.size = bytes;
        SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(m_device, &tinfo);
        if (transfer == nullptr) {
            SDL_ReleaseGPUTexture(m_device, texture);
            return out;
        }
        auto* mapped =
            static_cast<std::uint16_t*>(SDL_MapGPUTransferBuffer(m_device, transfer, false));
        std::size_t at = 0;
        for (std::uint32_t l = 0; l < levels; ++l) {
            const std::uint32_t lw = std::max(w >> l, 1u);
            const std::uint32_t lh = std::max(h >> l, 1u);
            const SkyImage& image = data.levels[l];
            for (std::uint32_t y = 0; y < lh; ++y) {
                for (std::uint32_t x = 0; x < lw; ++x) {
                    // Levels are built by halving, so sizes match; clamp in case they do not.
                    const Vec3 c = image.at(std::min(static_cast<int>(x), image.width - 1),
                                            std::min(static_cast<int>(y), image.height - 1));
                    mapped[at++] = toHalf(c.x);
                    mapped[at++] = toHalf(c.y);
                    mapped[at++] = toHalf(c.z);
                    mapped[at++] = toHalf(1.0f);
                }
            }
        }
        SDL_UnmapGPUTransferBuffer(m_device, transfer);
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        std::uint32_t offset = 0;
        for (std::uint32_t l = 0; l < levels; ++l) {
            const std::uint32_t lw = std::max(w >> l, 1u);
            const std::uint32_t lh = std::max(h >> l, 1u);
            SDL_GPUTextureTransferInfo src{};
            src.transfer_buffer = transfer;
            src.offset = offset;
            SDL_GPUTextureRegion dst{};
            dst.texture = texture;
            dst.mip_level = l;
            dst.w = lw;
            dst.h = lh;
            dst.d = 1;
            SDL_UploadToGPUTexture(copy, &src, &dst, false);
            offset += lw * lh * 8u;
        }
        SDL_EndGPUCopyPass(copy);
        SDL_SubmitGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(m_device, transfer);
        out.texture = texture;
        out.levels = levels;
        out.irradiance = data.irradiance;
        return out;
    }

    void releaseIf(SDL_GPUTexture*& texture) {
        if (texture != nullptr) {
            SDL_ReleaseGPUTexture(m_device, texture);
            texture = nullptr;
        }
    }

    void destroyTargets() {
        if (m_presentTexture != nullptr) {
            SDL_DestroyTexture(m_presentTexture);
            m_presentTexture = nullptr;
        }
        m_lastDepth = {};
        releaseIf(m_color);
        releaseIf(m_depth);
        releaseIf(m_hdr);
        releaseIf(m_multisampled);
        releaseIf(m_ldr);
        releaseIf(m_sceneColor);
        releaseIf(m_sceneDistance);
        releaseIf(m_prepassDepth);
        releaseIf(m_ao);
        releaseIf(m_aoBlurred);
        for (SDL_GPUTexture*& level : m_bloom) {
            releaseIf(level);
        }
        m_bloom.clear();
        m_bloomSizes.clear();
    }

    /// (Re)creates the color and depth targets when the output size or the samples
    /// per pixel change.
    bool ensureTargets(std::uint32_t w, std::uint32_t h, SDL_GPUSampleCount samples) {
        w = std::max(w, 1u);
        h = std::max(h, 1u);
        if (m_color != nullptr && w == m_targetWidth && h == m_targetHeight &&
            samples == m_samples) {
            return true;
        }
        destroyTargets();
        const bool multisampled = samples != SDL_GPU_SAMPLECOUNT_1;
        m_color = createTexture(kColorFormat, w, h);
        m_depth = createTexture(SDL_GPU_TEXTUREFORMAT_INVALID, w, h, samples);
        m_hdr = createTexture(m_sceneFormat, w, h);
        m_multisampled = multisampled ? createTexture(m_sceneFormat, w, h, samples) : nullptr;
        m_ldr = createTexture(kColorFormat, w, h);
        m_prepassDepth = createTexture(SDL_GPU_TEXTUREFORMAT_INVALID, w, h);
        const std::uint32_t halfW = std::max((w + 1) / 2, 1u);
        const std::uint32_t halfH = std::max((h + 1) / 2, 1u);
        m_ao = createTexture(kColorFormat, halfW, halfH);
        m_aoBlurred = createTexture(kColorFormat, halfW, halfH);
        // Bloom levels: half size, then halving while both sides stay at least 8.
        std::uint32_t bw = halfW;
        std::uint32_t bh = halfH;
        while (m_bloom.size() < kMaxBloomLevels && (m_bloom.empty() || (bw >= 8 && bh >= 8))) {
            m_bloom.push_back(createTexture(m_sceneFormat, bw, bh));
            m_bloomSizes.resize(m_bloom.size());
            m_bloomSizes.back() = {bw, bh};
            bw = std::max(bw / 2, 1u);
            bh = std::max(bh / 2, 1u);
        }
        const bool bloomOk = std::ranges::all_of(m_bloom, [](auto* t) { return t != nullptr; });
        if (m_color == nullptr || m_depth == nullptr || m_hdr == nullptr || m_ldr == nullptr ||
            m_prepassDepth == nullptr || m_ao == nullptr || m_aoBlurred == nullptr || !bloomOk ||
            (multisampled && m_multisampled == nullptr)) {
            destroyTargets();
            return false;
        }
        m_targetWidth = w;
        m_targetHeight = h;
        m_samples = samples;
        if (m_present != nullptr) {
            // Let the 2D renderer draw our color target like any other texture.
            const SDL_PropertiesID props = SDL_CreateProperties();
            SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER, m_color);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,
                                  SDL_PIXELFORMAT_ABGR8888);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER,
                                  SDL_TEXTUREACCESS_STATIC);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, w);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, h);
            m_presentTexture = SDL_CreateTextureWithProperties(m_present, props);
            SDL_DestroyProperties(props);
            if (m_presentTexture == nullptr) {
                log::error("Cannot wrap the 3D target for the 2D renderer: {}", SDL_GetError());
                return false;
            }
            SDL_SetTextureBlendMode(m_presentTexture, SDL_BLENDMODE_NONE);
        }
        return true;
    }

    // --- Per frame ---------------------------------------------------------------------

    /// A GPU buffer that is filled anew every frame.
    struct Stream {
        SDL_GPUBufferUsageFlags usage = 0;
        SDL_GPUBuffer* buffer = nullptr;
        SDL_GPUTransferBuffer* transfer = nullptr;
        std::uint32_t capacity = 0;
    };

    void release(const GpuMesh& mesh) {
        for (SDL_GPUBuffer* buffer : {mesh.vertices, mesh.indices, mesh.skin, mesh.morphs}) {
            if (buffer != nullptr) {
                SDL_ReleaseGPUBuffer(m_device, buffer);
            }
        }
        if (mesh.transfer != nullptr) {
            SDL_ReleaseGPUTransferBuffer(m_device, mesh.transfer);
        }
    }

    void release(Stream& stream) {
        if (stream.buffer != nullptr) {
            SDL_ReleaseGPUBuffer(m_device, stream.buffer);
            stream.buffer = nullptr;
        }
        if (stream.transfer != nullptr) {
            SDL_ReleaseGPUTransferBuffer(m_device, stream.transfer);
            stream.transfer = nullptr;
        }
        stream.capacity = 0;
    }

    /// Makes room for `count` values, lets `write` fill them in, and copies them to the
    /// GPU. False if there is no memory for them.
    template <typename T, typename Write>
    bool upload(SDL_GPUCommandBuffer* cmd, Stream& stream, std::size_t count, const Write& write) {
        const auto bytes = static_cast<std::uint32_t>(count * sizeof(T));
        if (bytes > stream.capacity) {
            // Grow by doubling so a growing army does not reallocate every frame.
            std::uint32_t capacity = std::max(stream.capacity, 64u * 1024u);
            while (capacity < bytes) {
                capacity *= 2;
            }
            release(stream);
            stream.buffer = makeBuffer(stream.usage, capacity);
            SDL_GPUTransferBufferCreateInfo info{};
            info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            info.size = capacity;
            stream.transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
            if (stream.buffer == nullptr || stream.transfer == nullptr) {
                release(stream);
                return false;
            }
            stream.capacity = capacity;
        }
        // Cycling lets the GPU keep reading last frame's data while we write this frame's.
        auto* mapped = static_cast<T*>(SDL_MapGPUTransferBuffer(m_device, stream.transfer, true));
        if (mapped == nullptr) {
            return false;
        }
        write(mapped);
        SDL_UnmapGPUTransferBuffer(m_device, stream.transfer);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation src{stream.transfer, 0};
        SDL_GPUBufferRegion dst{stream.buffer, 0, bytes};
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
        SDL_EndGPUCopyPass(copy);
        return true;
    }

    /// Copies the joints of every palette into one GPU buffer, and remembers where each
    /// one starts.
    void uploadJoints(SDL_GPUCommandBuffer* cmd, const Frame3D& frame) {
        m_firstJoint.clear();
        std::size_t total = 0;
        for (const auto& palette : frame.palettes) {
            m_firstJoint.push_back(total);
            total += palette.size();
        }
        m_jointsReady = total > 0 && upload<Mat4>(cmd, m_joints, total, [&](Mat4* mapped) {
                            for (std::size_t i = 0; i < frame.palettes.size(); ++i) {
                                std::copy(frame.palettes[i].begin(), frame.palettes[i].end(),
                                          mapped + m_firstJoint[i]);
                            }
                        });
    }

    /// Copies every instance of every batch (main pass, sun shadows, then each
    /// light shadow view) into one GPU buffer. Returns each batch's first
    /// instance, in that order. Needs the joints uploaded first.
    std::vector<std::size_t> uploadInstances(SDL_GPUCommandBuffer* cmd, const Frame3D& frame) {
        std::vector<const std::vector<Batch3D>*> lists{&frame.batches, &frame.shadowBatches};
        for (const ShadowView3D& view : frame.localShadows) {
            lists.push_back(&view.batches);
        }
        std::vector<std::size_t> offsets;
        std::size_t total = 0;
        for (const auto* list : lists) {
            for (const Batch3D& b : *list) {
                offsets.push_back(total);
                total += b.instances.size();
            }
        }
        if (total == 0) {
            return offsets;
        }
        const bool ready = upload<Instance3D>(cmd, m_instances, total, [&](Instance3D* mapped) {
            std::size_t at = 0;
            for (const auto* list : lists) {
                for (const Batch3D& b : *list) {
                    std::copy(b.instances.begin(), b.instances.end(), mapped + at);
                    if (!b.palettes.empty() && isSkinned(kindOf(frame, b))) {
                        // The first column's last number is always 0; skin.glsl reads where
                        // the copy's joints start from it instead.
                        for (std::size_t i = 0; i < b.instances.size(); ++i) {
                            const auto palette = static_cast<std::size_t>(b.palettes[i]);
                            mapped[at + i].world.m[3] = static_cast<float>(m_firstJoint[palette]);
                        }
                    }
                    at += b.instances.size();
                }
            }
        });
        if (!ready) {
            log::error("No GPU memory for {} instances", total);
        }
        return offsets;
    }

    /// Copies every particle of every batch, in order, into one GPU buffer.
    void uploadParticles(SDL_GPUCommandBuffer* cmd, const Frame3D& frame) {
        std::size_t total = 0;
        for (const ParticleBatch3D& b : frame.particles) {
            total += b.particles.size();
        }
        if (total == 0) {
            return;
        }
        upload<ParticleInstance>(cmd, m_particles, total, [&](ParticleInstance* mapped) {
            for (const ParticleBatch3D& b : frame.particles) {
                mapped = std::copy(b.particles.begin(), b.particles.end(), mapped);
            }
        });
    }

    /// Moves the particles that live on the GPU. They collide with what the
    /// camera saw last frame, whose depth is still in sampledDepth(). False if there are none.
    bool simulateParticles(SDL_GPUCommandBuffer* cmd, const Frame3D& frame) {
        bool any = false;
        if (m_simulator) {
            m_simulator->collect();
            for (const ParticleBatch3D& batch : frame.particles) {
                if (batch.simulation) {
                    any = true;
                    m_simulator->simulate(
                        cmd, *batch.simulation,
                        batch.additive ? ParticleOrder::Any : ParticleOrder::Distance,
                        frame.view.eye, m_lastDepth.texture != nullptr ? &m_lastDepth : nullptr);
                }
            }
        }
        m_lastDepth = {};
        return any;
    }

    /// While timing, puts what was recorded so far aside as a pass of its own and
    /// returns the command buffer for the next one, which starts with no uniforms.
    /// Otherwise everything stays in one.
    SDL_GPUCommandBuffer* passDone(SDL_GPUCommandBuffer* cmd, const char* name) {
        if (!m_timed) {
            return cmd;
        }
        SDL_GPUCommandBuffer* next = SDL_AcquireGPUCommandBuffer(m_device);
        if (next == nullptr) {
            return cmd; // counts toward the next pass
        }
        m_passes.emplace_back(cmd, name);
        return next;
    }

    [[nodiscard]] static bool needsDepth(const Frame3D& frame) {
        return std::ranges::any_of(frame.particles, [](const ParticleBatch3D& batch) {
            return batch.simulation &&
                   batch.simulation->effect->collision == ParticleEffect::Collision::World;
        });
    }

    [[nodiscard]] static bool softParticles(const Frame3D& frame) {
        return std::ranges::any_of(
            frame.particles, [](const ParticleBatch3D& batch) { return batch.softness > 0.0f; });
    }

    /// Draws the particle batches inside the scene pass, after every mesh. `soft` if
    /// m_sceneDistance has what is behind them.
    void drawParticles(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, const Frame3D& frame,
                       const GpuEnvironment* environment, bool soft) {
        if (frame.particles.empty()) {
            return;
        }
        const View3D& view = frame.view;
        const Vec4 eye{view.eye.x, view.eye.y, view.eye.z, 1.0f};
        const ParticleFrameUniforms uniforms{
            view.projection * view.view,
            {view.view.at(0, 0), view.view.at(0, 1), view.view.at(0, 2), 0.0f},
            {view.view.at(1, 0), view.view.at(1, 1), view.view.at(1, 2), 0.0f},
            eye,
            frame.lightViewProjection};
        SDL_PushGPUVertexUniformData(cmd, 0, &uniforms, sizeof(uniforms));
        SDL_PushGPUFragmentUniformData(cmd, 0, &m_lighting, sizeof(m_lighting));
        std::size_t first = 0;
        SDL_GPUGraphicsPipeline* bound = nullptr;
        for (const ParticleBatch3D& batch : frame.particles) {
            const std::size_t count = batch.particles.size();
            if (batch.simulation ? m_simulator == nullptr
                                 : count == 0 || m_particles.buffer == nullptr) {
                continue;
            }
            SDL_GPUGraphicsPipeline* pipeline =
                batch.additive ? m_scene->particles.additive : m_scene->particles.alpha;
            if (pipeline != bound) {
                SDL_BindGPUGraphicsPipeline(pass, pipeline);
                bound = pipeline;
            }
            // particle_scene.frag shares lighting.glsl with surfaces, but not their maps.
            const SDL_GPUTextureSamplerBinding unused{m_white, m_linearSampler};
            const SDL_GPUTextureSamplerBinding samplers[10] = {
                {textureOr(batch.texture, m_white), m_clampSampler},
                {m_shadowMap, m_shadowSampler},
                unused,
                unused,
                unused,
                unused,
                {environment != nullptr ? environment->texture : m_blackEnvironment,
                 m_environmentSampler},
                {m_shadowAtlas, m_shadowSampler},
                unused,
                {soft ? m_sceneDistance : m_white, m_clampSampler},
            };
            SDL_BindGPUFragmentSamplers(pass, 0, samplers, 10);
            const ParticleLookUniforms look{
                {batch.emissive, batch.additive ? 1.0f : 0.0f, soft ? batch.softness : 0.0f,
                 batch.lighting},
                {-view.view.at(2, 0), -view.view.at(2, 1), -view.view.at(2, 2), 0.0f}};
            SDL_PushGPUFragmentUniformData(cmd, 1, &look, sizeof(look));
            if (batch.simulation) {
                m_simulator->draw(pass, *batch.simulation);
                continue;
            }
            const SDL_GPUBufferBinding binding{
                m_particles.buffer, static_cast<std::uint32_t>(first * sizeof(ParticleInstance))};
            SDL_BindGPUVertexBuffers(pass, 0, &binding, 1);
            SDL_DrawGPUPrimitives(pass, 6, static_cast<std::uint32_t>(count), 0, 0);
            first += count;
        }
    }

    [[nodiscard]] Kind kindOf(const Frame3D& frame, const Batch3D& batch) const {
        if (batch.scatter >= 0) {
            return Kind::Scattered;
        }
        if (!batch.palettes.empty() && m_jointsReady && m_scene->has(Kind::Skinned)) {
            const auto it = m_meshes.find(batch.mesh);
            if (it != m_meshes.end() && it->second.morphs != nullptr &&
                m_scene->has(Kind::Morphed) && !morphsOf(frame, batch).empty()) {
                return Kind::Morphed;
            }
            if (it != m_meshes.end() && it->second.skin != nullptr) {
                return Kind::Skinned;
            }
        }
        if (batch.surface.groundLayer >= 0) {
            return Kind::Ground;
        }
        return batch.surface.pbr.twoSided || batch.surface.pbr.alphaCutoff > 0.0f ? Kind::Scattered
                                                                                  : Kind::Rigid;
    }

    [[nodiscard]] static bool isSkinned(Kind kind) {
        return kind == Kind::Skinned || kind == Kind::Morphed;
    }

    [[nodiscard]] SDL_GPUTexture* textureOr(std::uint32_t id, SDL_GPUTexture* fallback) const {
        const auto t = m_textures.find(id);
        return t != m_textures.end() ? t->second : fallback;
    }

    [[nodiscard]] SDL_GPUTextureSamplerBinding colorTexture(const Surface3D& surface) const {
        const bool ends =
            surface.pbr.clampTexture && surface.uvScale.x == 1.0f && surface.uvScale.y == 1.0f;
        return {textureOr(surface.texture, m_white), ends ? m_pictureSampler : m_linearSampler};
    }

    enum class Pass { Color, Shadow, Depth };

    /// The weights of the batch's morph targets, or none.
    [[nodiscard]] static const std::vector<float>& morphsOf(const Frame3D& frame,
                                                            const Batch3D& batch) {
        static const std::vector<float> none;
        if (batch.palettes.empty()) {
            return none;
        }
        const auto i = static_cast<std::size_t>(batch.palettes.front());
        return i < frame.morphs.size() ? frame.morphs[i] : none;
    }

    /// Gives the vertex shader a mesh's morph targets and which of them to add.
    void bindMorphs(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, const GpuMesh& mesh,
                    const std::vector<float>& weights) {
        std::vector<std::pair<std::uint32_t, float>> active;
        for (std::size_t t = 0; t < weights.size() && t < mesh.morphReach.size(); ++t) {
            if (weights[t] != 0.0f) {
                active.emplace_back(static_cast<std::uint32_t>(t), weights[t]);
            }
        }
        if (active.size() > kMaxActiveMorphs) {
            const auto moves = [&](const auto& m) {
                return std::abs(m.second) * mesh.morphReach[m.first];
            };
            std::partial_sort(
                active.begin(), active.begin() + static_cast<std::ptrdiff_t>(kMaxActiveMorphs),
                active.end(), [&](const auto& a, const auto& b) { return moves(a) > moves(b); });
            active.resize(kMaxActiveMorphs);
        }
        MorphUniforms u;
        u.count = static_cast<std::uint32_t>(active.size());
        u.vertices = mesh.vertexCount;
        for (std::size_t i = 0; i < active.size(); ++i) {
            const auto number = static_cast<float>(active[i].first);
            Vec4& pair = u.targets[i / 2];
            if (i % 2 == 0) {
                pair.x = number;
                pair.y = active[i].second;
            } else {
                pair.z = number;
                pair.w = active[i].second;
            }
        }
        SDL_PushGPUVertexUniformData(cmd, 1, &u, sizeof(u));
        SDL_BindGPUVertexStorageBuffers(pass, 1, &mesh.morphs, 1);
    }

    /// Binds the batch's pipeline for a pass (if it changed), and what its vertex
    /// shader needs: joints, or how scattered copies are placed.
    void bindFor(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, const Frame3D& frame,
                 const Batch3D& batch, Pass purpose, SDL_GPUGraphicsPipeline*& bound) {
        // Liquids are seen from both sides, like the other things drawn as scattered.
        const Kind kind = batch.liquid() && purpose == Pass::Depth && batch.clipRegion == 0
                              ? Kind::Scattered
                              : kindOf(frame, batch);
        const bool clipped = purpose == Pass::Depth && batch.clipRegion != 0;
        const DepthPipelines& depth = m_depthPipelines[static_cast<std::size_t>(kind)];
        const ScenePipelines::Mesh& scene = m_scene->meshes[static_cast<std::size_t>(kind)];
        SDL_GPUGraphicsPipeline* pipeline = purpose == Pass::Shadow  ? depth.shadow
                                            : clipped                ? depth.visible
                                            : purpose == Pass::Depth ? depth.camera
                                            : batch.blended()        ? scene.blended
                                                                     : scene.opaque;
        if (pipeline != bound) {
            SDL_BindGPUGraphicsPipeline(pass, pipeline);
            bound = pipeline;
        }
        if (isSkinned(kind)) {
            SDL_BindGPUVertexStorageBuffers(pass, 0, &m_joints.buffer, 1);
            if (kind == Kind::Morphed) {
                bindMorphs(cmd, pass, m_meshes.at(batch.mesh), morphsOf(frame, batch));
            }
        } else if (kind == Kind::Scattered) {
            const Vec3 eye = frame.view.eye;
            ScatterUniforms u{Mat4::identity(), {1.0f, 1.0f, 1.0f, 1.0f}, {}, {}, {}};
            u.eye = {eye.x, eye.y, eye.z, 1.0f};
            if (batch.scatter >= 0) {
                const ScatterDraw3D& draw = frame.scatters[static_cast<std::size_t>(batch.scatter)];
                const Scatter3D& look = draw.look;
                u.root = look.root;
                u.tint = {draw.tint.r, draw.tint.g, draw.tint.b, draw.tint.a};
                u.sway = {look.sway.x, look.sway.y, look.sway.z, look.time};
                u.fade = {look.fadeStart, look.fadeEnd, 0.0f, 0.0f};
            }
            SDL_PushGPUVertexUniformData(cmd, 1, &u, sizeof(u));
            if (purpose != Pass::Color && !clipped) {
                const SDL_GPUTextureSamplerBinding sampler = colorTexture(batch.surface);
                SDL_BindGPUFragmentSamplers(pass, 0, &sampler, 1);
                const PassUniforms cutout{{batch.surface.pbr.alphaCutoff, batch.surface.uvScale.x,
                                           batch.surface.uvScale.y, 0.0f}};
                SDL_PushGPUFragmentUniformData(cmd, 0, &cutout, sizeof(cutout));
            }
        }
        if (clipped) {
            const SDL_GPUTextureSamplerBinding sampler = colorTexture(batch.surface);
            SDL_BindGPUFragmentSamplers(pass, 0, &sampler, 1);
            VisibleUniforms visible{};
            const auto planes = clipPlanesOf(frame, batch.clipRegion, visible.clipPlanes);
            visible.params = {batch.surface.pbr.alphaCutoff, batch.surface.uvScale.x,
                              batch.surface.uvScale.y, planes};
            SDL_PushGPUFragmentUniformData(cmd, 0, &visible, sizeof(visible));
        }
    }

    void drawBatch(SDL_GPURenderPass* pass, const Frame3D& frame, const Batch3D& batch,
                   std::size_t firstInstance) {
        const auto it = m_meshes.find(batch.mesh);
        if (it == m_meshes.end() || it->second.vertices == nullptr) {
            return;
        }
        SDL_GPUBufferBinding instances{
            m_instances.buffer, static_cast<std::uint32_t>(firstInstance * sizeof(Instance3D))};
        auto count = static_cast<std::uint32_t>(batch.instances.size());
        if (batch.scatter >= 0) {
            const auto set = m_instanceSets.find(
                frame.scatters[static_cast<std::size_t>(batch.scatter)].instances);
            if (set == m_instanceSets.end()) {
                return;
            }
            instances = {set->second.buffer, 0};
            count = set->second.count;
        }
        if (count == 0) {
            return;
        }
        const GpuMesh& mesh = it->second;
        const SDL_GPUBufferBinding vertexBuffers[3] = {
            {mesh.vertices, 0}, instances, {mesh.skin, 0}};
        SDL_BindGPUVertexBuffers(pass, 0, vertexBuffers, isSkinned(kindOf(frame, batch)) ? 3 : 2);
        const SDL_GPUBufferBinding indices{mesh.indices, 0};
        SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        SDL_DrawGPUIndexedPrimitives(pass, mesh.indexCount, count, 0, 0, 0);
    }

    [[nodiscard]] std::uint32_t atlasSize() const {
        return static_cast<std::uint32_t>(Renderer3D::kShadowAtlasTiles *
                                          m_quality.lightShadowSize);
    }

    /// (Re)creates them at the sizes in m_quality. False, with the old ones kept, if there is no
    /// memory for them.
    bool createShadowMaps() {
        const auto side = static_cast<std::uint32_t>(m_quality.sunShadowSize);
        SDL_GPUTexture* sun = createTexture(SDL_GPU_TEXTUREFORMAT_INVALID, side, side);
        SDL_GPUTexture* atlas =
            createTexture(SDL_GPU_TEXTUREFORMAT_INVALID, atlasSize(), atlasSize());
        if (sun == nullptr || atlas == nullptr) {
            releaseIf(sun);
            releaseIf(atlas);
            return false;
        }
        releaseIf(m_shadowMap);
        releaseIf(m_shadowAtlas);
        m_shadowMap = sun;
        m_shadowAtlas = atlas;
        // Cleared once, so they are valid to sample before the first shadow pass.
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
        clearDepth(cmd, m_shadowMap);
        clearDepth(cmd, m_shadowAtlas);
        SDL_SubmitGPUCommandBuffer(cmd);
        return true;
    }

    void clearDepth(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* texture) {
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = texture;
        depth.clear_depth = 1.0f;
        depth.load_op = SDL_GPU_LOADOP_CLEAR;
        depth.store_op = SDL_GPU_STOREOP_STORE;
        depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cmd, nullptr, 0, &depth));
    }

    void renderShadows(SDL_GPUCommandBuffer* cmd, const Frame3D& frame,
                       const std::vector<std::size_t>& offsets) {
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = m_shadowMap;
        depth.clear_depth = 1.0f;
        depth.load_op = SDL_GPU_LOADOP_CLEAR;
        depth.store_op = SDL_GPU_STOREOP_STORE;
        depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.cycle = true;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &depth);
        SDL_GPUGraphicsPipeline* bound = nullptr;
        const std::size_t first = frame.batches.size();
        for (std::size_t i = 0; i < frame.shadowBatches.size(); ++i) {
            bindFor(cmd, pass, frame, frame.shadowBatches[i], Pass::Shadow, bound);
            drawBatch(pass, frame, frame.shadowBatches[i], offsets[first + i]);
        }
        SDL_EndGPURenderPass(pass);
    }

    /// Point and spot light shadows: each view renders into its tile of the atlas.
    void renderLocalShadows(SDL_GPUCommandBuffer* cmd, const Frame3D& frame,
                            const std::vector<std::size_t>& offsets) {
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = m_shadowAtlas;
        depth.clear_depth = 1.0f;
        depth.load_op = SDL_GPU_LOADOP_CLEAR;
        depth.store_op = SDL_GPU_STOREOP_STORE;
        depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.cycle = true;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &depth);
        SDL_GPUGraphicsPipeline* bound = nullptr;
        std::size_t index = frame.batches.size() + frame.shadowBatches.size();
        const auto tile = static_cast<float>(m_quality.lightShadowSize);
        for (const ShadowView3D& view : frame.localShadows) {
            const SDL_GPUViewport viewport{
                static_cast<float>(view.tile % Renderer3D::kShadowAtlasTiles) * tile,
                static_cast<float>(view.tile / Renderer3D::kShadowAtlasTiles) * tile,
                tile,
                tile,
                0.0f,
                1.0f};
            SDL_SetGPUViewport(pass, &viewport);
            const FrameUniforms uniforms{view.viewProjection, view.viewProjection};
            SDL_PushGPUVertexUniformData(cmd, 0, &uniforms, sizeof(uniforms));
            for (const Batch3D& batch : view.batches) {
                bindFor(cmd, pass, frame, batch, Pass::Shadow, bound);
                drawBatch(pass, frame, batch, offsets[index++]);
            }
        }
        SDL_EndGPURenderPass(pass);
    }

    /// Whether a batch darkens creases. Clipped views through portals and unlit
    /// surfaces do not.
    static bool occludes(const Batch3D& b) {
        return !b.blended() && !b.liquid() && !b.surface.unlit && b.clipRegion == 0;
    }

    /// Draws the depth of the batches that `wanted` picks into m_prepassDepth.
    template <typename Wanted>
    void drawPrepass(SDL_GPUCommandBuffer* cmd, const Frame3D& frame,
                     const std::vector<std::size_t>& offsets, bool clear, const Wanted& wanted) {
        const Mat4 viewProjection = frame.view.projection * frame.view.view;
        const FrameUniforms uniforms{viewProjection, viewProjection};
        SDL_PushGPUVertexUniformData(cmd, 0, &uniforms, sizeof(uniforms));
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = m_prepassDepth;
        depth.clear_depth = 1.0f;
        depth.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        depth.store_op = SDL_GPU_STOREOP_STORE;
        depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.cycle = clear;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &depth);
        SDL_GPUGraphicsPipeline* bound = nullptr;
        for (std::size_t i = 0; i < frame.batches.size(); ++i) {
            if (wanted(frame.batches[i])) {
                bindFor(cmd, pass, frame, frame.batches[i], Pass::Depth, bound);
                drawBatch(pass, frame, frame.batches[i], offsets[i]);
            }
        }
        SDL_EndGPURenderPass(pass);
    }

    /// The scene's depth where shaders can read it, once it is drawn. A multisampled
    /// depth buffer cannot be read, so then the prepass has to hold all of it.
    [[nodiscard]] SDL_GPUTexture* sampledDepth() const {
        return m_samples == SDL_GPU_SAMPLECOUNT_1 ? m_depth : m_prepassDepth;
    }

    /// Depth prepass, SSAO, and blur into m_aoBlurred. False if nothing opaque is drawn.
    bool renderOcclusion(SDL_GPUCommandBuffer* cmd, const Frame3D& frame,
                         const std::vector<std::size_t>& offsets) {
        if (std::ranges::none_of(frame.batches, occludes)) {
            return false;
        }
        drawPrepass(cmd, frame, offsets, true, occludes);

        const PostProcess3D& post = frame.view.post;
        AoUniforms ao{frame.view.projection,
                      inverse(frame.view.projection),
                      {post.aoRadius, post.ambientOcclusion,
                       1.0f / static_cast<float>(m_targetWidth),
                       1.0f / static_cast<float>(m_targetHeight)}};
        fullscreen(cmd, m_ssao, m_ao, {{m_prepassDepth, m_clampSampler}}, ao);
        const auto half = halfSize();
        fullscreen(cmd, m_aoBlur, m_aoBlurred, {{m_ao, m_clampSampler}},
                   PassUniforms{{1.0f / static_cast<float>(half.first),
                                 1.0f / static_cast<float>(half.second), 0.0f, 0.0f}});
        return true;
    }

    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> halfSize() const {
        return {std::max((m_targetWidth + 1) / 2, 1u), std::max((m_targetHeight + 1) / 2, 1u)};
    }

    /// Bloom's down and up chains; returns how many levels were summed into m_bloom[0].
    std::size_t renderBloom(SDL_GPUCommandBuffer* cmd, const PostProcess3D& post) {
        if (m_bloom.empty()) {
            return 0;
        }
        // Down: the scene into level 0 (thresholded), then each level into the next.
        fullscreen(
            cmd, m_bloomDown, m_bloom[0], {{m_hdr, m_clampSampler}},
            PassUniforms{{1.0f / static_cast<float>(m_targetWidth),
                          1.0f / static_cast<float>(m_targetHeight), post.bloomThreshold, 1.0f}});
        for (std::size_t i = 1; i < m_bloom.size(); ++i) {
            const auto [w, h] = m_bloomSizes[i - 1];
            fullscreen(cmd, m_bloomDown, m_bloom[i], {{m_bloom[i - 1], m_clampSampler}},
                       PassUniforms{{1.0f / static_cast<float>(w), 1.0f / static_cast<float>(h),
                                     0.0f, 0.0f}});
        }
        // Up: each smaller level blurred and added onto the next larger one.
        for (std::size_t i = m_bloom.size() - 1; i > 0; --i) {
            const auto [w, h] = m_bloomSizes[i];
            fullscreen(cmd, m_bloomUp, m_bloom[i - 1], {{m_bloom[i], m_clampSampler}},
                       PassUniforms{{1.0f / static_cast<float>(w), 1.0f / static_cast<float>(h),
                                     0.0f, 0.0f}},
                       true);
        }
        return m_bloom.size();
    }

    /// Bloom, exposure, tone mapping, and gamma: the HDR scene into `target`.
    void composite(SDL_GPUCommandBuffer* cmd, const PostProcess3D& post, std::size_t bloomLevels,
                   SDL_GPUTexture* target) {
        float curve = 0.0f;
        switch (post.tonemap) {
        case PostProcess3D::Tonemap::None:
            curve = 0.0f;
            break;
        case PostProcess3D::Tonemap::Neutral:
            curve = 1.0f;
            break;
        case PostProcess3D::Tonemap::Aces:
            curve = 2.0f;
            break;
        case PostProcess3D::Tonemap::Reinhard:
            curve = 3.0f;
            break;
        }
        SDL_GPUTexture* bloom = bloomLevels > 0 ? m_bloom[0] : m_hdr;
        fullscreen(cmd, m_post, target, {{m_hdr, m_clampSampler}, {bloom, m_clampSampler}},
                   PassUniforms{{post.exposure, bloomLevels > 0 ? post.bloom : 0.0f, curve,
                                 static_cast<float>(bloomLevels)}});
    }

    /// One full-screen pass into `target` (cleared unless `keep`).
    template <typename Uniforms>
    void fullscreen(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipeline,
                    SDL_GPUTexture* target,
                    std::initializer_list<SDL_GPUTextureSamplerBinding> samplers,
                    const Uniforms& uniforms, bool keep = false) {
        SDL_GPUColorTargetInfo color{};
        color.texture = target;
        color.load_op = keep ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_DONT_CARE;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(pass, pipeline);
        SDL_BindGPUFragmentSamplers(pass, 0, samplers.begin(),
                                    static_cast<std::uint32_t>(samplers.size()));
        SDL_PushGPUFragmentUniformData(cmd, 0, &uniforms, sizeof(uniforms));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }

    /// While timing, `cmd` changes: liquids and particles are passes of their own.
    void renderScene(SDL_GPUCommandBuffer*& cmd, const Frame3D& frame,
                     const std::vector<std::size_t>& offsets, const FrameUniforms& uniforms,
                     bool shadows, bool ao) {
        SDL_PushGPUVertexUniformData(cmd, 0, &uniforms, sizeof(uniforms));
        const Color& clear = frame.view.clearColor;
        const bool liquids =
            std::ranges::any_of(frame.batches, [](const Batch3D& b) { return b.liquid(); }) &&
            ensureSceneCopy(true);
        const bool soft = m_quality.softParticles && softParticles(frame) && ensureSceneCopy(false);
        const bool keepDepth = needsDepth(frame);
        // Particles need a pass of their own to read what is behind them, or to be timed.
        const bool splitParticles = soft || (m_timed && !frame.particles.empty());
        const bool multisampled = m_samples != SDL_GPU_SAMPLECOUNT_1;
        if (multisampled && (liquids || soft || keepDepth)) {
            // What ambient occlusion left out, or everything.
            drawPrepass(cmd, frame, offsets, !ao, [ao](const Batch3D& b) {
                return !b.blended() && !b.liquid() && !(ao && occludes(b));
            });
            cmd = passDone(cmd, "Scene depth");
            SDL_PushGPUVertexUniformData(cmd, 0, &uniforms, sizeof(uniforms));
        }

        SDL_GPUColorTargetInfo color{};
        color.texture = multisampled ? m_multisampled : m_hdr;
        // The clear color is what the screen shows, so it is gamma-encoded:
        // decode it to linear light (tone mapping leaves dark colors as they are).
        color.clear_color = {std::pow(clear.r, 2.2f), std::pow(clear.g, 2.2f),
                             std::pow(clear.b, 2.2f), clear.a};
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = m_depth;
        depth.clear_depth = 1.0f;
        depth.load_op = SDL_GPU_LOADOP_CLEAR;
        depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.cycle = true;
        // The passes that follow go on with what this one drew.
        const auto begin = [&](bool toLiquids, bool toParticles) {
            const bool last = !toLiquids && !toParticles;
            const bool readLater = keepDepth && !multisampled;
            depth.store_op = last && !readLater ? SDL_GPU_STOREOP_DONT_CARE : SDL_GPU_STOREOP_STORE;
            color.store_op = SDL_GPU_STOREOP_STORE;
            color.resolve_texture = nullptr;
            if (multisampled && !(toParticles && !toLiquids)) {
                color.store_op = last ? SDL_GPU_STOREOP_RESOLVE : SDL_GPU_STOREOP_RESOLVE_AND_STORE;
                color.resolve_texture = last ? m_hdr : m_sceneColor;
            }
            SDL_GPURenderPass* started = SDL_BeginGPURenderPass(cmd, &color, 1, &depth);
            color.load_op = SDL_GPU_LOADOP_LOAD;
            depth.load_op = SDL_GPU_LOADOP_LOAD;
            depth.cycle = false;
            return started;
        };
        SDL_GPURenderPass* pass = begin(liquids, splitParticles);

        const GpuEnvironment* environment = nullptr;
        if (const auto e = m_environments.find(frame.view.environment); e != m_environments.end()) {
            environment = &e->second;
        }
        if (environment != nullptr && frame.view.showSky) {
            SDL_BindGPUGraphicsPipeline(pass, m_scene->sky);
            const SDL_GPUTextureSamplerBinding sky{environment->texture, m_environmentSampler};
            SDL_BindGPUFragmentSamplers(pass, 0, &sky, 1);
            const SkyUniforms skyUniforms{inverse(frame.view.projection * frame.view.view),
                                          {frame.view.environmentIntensity, 0.0f, 0.0f, 0.0f}};
            SDL_PushGPUFragmentUniformData(cmd, 0, &skyUniforms, sizeof(skyUniforms));
            SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        }

        // ~2.5 KB: kept as a member rather than on the stack.
        LightingUniforms& lighting = m_lighting;
        lighting = lightingFor(frame, shadows);
        if (environment != nullptr) {
            for (std::size_t i = 0; i < 9; ++i) {
                const Vec3 c = environment->irradiance[i] * frame.view.environmentIntensity;
                lighting.irradiance[i] = {c.x, c.y, c.z, 0.0f};
            }
        }
        lighting.screen = {1.0f / static_cast<float>(m_targetWidth),
                           1.0f / static_cast<float>(m_targetHeight), 0.0f, 0.0f};
        lighting.environment = {
            environment != nullptr ? 1.0f : 0.0f, frame.view.environmentIntensity,
            environment != nullptr ? static_cast<float>(environment->levels - 1) : 0.0f,
            ao ? 1.0f : 0.0f};
        SDL_GPUGraphicsPipeline* bound = nullptr;
        bool copied = false;
        for (std::size_t i = 0; i < frame.batches.size(); ++i) {
            const Batch3D& batch = frame.batches[i];
            if (batch.liquid() && !liquids) {
                continue; // no memory for the copy
            }
            if (batch.liquid() && !copied) {
                // Everything opaque is there: copy it, and go on in a second pass.
                copied = true;
                SDL_EndGPURenderPass(pass);
                cmd = passDone(cmd, "Scene");
                copyScene(cmd, frame);
                SDL_PushGPUVertexUniformData(cmd, 0, &uniforms, sizeof(uniforms));
                pass = begin(false, splitParticles);
                bound = nullptr;
            }
            if (batch.liquid()) {
                if (bound != m_scene->liquid) {
                    SDL_BindGPUGraphicsPipeline(pass, m_scene->liquid);
                    bound = m_scene->liquid;
                }
                pushLiquid(cmd, frame, *batch.surface.liquid);
            } else {
                bindFor(cmd, pass, frame, batch, Pass::Color, bound);
            }
            const Surface3D& surface = batch.surface;
            SDL_GPUTexture* normal = textureOr(surface.normalTexture, nullptr);
            SDL_GPUTexture* metallicRoughness =
                textureOr(surface.metallicRoughnessTexture, nullptr);
            SDL_GPUTexture* occlusion = textureOr(surface.occlusionTexture, nullptr);
            SDL_GPUTexture* emissive = textureOr(surface.emissiveTexture, nullptr);
            const SDL_GPUTextureSamplerBinding samplers[11] = {
                colorTexture(surface),
                {m_shadowMap, m_shadowSampler},
                {normal != nullptr ? normal : m_flatNormal, m_linearSampler},
                {metallicRoughness != nullptr ? metallicRoughness : m_white, m_linearSampler},
                {occlusion != nullptr ? occlusion : m_white, m_linearSampler},
                {emissive != nullptr ? emissive : m_white, m_linearSampler},
                {environment != nullptr ? environment->texture : m_blackEnvironment,
                 m_environmentSampler},
                {m_shadowAtlas, m_shadowSampler},
                {ao ? m_aoBlurred : m_white, m_clampSampler},
                {m_sceneColor, m_clampSampler},
                {m_sceneDistance, m_clampSampler},
            };
            SDL_BindGPUFragmentSamplers(pass, 0, samplers, batch.liquid() ? 11 : 9);
            const PbrFactors& pbr = surface.pbr;
            lighting.screen.z = !batch.liquid() && !batch.blended() &&
                                        coversByAlpha(kindOf(frame, batch), m_samples)
                                    ? 1.0f
                                    : 0.0f;
            lighting.screen.w = surface.groundSides ? 1.0f : 0.0f;
            lighting.sunColor.w = metallicRoughness != nullptr ? 1.0f : 0.0f;
            lighting.ambient.w = occlusion != nullptr ? 1.0f : 0.0f;
            lighting.sky.w = emissive != nullptr ? 1.0f : 0.0f;
            lighting.material = {surface.unlit ? 1.0f : 0.0f, pbr.metallic, pbr.roughness,
                                 surface.specular};
            lighting.surface = {pbr.normalScale, pbr.occlusionStrength,
                                normal != nullptr ? 1.0f : 0.0f, surface.uvScale.x};
            lighting.emissive = {pbr.emissive.x, pbr.emissive.y, pbr.emissive.z, surface.uvScale.y};
            lighting.counts.z = pbr.alphaCutoff;
            lighting.counts.w =
                pbr.twoSided || pbr.alphaCutoff > 0.0f || batch.scatter >= 0 ? 1.0f : 0.0f;
            lighting.counts.y = clipPlanesOf(frame, batch.clipRegion, lighting.clipPlanes);
            SDL_PushGPUFragmentUniformData(cmd, 0, &lighting, sizeof(lighting));
            drawBatch(pass, frame, batch, offsets[i]);
        }
        const char* drawn = copied ? "Liquids" : "Scene";
        if (splitParticles) {
            SDL_EndGPURenderPass(pass);
            cmd = passDone(cmd, drawn);
            drawn = "Particle drawing";
            if (copied && multisampled && (soft || keepDepth)) {
                drawPrepass(cmd, frame, offsets, false,
                            [](const Batch3D& b) { return b.liquid(); });
            }
            if (soft) {
                copyDistance(cmd, frame);
            }
            pass = begin(false, false);
        }
        drawParticles(cmd, pass, frame, environment, soft);
        SDL_EndGPURenderPass(pass);
        cmd = passDone(cmd, drawn);
        if (keepDepth) {
            const Mat4& view = frame.view.view;
            m_lastDepth = {sampledDepth(), frame.view.projection * view, frame.view.eye,
                           -Vec3{view.at(2, 0), view.at(2, 1), view.at(2, 2)}};
        }
    }

    /// Room for how far everything is, and (`withColor`) for a copy of the picture.
    bool ensureSceneCopy(bool withColor) {
        if (withColor && m_sceneColor == nullptr) {
            m_sceneColor = createTexture(m_sceneFormat, m_targetWidth, m_targetHeight);
        }
        if (m_sceneDistance == nullptr) {
            m_sceneDistance = createTexture(kDistanceFormat, m_targetWidth, m_targetHeight);
        }
        return (!withColor || m_sceneColor != nullptr) && m_sceneDistance != nullptr;
    }

    /// The picture so far and how far everything in it is, for liquids to read.
    void copyScene(SDL_GPUCommandBuffer* cmd, const Frame3D& frame) {
        if (m_samples == SDL_GPU_SAMPLECOUNT_1) { // else the pass resolved into it
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureLocation from{};
            from.texture = m_hdr;
            SDL_GPUTextureLocation to{};
            to.texture = m_sceneColor;
            SDL_CopyGPUTextureToTexture(copy, &from, &to, m_targetWidth, m_targetHeight, 1, true);
            SDL_EndGPUCopyPass(copy);
        }
        copyDistance(cmd, frame);
    }

    void copyDistance(SDL_GPUCommandBuffer* cmd, const Frame3D& frame) {
        fullscreen(cmd, m_sceneDepth, m_sceneDistance, {{sampledDepth(), m_clampSampler}},
                   SceneDepthUniforms{inverse(frame.view.projection),
                                      {1.0f / static_cast<float>(m_targetWidth),
                                       1.0f / static_cast<float>(m_targetHeight), 0.0f, 0.0f}});
    }

    void pushLiquid(SDL_GPUCommandBuffer* cmd, const Frame3D& frame, const Liquid3D& look) const {
        const Mat4& view = frame.view.view;
        const LiquidUniforms u{
            frame.view.projection * view,
            frame.lightViewProjection,
            // The bottom row of a perspective matrix takes w from the depth.
            {-view.at(2, 0), -view.at(2, 1), -view.at(2, 2),
             frame.view.projection.at(3, 3) > 0.5f ? 1.0f : 0.0f},
            {look.clarity, look.refraction, look.ripples, look.time},
            {look.shoreFoam, look.foam, m_quality.detailedLiquids ? 1.0f : 0.0f, 0.0f}};
        SDL_PushGPUFragmentUniformData(cmd, 1, &u, sizeof(u));
    }

    /// Fills in the planes of a clip region, and returns how many it has.
    static float clipPlanesOf(const Frame3D& frame, std::uint32_t region,
                              Vec4 (&out)[Renderer3D::kMaxClipPlanes]) {
        std::size_t count = 0;
        if (region != 0 && region <= frame.clipRegions.size()) {
            for (const Plane& p : frame.clipRegions[region - 1].planes) {
                if (count == Renderer3D::kMaxClipPlanes) {
                    break;
                }
                out[count++] = {p.normal.x, p.normal.y, p.normal.z, p.d};
            }
        }
        return static_cast<float>(count);
    }

    [[nodiscard]] LightingUniforms lightingFor(const Frame3D& frame, bool shadows) const {
        LightingUniforms u{};
        const SunLight& sun = frame.sun;
        u.sunDirection = {sun.direction.x, sun.direction.y, sun.direction.z, shadows ? 1.0f : 0.0f};
        u.sunColor = {sun.color.r * sun.intensity, sun.color.g * sun.intensity,
                      sun.color.b * sun.intensity, 0.0f};
        const Color& a = frame.view.ambient;
        u.ambient = {a.r, a.g, a.b, 0.0f};
        const Color& sky = frame.view.clearColor; // seen on screen, so gamma-encoded
        u.sky = {std::pow(sky.r, 2.2f), std::pow(sky.g, 2.2f), std::pow(sky.b, 2.2f), 0.0f};
        const Color& f = frame.view.fogColor;
        u.fog = {f.r, f.g, f.b, frame.view.fogDensity};
        u.cameraPosition = {frame.view.eye.x, frame.view.eye.y, frame.view.eye.z, 1.0f};
        u.shadowParams = {1.0f / static_cast<float>(m_quality.sunShadowSize), 0.0008f,
                          1.0f / static_cast<float>(atlasSize()),
                          m_quality.smoothShadows ? 0.0f : 1.0f};
        const auto hemisphere = hemisphereIrradiance(a);
        for (std::size_t i = 0; i < 9; ++i) {
            u.irradiance[i] = {hemisphere[i].x, hemisphere[i].y, hemisphere[i].z, 0.0f};
        }
        const std::size_t count = std::min(frame.lights.size(), Renderer3D::kMaxLights);
        u.counts = {static_cast<float>(count), 0.0f, 0.0f, 0.0f};
        for (std::size_t i = 0; i < count; ++i) {
            const LocalLight3D& l = frame.lights[i];
            u.lightPosition[i] = {l.position.x, l.position.y, l.position.z, l.range};
            const bool shadowed = l.shadowView >= 0 && static_cast<std::size_t>(l.shadowView) <
                                                           frame.localShadows.size();
            u.lightColor[i] = {l.color.r * l.intensity, l.color.g * l.intensity,
                               l.color.b * l.intensity,
                               shadowed ? static_cast<float>(l.shadowView) : -1.0f};
            const float cosOuter = l.spot() ? std::cos(degreesToRadians(l.outerAngle)) : -2.0f;
            u.lightSpot[i] = {l.direction.x, l.direction.y, l.direction.z, cosOuter};
            u.lightCone[i] = {std::cos(degreesToRadians(l.innerAngle)), 0.0f, 0.0f, 0.0f};
        }
        const std::size_t views = std::min(frame.localShadows.size(), kMaxShadowViews);
        for (std::size_t v = 0; v < views; ++v) {
            // The shader finds a view's tile from its index, so they must match.
            u.shadowViews[static_cast<std::size_t>(frame.localShadows[v].tile)] =
                frame.localShadows[v].viewProjection;
        }
        return u;
    }

    Quality3D m_quality;
    int m_lines = 0; ///< most along the shorter side of the picture; 0 for all
    SDL_GPUTextureFormat m_sceneFormat = kHdrFormat;
    SDL_GPUDevice* m_device;
    bool m_ownsDevice;
    SDL_Renderer* m_present;
    std::uint32_t m_width;
    std::uint32_t m_height;

    SDL_GPUTextureFormat m_depthFormat = SDL_GPU_TEXTUREFORMAT_INVALID;
    std::array<DepthPipelines, kKinds> m_depthPipelines;
    /// By SDL_GPUSampleCount.
    std::array<ScenePipelines, 4> m_scenePipelines;
    /// Those of the frame being drawn.
    const ScenePipelines* m_scene = nullptr;
    /// Where making more samples per pixel failed, no more than this many are tried.
    SDL_GPUSampleCount m_mostSamples = SDL_GPU_SAMPLECOUNT_8;
    std::vector<SDL_GPUShader*> m_shaders; ///< every one below
    std::array<SDL_GPUShader*, kKinds> m_meshVertex{};
    SDL_GPUShader* m_meshFragment = nullptr;
    SDL_GPUShader* m_groundFragment = nullptr;
    SDL_GPUShader* m_liquidFragment = nullptr;
    SDL_GPUShader* m_fullscreenVertex = nullptr;
    SDL_GPUShader* m_skyFragment = nullptr;
    SDL_GPUShader* m_particleVertex = nullptr;
    SDL_GPUShader* m_particleFragment = nullptr;
    SDL_GPUGraphicsPipeline* m_ssao = nullptr;
    SDL_GPUGraphicsPipeline* m_aoBlur = nullptr;
    SDL_GPUGraphicsPipeline* m_bloomDown = nullptr;
    SDL_GPUGraphicsPipeline* m_bloomUp = nullptr;
    SDL_GPUGraphicsPipeline* m_post = nullptr;
    SDL_GPUGraphicsPipeline* m_fxaa = nullptr;
    SDL_GPUGraphicsPipeline* m_sceneDepth = nullptr;
    /// Made when the first effect asks for it.
    std::unique_ptr<GpuParticles> m_simulator;
    bool m_simulatorTried = false;
    /// What sampledDepth() holds from the last frame, for particles; no texture if nothing.
    ParticleDepth m_lastDepth;
    LightingUniforms m_lighting{};
    SDL_GPUSampler* m_linearSampler = nullptr;
    /// For textures that do not repeat.
    SDL_GPUSampler* m_pictureSampler = nullptr;
    SDL_GPUSampler* m_shadowSampler = nullptr;
    SDL_GPUSampler* m_clampSampler = nullptr;
    SDL_GPUSampler* m_environmentSampler = nullptr;
    SDL_GPUTexture* m_white = nullptr;
    SDL_GPUTexture* m_flatNormal = nullptr;
    SDL_GPUTexture* m_blackEnvironment = nullptr;
    SDL_GPUTexture* m_shadowMap = nullptr;
    SDL_GPUTexture* m_shadowAtlas = nullptr;

    SDL_GPUTexture* m_color = nullptr; ///< final image (tone mapped, 8-bit)
    SDL_GPUTexture* m_depth = nullptr; ///< with m_samples per pixel, as is m_multisampled
    SDL_GPUTexture* m_hdr = nullptr;   ///< the lit scene
    /// The scene pass draws into this, which then averages into m_hdr. Without
    /// multisampling it draws into m_hdr, and this is null.
    SDL_GPUTexture* m_multisampled = nullptr;
    SDL_GPUTexture* m_ldr = nullptr;        ///< tone mapped, before FXAA
    SDL_GPUTexture* m_sceneColor = nullptr; ///< m_hdr before liquids; made for the first one
    SDL_GPUTexture* m_sceneDistance = nullptr;
    SDL_GPUTexture* m_prepassDepth = nullptr; ///< camera depth, for SSAO and sampledDepth()
    SDL_GPUTexture* m_ao = nullptr;           ///< half size
    SDL_GPUTexture* m_aoBlurred = nullptr;
    std::vector<SDL_GPUTexture*> m_bloom;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> m_bloomSizes;
    SDL_Texture* m_presentTexture = nullptr;
    std::uint32_t m_targetWidth = 0;
    std::uint32_t m_targetHeight = 0;
    SDL_GPUSampleCount m_samples = SDL_GPU_SAMPLECOUNT_1;

    /// While a GpuTimer measures: recorded passes of this frame, not yet submitted.
    bool m_timed = false;
    std::vector<std::pair<SDL_GPUCommandBuffer*, const char*>> m_passes;

    Stream m_instances{SDL_GPU_BUFFERUSAGE_VERTEX};
    /// Every joint matrix of the frame's skinned draws, one palette after another.
    Stream m_joints{SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ};
    bool m_jointsReady = false;
    std::vector<std::size_t> m_firstJoint; ///< of each of the frame's palettes
    Stream m_particles{SDL_GPU_BUFFERUSAGE_VERTEX};

    std::unordered_map<std::uint32_t, GpuMesh> m_meshes;
    std::unordered_map<std::uint32_t, SDL_GPUTexture*> m_textures;
    std::unordered_map<std::uint32_t, GpuEnvironment> m_environments;
    struct InstanceSet {
        SDL_GPUBuffer* buffer = nullptr;
        std::uint32_t count = 0;
    };
    std::unordered_map<std::uint32_t, InstanceSet> m_instanceSets;
};

} // namespace

std::unique_ptr<Backend3D> createGpuBackend(SDL_GPUDevice* device, bool ownsDevice,
                                            SDL_Renderer* presentTo, int width, int height,
                                            const Quality3D& quality) {
    auto backend =
        std::make_unique<GpuBackend>(device, ownsDevice, presentTo, width, height, quality);
    if (!backend->init()) {
        log::warn("GPU 3D backend unavailable; falling back");
        return nullptr; // the destructor releases what init created (and the device, if owned)
    }
    return backend;
}

} // namespace splitter::detail
