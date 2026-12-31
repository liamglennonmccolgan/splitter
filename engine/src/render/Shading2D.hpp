#pragma once
// Private: draws with games' 2D shaders for Renderer2D. Where SDL's renderer runs on the GPU
// API it takes the shader as a render state. Where it runs on OpenGL ES 3 (the web, and phones
// without Vulkan), which has no such thing, GlShading2D draws those quads itself.

#include "render/ShaderText2D.hpp"
#include "splitter/render/Renderer2D.hpp"

#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_render.h>

#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace splitter::detail {

/// A compiled shader. What it holds on the GPU belongs to Shading2D and lasts as long as that.
struct ShaderProgram2D {
    ShaderText2D text;
    SDL_GPUShader* gpu = nullptr;
    unsigned gl = 0;
    std::set<std::string, std::less<>> reported;

    [[nodiscard]] bool draws() const { return gpu != nullptr || gl != 0; }
};

/// Where drawing goes now.
struct ShadingView2D {
    Rect area;           ///< of the render target, in its pixels
    bool window = false; ///< rather than a texture
    float time = 0.0f;
};

class GlShading2D;

class Shading2D {
public:
    /// nullptr if this renderer cannot take shaders.
    static std::unique_ptr<Shading2D> create(SDL_Renderer* renderer, SDL_GPUDevice* device);
    /// Before the SDL renderer is destroyed.
    ~Shading2D();
    /// After it: SDL holds on to shaders until then.
    static void releaseShaders(SDL_GPUDevice* device, std::vector<SDL_GPUShader*>& shaders);
    [[nodiscard]] std::vector<SDL_GPUShader*> takeShaders() { return std::move(m_shaders); }
    Shading2D(const Shading2D&) = delete;
    Shading2D& operator=(const Shading2D&) = delete;

    /// Logs what is wrong and returns false.
    bool compile(ShaderProgram2D& program);

    /// What a draw command needs from its shader. The rectangle for one without a texture is
    /// drawn with a white pixel.
    struct Draw {
        const ShaderUse2D* use = nullptr;
        SDL_Texture* texture = nullptr;
        Vec2 imageSize;
        Rect source; ///< of the texture, in pixels
        SDL_BlendMode blend = SDL_BLENDMODE_BLEND;
        std::optional<Rect> clip;
    };
    [[nodiscard]] SDL_Texture* whitePixel();
    /// True if SDL's renderer now draws with the shader; false if drawTriangles() has to.
    bool bind(const Draw& draw, const ShadingView2D& view);
    /// SDL's renderer draws by itself again. Also draws what drawTriangles() saved up.
    void unbind();
    /// Triangles in pixels, with every index into `vertices`.
    void drawTriangles(const Draw& draw, const ShadingView2D& view,
                       std::span<const SDL_Vertex> vertices, std::span<const int> indices);
    /// Once SDL's renderer has passed on what was drawn: its render states can be used again.
    void recycle() { m_usedStates = 0; }

private:
    Shading2D(SDL_Renderer* renderer, SDL_GPUDevice* device);
    bool createOwnVertexShader();
    SDL_GPURenderState* stateFor(const Draw& draw);

    struct State {
        SDL_GPURenderState* state = nullptr;
        SDL_GPUShader* shader = nullptr;
        std::vector<SDL_GPUTextureSamplerBinding> textures;
    };
    /// What the bound state was made for.
    struct Bound {
        const ShaderUse2D* use = nullptr;
        Vec2 imageSize;
        Rect region;
    };

    SDL_Renderer* m_renderer;
    SDL_GPUDevice* m_device;
    std::unique_ptr<GlShading2D> m_gl;
    SDL_Texture* m_white = nullptr;
    SDL_GPUSampler* m_nearest = nullptr;
    SDL_GPUSampler* m_linear = nullptr;
    /// Every one ever made: SDL finds its pipelines by the shader's address, so a new
    /// shader must never get the address of an old one.
    std::vector<SDL_GPUShader*> m_shaders;
    std::vector<State> m_states;
    std::size_t m_usedStates = 0;
    Bound m_bound;
    std::vector<std::byte> m_uniforms;
};

/// The region of a draw for its shader, in texture coordinates; everything if it does not ask.
Rect regionFor(const Shading2D::Draw& draw);

} // namespace splitter::detail
