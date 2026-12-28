#include "render/GpuParticles.hpp"

#include "render/GpuDevice.hpp"
#include "render/ShaderSource.hpp"
#include "render/TextureData.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/render/Particles.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <initializer_list>

namespace splitter::detail {

namespace {

#include "render/shaders/generated/particle_build_comp.inl"
#include "render/shaders/generated/particle_keys_comp.inl"
#include "render/shaders/generated/particle_sort_comp.inl"
#include "render/shaders/generated/particle_spawn_comp.inl"
#include "render/shaders/generated/particle_step_comp.inl"

static_assert(sizeof(ParticleInstance) == 64, "particle layout must match particle.vert");

/// Bytes of one particle in a state buffer (particles.glsl).
constexpr std::uint64_t kStateBytes = 48;
/// Threads per group of every shader but the sort's.
constexpr std::uint32_t kGroup = 64;
/// Pairs one group of particle_sort.comp sorts by itself.
constexpr std::uint32_t kSortBlock = 512;
/// Unused buffers are kept this many frames for the next explosion.
constexpr int kSpareFrames = 300;

// Bits of the `flags` uniforms, as in particles.glsl.
constexpr std::uint32_t kLocal = 1;
constexpr std::uint32_t kTwoD = 2;
constexpr std::uint32_t kFromSurface = 4;
constexpr std::uint32_t kRandomFrame = 8;
constexpr std::uint32_t kDie = 16;
constexpr std::uint32_t kStreak = 32;
constexpr std::uint32_t kSorted = 64;
constexpr std::uint32_t kByAge = 128;

struct UVec4 {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t z = 0;
    std::uint32_t w = 0;
};

// Uniforms of the compute shaders (std140), named after their files.
struct SpawnUniforms {
    Mat4 transform;
    Vec4 velocity;
    Vec4 box;
    Vec4 lifetimeSpeed;
    Vec4 sizeRotation;
    Vec4 spin;
    UVec4 batch;
    UVec4 modes;
};
struct StepUniforms {
    Mat4 viewProjection;
    Mat4 inverseViewProjection;
    Vec4 eye;
    Vec4 forward;
    Vec4 gravity;
    Vec4 surface;
    UVec4 modes;
    UVec4 speedCurve;
};
struct KeysUniforms {
    Mat4 transform;
    Vec4 eye;
    UVec4 modes;
};
struct SortUniforms {
    UVec4 params;
};
struct BuildUniforms {
    Mat4 transform;
    Vec4 tint;
    Vec4 params;
    UVec4 modes;
    UVec4 curves;
};

std::uint32_t flagsOf(const ParticleEffect& e, bool twoD) {
    return (e.localSpace ? kLocal : 0u) | (twoD ? kTwoD : 0u) |
           (e.fromSurface ? kFromSurface : 0u) | (e.randomFrame ? kRandomFrame : 0u) |
           (e.dieOnCollision ? kDie : 0u) |
           (e.align == ParticleEffect::Align::Velocity ? kStreak : 0u);
}

std::uint32_t size32(std::size_t n) {
    return static_cast<std::uint32_t>(n);
}

/// Where each curve starts in the key buffer: speed, size, then color (two per key).
struct CurveLayout {
    explicit CurveLayout(const ParticleEffect& e)
        : size(size32(e.speedScale.keys.size())), color(size + size32(e.sizeScale.keys.size())),
          total(color + 2 * size32(e.color.keys.size())) {}
    std::uint32_t speed = 0;
    std::uint32_t size;
    std::uint32_t color;
    std::uint32_t total;
};

/// Whether every particle has the same color, apart from how opaque it is. Then the picture is
/// the same whichever is drawn first (but for fog, whose share differs a little), and rain and
/// snow save the sorting, which costs more than moving them.
bool sameColor(const ParticleEffect& e) {
    const auto& keys = e.color.keys;
    return e.texture.empty() && e.lighting <= 0.0f && std::ranges::all_of(keys, [&](const auto& k) {
               const Color& first = keys.front().value;
               return k.value.r == first.r && k.value.g == first.g && k.value.b == first.b;
           });
}

std::uint32_t groupsFor(std::uint32_t threads, std::uint32_t perGroup = kGroup) {
    return (threads + perGroup - 1) / perGroup;
}

/// One dispatch in a pass of its own: SDL only orders work between passes.
template <typename Uniforms>
void dispatch(SDL_GPUCommandBuffer* cmd, SDL_GPUComputePipeline* pipeline,
              std::initializer_list<SDL_GPUBuffer*> reads,
              std::initializer_list<SDL_GPUBuffer*> writes, const Uniforms& uniforms,
              std::uint32_t groups, const SDL_GPUTextureSamplerBinding* sampler = nullptr) {
    SDL_GPUStorageBufferReadWriteBinding bindings[2] = {};
    std::uint32_t count = 0;
    for (SDL_GPUBuffer* buffer : writes) {
        bindings[count++].buffer = buffer;
    }
    SDL_GPUComputePass* pass = SDL_BeginGPUComputePass(cmd, nullptr, 0, bindings, count);
    SDL_BindGPUComputePipeline(pass, pipeline);
    if (sampler != nullptr) {
        SDL_BindGPUComputeSamplers(pass, 0, sampler, 1);
    }
    if (reads.size() > 0) {
        SDL_BindGPUComputeStorageBuffers(pass, 0, reads.begin(), size32(reads.size()));
    }
    SDL_PushGPUComputeUniformData(cmd, 0, &uniforms, sizeof(uniforms));
    SDL_DispatchGPUCompute(pass, groups, 1, 1);
    SDL_EndGPUComputePass(pass);
}

} // namespace

// --- Drawing -----------------------------------------------------------------------------

bool ParticlePipelines::create(SDL_GPUDevice* device, SDL_GPUShader* vertex,
                               SDL_GPUShader* fragment, SDL_GPUTextureFormat colorFormat,
                               SDL_GPUTextureFormat depth, SDL_GPUSampleCount samples) {
    if (vertex != nullptr && fragment != nullptr) {
        const SDL_GPUVertexBufferDescription buffer{0, sizeof(ParticleInstance),
                                                    SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0};
        const SDL_GPUVertexAttribute attributes[4] = {
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 16},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 32},
            {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 48},
        };
        SDL_GPUColorTargetDescription color{};
        color.format = colorFormat;
        color.blend_state.enable_blend = true;
        color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = vertex;
        info.fragment_shader = fragment;
        info.vertex_input_state = {&buffer, 1, attributes, 4};
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        info.multisample_state.sample_count = samples;
        info.target_info.color_target_descriptions = &color;
        info.target_info.num_color_targets = 1;
        if (depth != SDL_GPU_TEXTUREFORMAT_INVALID) {
            info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
            info.depth_stencil_state.enable_depth_test = true;
            info.depth_stencil_state.enable_depth_write = false;
            info.target_info.depth_stencil_format = depth;
            info.target_info.has_depth_stencil_target = true;
        }
        alpha = createPipeline(device, info);
        color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        additive = createPipeline(device, info);
    }
    if (alpha == nullptr || additive == nullptr) {
        log::error("SDL_CreateGPUGraphicsPipeline (particles) failed: {}", SDL_GetError());
        return false;
    }
    return true;
}

