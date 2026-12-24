#include "splitter/render/Renderer2D.hpp"

#include "render/GpuTimer.hpp"
#include "render/ParticleLayers2D.hpp"
#include "render/TextureData.hpp"
#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace splitter {

Renderer2D::Renderer2D() = default;

Renderer2D::~Renderer2D() {
    shutdown();
}

bool Renderer2D::init(SDL_Window* window, bool vsync, bool useGpu) {
    if (window == nullptr) {
        log::info("Renderer2D running headless (recording draw commands only)");
        return true;
    }
    if (useGpu) {
        // DXBC rather than DXIL: our Direct3D shaders are compiled at run time
        // by the d3dcompiler that ships with Windows (see Renderer3D).
        m_device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXBC |
                                           SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL,
                                       false, nullptr);
        if (m_device != nullptr) {
            m_renderer = SDL_CreateGPURenderer(m_device, window);
            if (m_renderer == nullptr) {
                log::warn("SDL_CreateGPURenderer failed: {}", SDL_GetError());
                SDL_DestroyGPUDevice(m_device);
                m_device = nullptr;
            }
        } else {
            log::warn("No GPU device ({}); 3D will use the software renderer", SDL_GetError());
        }
    }
    if (m_renderer == nullptr) {
        m_renderer = SDL_CreateRenderer(window, nullptr);
    }
    if (m_renderer == nullptr) {
        log::warn("No accelerated renderer ({}); falling back to software", SDL_GetError());
        m_renderer = SDL_CreateRenderer(window, SDL_SOFTWARE_RENDERER);
    }
    if (m_renderer == nullptr) {
        log::error("SDL_CreateRenderer failed: {}", SDL_GetError());
        return false;
    }
    if (vsync) {
        SDL_SetRenderVSync(m_renderer, 1);
    }
    log::info("Renderer2D using '{}'", SDL_GetRendererName(m_renderer));
    return true;
}

void Renderer2D::shutdown() {
    m_timer.reset();
    m_particles.reset();
    m_particlesTried = false;
    if (m_renderer != nullptr) {
        SDL_DestroyRenderer(m_renderer);
        m_renderer = nullptr;
    }
    if (m_device != nullptr) {
        SDL_DestroyGPUDevice(m_device);
        m_device = nullptr;
    }
}

void Renderer2D::setGpuTiming(bool on) {
    if (!on) {
        m_timer.reset();
    } else if (!m_timer && m_device != nullptr) {
        m_timer = std::make_unique<detail::GpuTimer>(m_device);
    }
}

std::vector<std::vector<GpuPassTime>> Renderer2D::takeGpuTimes() {
    return m_timer ? m_timer->take() : std::vector<std::vector<GpuPassTime>>{};
}

void Renderer2D::setHeadlessSize(int width, int height) {
    m_output = {static_cast<float>(width), static_cast<float>(height)};
}

std::optional<Texture> Renderer2D::createTexture(const unsigned char* rgba, int width,
                                                 int height) const {
    if (m_renderer == nullptr) {
        return Texture(width, height, nullptr);
    }
    SDL_Texture* gpu = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_ABGR8888,
                                         SDL_TEXTUREACCESS_STATIC, width, height);
    if (gpu == nullptr) {
        log::error("SDL_CreateTexture failed: {}", SDL_GetError());
        return std::nullopt;
    }
    SDL_UpdateTexture(gpu, nullptr, rgba, width * 4);
    // Pixel art should stay crisp; smooth filtering can become a per-texture option later.
    SDL_SetTextureScaleMode(gpu, SDL_SCALEMODE_NEAREST);
    SDL_SetTextureBlendMode(gpu, SDL_BLENDMODE_BLEND);
    return Texture(width, height, gpu);
}

std::optional<Texture> Renderer2D::loadTexture(std::string_view bytes) const {
    auto image = loadImage(bytes);
    if (image && !image->ktx2.empty()) {
        if (auto texture = createCompressedTexture(*image)) {
            return texture;
        }
        image = decodeImage(bytes);
    }
    if (!image) {
        log::error("Cannot decode image: not a PNG, JPEG, or Basis Universal KTX2 file");
        return std::nullopt;
    }
    return createTexture(image->rgba.data(), image->width, image->height);
}

