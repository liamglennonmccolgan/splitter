#include "splitter/render/Renderer2D.hpp"

#include "render/GpuDevice.hpp"
#include "render/GpuTimer.hpp"
#include "render/ParticleLayers2D.hpp"
#include "render/Shading2D.hpp"
#ifndef __EMSCRIPTEN__
#include "render/ShaderCompiler.hpp"
#endif
#include "render/TextureData.hpp"
#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>

namespace splitter {

namespace {
void sortByLayer(std::vector<DrawCommand>& commands) {
    std::stable_sort(commands.begin(), commands.end(),
                     [](const DrawCommand& l, const DrawCommand& r) { return l.layer < r.layer; });
}
} // namespace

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
        m_device = detail::createGpuDevice();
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

bool Renderer2D::initOffscreen() {
    m_device = detail::createGpuDevice();
    m_renderer = m_device != nullptr ? SDL_CreateGPURenderer(m_device, nullptr) : nullptr;
    if (m_renderer == nullptr) {
        shutdown();
        return false;
    }
    return true;
}

void Renderer2D::shutdown() {
    m_timer.reset();
    m_particles.reset();
    m_particlesTried = false;
    auto shaders = m_shading ? m_shading->takeShaders() : std::vector<SDL_GPUShader*>{};
    m_shading.reset();
    m_shadingTried = false;
    if (m_renderer != nullptr) {
        SDL_DestroyRenderer(m_renderer);
        m_renderer = nullptr;
    }
    detail::Shading2D::releaseShaders(m_device, shaders);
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

int Renderer2D::maxTextureSize() const {
    constexpr int kUsual = 8192;
    if (m_renderer == nullptr) {
        return kUsual;
    }
    // Zero from renderers without a limit, such as the software one.
    const auto size = SDL_GetNumberProperty(SDL_GetRendererProperties(m_renderer),
                                            SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, 0);
    return size > 0 ? static_cast<int>(size) : 16384;
}

bool Renderer2D::updateTexture(const Texture& texture, Rect area, const unsigned char* rgba,
                               int pitch) const {
    if (area.x < 0.0f || area.y < 0.0f || area.w < 1.0f || area.h < 1.0f ||
        area.x + area.w > static_cast<float>(texture.width()) ||
        area.y + area.h > static_cast<float>(texture.height()) ||
        texture.format() != TextureFormat::Rgba8) {
        log::error("updateTexture: the area is outside the texture, or it is compressed");
        return false;
    }
    if (texture.gpu() == nullptr) {
        return true;
    }
    const SDL_Rect rect{static_cast<int>(area.x), static_cast<int>(area.y),
                        static_cast<int>(area.w), static_cast<int>(area.h)};
    if (!SDL_UpdateTexture(texture.gpu(), &rect, rgba, pitch)) {
        log::error("SDL_UpdateTexture failed: {}", SDL_GetError());
        return false;
    }
    return true;
}

void Renderer2D::setTextureFilter(const Texture& texture, TextureFilter filter) const {
    if (texture.gpu() != nullptr) {
        SDL_SetTextureScaleMode(texture.gpu(), filter == TextureFilter::Linear
                                                   ? SDL_SCALEMODE_LINEAR
                                                   : SDL_SCALEMODE_NEAREST);
    }
}

std::optional<Texture> Renderer2D::createTarget(int width, int height) const {
    if (width < 1 || height < 1) {
        return std::nullopt;
    }
    if (m_renderer == nullptr) {
        return Texture(width, height, nullptr);
    }
    SDL_Texture* gpu = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_ABGR8888,
                                         SDL_TEXTUREACCESS_TARGET, width, height);
    if (gpu == nullptr) {
        log::error("Cannot make a texture to draw into: {}", SDL_GetError());
        return std::nullopt;
    }
    SDL_SetTextureScaleMode(gpu, SDL_SCALEMODE_NEAREST);
    SDL_SetTextureBlendMode(gpu, SDL_BLENDMODE_BLEND);
    SDL_Texture* before = SDL_GetRenderTarget(m_renderer);
    SDL_SetRenderTarget(m_renderer, gpu);
    SDL_SetRenderDrawColor(m_renderer, 0, 0, 0, 0);
    SDL_RenderClear(m_renderer);
    SDL_SetRenderTarget(m_renderer, before);
    return Texture(width, height, gpu);
}

bool Renderer2D::beginTarget(const Texture& target, std::optional<Color> clear,
                             const CameraView& camera) {
    if (m_target) {
        log::error("beginTarget: end the other target first");
        return false;
    }
    if (target.gpu() != nullptr) {
        const auto access =
            SDL_GetNumberProperty(SDL_GetTextureProperties(target.gpu()),
                                  SDL_PROP_TEXTURE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
        if (access != SDL_TEXTUREACCESS_TARGET) {
            log::error("beginTarget: only textures from createTarget() can be drawn into");
            return false;
        }
    }
    m_target.emplace(Suspended{target.gpu(), clear, m_camera, m_output, std::move(m_frame),
                               std::move(m_geometry), std::move(m_shaderUses), m_shader});
    m_frame.clear();
    m_geometry.clear();
    m_shaderUses.clear();
    m_shader = -1;
    m_camera = camera;
    m_output = {static_cast<float>(target.width()), static_cast<float>(target.height())};
    return true;
}

void Renderer2D::endTarget() {
    if (!m_target) {
        return;
    }
    sortByLayer(m_frame);
    if (m_renderer != nullptr && m_target->gpu != nullptr) {
        SDL_SetRenderTarget(m_renderer, m_target->gpu);
        if (const auto& clear = m_target->clear) {
            SDL_SetRenderDrawColorFloat(m_renderer, clear->r, clear->g, clear->b, clear->a);
            SDL_RenderClear(m_renderer);
        }
        drawCommands();
        SDL_SetRenderTarget(m_renderer, nullptr);
        if (m_shading) {
            m_shading->recycle(); // changing the target sent everything on its way
        }
    }
    m_lastTarget.swap(m_frame);
    m_frame = std::move(m_target->frame);
    m_geometry = std::move(m_target->geometry);
    m_shaderUses = std::move(m_target->shaderUses);
    m_shader = m_target->shader;
    m_camera = m_target->camera;
    m_output = m_target->output;
    m_target.reset();
}

std::optional<ImageData> Renderer2D::readTarget(const Texture& target) const {
    if (m_renderer == nullptr || target.gpu() == nullptr) {
        return std::nullopt;
    }
    SDL_Texture* before = SDL_GetRenderTarget(m_renderer);
    SDL_Surface* read = nullptr;
    if (SDL_SetRenderTarget(m_renderer, target.gpu())) {
        read = SDL_RenderReadPixels(m_renderer, nullptr);
        SDL_SetRenderTarget(m_renderer, before);
    }
    SDL_Surface* rgba =
        read != nullptr ? SDL_ConvertSurface(read, SDL_PIXELFORMAT_ABGR8888) : nullptr;
    SDL_DestroySurface(read);
    if (rgba == nullptr) {
        log::error("Cannot read a target: {}", SDL_GetError());
        return std::nullopt;
    }
    ImageData image;
    image.width = rgba->w;
    image.height = rgba->h;
    const auto row = static_cast<std::size_t>(rgba->w) * 4;
    image.rgba.reserve(row * static_cast<std::size_t>(rgba->h));
    for (int y = 0; y < rgba->h; ++y) {
        const auto* from = static_cast<const std::uint8_t*>(rgba->pixels) +
                           static_cast<std::size_t>(y) * static_cast<std::size_t>(rgba->pitch);
        image.rgba.insert(image.rgba.end(), from, from + row);
    }
    SDL_DestroySurface(rgba);
    return image;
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
    m_shaderUses.clear();
    m_shader = -1;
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
    record(cmd);
}

void Renderer2D::drawScreenRect(Rect pixels, Color color, int layer, bool outline) {
    DrawCommand cmd;
    cmd.dest = pixels;
    cmd.color = color;
    cmd.layer = layer;
    cmd.outline = outline;
    record(cmd);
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
    record(cmd);
}

void Renderer2D::draw(DrawCommand command) {
    command.geometry = -1;
    command.particles = -1;
    record(command);
}

void Renderer2D::record(DrawCommand command) {
    command.shader = m_shader;
    m_frame.push_back(command);
}

detail::Shading2D* Renderer2D::shading() {
    if (!m_shadingTried && m_renderer != nullptr) {
        m_shadingTried = true;
        m_shading = detail::Shading2D::create(m_renderer, m_device);
        if (!m_shading) {
            log::warn("2D shaders have no effect with the '{}' renderer; a game asks for one that "
                      "takes them with \"gpu\": true",
                      SDL_GetRendererName(m_renderer));
        }
    }
    return m_shading.get();
}

bool Renderer2D::drawsShaders() {
    return shading() != nullptr;
}

std::optional<Shader2D> Renderer2D::createShader(std::string_view source, std::string_view name) {
    auto text = detail::readShader2D(source, name);
    if (!text) {
        return std::nullopt;
    }
    auto program = std::make_shared<detail::ShaderProgram2D>();
    program->text = std::move(*text);
    if (detail::Shading2D* shading2D = shading()) {
        if (!shading2D->compile(*program)) {
            return std::nullopt;
        }
    } else {
#ifndef __EMSCRIPTEN__
        // Mistakes should show in tests, which have no graphics card.
        if (!detail::compileFragment(detail::vulkanFragment(program->text), name)) {
            return std::nullopt;
        }
#endif
    }
    return Shader2D(std::move(program));
}

void Renderer2D::setShader(const Shader2D& shader, std::span<const float> values,
                           std::span<const Texture* const> textures) {
    if (!shader.program()) {
        m_shader = -1;
        return;
    }
    // Entities that share a look mostly come one after another, or take turns with a few others.
    constexpr std::size_t kLook = 8;
    const std::size_t count = m_shaderUses.size();
    for (std::size_t i = count; i > (count > kLook ? count - kLook : 0); --i) {
        const ShaderUse2D& use = m_shaderUses[i - 1];
        if (use.shader.program() == shader.program() &&
            std::equal(values.begin(), values.end(), use.values.begin(), use.values.end()) &&
            std::equal(textures.begin(), textures.end(), use.textures.begin(),
                       use.textures.end())) {
            m_shader = static_cast<int>(i - 1);
            return;
        }
    }
    m_shader = static_cast<int>(count);
    m_shaderUses.push_back(
        {shader, {values.begin(), values.end()}, {textures.begin(), textures.end()}});
}

void Renderer2D::drawScreenGeometry(const Texture* texture, std::span<const Vertex2D> vertices,
                                    std::span<const int> indices, Vec2 translation,
                                    std::optional<Rect> clip, int layer, Blend2D blend) {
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
    cmd.blend = blend;
    cmd.geometry = static_cast<int>(m_geometry.size());
    if (clip) {
        cmd.clipped = true;
        cmd.clip = *clip;
    }
    m_geometry.push_back(std::move(mesh));
    record(cmd);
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
    cmd.blend = batch.additive ? Blend2D::Add : Blend2D::Alpha;
    cmd.particles = static_cast<int>(m_particleBatches.size());
    m_particleBatches.push_back(std::move(batch));
    m_frame.push_back(cmd);
}

std::vector<ParticleInstance> Renderer2D::readParticles(const ParticleStorage& storage) {
    return m_particles ? m_particles->read(storage) : std::vector<ParticleInstance>{};
}

void Renderer2D::endFrame() {
    if (m_target) {
        log::error("endFrame: a target was left open");
        endTarget();
    }
    sortByLayer(m_frame);
    submit();
    m_lastFrame.swap(m_frame);
    m_frame.clear();
    m_lastGeometry.swap(m_geometry);
    m_geometry.clear();
    m_lastShaderUses.swap(m_shaderUses);
    m_shaderUses.clear();
    m_shader = -1;
    m_particleBatches.clear();
}

namespace {

SDL_BlendMode blendMode(Blend2D blend) {
    switch (blend) {
    case Blend2D::Add:
        return SDL_BLENDMODE_ADD;
    case Blend2D::Replace:
        return SDL_BLENDMODE_NONE;
    case Blend2D::Alpha:
        break;
    }
    return SDL_BLENDMODE_BLEND;
}

void verticesOf(const Geometry2D& mesh, std::vector<SDL_Vertex>& vertices) {
    vertices.resize(mesh.vertices.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        const Vertex2D& v = mesh.vertices[i];
        vertices[i] = SDL_Vertex{{v.position.x, v.position.y},
                                 {v.color.r, v.color.g, v.color.b, v.color.a},
                                 {v.uv.x, v.uv.y}};
    }
}

/// In degrees, clockwise, as SDL wants it; ours is counter-clockwise with Y up.
/// Rounded, because a quarter turn in float radians is not quite 90 degrees, and only
/// exact quarter turns keep every pixel in the software renderer.
double turnOf(const DrawCommand& cmd) {
    const double turn = -static_cast<double>(cmd.rotation) * 180.0 / 3.14159265358979323846;
    return std::round(turn * 1e4) / 1e4;
}

/// The corners of a quad, for kQuad: what SDL_RenderTextureRotated would draw.
void verticesOf(const DrawCommand& cmd, Vec2 imageSize, std::vector<SDL_Vertex>& vertices) {
    const Vec2 center{cmd.dest.x + cmd.dest.w * 0.5f, cmd.dest.y + cmd.dest.h * 0.5f};
    const auto turn = static_cast<float>(turnOf(cmd) * 3.14159265358979323846 / 180.0);
    const float cosine = std::cos(turn);
    const float sine = std::sin(turn);
    vertices.clear();
    for (const Vec2 corner : {Vec2{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}}) {
        const float x = (corner.x - 0.5f) * cmd.dest.w;
        const float y = (corner.y - 0.5f) * cmd.dest.h;
        const float u = cmd.flipX ? 1.0f - corner.x : corner.x;
        const float v = cmd.flipY ? 1.0f - corner.y : corner.y;
        vertices.push_back({{center.x + x * cosine - y * sine, center.y + x * sine + y * cosine},
                            {cmd.color.r, cmd.color.g, cmd.color.b, cmd.color.a},
                            {(cmd.source.x + u * cmd.source.w) / imageSize.x,
                             (cmd.source.y + v * cmd.source.h) / imageSize.y}});
    }
}
constexpr std::array<int, 6> kQuad{0, 1, 2, 0, 2, 3};

void drawGeometry(SDL_Renderer* renderer, SDL_Texture* gpu, const DrawCommand& cmd,
                  const Geometry2D& mesh, std::vector<SDL_Vertex>& vertices) {
    verticesOf(mesh, vertices);
    const SDL_BlendMode blend = blendMode(cmd.blend);
    if (gpu != nullptr) {
        SDL_SetTextureColorModFloat(gpu, 1.0f, 1.0f, 1.0f);
        SDL_SetTextureAlphaModFloat(gpu, 1.0f);
        SDL_SetTextureBlendMode(gpu, blend);
    }
    SDL_SetRenderDrawBlendMode(renderer, blend);
    SDL_RenderGeometry(renderer, gpu, vertices.data(), static_cast<int>(vertices.size()),
                       mesh.indices.data(), static_cast<int>(mesh.indices.size()));
}

} // namespace

void Renderer2D::drawCommands() {
    const ProfileScope scope("2D commands");
    if (m_particles && !m_target) {
        m_particles->beginFrame();
    }
    std::vector<SDL_Vertex> vertices;
    std::optional<Rect> clip; // as SDL has it now
    const auto clipTo = [this, &clip](const DrawCommand& cmd) {
        const std::optional<Rect> wanted = cmd.clipped ? std::optional(cmd.clip) : std::nullopt;
        if (wanted == clip) {
            return;
        }
        clip = wanted;
        if (!clip) {
            SDL_SetRenderClipRect(m_renderer, nullptr);
            return;
        }
        const SDL_Rect rect{static_cast<int>(clip->x), static_cast<int>(clip->y),
                            static_cast<int>(clip->w), static_cast<int>(clip->h)};
        SDL_SetRenderClipRect(m_renderer, &rect);
    };
    // Shaders that are not drawn with leave everything as it is.
    detail::Shading2D* const shading2D = m_shaderUses.empty() ? nullptr : shading();
    detail::ShadingView2D view{{0.0f, 0.0f, m_output.x, m_output.y}, !m_target, m_shaderTime};
    if (!m_target && m_viewport) {
        view.area.x = std::floor(m_viewport->x);
        view.area.y = std::floor(m_viewport->y);
    }
    for (const DrawCommand& cmd : m_frame) {
        SDL_Texture* gpu = cmd.texture != nullptr ? cmd.texture->gpu() : nullptr;
        if (shading2D != nullptr) {
            const ShaderUse2D* use =
                cmd.shader >= 0 && cmd.particles < 0 && !(gpu == nullptr && cmd.outline)
                    ? &m_shaderUses[static_cast<std::size_t>(cmd.shader)]
                    : nullptr;
            if (use == nullptr || !use->shader.program()->draws()) {
                shading2D->unbind();
            } else {
                detail::Shading2D::Draw draw{
                    use, gpu, {1.0f, 1.0f}, cmd.source, blendMode(cmd.blend), std::nullopt};
                if (gpu == nullptr) {
                    draw.texture = gpu = shading2D->whitePixel();
                    draw.source = {0.0f, 0.0f, 1.0f, 1.0f};
                } else {
                    draw.imageSize = {static_cast<float>(cmd.texture->width()),
                                      static_cast<float>(cmd.texture->height())};
                }
                if (cmd.geometry >= 0) {
                    draw.source = {0.0f, 0.0f, draw.imageSize.x, draw.imageSize.y};
                }
                if (!shading2D->bind(draw, view)) {
                    if (cmd.clipped) {
                        draw.clip = cmd.clip;
                    }
                    if (cmd.geometry >= 0) {
                        const Geometry2D& mesh = m_geometry[static_cast<std::size_t>(cmd.geometry)];
                        verticesOf(mesh, vertices);
                        shading2D->drawTriangles(draw, view, vertices, mesh.indices);
                    } else {
                        DrawCommand quad = cmd;
                        quad.source = draw.source;
                        verticesOf(quad, draw.imageSize, vertices);
                        shading2D->drawTriangles(draw, view, vertices, kQuad);
                    }
                    continue;
                }
            }
        }
        if (cmd.particles >= 0) {
            clipTo(DrawCommand{});
            if (m_particles && !m_target) { // they are simulated once a frame, for the window
                m_particles->draw(m_particleBatches[static_cast<std::size_t>(cmd.particles)], gpu,
                                  m_camera, m_output, m_timer.get());
            }
            continue;
        }
        clipTo(cmd);
        if (cmd.geometry >= 0) {
            drawGeometry(m_renderer, gpu, cmd, m_geometry[static_cast<std::size_t>(cmd.geometry)],
                         vertices);
            continue;
        }
        const SDL_FRect dst{cmd.dest.x, cmd.dest.y, cmd.dest.w, cmd.dest.h};
        if (gpu == nullptr) {
            SDL_SetRenderDrawBlendMode(m_renderer, blendMode(cmd.blend));
            SDL_SetRenderDrawColorFloat(m_renderer, cmd.color.r, cmd.color.g, cmd.color.b,
                                        cmd.color.a);
            if (cmd.outline) {
                SDL_RenderRect(m_renderer, &dst);
            } else {
                SDL_RenderFillRect(m_renderer, &dst);
            }
            continue;
        }
        SDL_SetTextureColorModFloat(gpu, cmd.color.r, cmd.color.g, cmd.color.b);
        SDL_SetTextureAlphaModFloat(gpu, cmd.color.a);
        SDL_SetTextureBlendMode(gpu, blendMode(cmd.blend));
        const Rect source = cmd.texture != nullptr && cmd.texture->gpu() != nullptr
                                ? cmd.source
                                : Rect{0.0f, 0.0f, 1.0f, 1.0f}; // the white pixel
        const SDL_FRect src{source.x, source.y, source.w, source.h};
        SDL_RenderTextureRotated(
            m_renderer, gpu, &src, &dst, turnOf(cmd), nullptr,
            static_cast<SDL_FlipMode>((cmd.flipX ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE) |
                                      (cmd.flipY ? SDL_FLIP_VERTICAL : SDL_FLIP_NONE)));
    }
    if (shading2D != nullptr) {
        shading2D->unbind();
    }
    if (clip) {
        SDL_SetRenderClipRect(m_renderer, nullptr);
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
        const std::uint64_t before = SDL_GetTicksNS();
        SDL_RenderPresent(m_renderer);
        m_presentSeconds = static_cast<double>(SDL_GetTicksNS() - before) * 1e-9;
    }
    if (m_shading) {
        m_shading->recycle();
    }
    if (m_timer) {
        // SDL's renderer submits its work by itself, with the wait for the window's next image.
        m_timer->mark("2D and present", true);
        m_timer->endFrame();
    }
}

} // namespace splitter