void ParticlePipelines::release(SDL_GPUDevice* device) {
    for (SDL_GPUGraphicsPipeline** pipeline : {&alpha, &additive}) {
        if (*pipeline != nullptr) {
            SDL_ReleaseGPUGraphicsPipeline(device, *pipeline);
            *pipeline = nullptr;
        }
    }
}

// --- Setup -------------------------------------------------------------------------------

std::unique_ptr<GpuParticles> GpuParticles::create(SDL_GPUDevice* device) {
    std::unique_ptr<GpuParticles> particles(new GpuParticles(device));
    if (!particles->createPipelines()) {
        log::warn("Particles cannot be simulated on this GPU; using the CPU");
        return nullptr;
    }
    return particles;
}

GpuParticles::~GpuParticles() {
    for (auto& [id, emitter] : m_emitters) {
        release(emitter.buffers);
        if (emitter.keys != nullptr) {
            SDL_ReleaseGPUBuffer(m_device, emitter.keys);
        }
    }
    for (Spare& spare : m_spares) {
        release(spare.buffers);
    }
    for (SDL_GPUComputePipeline* pipeline : {m_spawn, m_step, m_keys, m_sort, m_build}) {
        if (pipeline != nullptr) {
            SDL_ReleaseGPUComputePipeline(m_device, pipeline);
        }
    }
    if (m_zero != nullptr) {
        SDL_ReleaseGPUBuffer(m_device, m_zero);
    }
    if (m_noDepth != nullptr) {
        SDL_ReleaseGPUTexture(m_device, m_noDepth);
    }
    if (m_sampler != nullptr) {
        SDL_ReleaseGPUSampler(m_device, m_sampler);
    }
}