std::optional<Texture> Renderer2D::createCompressedTexture(const ImageData& image) const {
    if (m_renderer == nullptr) {
        return Texture(image.width, image.height, nullptr);
    }
    if (m_device == nullptr) {
        return std::nullopt;
    }
    auto data = detail::transcode(
        image, [this](TextureFormat format) { return detail::gpuSupports(m_device, format); });
    if (!data || data->format == TextureFormat::Rgba8) {
        return std::nullopt;
    }
    // Sprites are drawn from the full-size level only, like uncompressed ones.
    data->levels.resize(1);
    SDL_GPUTexture* texels = detail::uploadGpuTexture(m_device, *data);
    if (texels == nullptr) {
        return std::nullopt;
    }
    std::shared_ptr<void> storage(texels, [device = m_device](void* texture) {
        SDL_ReleaseGPUTexture(device, static_cast<SDL_GPUTexture*>(texture));
    });
    // SDL_Renderer has no compressed pixel formats, but it samples whatever
    // GPU texture it is given.
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER, texels);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_ABGR8888);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, data->width);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, data->height);
    SDL_Texture* gpu = SDL_CreateTextureWithProperties(m_renderer, props);
    SDL_DestroyProperties(props);
    if (gpu == nullptr) {
        log::warn("Cannot draw a compressed texture in 2D ({}); unpacking it", SDL_GetError());
        return std::nullopt;
    }
    SDL_SetTextureScaleMode(gpu, SDL_SCALEMODE_NEAREST);
    SDL_SetTextureBlendMode(gpu, SDL_BLENDMODE_BLEND);
    return Texture(data->width, data->height, gpu, data->format, std::move(storage));
}

void Renderer2D::beginFrame(const CameraView& camera) {
    m_camera = camera;
    if (m_camera.viewHeight <= 0.0f) {
        m_camera.viewHeight = 1.0f;
    }
    if (m_viewport && m_viewport->w >= 1.0f && m_viewport->h >= 1.0f) {
        m_output = {std::floor(m_viewport->w), std::floor(m_viewport->h)};
    } else if (m_renderer != nullptr) {
        int w = 0;
        int h = 0;
        if (SDL_GetCurrentRenderOutputSize(m_renderer, &w, &h) && w > 0 && h > 0) {
            m_output = {static_cast<float>(w), static_cast<float>(h)};
        }
    }
    m_frame.clear();
}

float Renderer2D::pixelsPerUnit() const {
    return m_output.y / m_camera.viewHeight;
}

Vec2 Renderer2D::worldToScreen(Vec2 world) const {
    const float ppu = pixelsPerUnit();
    return {(world.x - m_camera.center.x) * ppu + m_output.x * 0.5f,
            (m_camera.center.y - world.y) * ppu + m_output.y * 0.5f};
}

Vec2 Renderer2D::screenToWorld(Vec2 screen) const {
    const float ppu = pixelsPerUnit();
    return {(screen.x - m_output.x * 0.5f) / ppu + m_camera.center.x,
            m_camera.center.y - (screen.y - m_output.y * 0.5f) / ppu};
}

Rect Renderer2D::visibleWorld() const {
    const float h = m_camera.viewHeight;
    const float w = h * (m_output.x / m_output.y);
    return {m_camera.center.x - w * 0.5f, m_camera.center.y - h * 0.5f, w, h};
}

void Renderer2D::drawQuad(const Texture* texture, Rect source, Vec2 position, Vec2 size, Vec2 pivot,
                          float rotation, Color color, bool flipX, int layer) {
    if (texture != nullptr && (source.w <= 0.0f || source.h <= 0.0f)) {
        source = {0.0f, 0.0f, static_cast<float>(texture->width()),
                  static_cast<float>(texture->height())};
    }
    // World-space top-left corner, then to screen. Snapping both edges to whole
    // pixels keeps neighboring tiles seamless.
    const Vec2 topLeft{position.x - size.x * pivot.x, position.y + size.y * (1.0f - pivot.y)};
    const Vec2 a = worldToScreen(topLeft);
    const Vec2 b = worldToScreen({topLeft.x + size.x, topLeft.y - size.y});
    const float x0 = std::round(std::min(a.x, b.x));
    const float x1 = std::round(std::max(a.x, b.x));
    const float y0 = std::round(std::min(a.y, b.y));
    const float y1 = std::round(std::max(a.y, b.y));

    DrawCommand cmd;
    cmd.texture = texture;
    cmd.source = source;
    cmd.dest = {x0, y0, x1 - x0, y1 - y0};
    cmd.rotation = rotation;
    cmd.color = color;
    cmd.flipX = flipX;
    cmd.layer = layer;
    m_frame.push_back(cmd);
}

