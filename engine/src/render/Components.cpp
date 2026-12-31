#include "splitter/render/Components.hpp"

#include "splitter/ecs/Reflection.hpp"

namespace splitter {

void registerRenderComponents(ComponentRegistry& registry) {
    registry.add<Sprite>("Sprite")
        .field("texture", &Sprite::texture)
        .field("region", &Sprite::region)
        .field("size", &Sprite::size)
        .field("pivot", &Sprite::pivot)
        .field("color", &Sprite::color)
        .field("flipX", &Sprite::flipX)
        .field("layer", &Sprite::layer);
    registry.add<SpriteBatch>("SpriteBatch")
        .field("texture", &SpriteBatch::texture)
        .field("pixelsPerUnit", &SpriteBatch::pixelsPerUnit)
        .field("sprites", &SpriteBatch::sprites)
        .field("tints", &SpriteBatch::tints)
        .field("layer", &SpriteBatch::layer);
    registry.add<Tilemap>("Tilemap")
        .field("tileset", &Tilemap::tileset)
        .field("tilePixels", &Tilemap::tilePixels)
        .field("tileSize", &Tilemap::tileSize)
        .field("palette", &Tilemap::palette)
        .field("solid", &Tilemap::solid)
        .field("rows", &Tilemap::rows)
        .field("layer", &Tilemap::layer);
    registry.add<SpriteShader>("SpriteShader")
        .field("file", &SpriteShader::file)
        .field("values", &SpriteShader::values);
    registry.add<Camera2D>("Camera2D")
        .field("viewHeight", &Camera2D::viewHeight)
        .field("clearColor", &Camera2D::clearColor);
    registry.add<Text>("Text")
        .field("text", &Text::text)
        .field("key", &Text::key)
        .field("font", &Text::font)
        .field("size", &Text::size)
        .field("color", &Text::color)
        .field("align", &Text::align)
        .field("wrapWidth", &Text::wrapWidth)
        .field("pivot", &Text::pivot)
        .field("layer", &Text::layer);
    registry.add<ScreenText>("ScreenText")
        .field("text", &ScreenText::text)
        .field("key", &ScreenText::key)
        .field("font", &ScreenText::font)
        .field("size", &ScreenText::size)
        .field("color", &ScreenText::color)
        .field("align", &ScreenText::align)
        .field("wrapWidth", &ScreenText::wrapWidth)
        .field("anchor", &ScreenText::anchor)
        .field("offset", &ScreenText::offset)
        .field("pivot", &ScreenText::pivot)
        .field("layer", &ScreenText::layer);
}

int tileAt(const Tilemap& map, int column, int row) {
    if (row < 0 || column < 0 || static_cast<std::size_t>(row) >= map.rows.size()) {
        return -1;
    }
    const std::string& line = map.rows[static_cast<std::size_t>(row)];
    if (static_cast<std::size_t>(column) >= line.size()) {
        return -1;
    }
    const auto pos = map.palette.find(line[static_cast<std::size_t>(column)]);
    return pos == std::string::npos ? -1 : static_cast<int>(pos);
}

} // namespace splitter