bool GpuParticles::createPipelines() {
    const auto make = [this](const ShaderSource& source, std::uint32_t samplers,
                             std::uint32_t reads, std::uint32_t writes,
                             std::uint32_t threads) -> SDL_GPUComputePipeline* {
        const auto code = shaderCode(m_device, source, "cs_5_1");
        if (!code) {
            return nullptr;
        }
        SDL_GPUComputePipelineCreateInfo info{};
        info.code = code->code;
        info.code_size = code->size;
        info.entrypoint = code->entrypoint;
        info.format = code->format;
        info.num_samplers = samplers;
        info.num_readonly_storage_buffers = reads;
        info.num_readwrite_storage_buffers = writes;
        info.num_uniform_buffers = 1;
        info.threadcount_x = threads;
        info.threadcount_y = 1;
        info.threadcount_z = 1;
        SDL_GPUComputePipeline* pipeline = SDL_CreateGPUComputePipeline(m_device, &info);
        if (pipeline == nullptr) {
            log::error("SDL_CreateGPUComputePipeline failed: {}", SDL_GetError());
        }
        return pipeline;
    };
    m_spawn = make(SPLITTER_SHADER(kParticleSpawnComp), 0, 0, 2, kGroup);
    m_step = make(SPLITTER_SHADER(kParticleStepComp), 1, 3, 2, kGroup);
    m_keys = make(SPLITTER_SHADER(kParticleKeysComp), 0, 2, 1, kGroup);
    m_sort = make(SPLITTER_SHADER(kParticleSortComp), 0, 0, 1, kSortBlock / 2);
    m_build = make(SPLITTER_SHADER(kParticleBuildComp), 0, 4, 2, kGroup);
    m_zero = makeBuffer(SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ, 16);
    // Bound when there is no depth to collide with: as far away as can be.
    m_noDepth = uploadGpuTexture(m_device, {TextureFormat::Rgba8, 1, 1, {{255, 255, 255, 255}}});
    const SDL_GPUSamplerCreateInfo sampler{};
    m_sampler = SDL_CreateGPUSampler(m_device, &sampler);
    return m_spawn != nullptr && m_step != nullptr && m_keys != nullptr && m_sort != nullptr &&
           m_build != nullptr && m_zero != nullptr && m_noDepth != nullptr && m_sampler != nullptr;
}

// --- Buffers -----------------------------------------------------------------------------

SDL_GPUBuffer* GpuParticles::makeBuffer(SDL_GPUBufferUsageFlags usage, std::uint64_t bytes) const {
    SDL_GPUBufferCreateInfo info{};
    info.usage = usage;
    info.size = static_cast<std::uint32_t>(bytes);
    SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(m_device, &info);
    if (buffer == nullptr) {
        log::error("SDL_CreateGPUBuffer (particles, {} bytes) failed: {}", bytes, SDL_GetError());
    }
    return buffer;
}

