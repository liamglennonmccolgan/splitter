#pragma once

#include "splitter/core/Math.hpp"
#include "splitter/render/Texture.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

struct SDL_Window;
struct SDL_Renderer;

namespace splitter {

/// What the camera sees this frame.
struct CameraView {
    Vec2 center;
    float viewHeight = 12.0f;
    Color clearColor{0.1f, 0.1f, 0.12f, 1.0f};
};

/// One quad, already in screen pixels (origin top-left, Y down).
struct DrawCommand {
    const Texture* texture = nullptr; ///< null draws a solid rectangle
    Rect source;                      ///< pixels in the texture
    Rect dest;                        ///< pixels on screen, snapped to whole pixels
    float rotation = 0.0f;            ///< radians, counter-clockwise in world space
    Color color;
    bool flipX = false;
    int layer = 0;
};

/// Batches 2D quads and draws them with SDL's renderer.
///
/// Without a window it still records every command (see commands()), so
/// headless tests can check what would be drawn.
class Renderer2D {
public:
    Renderer2D() = default;
    ~Renderer2D();
    Renderer2D(const Renderer2D&) = delete;
    Renderer2D& operator=(const Renderer2D&) = delete;

    /// Attaches to a window. Pass nullptr to run headless (records only).
    bool init(SDL_Window* window, bool vsync = true);
    void shutdown();
    [[nodiscard]] bool hasDevice() const { return m_renderer != nullptr; }
    /// Output size used when headless (default 1280x720).
    void setHeadlessSize(int width, int height);

    /// Decodes a PNG and uploads it. Works headless (no GPU texture is made).
    [[nodiscard]] std::optional<Texture> loadTexture(std::string_view pngBytes) const;
    /// Uploads tightly packed RGBA8 pixels.
    [[nodiscard]] std::optional<Texture> createTexture(const unsigned char* rgba, int width,
                                                       int height) const;

    void beginFrame(const CameraView& camera);
    /// Draws a quad whose `pivot` point sits at `position` (all in world units).
    void drawQuad(const Texture* texture, Rect source, Vec2 position, Vec2 size, Vec2 pivot,
                  float rotation, Color color, bool flipX, int layer);
    /// Sorts by layer, draws, and presents.
    void endFrame();

    /// Commands recorded in the last finished frame, in draw order.
    [[nodiscard]] const std::vector<DrawCommand>& commands() const { return m_lastFrame; }

    /// Output size in pixels.
    [[nodiscard]] Vec2 outputSize() const { return m_output; }
    [[nodiscard]] const CameraView& camera() const { return m_camera; }
    /// Pixels per world unit for the current camera and output size.
    [[nodiscard]] float pixelsPerUnit() const;
    [[nodiscard]] Vec2 worldToScreen(Vec2 world) const;
    [[nodiscard]] Vec2 screenToWorld(Vec2 screen) const;
    /// The world-space rectangle visible this frame (x, y = bottom-left).
    [[nodiscard]] Rect visibleWorld() const;

private:
    void submit();

    SDL_Renderer* m_renderer = nullptr;
    CameraView m_camera;
    Vec2 m_output{1280.0f, 720.0f};
    std::vector<DrawCommand> m_frame;
    std::vector<DrawCommand> m_lastFrame;
};

} // namespace splitter
