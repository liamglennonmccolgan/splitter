#pragma once
// Private: games' 2D shaders where SDL's renderer runs on OpenGL ES 3 or WebGL 2.

#include "render/Shading2D.hpp"

#include <array>

namespace splitter::detail {

struct GlFunctions;

/// Collects quads and makes their draw calls between SDL's own, one for neighbors that share
/// everything. Their data goes to the GPU together: changing a buffer between draw calls makes
/// some drivers wait for the first.
class GlShading2D {
public:
    /// nullptr if `renderer` is not SDL's "opengles2", or has only version 2.
    static std::unique_ptr<GlShading2D> create(SDL_Renderer* renderer);
    ~GlShading2D();
    GlShading2D(const GlShading2D&) = delete;
    GlShading2D& operator=(const GlShading2D&) = delete;

    /// 0, and a log, on errors.
    unsigned compile(const ShaderText2D& text);
    void add(const Shading2D::Draw& draw, const ShadingView2D& view, SDL_Texture* white,
             std::span<const SDL_Vertex> vertices, std::span<const int> indices);
    void flush();

private:
    explicit GlShading2D(SDL_Renderer* renderer);
    void bindTexture(unsigned unit, SDL_Texture* texture);

    SDL_Renderer* m_renderer;
    std::unique_ptr<GlFunctions> m_gl;
    unsigned m_vertexShader = 0;
    unsigned m_vertexBuffer = 0;
    unsigned m_uniformBuffer = 0;
    std::array<unsigned, 2> m_samplers{}; ///< nearest, linear
    std::vector<unsigned> m_programs;

    /// A draw call that waits.
    struct Run {
        Shading2D::Draw draw;
        ShadingView2D view;
        Rect region;
        std::size_t first = 0;    ///< in m_vertices
        std::size_t uniforms = 0; ///< in m_uniforms, in bytes
        std::size_t uniformBytes = 0;
    };
    void drawRun(const Run& run, std::size_t end, int height);

    std::vector<Run> m_runs;
    std::vector<SDL_Vertex> m_vertices;
    std::vector<std::byte> m_uniforms;
    std::vector<std::byte> m_packed;
    std::size_t m_uniformAlignment = 256;
    SDL_Texture* m_white = nullptr;
};

} // namespace splitter::detail