void GpuParticles::release(Buffers& b) const {
    for (SDL_GPUBuffer* buffer :
         {b.state[0], b.state[1], b.count[0], b.count[1], b.instances, b.drawCall, b.pairs}) {
        if (buffer != nullptr) {
            SDL_ReleaseGPUBuffer(m_device, buffer);
        }
    }
    b = {};
}

std::optional<GpuParticles::Buffers> GpuParticles::takeBuffers(std::uint32_t capacity) {
    for (auto it = m_spares.begin(); it != m_spares.end(); ++it) {
        if (it->buffers.capacity == capacity) {
            const Buffers found = it->buffers;
            m_spares.erase(it);
            return found;
        }
    }
    constexpr SDL_GPUBufferUsageFlags kReadWrite =
        SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
    Buffers b;
    b.capacity = capacity;
    for (int i = 0; i < 2; ++i) {
        b.state[i] = makeBuffer(kReadWrite, capacity * kStateBytes);
        b.count[i] = makeBuffer(kReadWrite, 16);
    }
    b.instances = makeBuffer(SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,
                             std::uint64_t{capacity} * sizeof(ParticleInstance));
    b.drawCall =
        makeBuffer(SDL_GPU_BUFFERUSAGE_INDIRECT | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,
                   sizeof(SDL_GPUIndirectDrawCommand));
    if (b.state[0] == nullptr || b.state[1] == nullptr || b.count[0] == nullptr ||
        b.count[1] == nullptr || b.instances == nullptr || b.drawCall == nullptr) {
        release(b);
        return std::nullopt;
    }
    return b;
}

void GpuParticles::collect() {
    for (auto it = m_emitters.begin(); it != m_emitters.end();) {
        if (it->second.storage.expired()) {
            if (it->second.keys != nullptr) {
                SDL_ReleaseGPUBuffer(m_device, it->second.keys);
            }
            m_spares.push_back({it->second.buffers, 0});
            it = m_emitters.erase(it);
        } else {
            ++it;
        }
    }
    std::erase_if(m_spares, [this](Spare& spare) {
        if (++spare.frames < kSpareFrames) {
            return false;
        }
        release(spare.buffers);
        return true;
    });
}

void GpuParticles::clearCount(SDL_GPUCommandBuffer* cmd, SDL_GPUBuffer* count) const {
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUBufferLocation from{m_zero, 0};
    const SDL_GPUBufferLocation to{count, 0};
    SDL_CopyGPUBufferToBuffer(copy, &from, &to, 16, false);
    SDL_EndGPUCopyPass(copy);
}

bool GpuParticles::uploadKeys(SDL_GPUCommandBuffer* cmd, Emitter& emitter,
                              std::shared_ptr<const ParticleEffect> effect) {
    const ParticleEffect& e = *effect;
    std::vector<Vec4> keys;
    keys.reserve(CurveLayout(e).total + 1);
    for (const auto* curve : {&e.speedScale, &e.sizeScale}) {
        for (const auto& k : curve->keys) {
            keys.push_back({k.t, k.value, 0.0f, 0.0f});
        }
    }
    for (const auto& k : e.color.keys) {
        keys.push_back({k.t, 0.0f, 0.0f, 0.0f});
        keys.push_back({k.value.r, k.value.g, k.value.b, k.value.a});
    }
    if (keys.empty()) {
        keys.emplace_back(); // a buffer cannot be empty
    }
    const auto bytes = size32(keys.size() * sizeof(Vec4));
    SDL_GPUBuffer* buffer = makeBuffer(SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ, bytes);
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size = bytes;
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
    std::memcpy(SDL_MapGPUTransferBuffer(m_device, transfer, false), keys.data(), bytes);
    SDL_UnmapGPUTransferBuffer(m_device, transfer);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation from{transfer, 0};
    const SDL_GPUBufferRegion to{buffer, 0, bytes};
    SDL_UploadToGPUBuffer(copy, &from, &to, false);
    SDL_EndGPUCopyPass(copy);
    SDL_ReleaseGPUTransferBuffer(m_device, transfer);
    if (emitter.keys != nullptr) {
        SDL_ReleaseGPUBuffer(m_device, emitter.keys);
    }
    emitter.keys = buffer;
    emitter.effect = std::move(effect);
    return true;
}

