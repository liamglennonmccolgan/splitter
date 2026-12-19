// The SDL GPU backend for Renderer3D: Vulkan, Direct3D 12, or Metal.
//
// Each frame: upload every instance (model matrix + color) into one buffer,
// render the sun's shadow map, then render the scene into an off-screen color
// target. In a window, that target is wrapped as an SDL_Texture and drawn by
// the 2D renderer underneath sprites and UI.
#include "render/Backend3D.hpp"
#include "render/ShaderCompilerD3D.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/render/Animation.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace splitter::detail {

namespace {

#include "render/shaders/generated/mesh_frag.inl"
#include "render/shaders/generated/mesh_skinned_vert.inl"
#include "render/shaders/generated/mesh_vert.inl"
#include "render/shaders/generated/shadow_frag.inl"
#include "render/shaders/generated/shadow_skinned_vert.inl"
#include "render/shaders/generated/shadow_vert.inl"

static_assert(sizeof(Vertex3D) == 32, "vertex layout must match mesh.vert");
static_assert(sizeof(Instance3D) == 80, "instance layout must match mesh.vert");
static_assert(sizeof(SkinWeights) == 24, "skin layout must match mesh_skinned.vert");

/// Vertex uniforms (mesh_skinned.vert `Skin`), std140.
struct SkinUniforms {
    Mat4 joints[kMaxSkinJoints];
};

/// Vertex uniforms (mesh.vert and shadow.vert `Frame`), std140.
struct FrameUniforms {
    Mat4 viewProjection;
    Mat4 lightViewProjection;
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
    Vec4 pointPosition[Renderer3D::kMaxPointLights];
    Vec4 pointColor[Renderer3D::kMaxPointLights];
    Vec4 clipPlanes[Renderer3D::kMaxClipPlanes];
};

constexpr SDL_GPUTextureFormat kColorFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

struct ShaderSource {
    const unsigned char* spirv;
    std::size_t spirvSize;
    const unsigned char* msl;
    const unsigned char* hlsl;
    std::size_t hlslSize;
};

#define SPLITTER_SHADER(name)                                                                      \
    ShaderSource {                                                                                 \
        name##Spirv, sizeof(name##Spirv), name##Msl, name##Hlsl, sizeof(name##Hlsl) - 1            \
    }

struct GpuMesh {
    SDL_GPUBuffer* vertices = nullptr;
    /// Joint indices and weights, for skinned meshes only.
    SDL_GPUBuffer* skin = nullptr;
    SDL_GPUBuffer* indices = nullptr;
    std::uint32_t indexCount = 0;
};

class GpuBackend final : public Backend3D {
public:
    GpuBackend(SDL_GPUDevice* device, bool ownsDevice, SDL_Renderer* presentTo, int width,
               int height)
        : m_device(device), m_ownsDevice(ownsDevice), m_present(presentTo),
          m_width(static_cast<std::uint32_t>(std::max(width, 1))),
          m_height(static_cast<std::uint32_t>(std::max(height, 1))) {}

