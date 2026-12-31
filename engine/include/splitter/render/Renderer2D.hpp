#pragma once

#include "splitter/core/Math.hpp"
#include "splitter/core/Profiler.hpp"
#include "splitter/render/ParticleBatch.hpp"
#include "splitter/render/Shader2D.hpp"
#include "splitter/render/Texture.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Window;
struct SDL_Renderer;
struct SDL_GPUDevice;

namespace splitter {

namespace detail {
class ParticleLayers2D;
class GpuTimer;
class Shading2D;
} // namespace detail

/// What the camera sees this frame.
struct CameraView {
    Vec2 center;
    float viewHeight = 12.0f;
    Color clearColor{0.1f, 0.1f, 0.12f, 1.0f};
};

/// How a draw combines with what is underneath.
enum class Blend2D : std::uint8_t {
    Alpha,   ///< cover it, as far as the colour's alpha says
    Add,     ///< add to it: glows, sparks
    Replace, ///< overwrite it, alpha too: to clear or punch holes in a target
};

/// How a texture looks when it is drawn larger or smaller than it is.
enum class TextureFilter : std::uint8_t { Nearest, Linear };

/// One quad, already in screen pixels (origin top-left, Y down).
struct DrawCommand {
    const Texture* texture = nullptr; ///< null draws a solid rectangle
    Rect source;                      ///< pixels in the texture
    Rect dest;                        ///< pixels on screen, snapped to whole pixels
    float rotation = 0.0f;            ///< radians, counter-clockwise in world space
    Color color;
    bool flipX = false;
    bool flipY = false;
    int layer = 0;
    /// Draw only the rectangle's outline (solid rectangles only).
    bool outline = false;
    /// Index into geometry() for a triangle mesh (UI), or -1 for a quad.
    int geometry = -1;
    /// Index into the frame's GPU particles, or -1.
    int particles = -1;
    /// Index into shaderUses(), or -1 for none. Filled in from setShader().
    int shader = -1;
    Blend2D blend = Blend2D::Alpha;
    /// Pixels outside this rectangle are not drawn (when `clipped`).
    bool clipped = false;
    Rect clip;
};

/// A vertex of screen-space triangle geometry (pixels, origin top-left).
struct Vertex2D {
    Vec2 position;
    Color color;
    Vec2 uv; ///< texture coordinates, 0 to 1
};

/// Triangles recorded by drawScreenGeometry, stored per frame.
struct Geometry2D {
    std::vector<Vertex2D> vertices;
    std::vector<int> indices;
};

/// Batches 2D quads and draws them with SDL's renderer.
///
/// Without a window it still records every command (see commands()), so
/// headless tests can check what would be drawn.
class Renderer2D {
public:
    Renderer2D();
    ~Renderer2D();
    Renderer2D(const Renderer2D&) = delete;
    Renderer2D& operator=(const Renderer2D&) = delete;

    /// Attaches to a window. Pass nullptr to run headless (records only).
    /// With `useGpu`, it first tries the SDL GPU API (Vulkan, Direct3D 12,
    /// Metal), which 3D needs; if that fails it falls back to SDL's usual renderer.
    bool init(SDL_Window* window, bool vsync = true, bool useGpu = false);
    /// Runs on the GPU without a window, so that only targets show what is drawn (readTarget).
    /// For tests and tools. False without a GPU device.
    bool initOffscreen();
    void shutdown();
    [[nodiscard]] bool hasDevice() const { return m_renderer != nullptr; }
    /// The SDL renderer, or nullptr when headless. For engine modules only.
    [[nodiscard]] SDL_Renderer* sdlRenderer() const { return m_renderer; }
    /// The GPU device under the SDL renderer, if init() was asked to use one
    /// and it worked. For engine modules (Renderer3D) only.
    [[nodiscard]] SDL_GPUDevice* gpuDevice() const { return m_device; }

    /// Times each GPU pass of later frames, 2D and 3D, until turned off. Each
    /// pass is then submitted by itself, which costs a little. Does nothing
    /// without a gpuDevice().
    void setGpuTiming(bool on);
    /// The passes of every frame the GPU finished since the last call.
    [[nodiscard]] std::vector<std::vector<GpuPassTime>> takeGpuTimes();
    /// How long the last frame waited for the screen, or for the GPU if that was behind.
    [[nodiscard]] double presentSeconds() const { return m_presentSeconds; }
    /// For engine modules: nullptr unless timing.
    [[nodiscard]] detail::GpuTimer* gpuTimer() const { return m_timer.get(); }

    /// Called every frame after clearing and before 2D commands, so 3D can
    /// draw underneath sprites and UI.
    void setUnderlay(std::function<void()> underlay) { m_underlay = std::move(underlay); }
    /// Called every frame after the 2D commands, with the viewport reset to the
    /// whole window, right before the screenshot and present. Tools (the editor)
    /// draw their UI here, so screenshots include it.
    void setOverlay(std::function<void()> overlay) { m_overlay = std::move(overlay); }
    /// Output size used when headless (default 1280x720).
    void setHeadlessSize(int width, int height);
    /// Draws the world (2D and 3D) into this rectangle of the window, in pixels,
    /// instead of the whole window. outputSize(), screen rectangles, and the
    /// 3D renderer then measure from the rectangle's top-left corner. The
    /// editor uses this for its scene view. nullopt restores the whole window.
    void setViewport(std::optional<Rect> pixels) { m_viewport = pixels; }
    [[nodiscard]] const std::optional<Rect>& viewport() const { return m_viewport; }