GpuParticles::Emitter* GpuParticles::emitterFor(SDL_GPUCommandBuffer* cmd,
                                                const ParticleSimulation& batch) {
    if (!m_zeroed) {
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = 16;
        SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
        if (transfer == nullptr) {
            return nullptr;
        }
        std::memset(SDL_MapGPUTransferBuffer(m_device, transfer, false), 0, 16);
        SDL_UnmapGPUTransferBuffer(m_device, transfer);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTransferBufferLocation from{transfer, 0};
        const SDL_GPUBufferRegion to{m_zero, 0, 16};
        SDL_UploadToGPUBuffer(copy, &from, &to, false);
        SDL_EndGPUCopyPass(copy);
        SDL_ReleaseGPUTransferBuffer(m_device, transfer);
        m_zeroed = true;
    }
    auto it = m_emitters.find(batch.storage->id());
    if (it == m_emitters.end()) {
        const auto buffers = takeBuffers(batch.storage->capacity());
        if (!buffers) {
            return nullptr;
        }
        Emitter emitter;
        emitter.storage = batch.storage;
        emitter.buffers = *buffers;
        clearCount(cmd, emitter.buffers.count[0]);
        it = m_emitters.emplace(batch.storage->id(), std::move(emitter)).first;
    }
    Emitter& emitter = it->second;
    if (emitter.effect != batch.effect && !uploadKeys(cmd, emitter, batch.effect)) {
        if (emitter.keys != nullptr) {
            SDL_ReleaseGPUBuffer(m_device, emitter.keys);
        }
        release(emitter.buffers);
        m_emitters.erase(it);
        return nullptr;
    }
    return &emitter;
}

// --- Simulation --------------------------------------------------------------------------

void GpuParticles::simulate(SDL_GPUCommandBuffer* cmd, const ParticleSimulation& batch,
                            ParticleOrder order, Vec3 eye, const ParticleDepth* depth) {
    Emitter* emitter = emitterFor(cmd, batch);
    if (emitter == nullptr) {
        return;
    }
    for (const ParticleStep& step : batch.steps) {
        if (step.index <= emitter->lastStep) {
            continue; // this frame was drawn before
        }
        emitter->lastStep = step.index;
        if (step.spawn > 0) {
            spawn(cmd, *emitter, batch, step);
        }
        if (step.dt > 0.0f) {
            advance(cmd, *emitter, batch, step, depth);
        }
    }
    bool sorted = order != ParticleOrder::Any && !sameColor(*batch.effect);
    if (sorted && emitter->buffers.pairs == nullptr) {
        emitter->buffers.pairs = makeBuffer(
            SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,
            std::uint64_t{std::bit_ceil(std::max(emitter->buffers.capacity, kSortBlock))} * 8);
        sorted = emitter->buffers.pairs != nullptr;
    }
    if (sorted) {
        sort(cmd, *emitter, batch, order, eye);
    }
    build(cmd, *emitter, batch, sorted);
}