    ~GpuBackend() override {
        SDL_WaitForGPUIdle(m_device);
        for (auto& [id, mesh] : m_meshes) {
            SDL_ReleaseGPUBuffer(m_device, mesh.vertices);
            SDL_ReleaseGPUBuffer(m_device, mesh.indices);
            if (mesh.skin != nullptr) {
                SDL_ReleaseGPUBuffer(m_device, mesh.skin);
            }
        }
        for (auto& [id, texture] : m_textures) {
            SDL_ReleaseGPUTexture(m_device, texture);
        }
        destroyTargets();
        releaseIf(m_white);
        releaseIf(m_flatNormal);
        releaseIf(m_shadowMap);
        if (m_instanceBuffer != nullptr) {
            SDL_ReleaseGPUBuffer(m_device, m_instanceBuffer);
        }
        if (m_instanceTransfer != nullptr) {
            SDL_ReleaseGPUTransferBuffer(m_device, m_instanceTransfer);
        }
        for (SDL_GPUGraphicsPipeline* p : {m_opaque, m_transparent, m_shadow, m_skinnedOpaque,
                                           m_skinnedTransparent, m_skinnedShadow}) {
            if (p != nullptr) {
                SDL_ReleaseGPUGraphicsPipeline(m_device, p);
            }
        }
        for (SDL_GPUSampler* s : {m_linearSampler, m_shadowSampler}) {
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
        if (!createPipelines() || !createSamplers()) {
            return false;
        }
        const ImageData white{1, 1, {255, 255, 255, 255}};
        m_white = uploadTexture(white);
        const ImageData flat{1, 1, {128, 128, 255, 255}}; // a normal map that changes nothing
        m_flatNormal = uploadTexture(flat);
        m_shadowMap = createTexture(SDL_GPU_TEXTUREFORMAT_INVALID, detail::kShadowMapSize,
                                    detail::kShadowMapSize, true);
        if (m_white == nullptr || m_flatNormal == nullptr || m_shadowMap == nullptr) {
            return false;
        }
        // Clear the shadow map once, so it is valid to sample before the first shadow pass.
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
        clearShadowMap(cmd);
        SDL_SubmitGPUCommandBuffer(cmd);
        return true;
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
        const bool skinned = data->skin.size() == data->vertices.size();
        const auto skinSize =
            skinned ? static_cast<std::uint32_t>(data->skin.size() * sizeof(SkinWeights)) : 0u;
        GpuMesh mesh;
        if (skinned) {
            mesh.skin = makeBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, skinSize);
            if (mesh.skin == nullptr) {
                return false;
            }
        }
        mesh.vertices = makeBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, vbSize);
        mesh.indices = makeBuffer(SDL_GPU_BUFFERUSAGE_INDEX, ibSize);
        mesh.indexCount = static_cast<std::uint32_t>(data->indices.size());
        if (mesh.vertices == nullptr || mesh.indices == nullptr) {
            return false;
        }
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = vbSize + ibSize + skinSize;
        SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
        if (transfer == nullptr) {
            return false;
        }
        auto* mapped =
            static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(m_device, transfer, false));
        std::memcpy(mapped, data->vertices.data(), vbSize);
        std::memcpy(mapped + vbSize, data->indices.data(), ibSize);
        if (skinned) {
            std::memcpy(mapped + vbSize + ibSize, data->skin.data(), skinSize);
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
        SDL_EndGPUCopyPass(copy);
        SDL_SubmitGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(m_device, transfer);
        m_meshes[id] = mesh;
        return true;
    }

    void destroyMesh(std::uint32_t id) override {
        const auto it = m_meshes.find(id);
        if (it == m_meshes.end()) {
            return;
        }
        if (it->second.vertices != nullptr) {
            SDL_ReleaseGPUBuffer(m_device, it->second.vertices);
            SDL_ReleaseGPUBuffer(m_device, it->second.indices);
        }
        if (it->second.skin != nullptr) {
            SDL_ReleaseGPUBuffer(m_device, it->second.skin);
        }
        m_meshes.erase(it);
    }