    /// Uploads a PNG, JPEG, or KTX2 file; KTX2 stays compressed if the GPU can
    /// sample it. Works headless (no GPU texture is made).
    [[nodiscard]] std::optional<Texture> loadTexture(std::string_view bytes) const;
    /// Uploads tightly packed RGBA8 pixels.
    [[nodiscard]] std::optional<Texture> createTexture(const unsigned char* rgba, int width,
                                                       int height) const;
    /// The widest and tallest a texture may be: 8192 on some phones, 16384 on most computers.
    /// For packing atlases.
    [[nodiscard]] int maxTextureSize() const;
    /// Replaces a part of a texture from createTexture(), in texture pixels, with RGBA8 pixels
    /// whose rows start `pitch` bytes apart. For atlases that fill up as they are used.
    bool updateTexture(const Texture& texture, Rect area, const unsigned char* rgba,
                       int pitch) const;
    /// Textures start out as Nearest, which keeps pixel art crisp.
    void setTextureFilter(const Texture& texture, TextureFilter filter) const;

    /// Makes a texture to draw into (see beginTarget), clear to begin with. For minimaps,
    /// mirrors, pictures that are costly to draw and seldom change, and interfaces that redraw
    /// only what changed. Its pixels are lost with the graphics device (see
    /// SDL_EVENT_RENDER_TARGETS_RESET), so be ready to draw them again.
    [[nodiscard]] std::optional<Texture> createTarget(int width, int height) const;
    /// Everything drawn until endTarget() goes into `target`, on top of what is there from
    /// before, unless `clear` wipes it first. Positions are pixels of the target; with a
    /// `camera`, drawQuad() works too. Fine at any time, inside a frame or between two, but not
    /// inside itself. GPU particles are left out. False if the texture did not come from
    /// createTarget().
    bool beginTarget(const Texture& target, std::optional<Color> clear = std::nullopt,
                     const CameraView& camera = {});
    /// Draws it all, sorted by layer. The textures used may be changed or freed afterwards.
    void endTarget();
    [[nodiscard]] bool drawingToTarget() const { return m_target.has_value(); }
    /// The pixels of a target. Slow: for screenshots, tests, and tools. nullopt when headless.
    [[nodiscard]] std::optional<ImageData> readTarget(const Texture& target) const;

    /// Compiles a shader for setShader() from GLSL (see Shader2D). `name` is its file, for error
    /// messages, which are logged. Checks it even where it cannot be drawn with.
    [[nodiscard]] std::optional<Shader2D> createShader(std::string_view source,
                                                       std::string_view name);
    /// Whether shaders have an effect. They need the GPU device (`useGpu` in init()) or, on the web
    /// and on phones without one, OpenGL ES 3. Elsewhere things are drawn as if without shader.
    [[nodiscard]] bool drawsShaders();
    /// What is drawn from now on goes through `shader`, until resetShader() or the end of the
    /// frame or target: pictures, rectangles, text, and geometry, but not outlines and
    /// particles. `values` are the numbers of its parameters() in a row (see Shader2D::pack),
    /// `textures` go with its textures(). What is missing at the end has its initial
    /// value; a texture without one is white. Draws with the same shader, settings, and picture in
    /// a row are one draw call.
    void setShader(const Shader2D& shader, std::span<const float> values = {},
                   std::span<const Texture* const> textures = {});
    void resetShader() { m_shader = -1; }
    /// What `time` is in shaders, in seconds.
    void setShaderTime(float seconds) { m_shaderTime = seconds; }

