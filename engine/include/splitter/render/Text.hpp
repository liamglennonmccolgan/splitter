#pragma once

#include "splitter/core/Math.hpp"
#include "splitter/core/Math3D.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class AssetManager;
class Localization;
class World;
class Renderer2D;
class Texture;

/// How lines of text line up with each other and with their anchor point.
enum class TextAlign { Left, Center, Right };

/// Reads "left", "center" or "right" (anything else is Left).
TextAlign parseTextAlign(std::string_view name);

/// How to draw a piece of text. Sizes are in pixels.
struct TextStyle {
    /// Asset path of a TTF or OTF font. Empty uses the built-in font (Inter).
    std::string font;
    /// Font size in pixels (roughly the height of a capital letter plus accents).
    float size = 24.0f;
    Color color;
    TextAlign align = TextAlign::Left;
    /// Wraps lines longer than this many pixels at word boundaries. 0 never wraps.
    float wrapWidth = 0.0f;
};

/// Shapes and rasterizes text with SDL_ttf (FreeType and HarfBuzz), so any
/// script and language lays out correctly, and draws it through Renderer2D.
///
/// Each distinct string, font, size, and wrap width is rasterized once and
/// cached while it keeps being drawn; colour is applied when drawing, so
/// changing it costs nothing. Fonts hot-reload when their files change.
/// Headless runs measure text exactly but create no GPU textures.
class TextRenderer {
public:
    TextRenderer(AssetManager& assets, Renderer2D& renderer);
    ~TextRenderer();
    TextRenderer(const TextRenderer&) = delete;
    TextRenderer& operator=(const TextRenderer&) = delete;

    /// Fonts (asset paths) to look in, in this order, for letters that a text's own font lacks.
    /// One is read when a text first needs it. `language` (such as "ja") picks between the
    /// shapes that some fonts have for the same letter in different languages.
    void setFallbackFonts(std::vector<std::string> fonts, std::string_view language = {});

    /// Size of the text's bounding box in pixels, or {0, 0} if the font cannot be loaded.
    [[nodiscard]] Vec2 measure(std::string_view text, const TextStyle& style);

    /// Draws text in screen pixels (origin top-left). `pivot` picks the point of
    /// the text's box placed at `position`: {0, 0} = top-left, {0.5, 0.5} = centre.
    void drawScreen(std::string_view text, Vec2 position, Vec2 pivot, const TextStyle& style,
                    int layer = 1000);

    /// Draws text in the 2D world. `worldSize` is the font size in world units;
    /// the text is rasterized at the matching pixel size so it stays sharp at
    /// any zoom. `pivot` is in [0, 1] with {0, 0} = bottom-left, like Sprite.
    void drawWorld(std::string_view text, Vec2 position, Vec2 pivot, float worldSize,
                   float wrapWidthWorld, const TextStyle& style, float rotation, int layer);

    /// The rasterized text, for callers that place it themselves. Owned by the
    /// cache; valid until the next endFrame() in which it was not used.
    const Texture* rasterize(std::string_view text, const TextStyle& style);

    /// Drops cached text not drawn this frame or the one before. Call once per frame.
    void endFrame();

    /// Forgets every rasterized text, for when the graphics device has lost its textures.
    void clearCache();

    /// The renderer this draws through.
    [[nodiscard]] Renderer2D& renderer();

    /// Number of cached rasterized strings (for tests and stats).
    [[nodiscard]] std::size_t cachedCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

/// The 3D camera Label3D components are projected with.
struct TextView3D {
    Mat4 viewProjection;
    Vec3 eye;
    /// Size of the 3D output in pixels (the same as the 2D output in games).
    Vec2 viewport;
};

/// Draws every Text (2D world), ScreenText (screen), and, when `view3D` is
/// given, Label3D (3D world point) component. Call between Renderer2D's
/// beginFrame and endFrame, for example from renderWorld's overlay. `alpha`
/// blends moving entities between simulation steps like sprites. Texts with a `key` are translated
/// by `localization`, if given.
void renderText(World& world, TextRenderer& text, float alpha, const TextView3D* view3D = nullptr,
                const Localization* localization = nullptr);

} // namespace splitter