    bool createTexture(std::uint32_t id, const ImageData& image) override {
        SDL_GPUTexture* texture = uploadTexture(image);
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

    void render(const Frame3D& frame) override {
        const Vec2 size = outputSize();
        if (!ensureTargets(static_cast<std::uint32_t>(size.x),
                           static_cast<std::uint32_t>(size.y))) {
            return;
        }
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
        if (cmd == nullptr) {
            log::error("SDL_AcquireGPUCommandBuffer failed: {}", SDL_GetError());
            return;
        }
        const std::vector<std::size_t> offsets = uploadInstances(cmd, frame);

        FrameUniforms uniforms{frame.view.projection * frame.view.view, frame.lightViewProjection};
        SDL_PushGPUVertexUniformData(cmd, 0, &uniforms, sizeof(uniforms));

        const bool shadows = frame.sun.shadows && frame.sun.intensity > 0.0f;
        if (shadows) {
            renderShadows(cmd, frame, offsets);
        }
        renderScene(cmd, frame, offsets, shadows);
        SDL_SubmitGPUCommandBuffer(cmd);

        if (m_present != nullptr && m_presentTexture != nullptr) {
            SDL_RenderTexture(m_present, m_presentTexture, nullptr, nullptr);
        }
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

    SDL_GPUShader* makeShader(const ShaderSource& src, SDL_GPUShaderStage stage,
                              std::uint32_t samplers, std::uint32_t uniforms) {
        SDL_GPUShaderCreateInfo info{};
        info.stage = stage;
        info.num_samplers = samplers;
        info.num_uniform_buffers = uniforms;
        const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(m_device);
        std::vector<std::uint8_t> dxbc;
        if ((formats & SDL_GPU_SHADERFORMAT_SPIRV) != 0) {
            info.format = SDL_GPU_SHADERFORMAT_SPIRV;
            info.code = src.spirv;
            info.code_size = src.spirvSize;
            info.entrypoint = "main";
        } else if ((formats & SDL_GPU_SHADERFORMAT_MSL) != 0) {
            info.format = SDL_GPU_SHADERFORMAT_MSL;
            info.code = src.msl;
            info.code_size = std::strlen(reinterpret_cast<const char*>(src.msl));
            info.entrypoint = "main0";
        } else if ((formats & SDL_GPU_SHADERFORMAT_DXBC) != 0) {
            const char* target = stage == SDL_GPU_SHADERSTAGE_VERTEX ? "vs_5_1" : "ps_5_1";
            auto compiled =
                compileHlslToDxbc({reinterpret_cast<const char*>(src.hlsl), src.hlslSize}, target);
            if (!compiled) {
                return nullptr;
            }
            dxbc = std::move(*compiled);
            info.format = SDL_GPU_SHADERFORMAT_DXBC;
            info.code = dxbc.data();
            info.code_size = dxbc.size();
            info.entrypoint = "main";
        } else {
            log::error("GPU driver '{}' accepts no shader format we ship",
                       SDL_GetGPUDeviceDriver(m_device));
            return nullptr;
        }
        SDL_GPUShader* shader = SDL_CreateGPUShader(m_device, &info);
        if (shader == nullptr) {
            log::error("SDL_CreateGPUShader failed: {}", SDL_GetError());
        }
        return shader;
    }

    /// The opaque, transparent, and shadow pipelines for one pair of vertex
    /// shaders (rigid or skinned).
    struct PipelineSet {
        SDL_GPUGraphicsPipeline* opaque = nullptr;
        SDL_GPUGraphicsPipeline* transparent = nullptr;
        SDL_GPUGraphicsPipeline* shadow = nullptr;
    };

    PipelineSet createPipelineSet(SDL_GPUShader* meshVert, SDL_GPUShader* meshFrag,
                                  SDL_GPUShader* shadowVert, SDL_GPUShader* shadowFrag,
                                  bool skinned) {
        // Slot 0: per-vertex mesh data. Slot 1: per-instance matrix and color.
        // Slot 2 (skinned only): per-vertex joints and weights.
        const SDL_GPUVertexBufferDescription buffers[3] = {
            {0, sizeof(Vertex3D), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
            {1, sizeof(Instance3D), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0},
            {2, sizeof(SkinWeights), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
        };
        const SDL_GPUVertexAttribute attributes[10] = {
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 12},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 24},
            {3, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0},
            {4, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 16},
            {5, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 32},
            {6, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 48},
            {7, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 64},
            {8, 2, SDL_GPU_VERTEXELEMENTFORMAT_USHORT4, 0},
            {9, 2, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 8},
        };
        // The shadow shaders read only the position, the matrix, and the joints.
        const SDL_GPUVertexAttribute shadowAttributes[7] = {
            attributes[0], attributes[3], attributes[4], attributes[5],
            attributes[6], attributes[8], attributes[9],
        };
        const std::uint32_t bufferCount = skinned ? 3 : 2;

        PipelineSet set;
        SDL_GPUColorTargetDescription color{};
        color.format = kColorFormat;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = meshVert;
        info.fragment_shader = meshFrag;
        info.vertex_input_state = {buffers, bufferCount, attributes, skinned ? 10u : 8u};
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
        info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = true;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        info.target_info.depth_stencil_format = m_depthFormat;
        info.target_info.has_depth_stencil_target = true;
        set.opaque = SDL_CreateGPUGraphicsPipeline(m_device, &info);

        // Transparent: blended, tested against depth but not writing it, both sides.
        color.blend_state.enable_blend = true;
        color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        info.depth_stencil_state.enable_depth_write = false;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        set.transparent = SDL_CreateGPUGraphicsPipeline(m_device, &info);

        SDL_GPUGraphicsPipelineCreateInfo shadow{};
        shadow.vertex_shader = shadowVert;
        shadow.fragment_shader = shadowFrag;
        shadow.vertex_input_state = {buffers, bufferCount, shadowAttributes, skinned ? 7u : 5u};
        shadow.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        // No culling: thin walls and planes must cast from both sides.
        shadow.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        shadow.rasterizer_state.enable_depth_bias = true;
        shadow.rasterizer_state.depth_bias_constant_factor = 1.0f;
        shadow.rasterizer_state.depth_bias_slope_factor = 1.5f;
        shadow.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        shadow.depth_stencil_state.enable_depth_test = true;
        shadow.depth_stencil_state.enable_depth_write = true;
        shadow.target_info.depth_stencil_format = m_depthFormat;
        shadow.target_info.has_depth_stencil_target = true;
        set.shadow = SDL_CreateGPUGraphicsPipeline(m_device, &shadow);
        return set;
    }

    bool createPipelines() {
        SDL_GPUShader* meshVert =
            makeShader(SPLITTER_SHADER(kMeshVert), SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
        SDL_GPUShader* skinnedVert =
            makeShader(SPLITTER_SHADER(kMeshSkinnedVert), SDL_GPU_SHADERSTAGE_VERTEX, 0, 2);
        SDL_GPUShader* meshFrag =
            makeShader(SPLITTER_SHADER(kMeshFrag), SDL_GPU_SHADERSTAGE_FRAGMENT, 6, 1);
        SDL_GPUShader* shadowVert =
            makeShader(SPLITTER_SHADER(kShadowVert), SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
        SDL_GPUShader* skinnedShadowVert =
            makeShader(SPLITTER_SHADER(kShadowSkinnedVert), SDL_GPU_SHADERSTAGE_VERTEX, 0, 2);
        SDL_GPUShader* shadowFrag =
            makeShader(SPLITTER_SHADER(kShadowFrag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0);
        bool ok = meshVert != nullptr && meshFrag != nullptr && shadowVert != nullptr &&
                  shadowFrag != nullptr;
        if (ok) {
            const PipelineSet rigid =
                createPipelineSet(meshVert, meshFrag, shadowVert, shadowFrag, false);
            m_opaque = rigid.opaque;
            m_transparent = rigid.transparent;
            m_shadow = rigid.shadow;
            ok = m_opaque != nullptr && m_transparent != nullptr && m_shadow != nullptr;
            if (!ok) {
                log::error("SDL_CreateGPUGraphicsPipeline failed: {}", SDL_GetError());
            }
        }
        // Skinned meshes are optional: without these pipelines they draw at rest.
        if (ok && skinnedVert != nullptr && skinnedShadowVert != nullptr) {
            const PipelineSet skinned =
                createPipelineSet(skinnedVert, meshFrag, skinnedShadowVert, shadowFrag, true);
            m_skinnedOpaque = skinned.opaque;
            m_skinnedTransparent = skinned.transparent;
            m_skinnedShadow = skinned.shadow;
            if (m_skinnedOpaque == nullptr || m_skinnedTransparent == nullptr ||
                m_skinnedShadow == nullptr) {
                log::warn("Skinned mesh pipelines unavailable ({}); skinned models draw at rest",
                          SDL_GetError());
            }
        }
        for (SDL_GPUShader* sh :
             {meshVert, skinnedVert, meshFrag, shadowVert, skinnedShadowVert, shadowFrag}) {
            if (sh != nullptr) {
                SDL_ReleaseGPUShader(m_device, sh);
            }
        }
        return ok;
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
        if (m_linearSampler == nullptr || m_shadowSampler == nullptr) {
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

    /// A render target: color (sampled by the 2D renderer) or depth.
    SDL_GPUTexture* createTexture(SDL_GPUTextureFormat color, std::uint32_t w, std::uint32_t h,
                                  bool depthSampled) {
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.width = w;
        info.height = h;
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        if (color != SDL_GPU_TEXTUREFORMAT_INVALID) {
            info.format = color;
            info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        } else {
            info.format = m_depthFormat;
            info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET |
                         (depthSampled ? SDL_GPU_TEXTUREUSAGE_SAMPLER : 0u);
        }
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(m_device, &info);
        if (texture == nullptr) {
            log::error("SDL_CreateGPUTexture failed: {}", SDL_GetError());
        }
        return texture;
    }

    /// Uploads RGBA8 pixels with a full mip chain.
    SDL_GPUTexture* uploadTexture(const ImageData& image) {
        if (image.width <= 0 || image.height <= 0 ||
            image.rgba.size() < static_cast<std::size_t>(image.width * image.height * 4)) {
            return nullptr;
        }
        const auto w = static_cast<std::uint32_t>(image.width);
        const auto h = static_cast<std::uint32_t>(image.height);
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = kColorFormat;
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        info.width = w;
        info.height = h;
        info.layer_count_or_depth = 1;
        info.num_levels = static_cast<std::uint32_t>(std::bit_width(std::max(w, h)));
        SDL_GPUTexture* texture = SDL_CreateGPUTexture(m_device, &info);
        if (texture == nullptr) {
            log::error("SDL_CreateGPUTexture failed: {}", SDL_GetError());
            return nullptr;
        }
        SDL_GPUTransferBufferCreateInfo tinfo{};
        tinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        tinfo.size = w * h * 4;
        SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(m_device, &tinfo);
        if (transfer == nullptr) {
            SDL_ReleaseGPUTexture(m_device, texture);
            return nullptr;
        }
        void* mapped = SDL_MapGPUTransferBuffer(m_device, transfer, false);
        std::memcpy(mapped, image.rgba.data(), tinfo.size);
        SDL_UnmapGPUTransferBuffer(m_device, transfer);

        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = transfer;
        SDL_GPUTextureRegion dst{};
        dst.texture = texture;
        dst.w = w;
        dst.h = h;
        dst.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
        SDL_EndGPUCopyPass(copy);
        if (info.num_levels > 1) {
            SDL_GenerateMipmapsForGPUTexture(cmd, texture);
        }
        SDL_SubmitGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(m_device, transfer);
        return texture;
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
        releaseIf(m_color);
        releaseIf(m_depth);
    }

    /// (Re)creates the color and depth targets when the output size changes.
    bool ensureTargets(std::uint32_t w, std::uint32_t h) {
        w = std::max(w, 1u);
        h = std::max(h, 1u);
        if (m_color != nullptr && w == m_targetWidth && h == m_targetHeight) {
            return true;
        }
        destroyTargets();
        m_color = createTexture(kColorFormat, w, h, false);
        m_depth = createTexture(SDL_GPU_TEXTUREFORMAT_INVALID, w, h, false);
        if (m_color == nullptr || m_depth == nullptr) {
            destroyTargets();
            return false;
        }
        m_targetWidth = w;
        m_targetHeight = h;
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
            SDL_SetTextureScaleMode(m_presentTexture, SDL_SCALEMODE_NEAREST);
        }
        return true;
    }

    // --- Per frame ---------------------------------------------------------------------

    /// Copies every instance of every batch (main pass, then shadow pass) into
    /// one GPU buffer. Returns each batch's first instance, in that order.
    std::vector<std::size_t> uploadInstances(SDL_GPUCommandBuffer* cmd, const Frame3D& frame) {
        std::vector<std::size_t> offsets;
        std::size_t total = 0;
        for (const auto* list : {&frame.batches, &frame.shadowBatches}) {
            for (const Batch3D& b : *list) {
                offsets.push_back(total);
                total += b.instances.size();
            }
        }
        if (total == 0) {
            return offsets;
        }
        const auto bytes = static_cast<std::uint32_t>(total * sizeof(Instance3D));
        if (bytes > m_instanceCapacity) {
            // Grow by doubling so a growing army does not reallocate every frame.
            std::uint32_t capacity = std::max(m_instanceCapacity, 64u * 1024u);
            while (capacity < bytes) {
                capacity *= 2;
            }
            if (m_instanceBuffer != nullptr) {
                SDL_ReleaseGPUBuffer(m_device, m_instanceBuffer);
                SDL_ReleaseGPUTransferBuffer(m_device, m_instanceTransfer);
            }
            m_instanceBuffer = makeBuffer(SDL_GPU_BUFFERUSAGE_VERTEX, capacity);
            SDL_GPUTransferBufferCreateInfo info{};
            info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            info.size = capacity;
            m_instanceTransfer = SDL_CreateGPUTransferBuffer(m_device, &info);
            m_instanceCapacity = capacity;
        }
        // Cycling lets the GPU keep reading last frame's data while we write this frame's.
        auto* mapped =
            static_cast<Instance3D*>(SDL_MapGPUTransferBuffer(m_device, m_instanceTransfer, true));
        std::size_t at = 0;
        for (const auto* list : {&frame.batches, &frame.shadowBatches}) {
            for (const Batch3D& b : *list) {
                std::memcpy(mapped + at, b.instances.data(),
                            b.instances.size() * sizeof(Instance3D));
                at += b.instances.size();
            }
        }
        SDL_UnmapGPUTransferBuffer(m_device, m_instanceTransfer);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation src{m_instanceTransfer, 0};
        SDL_GPUBufferRegion dst{m_instanceBuffer, 0, bytes};
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
        SDL_EndGPUCopyPass(copy);
        return offsets;
    }

    /// Whether a batch draws with the skinned pipelines.
    [[nodiscard]] bool skinned(const Batch3D& batch) const {
        if (batch.palette < 0 || m_skinnedOpaque == nullptr || m_skinnedTransparent == nullptr ||
            m_skinnedShadow == nullptr) {
            return false;
        }
        const auto it = m_meshes.find(batch.mesh);
        return it != m_meshes.end() && it->second.skin != nullptr;
    }

    /// Binds the right pipeline (if it changed) and, for skinned batches, their joints.
    void bindFor(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, const Frame3D& frame,
                 const Batch3D& batch, SDL_GPUGraphicsPipeline* rigid,
                 SDL_GPUGraphicsPipeline* skinnedPipeline, SDL_GPUGraphicsPipeline*& bound) {
        const bool isSkinned = skinned(batch);
        SDL_GPUGraphicsPipeline* pipeline = isSkinned ? skinnedPipeline : rigid;
        if (pipeline != bound) {
            SDL_BindGPUGraphicsPipeline(pass, pipeline);
            bound = pipeline;
        }
        if (isSkinned) {
            const auto& palette = frame.palettes[static_cast<std::size_t>(batch.palette)];
            const std::size_t count = std::min(palette.size(), kMaxSkinJoints);
            std::copy(palette.begin(), palette.begin() + static_cast<std::ptrdiff_t>(count),
                      m_skinUniforms.joints);
            SDL_PushGPUVertexUniformData(cmd, 1, &m_skinUniforms, sizeof(m_skinUniforms));
        }
    }

    void drawBatch(SDL_GPURenderPass* pass, const Batch3D& batch, std::size_t firstInstance) {
        const auto it = m_meshes.find(batch.mesh);
        if (it == m_meshes.end() || it->second.vertices == nullptr || batch.instances.empty()) {
            return;
        }
        const GpuMesh& mesh = it->second;
        const SDL_GPUBufferBinding vertexBuffers[3] = {
            {mesh.vertices, 0},
            {m_instanceBuffer, static_cast<std::uint32_t>(firstInstance * sizeof(Instance3D))},
            {mesh.skin, 0},
        };
        SDL_BindGPUVertexBuffers(pass, 0, vertexBuffers, skinned(batch) ? 3 : 2);
        const SDL_GPUBufferBinding indices{mesh.indices, 0};
        SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        SDL_DrawGPUIndexedPrimitives(pass, mesh.indexCount,
                                     static_cast<std::uint32_t>(batch.instances.size()), 0, 0, 0);
    }

    void clearShadowMap(SDL_GPUCommandBuffer* cmd) {
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = m_shadowMap;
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
            bindFor(cmd, pass, frame, frame.shadowBatches[i], m_shadow, m_skinnedShadow, bound);
            drawBatch(pass, frame.shadowBatches[i], offsets[first + i]);
        }
        SDL_EndGPURenderPass(pass);
    }

    void renderScene(SDL_GPUCommandBuffer* cmd, const Frame3D& frame,
                     const std::vector<std::size_t>& offsets, bool shadows) {
        const Color& clear = frame.view.clearColor;
        SDL_GPUColorTargetInfo color{};
        color.texture = m_color;
        // The output is gamma-encoded in the shader, so encode the clear color too.
        color.clear_color = {std::pow(clear.r, 1.0f / 2.2f), std::pow(clear.g, 1.0f / 2.2f),
                             std::pow(clear.b, 1.0f / 2.2f), clear.a};
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = m_depth;
        depth.clear_depth = 1.0f;
        depth.load_op = SDL_GPU_LOADOP_CLEAR;
        depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.cycle = true;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, &depth);

        LightingUniforms lighting = lightingFor(frame, shadows);
        SDL_GPUGraphicsPipeline* bound = nullptr;
        for (std::size_t i = 0; i < frame.batches.size(); ++i) {
            const Batch3D& batch = frame.batches[i];
            bindFor(cmd, pass, frame, batch, batch.transparent ? m_transparent : m_opaque,
                    batch.transparent ? m_skinnedTransparent : m_skinnedOpaque, bound);
            const Surface3D& surface = batch.surface;
            auto textureOr = [&](std::uint32_t id, SDL_GPUTexture* fallback) {
                if (id != 0) {
                    if (const auto t = m_textures.find(id); t != m_textures.end()) {
                        return t->second;
                    }
                }
                return fallback;
            };
            SDL_GPUTexture* normal = textureOr(surface.normalTexture, nullptr);
            const SDL_GPUTextureSamplerBinding samplers[6] = {
                {textureOr(surface.texture, m_white), m_linearSampler},
                {m_shadowMap, m_shadowSampler},
                {normal != nullptr ? normal : m_flatNormal, m_linearSampler},
                {textureOr(surface.metallicRoughnessTexture, m_white), m_linearSampler},
                {textureOr(surface.occlusionTexture, m_white), m_linearSampler},
                {textureOr(surface.emissiveTexture, m_white), m_linearSampler},
            };
            SDL_BindGPUFragmentSamplers(pass, 0, samplers, 6);
            const PbrFactors& pbr = surface.pbr;
            lighting.material = {surface.unlit ? 1.0f : 0.0f, pbr.metallic, pbr.roughness,
                                 surface.specular};
            lighting.surface = {pbr.normalScale, pbr.occlusionStrength,
                                normal != nullptr ? 1.0f : 0.0f, surface.uvScale.x};
            lighting.emissive = {pbr.emissive.x, pbr.emissive.y, pbr.emissive.z, surface.uvScale.y};
            setClipPlanes(lighting, frame, batch.clipRegion);
            SDL_PushGPUFragmentUniformData(cmd, 0, &lighting, sizeof(lighting));
            drawBatch(pass, batch, offsets[i]);
        }
        SDL_EndGPURenderPass(pass);
    }

    static void setClipPlanes(LightingUniforms& u, const Frame3D& frame, std::uint32_t region) {
        std::size_t count = 0;
        if (region != 0 && region <= frame.clipRegions.size()) {
            for (const Plane& p : frame.clipRegions[region - 1].planes) {
                if (count == Renderer3D::kMaxClipPlanes) {
                    break;
                }
                u.clipPlanes[count++] = {p.normal.x, p.normal.y, p.normal.z, p.d};
            }
        }
        u.counts.y = static_cast<float>(count);
    }

    static LightingUniforms lightingFor(const Frame3D& frame, bool shadows) {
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
        u.shadowParams = {1.0f / static_cast<float>(detail::kShadowMapSize), 0.0008f, 0.0f, 0.0f};
        const std::size_t count = std::min(frame.pointLights.size(), Renderer3D::kMaxPointLights);
        u.counts = {static_cast<float>(count), 0.0f, 0.0f, 0.0f};
        for (std::size_t i = 0; i < count; ++i) {
            const PointLight3D& l = frame.pointLights[i];
            u.pointPosition[i] = {l.position.x, l.position.y, l.position.z, l.range};
            u.pointColor[i] = {l.color.r * l.intensity, l.color.g * l.intensity,
                               l.color.b * l.intensity, 0.0f};
        }
        return u;
    }

    SDL_GPUDevice* m_device;
    bool m_ownsDevice;
    SDL_Renderer* m_present;
    std::uint32_t m_width;
    std::uint32_t m_height;

    SDL_GPUTextureFormat m_depthFormat = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* m_opaque = nullptr;
    SDL_GPUGraphicsPipeline* m_transparent = nullptr;
    SDL_GPUGraphicsPipeline* m_shadow = nullptr;
    SDL_GPUGraphicsPipeline* m_skinnedOpaque = nullptr;
    SDL_GPUGraphicsPipeline* m_skinnedTransparent = nullptr;
    SDL_GPUGraphicsPipeline* m_skinnedShadow = nullptr;
    /// Scratch for pushing a skinned draw's joints (8 KB, so not on the stack).
    SkinUniforms m_skinUniforms{};
    SDL_GPUSampler* m_linearSampler = nullptr;
    SDL_GPUSampler* m_shadowSampler = nullptr;
    SDL_GPUTexture* m_white = nullptr;
    SDL_GPUTexture* m_flatNormal = nullptr;
    SDL_GPUTexture* m_shadowMap = nullptr;

    SDL_GPUTexture* m_color = nullptr;
    SDL_GPUTexture* m_depth = nullptr;
    SDL_Texture* m_presentTexture = nullptr;
    std::uint32_t m_targetWidth = 0;
    std::uint32_t m_targetHeight = 0;

    SDL_GPUBuffer* m_instanceBuffer = nullptr;
    SDL_GPUTransferBuffer* m_instanceTransfer = nullptr;
    std::uint32_t m_instanceCapacity = 0;

    std::unordered_map<std::uint32_t, GpuMesh> m_meshes;
    std::unordered_map<std::uint32_t, SDL_GPUTexture*> m_textures;
};

} // namespace

std::unique_ptr<Backend3D> createGpuBackend(SDL_GPUDevice* device, bool ownsDevice,
                                            SDL_Renderer* presentTo, int width, int height) {
    auto backend = std::make_unique<GpuBackend>(device, ownsDevice, presentTo, width, height);
    if (!backend->init()) {
        log::warn("GPU 3D backend unavailable; falling back");
        return nullptr; // the destructor releases what init created (and the device, if owned)
    }
    return backend;
}

} // namespace splitter::detail