    void beginFrame(const CameraView& camera);
    /// Draws a quad whose `pivot` point sits at `position` (all in world units).
    void drawQuad(const Texture* texture, Rect source, Vec2 position, Vec2 size, Vec2 pivot,
                  float rotation, Color color, bool flipX, int layer);
    /// Draws a rectangle in screen pixels (origin top-left), unaffected by the
    /// camera: for UI, HUDs, and selection boxes. Use a high layer to draw on top.
    void drawScreenRect(Rect pixels, Color color, int layer = 1000, bool outline = false);
    /// Draws part of a texture (`source`, in texture pixels) into a rectangle in
    /// screen pixels, tinted by `color`, unaffected by the camera. Text uses it.
    void drawScreenImage(const Texture* texture, Rect source, Rect pixels, Color color,
                         int layer = 1000);
    /// Draws a command as it stands, for what the functions here have no parameters for
    /// (clipping or turning an image, blending). Its `geometry` and `particles` are ignored.
    void draw(DrawCommand command);
    /// Draws indexed triangles in screen pixels, offset by `translation`,
    /// optionally clipped to `clip`. Vertex colours use straight alpha and
    /// multiply the texture.
    /// The game UI and 2D particles use it.
    void drawScreenGeometry(const Texture* texture, std::span<const Vertex2D> vertices,
                            std::span<const int> indices, Vec2 translation,
                            std::optional<Rect> clip, int layer, Blend2D blend = Blend2D::Alpha);
    /// Whether drawParticles() works: needs a GPU device (gpuDevice()). The first
    /// call compiles the shaders for it.
    [[nodiscard]] bool simulatesParticles();
    /// Simulates and draws particles that live on the GPU, in world units.
    /// `texture` must be set; the batch's own is for Renderer3D.
    void drawParticles(const Texture* texture, ParticleBatch3D batch, int layer);
    /// The particles of one simulation as last drawn. Slow: for tests and tools.
    [[nodiscard]] std::vector<ParticleInstance> readParticles(const ParticleStorage& storage);
    /// Saves the next presented frame (3D and 2D together) to a PNG file.
    /// Does nothing when headless.
    void requestScreenshot(std::string path) { m_screenshotPath = std::move(path); }
    /// Sorts by layer, draws, and presents.
    void endFrame();

    /// Commands recorded in the last finished frame, in draw order.
    [[nodiscard]] const std::vector<DrawCommand>& commands() const { return m_lastFrame; }
    /// Meshes the last frame's geometry commands refer to.
    [[nodiscard]] const std::vector<Geometry2D>& geometry() const { return m_lastGeometry; }
    /// The shaders and settings the last frame's commands refer to.
    [[nodiscard]] const std::vector<ShaderUse2D>& shaderUses() const { return m_lastShaderUses; }
    /// Commands of the last target finished with endTarget(), in draw order.
    [[nodiscard]] const std::vector<DrawCommand>& targetCommands() const { return m_lastTarget; }

    /// Output size in pixels.
    [[nodiscard]] Vec2 outputSize() const { return m_output; }
    /// Pixels per interface pixel: what HUDs, menus, and on-screen controls are measured in
    /// (see Game::uiScale).
    void setUiScale(float scale) { m_uiScale = scale; }
    [[nodiscard]] float uiScale() const { return m_uiScale; }
    /// The part of the output, in pixels, without notches. nullopt is all of it.
    void setSafeArea(std::optional<Rect> pixels) { m_safeArea = pixels; }
    [[nodiscard]] Rect safeArea() const {
        return m_safeArea.value_or(Rect{0.0f, 0.0f, m_output.x, m_output.y});
    }
    [[nodiscard]] const CameraView& camera() const { return m_camera; }
    /// Pixels per world unit for the current camera and output size.
    [[nodiscard]] float pixelsPerUnit() const;
    [[nodiscard]] Vec2 worldToScreen(Vec2 world) const;
    [[nodiscard]] Vec2 screenToWorld(Vec2 screen) const;
    /// The world-space rectangle visible this frame (x, y = bottom-left).
    [[nodiscard]] Rect visibleWorld() const;

private:
    [[nodiscard]] std::optional<Texture> createCompressedTexture(const ImageData& image) const;
    void submit();
    void drawCommands();
    void record(DrawCommand command);
    [[nodiscard]] detail::Shading2D* shading();

    SDL_Renderer* m_renderer = nullptr;
    SDL_GPUDevice* m_device = nullptr;
    std::unique_ptr<detail::GpuTimer> m_timer;
    std::function<void()> m_underlay;
    std::function<void()> m_overlay;
    std::optional<Rect> m_viewport;
    std::string m_screenshotPath;
    CameraView m_camera;
    Vec2 m_output{1280.0f, 720.0f};
    float m_uiScale = 1.0f;
    double m_presentSeconds = 0.0;
    std::optional<Rect> m_safeArea;
    std::unique_ptr<detail::ParticleLayers2D> m_particles;
    bool m_particlesTried = false;
    std::vector<ParticleBatch3D> m_particleBatches;
    std::vector<DrawCommand> m_frame;
    std::vector<DrawCommand> m_lastFrame;
    std::vector<Geometry2D> m_geometry;
    std::vector<Geometry2D> m_lastGeometry;
    std::vector<DrawCommand> m_lastTarget;
    std::unique_ptr<detail::Shading2D> m_shading;
    bool m_shadingTried = false;
    float m_shaderTime = 0.0f;
    int m_shader = -1; ///< what setShader() chose
    std::vector<ShaderUse2D> m_shaderUses;
    std::vector<ShaderUse2D> m_lastShaderUses;
    /// The frame that waits while a target is being drawn.
    struct Suspended {
        SDL_Texture* gpu = nullptr;
        std::optional<Color> clear;
        CameraView camera;
        Vec2 output;
        std::vector<DrawCommand> frame;
        std::vector<Geometry2D> geometry;
        std::vector<ShaderUse2D> shaderUses;
        int shader = -1;
    };
    std::optional<Suspended> m_target;
};

} // namespace splitter
