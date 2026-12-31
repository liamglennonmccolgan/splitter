#include "render/GlShading2D.hpp"

#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>
#ifdef __EMSCRIPTEN__
#include <GLES3/gl3.h>
#else
// The headers that come with SDL: a Mac has none of its own.
#define SDL_USE_BUILTIN_OPENGL_DEFINITIONS
#include <SDL3/SDL_opengles2.h>
#endif

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>

namespace splitter::detail {

namespace {
// From OpenGL ES 3, which SDL's header lacks.
constexpr GLenum kUniformBuffer = 0x8A11;
constexpr GLenum kUniformBufferAlignment = 0x8A34;
constexpr unsigned kNoBlock = 0xFFFFFFFFu;
} // namespace

#ifndef __EMSCRIPTEN__
using GenObjects = void(GL_APIENTRY*)(GLsizei, GLuint*);
using BindSampler = void(GL_APIENTRY*)(GLuint, GLuint);
using SamplerParameter = void(GL_APIENTRY*)(GLuint, GLenum, GLint);
using BindBufferRange = void(GL_APIENTRY*)(GLenum, GLuint, GLuint, GLintptr, GLsizeiptr);
using BlockIndex = GLuint(GL_APIENTRY*)(GLuint, const char*);
using BlockBinding = void(GL_APIENTRY*)(GLuint, GLuint, GLuint);
#define SPLITTER_GL3_FUNCTIONS(X)                                                                  \
    X(GenObjects, glGenSamplers)                                                                   \
    X(BindSampler, glBindSampler)                                                                  \
    X(SamplerParameter, glSamplerParameteri)                                                       \
    X(BindBufferRange, glBindBufferRange)                                                          \
    X(BlockIndex, glGetUniformBlockIndex)                                                          \
    X(BlockBinding, glUniformBlockBinding)
#else
#define SPLITTER_GL3_FUNCTIONS(X)                                                                  \
    X(decltype(&::glGenSamplers), glGenSamplers)                                                   \
    X(decltype(&::glBindSampler), glBindSampler)                                                   \
    X(decltype(&::glSamplerParameteri), glSamplerParameteri)                                       \
    X(decltype(&::glBindBufferRange), glBindBufferRange)                                           \
    X(decltype(&::glGetUniformBlockIndex), glGetUniformBlockIndex)                                 \
    X(decltype(&::glUniformBlockBinding), glUniformBlockBinding)
#endif

#define SPLITTER_GL2_FUNCTIONS(X)                                                                  \
    X(glActiveTexture)                                                                             \
    X(glAttachShader)                                                                              \
    X(glBindAttribLocation)                                                                        \
    X(glBindBuffer)                                                                                \
    X(glBindTexture)                                                                               \
    X(glBlendFuncSeparate)                                                                         \
    X(glBlendEquation)                                                                             \
    X(glBufferData)                                                                                \
    X(glCompileShader)                                                                             \
    X(glCreateProgram)                                                                             \
    X(glCreateShader)                                                                              \
    X(glDeleteBuffers)                                                                             \
    X(glDeleteProgram)                                                                             \
    X(glDeleteShader)                                                                              \
    X(glDisable)                                                                                   \
    X(glDrawArrays)                                                                                \
    X(glEnable)                                                                                    \
    X(glEnableVertexAttribArray)                                                                   \
    X(glGenBuffers)                                                                                \
    X(glGetIntegerv)                                                                               \
    X(glGetProgramiv)                                                                              \
    X(glGetShaderInfoLog)                                                                          \
    X(glGetShaderiv)                                                                               \
    X(glGetString)                                                                                 \
    X(glGetUniformLocation)                                                                        \
    X(glLinkProgram)                                                                               \
    X(glScissor)                                                                                   \
    X(glShaderSource)                                                                              \
    X(glUniform1i)                                                                                 \
    X(glUniform4f)                                                                                 \
    X(glUseProgram)                                                                                \
    X(glVertexAttribPointer)                                                                       \
    X(glViewport)

/// Asked of SDL rather than linked, because only some platforms have the library.
struct GlFunctions {
#define SPLITTER_DECLARE(name) decltype(&::name) name = nullptr;
#define SPLITTER_DECLARE3(type, name) type name = nullptr;
    SPLITTER_GL2_FUNCTIONS(SPLITTER_DECLARE)
    SPLITTER_GL3_FUNCTIONS(SPLITTER_DECLARE3)
#undef SPLITTER_DECLARE
#undef SPLITTER_DECLARE3