void GpuParticles::spawn(SDL_GPUCommandBuffer* cmd, const Emitter& emitter,
                         const ParticleSimulation& batch, const ParticleStep& step) const {
    const ParticleEffect& e = *batch.effect;
    SpawnUniforms u;
    u.transform = step.transform;
    u.velocity = {step.velocity.x, step.velocity.y, step.velocity.z, e.randomDirection};
    u.box = {e.boxSize.x, e.boxSize.y, e.boxSize.z, e.radius};
    u.lifetimeSpeed = {e.lifetime.min, e.lifetime.max, e.speed.min, e.speed.max};
    u.sizeRotation = {e.size.min, e.size.max, degreesToRadians(e.rotation.min),
                      degreesToRadians(e.rotation.max)};
    u.spin = {degreesToRadians(e.spin.min), degreesToRadians(e.spin.max),
              std::cos(degreesToRadians(std::clamp(e.angle, 0.0f, 180.0f))), 0.0f};
    u.batch = {step.spawn, step.firstSerial, batch.storage->seed(), emitter.buffers.capacity};
    u.modes = {static_cast<std::uint32_t>(e.shape), flagsOf(e, batch.twoD), 0, 0};
    const auto at = static_cast<std::size_t>(emitter.current);
    dispatch(cmd, m_spawn, {}, {emitter.buffers.state[at], emitter.buffers.count[at]}, u,
             groupsFor(step.spawn));
}

void GpuParticles::advance(SDL_GPUCommandBuffer* cmd, Emitter& emitter,
                           const ParticleSimulation& batch, const ParticleStep& step,
                           const ParticleDepth* depth) const {
    const ParticleEffect& e = *batch.effect;
    StepUniforms u;
    u.gravity = {e.gravity.x, e.gravity.y, e.gravity.z, step.dt};
    u.surface = {e.planeHeight, e.bounce, std::clamp(e.friction, 0.0f, 1.0f),
                 std::max(0.0f, 1.0f - e.drag * step.dt)};
    u.modes = {flagsOf(e, batch.twoD), 0, emitter.buffers.capacity, 0};
    SDL_GPUTextureSamplerBinding sampler{m_noDepth, m_sampler};
    if (e.localSpace) {
        // Collisions are in world space, as on the CPU.
    } else if (e.collision == ParticleEffect::Collision::Plane) {
        u.modes.y = 1;
    } else if (e.collision == ParticleEffect::Collision::World && depth != nullptr) {
        u.modes.y = 2;
        u.viewProjection = depth->viewProjection;
        u.inverseViewProjection = inverse(depth->viewProjection);
        u.eye = {depth->eye.x, depth->eye.y, depth->eye.z, 1.0f};
        u.forward = {depth->forward.x, depth->forward.y, depth->forward.z, 0.0f};
        sampler.texture = depth->texture;
    }
    u.speedCurve = {CurveLayout(e).speed, size32(e.speedScale.keys.size()), 0, 0};
    const auto from = static_cast<std::size_t>(emitter.current);
    const std::size_t to = 1 - from;
    const Buffers& b = emitter.buffers;
    clearCount(cmd, b.count[to]);
    if (step.bound > 0) {
        dispatch(cmd, m_step, {b.state[from], b.count[from], emitter.keys},
                 {b.state[to], b.count[to]}, u, groupsFor(std::min(step.bound, b.capacity)),
                 &sampler);
    }
    emitter.current = static_cast<int>(to);
}

void GpuParticles::sort(SDL_GPUCommandBuffer* cmd, const Emitter& emitter,
                        const ParticleSimulation& batch, ParticleOrder order, Vec3 eye) const {
    const Buffers& b = emitter.buffers;
    const std::uint32_t n = std::bit_ceil(std::max(std::min(batch.bound, b.capacity), kSortBlock));
    const std::uint32_t flags =
        flagsOf(*batch.effect, batch.twoD) | (order == ParticleOrder::Age ? kByAge : 0u);
    const auto at = static_cast<std::size_t>(emitter.current);
    dispatch(cmd, m_keys, {b.state[at], b.count[at]}, {b.pairs},
             KeysUniforms{batch.transform,
                          {eye.x, eye.y, eye.z, 1.0f},
                          {flags, n, b.capacity, batch.nextSerial}},
             groupsFor(n));
    // Bitonic sort: sort blocks, then merge them into blocks twice as large, and so on.
    enum Kind : std::uint32_t { SortBlocks, Flip, Disperse, MergeBlocks };
    const auto pass = [&](Kind kind, std::uint32_t size) {
        dispatch(cmd, m_sort, {}, {b.pairs}, SortUniforms{{kind, size, n, 0}},
                 groupsFor(n / 2, kSortBlock / 2));
    };
    pass(SortBlocks, kSortBlock);
    for (std::uint32_t size = kSortBlock * 2; size <= n; size *= 2) {
        pass(Flip, size);
        for (std::uint32_t part = size / 2; part > kSortBlock; part /= 2) {
            pass(Disperse, part);
        }
        pass(MergeBlocks, kSortBlock);
    }
}

