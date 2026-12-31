#include "splitter/render/RenderSystem.hpp"

#include "splitter/core/Profiler.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/render/Components.hpp"
#include "splitter/render/Renderer2D.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <variant>
#include <vector>

namespace splitter {

namespace {

/// Transform blended between the previous and current simulation step.
Transform2D blended(World& world, Entity e, const Transform2D& now, float alpha) {
    Transform2D t = now;
    if (const auto* prev = world.get<PreviousTransform2D>(e)) {
        t.position = lerp(prev->position, now.position, alpha);
        t.rotation = lerp(prev->rotation, now.rotation, alpha);
    }
    return t;
}

void drawTilemap(Renderer2D& renderer, const Tilemap& map, Vec2 origin, const Texture* tileset) {
    if (map.tileSize <= 0.0f || map.tilePixels <= 0) {
        return;
    }
    const int columns = tileset != nullptr ? std::max(1, tileset->width() / map.tilePixels) : 1;
    const float ts = map.tileSize;
    const float px = static_cast<float>(map.tilePixels);

    // Only visit tiles inside the camera's view.
    const Rect view = renderer.visibleWorld();
    const int firstCol = std::max(0, static_cast<int>(std::floor((view.x - origin.x) / ts)));
    const int lastCol = static_cast<int>(std::ceil((view.x + view.w - origin.x) / ts));
    const int firstRow =
        std::max(0, static_cast<int>(std::floor((origin.y - (view.y + view.h)) / ts)));
    const int lastRow = std::min(static_cast<int>(map.rows.size()) - 1,
                                 static_cast<int>(std::ceil((origin.y - view.y) / ts)));

    for (int row = firstRow; row <= lastRow; ++row) {
        for (int col = firstCol; col <= lastCol; ++col) {
            const int tile = tileAt(map, col, row);
            if (tile < 0) {
                continue;
            }
            const Rect source{static_cast<float>(tile % columns) * px,
                              static_cast<float>(tile / columns) * px, px, px};
            const Vec2 topLeft{origin.x + static_cast<float>(col) * ts,
                               origin.y - static_cast<float>(row) * ts};
            renderer.drawQuad(tileset, source, topLeft, {ts, ts}, {0.0f, 1.0f}, 0.0f, Color{},
                              false, map.layer);
        }
    }
}

void drawBatch(Renderer2D& renderer, const SpriteBatch& batch, const Transform2D& t,
               const Texture* texture) {
    if (batch.pixelsPerUnit <= 0.0f) {
        return;
    }
    const float unit = 1.0f / batch.pixelsPerUnit;
    const float cosine = std::cos(t.rotation);
    const float sine = std::sin(t.rotation);
    const Rect view = renderer.visibleWorld();
    const std::size_t count = batch.sprites.size() / SpriteBatch::kSpriteValues;
    for (std::size_t i = 0; i < count; ++i) {
        const float* s = batch.sprites.data() + i * SpriteBatch::kSpriteValues;
        const Vec2 local{s[0] * t.scale.x, s[1] * t.scale.y};
        const Vec2 at{t.position.x + local.x * cosine - local.y * sine,
                      t.position.y + local.x * sine + local.y * cosine};
        const Vec2 size{std::abs(s[4]) * unit * t.scale.x, s[5] * unit * t.scale.y};
        const float reach = (std::abs(size.x) + std::abs(size.y)) * 0.5f; // whichever way it turns
        if (at.x + reach < view.x || at.x - reach > view.x + view.w || at.y + reach < view.y ||
            at.y - reach > view.y + view.h) {
            continue;
        }
        Color color;
        const auto tint = static_cast<std::size_t>(std::max(s[7], 0.0f));
        if (tint > 0 && tint * 4 <= batch.tints.size()) {
            const float* c = batch.tints.data() + (tint - 1) * 4;
            color = {c[0], c[1], c[2], c[3]};
        }
        renderer.drawQuad(texture, {s[2], s[3], std::abs(s[4]), s[5]}, at, size, {0.5f, 0.5f},
                          t.rotation + s[6], color, s[4] < 0.0f, batch.layer);
    }
}

/// Turns SpriteShaders on and off around the entities that have one.
class ShaderSwitch {
public:
    ShaderSwitch(World& world, Renderer2D& renderer, AssetCache<Texture>& textures,
                 AssetCache<Shader2D>* shaders)
        : m_world(world), m_renderer(renderer), m_textures(textures), m_shaders(shaders) {
        world.each<SpriteShader>([this](Entity, SpriteShader&) { m_any = m_shaders != nullptr; });
    }

