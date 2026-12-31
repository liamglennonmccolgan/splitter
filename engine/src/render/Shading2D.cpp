#include "render/Shading2D.hpp"

#include "render/GlShading2D.hpp"
#include "render/ShaderSource.hpp"
#ifndef __EMSCRIPTEN__
#include "render/ShaderCompiler.hpp"
#endif
#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>

namespace splitter::detail {

namespace {

#include "render/shaders/generated/sprite_vert.inl"

/// See cmake/sdl/custom_vertex_shader.cmake.
constexpr const char* kVertexShaderProperty = "splitter.custom_vertex_shader";

SDL_GPUSampler* makeSampler(SDL_GPUDevice* device, SDL_GPUFilter filter) {
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = filter;
    info.mag_filter = filter;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    return SDL_CreateGPUSampler(device, &info);
}

SDL_GPUShader* makeFragment([[maybe_unused]] SDL_GPUDevice* device,
                            [[maybe_unused]] const ShaderProgram2D& program) {
#ifdef __EMSCRIPTEN__
    return nullptr;
#else
    const std::string& name = program.text.name;
    const auto spirv = compileFragment(vulkanFragment(program.text), name);
    if (!spirv) {
        return nullptr;
    }
    ShaderSource source{reinterpret_cast<const unsigned char*>(spirv->data()),
                        spirv->size() * sizeof(std::uint32_t), nullptr, nullptr, 0};
#if defined(_WIN32) || defined(__APPLE__)
    std::optional<std::string> translated;
    const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
    if ((formats & SDL_GPU_SHADERFORMAT_SPIRV) == 0) {
        const bool metal = (formats & SDL_GPU_SHADERFORMAT_MSL) != 0;
        translated = metal ? translateToMetal(*spirv, name) : translateToHlsl(*spirv, name);
        if (!translated) {
            return nullptr;
        }
        const auto* text = reinterpret_cast<const unsigned char*>(translated->c_str());
        (metal ? source.msl : source.hlsl) = text;
        source.hlslSize = metal ? 0 : translated->size();
    }
#endif
    const auto textures = static_cast<std::uint32_t>(program.text.textures.size());
    return makeShader(device, source, SDL_GPU_SHADERSTAGE_FRAGMENT, 1 + textures, 1);
#endif
}

bool sameBindings(const std::vector<SDL_GPUTextureSamplerBinding>& a,
                  const std::vector<SDL_GPUTextureSamplerBinding>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const auto& x, const auto& y) {
        return x.texture == y.texture && x.sampler == y.sampler;
    });
}

} // namespace

Rect regionFor(const Shading2D::Draw& draw) {
    const Vec2 size = draw.imageSize;
    if (!draw.use->shader.program()->text.usesRegion || size.x <= 0.0f || size.y <= 0.0f) {
        return {0.0f, 0.0f, 1.0f, 1.0f};
    }
    return {draw.source.x / size.x, draw.source.y / size.y, draw.source.w / size.x,
            draw.source.h / size.y};
}

Shading2D::Shading2D(SDL_Renderer* renderer, SDL_GPUDevice* device)
    : m_renderer(renderer), m_device(device) {}

std::unique_ptr<Shading2D> Shading2D::create(SDL_Renderer* renderer, SDL_GPUDevice* device) {
    std::unique_ptr<Shading2D> shading(new Shading2D(renderer, device));
    if (device != nullptr) {
        shading->m_nearest = makeSampler(device, SDL_GPU_FILTER_NEAREST);
        shading->m_linear = makeSampler(device, SDL_GPU_FILTER_LINEAR);
        if (shading->m_nearest == nullptr || shading->m_linear == nullptr ||
            !shading->createOwnVertexShader()) {
            log::error("Cannot prepare 2D shaders: {}", SDL_GetError());
            return nullptr;
        }
        return shading;
    }
    shading->m_gl = GlShading2D::create(renderer);
    return shading->m_gl ? std::move(shading) : nullptr;
}

Shading2D::~Shading2D() {
    for (State& state : m_states) {
        SDL_DestroyGPURenderState(state.state);
    }
    if (m_white != nullptr) {
        SDL_DestroyTexture(m_white);
    }
    for (SDL_GPUSampler* sampler : {m_nearest, m_linear}) {
        if (sampler != nullptr) {
            SDL_ReleaseGPUSampler(m_device, sampler);
        }
    }
}

void Shading2D::releaseShaders(SDL_GPUDevice* device, std::vector<SDL_GPUShader*>& shaders) {
    for (SDL_GPUShader* shader : shaders) {
        SDL_ReleaseGPUShader(device, shader);
    }
    shaders.clear();
}

