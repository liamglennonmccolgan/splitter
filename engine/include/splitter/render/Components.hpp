#pragma once

#include "splitter/core/Math.hpp"
#include "splitter/ecs/NamedValues.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace splitter {

class ComponentRegistry;

/// Draws a textured (or, with no texture, solid-colored) quad at the entity's Transform2D.
struct Sprite {
    /// Asset path of the image, e.g. "textures/sprites.png". Empty draws a solid rectangle.
    std::string texture;
    /// Pixel rectangle inside the texture (origin top-left). Zero size means the whole image.
    Rect region;
    /// Size in world units.
    Vec2 size{1.0f, 1.0f};
    /// Point of the sprite placed at the transform, in [0, 1] (0,0 = bottom-left).
    Vec2 pivot{0.5f, 0.5f};
    Color color;
    bool flipX = false;
    /// Draw order: higher layers draw on top. Ties keep scene order.
    int layer = 0;
};

/// A grid of tiles written as text, one string per row, top row first:
///
///     "palette": "#=",  "rows": ["....", ".##.", "===="]
///
/// Each character's position in `palette` picks the tile from the tileset
/// (0 = first tile); any other character is empty. The entity's Transform2D
/// is the map's top-left corner.
struct Tilemap {
    std::string tileset;
    /// Width and height of one tile in the tileset image, in pixels.
    int tilePixels = 16;
    /// Size of one tile in the world, in units.
    float tileSize = 1.0f;
    std::string palette;
    /// Characters that block movement (used by gameplay kits, not the renderer).
    std::string solid;
    std::vector<std::string> rows;
    int layer = -10;
};

/// Many pictures from one texture, drawn in one go: a map whose tiles overlap, turn, or are lit
/// one by one, a crowd, bullets, a deck of cards. A Tilemap is simpler for a plain grid, and a
/// Sprite each for things with behavior of their own.
///
/// `sprites` has kSpriteValues numbers for each, drawn in this order:
///
///     x, y,                  its center, in world units from the entity
///     left, top, wide, high, its part of the texture in pixels (negative wide: mirrored)
///     turn,                  counter-clockwise, in radians
///     tint                   which of `tints` to multiply it by, from 1; 0 for none
///
/// Scripts replace the whole list: `world.set(e, "SpriteBatch", {sprites = list})`.
struct SpriteBatch {
    static constexpr std::size_t kSpriteValues = 8;

    std::string texture;
    /// How many of the texture's pixels are one world unit.
    float pixelsPerUnit = 16.0f;
    std::vector<float> sprites;
    /// Colors, as four numbers each (red, green, blue, alpha, 0 to 1).
    std::vector<float> tints;
    int layer = 0;
};

/// Draws the entity's Sprite, SpriteBatch, or Tilemap with a shader of the game's: glowing
/// outlines, dissolving, flashing when hit, other colors for the same picture. See Shader2D for how
/// to write one. Needs `"gpu": true` in game.json (3D games and the web have it anyway).
struct SpriteShader {
    /// Asset path of the GLSL file, e.g. "shaders/dissolve.frag".
    std::string file;
    /// What the shader's uniforms are, by name: numbers, or for a texture the path of an image.
    /// Those left out have the value the shader gives them.
    NamedValues values;
};

/// Makes the entity a 2D camera. The first camera found is used.
struct Camera2D {
    /// How many world units fit vertically on screen; width follows the aspect ratio.
    float viewHeight = 12.0f;
    Color clearColor{0.1f, 0.1f, 0.12f, 1.0f};
};

/// Text drawn in the 2D world at the entity's Transform2D, moving and zooming
/// with the camera (signs, speech bubbles, damage numbers).
struct Text {
    std::string text;
    /// Shows the translation with this key, if there is one, instead of `text` (see Localization).
    std::string key;
    /// Asset path of a TTF or OTF font. Empty uses the built-in font (Inter).
    std::string font;
    /// Font size in world units.
    float size = 0.5f;
    Color color;
    /// "left", "center", or "right": how wrapped lines line up.
    std::string align = "center";
    /// Wraps lines longer than this, in world units. 0 never wraps.
    float wrapWidth = 0.0f;
    /// Point of the text's box placed at the transform, in [0, 1] (0,0 = bottom-left).
    Vec2 pivot{0.5f, 0.5f};
    int layer = 10;
};

/// Text fixed to the screen (scores, labels, dialogue), unaffected by the
/// camera. Placed at `anchor` (fractions of the screen, 0,0 = top-left)
/// plus `offset` pixels, so it stays put at any resolution. Pixels are interface
/// pixels (see Game::uiScale), and a phone's notch does not cover it.
struct ScreenText {
    std::string text;
    /// Shows the translation with this key, if there is one, instead of `text` (see Localization).
    std::string key;
    std::string font;
    /// Font size in pixels.
    float size = 24.0f;
    Color color;
    std::string align = "left";
    /// Wraps lines longer than this many pixels. 0 never wraps.
    float wrapWidth = 0.0f;
    /// Where on the screen, as fractions of its size: {0,0} = top-left, {1,1} = bottom-right.
    Vec2 anchor{0.0f, 0.0f};
    /// Pixels added to the anchor point (+Y is down).
    Vec2 offset{16.0f, 16.0f};
    /// Point of the text's box placed there: {0,0} = its top-left, {1,1} = bottom-right.
    Vec2 pivot{0.0f, 0.0f};
    int layer = 1000;
};

/// Registers Sprite, SpriteBatch, Tilemap, SpriteShader, Camera2D, Text, and ScreenText for scenes
/// and scripts.
void registerRenderComponents(ComponentRegistry& registry);

/// Tile index at (column, row), or -1 for empty or out of range.
int tileAt(const Tilemap& map, int column, int row);

} // namespace splitter