    bool load() {
        bool all = true;
#ifdef __EMSCRIPTEN__
#define SPLITTER_LOAD(name) name = &::name;
#define SPLITTER_LOAD3(type, name) name = &::name;
#else
#define SPLITTER_LOAD(name)                                                                        \
    name = reinterpret_cast<decltype(name)>(SDL_GL_GetProcAddress(#name));                         \
    all = all && name != nullptr;
#define SPLITTER_LOAD3(type, name) SPLITTER_LOAD(name)
#endif
        SPLITTER_GL2_FUNCTIONS(SPLITTER_LOAD)
        SPLITTER_GL3_FUNCTIONS(SPLITTER_LOAD3)
#undef SPLITTER_LOAD
#undef SPLITTER_LOAD3
        return all;
    }
};

GlShading2D::GlShading2D(SDL_Renderer* renderer)
    : m_renderer(renderer), m_gl(std::make_unique<GlFunctions>()) {}

std::unique_ptr<GlShading2D> GlShading2D::create(SDL_Renderer* renderer) {
    const char* name = SDL_GetRendererName(renderer);
    if (name == nullptr || std::string_view(name) != "opengles2") {
        return nullptr;
    }
    SDL_FlushRenderer(renderer); // makes its context current
    std::unique_ptr<GlShading2D> shading(new GlShading2D(renderer));
    GlFunctions& gl = *shading->m_gl;
    if (!gl.load()) {
        return nullptr;
    }
    const auto* version = reinterpret_cast<const char*>(gl.glGetString(GL_VERSION));
    if (version == nullptr || !std::string_view(version).starts_with("OpenGL ES 3")) {
        log::warn("2D shaders need OpenGL ES 3; this is '{}'", version != nullptr ? version : "?");
        return nullptr;
    }
    shading->m_vertexShader = gl.glCreateShader(GL_VERTEX_SHADER);
    gl.glShaderSource(shading->m_vertexShader, 1, &kGlesVertex, nullptr);
    gl.glCompileShader(shading->m_vertexShader);
    gl.glGenBuffers(1, &shading->m_vertexBuffer);
    gl.glGenBuffers(1, &shading->m_uniformBuffer);
    GLint alignment = 0;
    gl.glGetIntegerv(kUniformBufferAlignment, &alignment);
    if (alignment > 0) {
        shading->m_uniformAlignment = static_cast<std::size_t>(alignment);
    }
    // Samplers, so that the settings SDL keeps in each texture stay as SDL left them.
    gl.glGenSamplers(2, shading->m_samplers.data());
    for (std::size_t i = 0; i < 2; ++i) {
        const GLuint sampler = shading->m_samplers.at(i);
        const GLint filter = i == 0 ? GL_NEAREST : GL_LINEAR;
        gl.glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, filter);
        gl.glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, filter);
        gl.glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl.glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    return shading;
}

GlShading2D::~GlShading2D() {
    if (m_vertexShader == 0) {
        return;
    }
    // The rest goes with SDL's context, right after this.
    SDL_FlushRenderer(m_renderer);
    for (const unsigned program : m_programs) {
        m_gl->glDeleteProgram(program);
    }
    m_gl->glDeleteShader(m_vertexShader);
    m_gl->glDeleteBuffers(1, &m_vertexBuffer);
    m_gl->glDeleteBuffers(1, &m_uniformBuffer);
}

unsigned GlShading2D::compile(const ShaderText2D& text) {
    flush();
    SDL_FlushRenderer(m_renderer);
    GlFunctions& gl = *m_gl;
    const std::string source = glesFragment(text);
    const char* code = source.c_str();
    const GLuint fragment = gl.glCreateShader(GL_FRAGMENT_SHADER);
    gl.glShaderSource(fragment, 1, &code, nullptr);
    gl.glCompileShader(fragment);
    GLint ok = 0;
    gl.glGetShaderiv(fragment, GL_COMPILE_STATUS, &ok);
    if (ok == 0) {
        std::string messages(4096, '\0');
        GLsizei length = 0;
        gl.glGetShaderInfoLog(fragment, static_cast<GLsizei>(messages.size()), &length,
                              messages.data());
        messages.resize(static_cast<std::size_t>(length));
        // Browsers write errors like glslang does, some drivers their own way.
        log::error("{}", messages.find("ERROR: 0:") != std::string::npos
                             ? withFileName(messages, text.name)
                             : text.name + ": " + messages);
        gl.glDeleteShader(fragment);
        return 0;
    }
    const GLuint program = gl.glCreateProgram();
    gl.glAttachShader(program, m_vertexShader);
    gl.glAttachShader(program, fragment);
    gl.glBindAttribLocation(program, 0, "a_position");
    gl.glBindAttribLocation(program, 1, "a_color");
    gl.glBindAttribLocation(program, 2, "a_uv");
    gl.glLinkProgram(program);
    gl.glDeleteShader(fragment);
    gl.glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok == 0) {
        log::error("{}: the graphics driver cannot link the shader", text.name);
        gl.glDeleteProgram(program);
        return 0;
    }
    gl.glUseProgram(program);
    gl.glUniform1i(gl.glGetUniformLocation(program, "image"), 0);
    for (std::size_t i = 0; i < text.textures.size(); ++i) {
        gl.glUniform1i(gl.glGetUniformLocation(program, text.textures[i].c_str()),
                       static_cast<GLint>(i + 1));
    }
    if (const GLuint block = gl.glGetUniformBlockIndex(program, "splitter_Values");
        block != kNoBlock) {
        gl.glUniformBlockBinding(program, block, 0);
    }
    m_programs.push_back(program);
    return program;
}

void GlShading2D::add(const Shading2D::Draw& draw, const ShadingView2D& view, SDL_Texture* white,
                      std::span<const SDL_Vertex> vertices, std::span<const int> indices) {
    const Rect region = regionFor(draw);
    const Shading2D::Draw* const last = m_runs.empty() ? nullptr : &m_runs.back().draw;
    if (last == nullptr || last->use != draw.use || last->texture != draw.texture ||
        last->imageSize != draw.imageSize || last->blend != draw.blend || last->clip != draw.clip ||
        m_runs.back().region != region) {
        const ShaderFrame2D frame{{region.x, region.y, region.w, region.h},
                                  {view.area.x, view.area.y, view.area.w, view.area.h},
                                  {draw.imageSize.x, draw.imageSize.y},
                                  view.time};
        packUniforms(draw.use->shader.program()->text, frame, draw.use->values, m_packed);
        const std::size_t at =
            (m_uniforms.size() + m_uniformAlignment - 1) / m_uniformAlignment * m_uniformAlignment;
        m_uniforms.resize(at + m_packed.size());
        std::memcpy(m_uniforms.data() + at, m_packed.data(), m_packed.size());
        m_runs.push_back({draw, view, region, m_vertices.size(), at, m_packed.size()});
    }
    m_white = white;
    for (const int i : indices) {
        m_vertices.push_back(vertices[static_cast<std::size_t>(i)]);
    }
}

void GlShading2D::bindTexture(unsigned unit, SDL_Texture* texture) {
    const auto id = static_cast<GLuint>(SDL_GetNumberProperty(
        SDL_GetTextureProperties(texture), SDL_PROP_TEXTURE_OPENGLES2_TEXTURE_NUMBER, 0));
    SDL_ScaleMode mode = SDL_SCALEMODE_NEAREST;
    SDL_GetTextureScaleMode(texture, &mode);
    m_gl->glActiveTexture(GL_TEXTURE0 + unit);
    m_gl->glBindTexture(GL_TEXTURE_2D, id);
    m_gl->glBindSampler(unit, m_samplers.at(mode == SDL_SCALEMODE_LINEAR ? 1 : 0));
}

void GlShading2D::flush() {
    if (m_runs.empty()) {
        return;
    }
    // Draws what came before, and makes SDL set all it needs again afterwards.
    SDL_FlushRenderer(m_renderer);
    GlFunctions& gl = *m_gl;
    gl.glBindBuffer(kUniformBuffer, m_uniformBuffer);
    gl.glBufferData(kUniformBuffer, static_cast<GLsizeiptr>(m_uniforms.size()), m_uniforms.data(),
                    GL_STREAM_DRAW);
    gl.glBindBuffer(GL_ARRAY_BUFFER, m_vertexBuffer);
    gl.glBufferData(GL_ARRAY_BUFFER,
                    static_cast<GLsizeiptr>(m_vertices.size() * sizeof(SDL_Vertex)),
                    m_vertices.data(), GL_STREAM_DRAW);
    const auto attribute = [&gl](GLuint index, GLint size, std::size_t offset) {
        gl.glEnableVertexAttribArray(index);
        gl.glVertexAttribPointer(index, size, GL_FLOAT, GL_FALSE, sizeof(SDL_Vertex),
                                 reinterpret_cast<const void*>(offset));
    };
    attribute(0, 2, offsetof(SDL_Vertex, position));
    attribute(1, 4, offsetof(SDL_Vertex, color));
    attribute(2, 2, offsetof(SDL_Vertex, tex_coord));

    int width = 0;
    int height = 0;
    SDL_GetCurrentRenderOutputSize(m_renderer, &width, &height);
    std::size_t units = 0;
    for (std::size_t i = 0; i < m_runs.size(); ++i) {
        const std::size_t end = i + 1 < m_runs.size() ? m_runs[i + 1].first : m_vertices.size();
        drawRun(m_runs[i], end, height);
        units = std::max(units, 1 + m_runs[i].draw.use->shader.program()->text.textures.size());
    }

    for (std::size_t i = 0; i < units; ++i) {
        gl.glBindSampler(static_cast<GLuint>(i), 0);
    }
    gl.glBindBuffer(GL_ARRAY_BUFFER, 0); // SDL draws from plain memory, except on the web
    m_runs.clear();
    m_vertices.clear();
    m_uniforms.clear();
}

void GlShading2D::drawRun(const Run& run, std::size_t end, int height) {
    GlFunctions& gl = *m_gl;
    const Shading2D::Draw& draw = run.draw;
    const ShaderProgram2D& program = *draw.use->shader.program();
    // OpenGL counts rows of the window from the bottom. SDL keeps textures the right way up.
    const auto row = [&run, height](const Rect& r) {
        return static_cast<GLint>(run.view.window ? static_cast<float>(height) - r.y - r.h : r.y);
    };
    const Rect& area = run.view.area;
    gl.glViewport(static_cast<GLint>(area.x), row(area), static_cast<GLsizei>(area.w),
                  static_cast<GLsizei>(area.h));
    if (draw.clip) {
        const Rect clip{area.x + draw.clip->x, area.y + draw.clip->y, draw.clip->w, draw.clip->h};
        gl.glEnable(GL_SCISSOR_TEST);
        gl.glScissor(static_cast<GLint>(clip.x), row(clip), static_cast<GLsizei>(clip.w),
                     static_cast<GLsizei>(clip.h));
    } else {
        gl.glDisable(GL_SCISSOR_TEST);
    }
    if (draw.blend == SDL_BLENDMODE_NONE) {
        gl.glDisable(GL_BLEND);
    } else {
        const bool adds = draw.blend == SDL_BLENDMODE_ADD;
        gl.glEnable(GL_BLEND);
        gl.glBlendEquation(GL_FUNC_ADD);
        gl.glBlendFuncSeparate(GL_SRC_ALPHA, adds ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA,
                               adds ? GL_ZERO : GL_ONE, adds ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
    }

    gl.glUseProgram(program.gl);
    const float up = run.view.window ? -1.0f : 1.0f;
    gl.glUniform4f(gl.glGetUniformLocation(program.gl, "splitter_place"), 2.0f / area.w,
                   up * 2.0f / area.h, -1.0f, -up);
    gl.glBindBufferRange(kUniformBuffer, 0, m_uniformBuffer, static_cast<GLintptr>(run.uniforms),
                         static_cast<GLsizeiptr>(run.uniformBytes));

    const std::size_t extra = program.text.textures.size();
    for (std::size_t i = extra; i > 0; --i) {
        const auto& given = draw.use->textures;
        const Texture* texture = i <= given.size() ? given[i - 1] : nullptr;
        bindTexture(static_cast<unsigned>(i),
                    texture != nullptr && texture->gpu() != nullptr ? texture->gpu() : m_white);
    }
    bindTexture(0, draw.texture); // last: SDL counts on unit 0 being the active one

    gl.glDrawArrays(GL_TRIANGLES, static_cast<GLint>(run.first),
                    static_cast<GLsizei>(end - run.first));
}

} // namespace splitter::detail
