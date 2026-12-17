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
    registry.add<Tilemap>("Tilemap")
        .field("tileset", &Tilemap::tileset)
        .field("tilePixels", &Tilemap::tilePixels)
        .field("tileSize", &Tilemap::tileSize)
        .field("palette", &Tilemap::palette)
        .field("solid", &Tilemap::solid)
        .field("rows", &Tilemap::rows)
        .field("layer", &Tilemap::layer);
    registry.add<Camera2D>("Camera2D")
        .field("viewHeight", &Camera2D::viewHeight)
        .field("clearColor", &Camera2D::clearColor);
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