    void use(Entity e) {
        if (!m_any) {
            return;
        }
        const auto* wanted = m_world.get<SpriteShader>(e);
        const Shader2D* shader =
            wanted != nullptr && !wanted->file.empty() ? m_shaders->get(wanted->file) : nullptr;
        if (shader == nullptr) {
            m_renderer.resetShader();
            return;
        }
        shader->pack(wanted->values, m_values);
        m_images.clear();
        for (const std::string& name : shader->textures()) {
            const auto it = wanted->values.find(name);
            const auto* path =
                it != wanted->values.end() ? std::get_if<std::string>(&it->second) : nullptr;
            m_images.push_back(path != nullptr && !path->empty() ? m_textures.get(*path) : nullptr);
        }
        m_renderer.setShader(*shader, m_values, m_images);
    }

private:
    World& m_world;
    Renderer2D& m_renderer;
    AssetCache<Texture>& m_textures;
    AssetCache<Shader2D>* m_shaders;
    bool m_any = false;
    std::vector<float> m_values;
    std::vector<const Texture*> m_images;
};

/// Records sprites, tilemaps, and what `overlay` adds.
void collect2D(World& world, Renderer2D& renderer, AssetCache<Texture>& textures,
               AssetCache<Shader2D>* shaders, float alpha,
               const std::function<void(Renderer2D&)>& overlay) {
    const ProfileScope scope("2D, text, and UI");
    ShaderSwitch shader(world, renderer, textures, shaders);
    world.each<Tilemap, Transform2D>([&](Entity e, Tilemap& map, Transform2D& t) {
        shader.use(e);
        const Texture* tileset = map.tileset.empty() ? nullptr : textures.get(map.tileset);
        drawTilemap(renderer, map, t.position, tileset);
    });

    world.each<SpriteBatch, Transform2D>([&](Entity e, SpriteBatch& batch, Transform2D& now) {
        shader.use(e);
        const Texture* texture = batch.texture.empty() ? nullptr : textures.get(batch.texture);
        drawBatch(renderer, batch, blended(world, e, now, alpha), texture);
    });

    world.each<Sprite, Transform2D>([&](Entity e, Sprite& sprite, Transform2D& now) {
        shader.use(e);
        const Transform2D t = blended(world, e, now, alpha);
        const Texture* texture = sprite.texture.empty() ? nullptr : textures.get(sprite.texture);
        const Vec2 size{sprite.size.x * t.scale.x, sprite.size.y * t.scale.y};
        renderer.drawQuad(texture, sprite.region, t.position, size, sprite.pivot, t.rotation,
                          sprite.color, sprite.flipX, sprite.layer);
    });

    renderer.resetShader();
    if (overlay) {
        overlay(renderer);
    }
}

} // namespace

void snapshotTransforms(World& world) {
    world.each<Transform2D>([&](Entity e, Transform2D& t) {
        world.add<PreviousTransform2D>(e, PreviousTransform2D{t.position, t.rotation});
    });
}

void renderWorld(World& world, Renderer2D& renderer, AssetCache<Texture>& textures, float alpha,
                 const std::function<void(Renderer2D&)>& overlay, const CameraView* viewOverride,
                 AssetCache<Shader2D>* shaders) {
    CameraView view;
    bool haveCamera = viewOverride != nullptr;
    if (viewOverride != nullptr) {
        view = *viewOverride;
    }
    world.each<Camera2D, Transform2D>([&](Entity e, Camera2D& cam, Transform2D& t) {
        if (haveCamera) {
            return;
        }
        view.center = blended(world, e, t, alpha).position;
        view.viewHeight = cam.viewHeight;
        view.clearColor = cam.clearColor;
        haveCamera = true;
    });
    renderer.beginFrame(view);
    collect2D(world, renderer, textures, shaders, alpha, overlay);
    renderer.endFrame();
}

} // namespace splitter