void GpuParticles::build(SDL_GPUCommandBuffer* cmd, const Emitter& emitter,
                         const ParticleSimulation& batch, bool sorted) const {
    const ParticleEffect& e = *batch.effect;
    const Buffers& b = emitter.buffers;
    const CurveLayout curves(e);
    BuildUniforms u;
    u.transform = batch.transform;
    u.tint = {e.tint.r, e.tint.g, e.tint.b, e.tint.a};
    u.params = {e.frameRate, e.stretch, 0.0f, 0.0f};
    // Never more than the bound: only that many places were sorted.
    u.modes = {flagsOf(e, batch.twoD) | (sorted ? kSorted : 0u),
               static_cast<std::uint32_t>(e.columns), static_cast<std::uint32_t>(e.rows),
               std::min(batch.bound, b.capacity)};
    u.curves = {curves.color, size32(e.color.keys.size()), curves.size,
                size32(e.sizeScale.keys.size())};
    const auto at = static_cast<std::size_t>(emitter.current);
    dispatch(cmd, m_build, {b.state[at], b.count[at], emitter.keys, sorted ? b.pairs : b.state[at]},
             {b.instances, b.drawCall}, u, std::max(groupsFor(u.modes.w), 1u));
}

void GpuParticles::draw(SDL_GPURenderPass* pass, const ParticleSimulation& batch) const {
    const auto it = m_emitters.find(batch.storage->id());
    if (it == m_emitters.end()) {
        return;
    }
    const SDL_GPUBufferBinding binding{it->second.buffers.instances, 0};
    SDL_BindGPUVertexBuffers(pass, 0, &binding, 1);
    SDL_DrawGPUPrimitivesIndirect(pass, it->second.buffers.drawCall, 0, 1);
}

std::vector<ParticleInstance> GpuParticles::read(const ParticleStorage& storage) const {
    const auto it = m_emitters.find(storage.id());
    if (it == m_emitters.end()) {
        return {};
    }
    const Buffers& b = it->second.buffers;
    const auto bytes = size32(b.capacity * sizeof(ParticleInstance));
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    info.size = bytes + size32(sizeof(SDL_GPUIndirectDrawCommand));
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
    if (transfer == nullptr) {
        return {};
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUBufferRegion instances{b.instances, 0, bytes};
    const SDL_GPUTransferBufferLocation toInstances{transfer, 0};
    SDL_DownloadFromGPUBuffer(copy, &instances, &toInstances);
    const SDL_GPUBufferRegion call{b.drawCall, 0, sizeof(SDL_GPUIndirectDrawCommand)};
    const SDL_GPUTransferBufferLocation toCall{transfer, bytes};
    SDL_DownloadFromGPUBuffer(copy, &call, &toCall);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    SDL_WaitForGPUFences(m_device, true, &fence, 1);
    SDL_ReleaseGPUFence(m_device, fence);
    const auto* mapped =
        static_cast<const std::uint8_t*>(SDL_MapGPUTransferBuffer(m_device, transfer, false));
    SDL_GPUIndirectDrawCommand drawn{};
    std::memcpy(&drawn, mapped + bytes, sizeof(drawn));
    std::vector<ParticleInstance> out(std::min(drawn.num_instances, b.capacity));
    std::memcpy(static_cast<void*>(out.data()), mapped, out.size() * sizeof(ParticleInstance));
    SDL_UnmapGPUTransferBuffer(m_device, transfer);
    SDL_ReleaseGPUTransferBuffer(m_device, transfer);
    return out;
}

} // namespace splitter::detail