void Renderer2D::drawScreenRect(Rect pixels, Color color, int layer, bool outline) {
    DrawCommand cmd;
    cmd.dest = pixels;
    cmd.color = color;
    cmd.layer = layer;
    cmd.outline = outline;
    m_frame.push_back(cmd);
}

void Renderer2D::drawScreenImage(const Texture* texture, Rect source, Rect pixels, Color color,
                                 int layer) {
    if (texture == nullptr) {
        return;
    }
    DrawCommand cmd;
    cmd.texture = texture;
    cmd.source = source;
    cmd.dest = pixels;
    cmd.color = color;
    cmd.layer = layer;
    m_frame.push_back(cmd);
}

void Renderer2D::drawScreenGeometry(const Texture* texture, std::span<const Vertex2D> vertices,
                                    std::span<const int> indices, Vec2 translation,
                                    std::optional<Rect> clip, int layer, bool additive) {
    if (vertices.empty() || indices.empty()) {
        return;
    }
    Geometry2D mesh;
    mesh.vertices.assign(vertices.begin(), vertices.end());
    for (Vertex2D& v : mesh.vertices) {
        v.position = v.position + translation;
    }
    mesh.indices.assign(indices.begin(), indices.end());
    DrawCommand cmd;
    cmd.texture = texture;
    cmd.layer = layer;
    cmd.additive = additive;
    cmd.geometry = static_cast<int>(m_geometry.size());
    if (clip) {
        cmd.clipped = true;
        cmd.clip = *clip;
    }
    m_geometry.push_back(std::move(mesh));
    m_frame.push_back(cmd);
}

bool Renderer2D::simulatesParticles() {
    if (!m_particlesTried && m_device != nullptr) {
        m_particlesTried = true;
        m_particles = detail::ParticleLayers2D::create(m_device, m_renderer);
    }
    return m_particles != nullptr;
}

void Renderer2D::drawParticles(const Texture* texture, ParticleBatch3D batch, int layer) {
    DrawCommand cmd;
    cmd.texture = texture;
    cmd.layer = layer;
    cmd.additive = batch.additive;
    cmd.particles = static_cast<int>(m_particleBatches.size());
    m_particleBatches.push_back(std::move(batch));
    m_frame.push_back(cmd);
}

std::vector<ParticleInstance> Renderer2D::readParticles(const ParticleStorage& storage) {
    return m_particles ? m_particles->read(storage) : std::vector<ParticleInstance>{};
}

void Renderer2D::endFrame() {
    std::stable_sort(m_frame.begin(), m_frame.end(),
                     [](const DrawCommand& l, const DrawCommand& r) { return l.layer < r.layer; });
    submit();
    m_lastFrame.swap(m_frame);
    m_frame.clear();
    m_lastGeometry.swap(m_geometry);
    m_geometry.clear();
    m_particleBatches.clear();
}

namespace {

void drawGeometry(SDL_Renderer* renderer, const DrawCommand& cmd, const Geometry2D& mesh,
                  std::vector<SDL_Vertex>& vertices) {
    vertices.resize(mesh.vertices.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        const Vertex2D& v = mesh.vertices[i];
        vertices[i] = SDL_Vertex{{v.position.x, v.position.y},
                                 {v.color.r, v.color.g, v.color.b, v.color.a},
                                 {v.uv.x, v.uv.y}};
    }
    if (cmd.clipped) {
        const SDL_Rect clip{static_cast<int>(cmd.clip.x), static_cast<int>(cmd.clip.y),
                            static_cast<int>(cmd.clip.w), static_cast<int>(cmd.clip.h)};
        SDL_SetRenderClipRect(renderer, &clip);
    }
    SDL_Texture* gpu = cmd.texture != nullptr ? cmd.texture->gpu() : nullptr;
    const SDL_BlendMode blend = cmd.additive ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND;
    if (gpu != nullptr) {
        SDL_SetTextureColorModFloat(gpu, 1.0f, 1.0f, 1.0f);
        SDL_SetTextureAlphaModFloat(gpu, 1.0f);
        SDL_SetTextureBlendMode(gpu, blend);
    }
    SDL_SetRenderDrawBlendMode(renderer, blend);
    SDL_RenderGeometry(renderer, gpu, vertices.data(), static_cast<int>(vertices.size()),
                       mesh.indices.data(), static_cast<int>(mesh.indices.size()));
    if (gpu != nullptr && cmd.additive) {
        SDL_SetTextureBlendMode(gpu, SDL_BLENDMODE_BLEND);
    }
    if (cmd.clipped) {
        SDL_SetRenderClipRect(renderer, nullptr);
    }
}

} // namespace

