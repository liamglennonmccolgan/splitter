#pragma once

#include "splitter/core/Math.hpp"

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

/// Makes the entity a 2D camera. The first camera found is used.
struct Camera2D {
    /// How many world units fit vertically on screen; width follows the aspect ratio.
    float viewHeight = 12.0f;
    Color clearColor{0.1f, 0.1f, 0.12f, 1.0f};
};

/// Registers Sprite, Tilemap, and Camera2D for scenes and scripts.
void registerRenderComponents(ComponentRegistry& registry);

/// Tile index at (column, row), or -1 for empty or out of range.
int tileAt(const Tilemap& map, int column, int row);

} // namespace splitter