bool Shading2D::createOwnVertexShader() {
    if ((SDL_GetGPUShaderFormats(m_device) & SDL_GPU_SHADERFORMAT_DXBC) == 0) {
        return true; // SDL's own goes with ours
    }
    SDL_GPUShader* vertex =
        makeShader(m_device, SPLITTER_SHADER(kSpriteVert), SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    if (vertex == nullptr) {
        return false;
    }
    m_shaders.push_back(vertex);
    return SDL_SetPointerProperty(SDL_GetGPUDeviceProperties(m_device), kVertexShaderProperty,
                                  vertex);
}

bool Shading2D::compile(ShaderProgram2D& program) {
    if (m_gl) {
        program.gl = m_gl->compile(program.text);
    } else {
        program.gpu = makeFragment(m_device, program);
        if (program.gpu != nullptr) {
            m_shaders.push_back(program.gpu);
        }
    }
    return program.draws();
}

SDL_Texture* Shading2D::whitePixel() {
    if (m_white == nullptr) {
        m_white =
            SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, 1, 1);
        constexpr std::uint32_t kWhite = 0xFFFFFFFFu;
        SDL_UpdateTexture(m_white, nullptr, &kWhite, 4);
        SDL_SetTextureScaleMode(m_white, SDL_SCALEMODE_NEAREST);
    }
    return m_white;
}

SDL_GPURenderState* Shading2D::stateFor(const Draw& draw) {
    const ShaderProgram2D& program = *draw.use->shader.program();
    std::vector<SDL_GPUTextureSamplerBinding> textures;
    for (std::size_t i = 0; i < program.text.textures.size(); ++i) {
        const Texture* given = i < draw.use->textures.size() ? draw.use->textures[i] : nullptr;
        SDL_Texture* image =
            given != nullptr && given->gpu() != nullptr ? given->gpu() : whitePixel();
        SDL_ScaleMode mode = SDL_SCALEMODE_NEAREST;
        SDL_GetTextureScaleMode(image, &mode);
        auto* texels = static_cast<SDL_GPUTexture*>(SDL_GetPointerProperty(
            SDL_GetTextureProperties(image), SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr));
        textures.push_back({texels, mode == SDL_SCALEMODE_LINEAR ? m_linear : m_nearest});
    }
    if (m_usedStates == m_states.size()) {
        m_states.emplace_back();
    }
    // Frames are much alike, so the state in this place is mostly the one made for this draw.
    State& slot = m_states[m_usedStates];
    if (slot.state == nullptr || slot.shader != program.gpu ||
        !sameBindings(slot.textures, textures)) {
        SDL_DestroyGPURenderState(slot.state);
        SDL_GPURenderStateCreateInfo info{};
        info.fragment_shader = program.gpu;
        info.num_sampler_bindings = static_cast<Sint32>(textures.size());
        info.sampler_bindings = textures.data();
        slot.state = SDL_CreateGPURenderState(m_renderer, &info);
        slot.shader = program.gpu;
        slot.textures = std::move(textures);
    }
    if (slot.state != nullptr) {
        ++m_usedStates;
    }
    return slot.state;
}

bool Shading2D::bind(const Draw& draw, const ShadingView2D& view) {
    if (m_gl) {
        return false;
    }
    const Rect region = regionFor(draw);
    if (m_bound.use == draw.use && m_bound.imageSize == draw.imageSize &&
        m_bound.region == region) {
        return true;
    }
    SDL_GPURenderState* state = stateFor(draw);
    ShaderFrame2D frame{{region.x, region.y, region.w, region.h},
                        {view.area.x, view.area.y, view.area.w, view.area.h},
                        {draw.imageSize.x, draw.imageSize.y},
                        view.time};
    packUniforms(draw.use->shader.program()->text, frame, draw.use->values, m_uniforms);
    if (state != nullptr) {
        SDL_SetGPURenderStateFragmentUniforms(state, 0, m_uniforms.data(),
                                              static_cast<Uint32>(m_uniforms.size()));
    }
    SDL_SetGPURenderState(m_renderer, state);
    m_bound = {draw.use, draw.imageSize, region};
    return true;
}

void Shading2D::unbind() {
    if (m_gl) {
        m_gl->flush();
    } else if (m_bound.use != nullptr) {
        SDL_SetGPURenderState(m_renderer, nullptr);
        m_bound = {};
    }
}

void Shading2D::drawTriangles(const Draw& draw, const ShadingView2D& view,
                              std::span<const SDL_Vertex> vertices, std::span<const int> indices) {
    if (m_gl) {
        m_gl->add(draw, view, whitePixel(), vertices, indices);
    }
}

} // namespace splitter::detail