void Renderer2D::drawCommands() {
    const ProfileScope scope("2D commands");
    if (m_particles) {
        m_particles->beginFrame();
    }
    std::vector<SDL_Vertex> vertices;
    for (const DrawCommand& cmd : m_frame) {
        if (cmd.particles >= 0) {
            if (m_particles) {
                m_particles->draw(m_particleBatches[static_cast<std::size_t>(cmd.particles)],
                                  cmd.texture != nullptr ? cmd.texture->gpu() : nullptr, m_camera,
                                  m_output, m_timer.get());
            }
            continue;
        }
        if (cmd.geometry >= 0) {
            drawGeometry(m_renderer, cmd, m_geometry[static_cast<std::size_t>(cmd.geometry)],
                         vertices);
            continue;
        }
        const SDL_FRect dst{cmd.dest.x, cmd.dest.y, cmd.dest.w, cmd.dest.h};
        if (cmd.texture == nullptr || cmd.texture->gpu() == nullptr) {
            SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColorFloat(m_renderer, cmd.color.r, cmd.color.g, cmd.color.b,
                                        cmd.color.a);
            if (cmd.outline) {
                SDL_RenderRect(m_renderer, &dst);
            } else {
                SDL_RenderFillRect(m_renderer, &dst);
            }
            continue;
        }
        SDL_Texture* gpu = cmd.texture->gpu();
        SDL_SetTextureColorModFloat(gpu, cmd.color.r, cmd.color.g, cmd.color.b);
        SDL_SetTextureAlphaModFloat(gpu, cmd.color.a);
        const SDL_FRect src{cmd.source.x, cmd.source.y, cmd.source.w, cmd.source.h};
        // World rotation is counter-clockwise with Y up; SDL wants clockwise degrees.
        const double degrees = -static_cast<double>(cmd.rotation) * 180.0 / 3.14159265358979323846;
        SDL_RenderTextureRotated(m_renderer, gpu, &src, &dst, degrees, nullptr,
                                 cmd.flipX ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE);
    }
}

void Renderer2D::submit() {
    if (m_renderer == nullptr) {
        return;
    }
    const Color& clear = m_camera.clearColor;
    SDL_SetRenderDrawColorFloat(m_renderer, clear.r, clear.g, clear.b, clear.a);
    SDL_RenderClear(m_renderer);
    const bool clipped = m_viewport && m_viewport->w >= 1.0f && m_viewport->h >= 1.0f;
    if (clipped) {
        // SDL measures draws and the 3D backends' output size from the viewport.
        const SDL_Rect area{static_cast<int>(m_viewport->x), static_cast<int>(m_viewport->y),
                            static_cast<int>(m_output.x), static_cast<int>(m_output.y)};
        SDL_SetRenderViewport(m_renderer, &area);
    }
    if (m_underlay) {
        const ProfileScope scope("3D commands");
        m_underlay();
    }

    drawCommands();
    if (clipped) {
        SDL_SetRenderViewport(m_renderer, nullptr);
    }
    if (m_overlay) {
        const ProfileScope scope("Tools");
        m_overlay();
    }
    if (!m_screenshotPath.empty()) {
        SDL_Surface* shot = SDL_RenderReadPixels(m_renderer, nullptr);
        if (shot != nullptr && SDL_SavePNG(shot, m_screenshotPath.c_str())) {
            log::info("Saved screenshot '{}'", m_screenshotPath);
        } else {
            log::error("Cannot save screenshot '{}': {}", m_screenshotPath, SDL_GetError());
        }
        SDL_DestroySurface(shot);
        m_screenshotPath.clear();
        if (Profiler* profiler = Profiler::current()) {
            profiler->skipFrame();
        }
    }
    {
        // Here the frame waits for the screen (vsync), or for the GPU if that is behind.
        const ProfileScope scope("Present and wait", true);
        SDL_RenderPresent(m_renderer);
    }
    if (m_timer) {
        // SDL's renderer submits its work by itself, with the wait for the window's next image.
        m_timer->mark("2D and present", true);
        m_timer->endFrame();
    }
}

} // namespace splitter
