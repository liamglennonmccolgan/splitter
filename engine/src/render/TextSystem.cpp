#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/loc/Localization.hpp"
#include "splitter/render/Components.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/render/RenderSystem.hpp"
#include "splitter/render/RenderSystem3D.hpp"
#include "splitter/render/Renderer2D.hpp"
#include "splitter/render/Text.hpp"

#include <optional>
#include <string>
#include <utility>

namespace splitter {

namespace {

/// `scale` turns the component's sizes into pixels.
template <typename T> TextStyle styleOf(const T& c, float scale = 1.0f) {
    TextStyle style;
    style.font = c.font;
    style.size = c.size * scale;
    style.color = c.color;
    style.align = parseTextAlign(c.align);
    style.wrapWidth = c.wrapWidth * scale;
    return style;
}

/// What a component says: the translation of its key, or else its own text.
template <typename T>
const std::string& wordsOf(const T& c, const Localization* localization, std::string& storage) {
    if (!c.key.empty() && localization != nullptr) {
        if (auto found = localization->find(c.key)) {
            storage = std::move(*found);
            return storage;
        }
    }
    return c.text;
}

} // namespace

void renderText(World& world, TextRenderer& text, float alpha, const TextView3D* view3D,
                const Localization* localization) {
    Renderer2D& renderer = text.renderer();
    std::string storage;

    world.each<Text, Transform2D>([&](Entity e, Text& t, Transform2D& now) {
        const std::string& words = wordsOf(t, localization, storage);
        if (words.empty()) {
            return;
        }
        Vec2 position = now.position;
        float rotation = now.rotation;
        if (const auto* prev = world.get<PreviousTransform2D>(e)) {
            position = lerp(prev->position, now.position, alpha);
            rotation = lerp(prev->rotation, now.rotation, alpha);
        }
        const float scale = now.scale.y;
        text.drawWorld(words, position, t.pivot, t.size * scale, t.wrapWidth * scale, styleOf(t),
                       rotation, t.layer);
    });

    const Rect screen = renderer.safeArea();
    const float ui = renderer.uiScale();
    world.each<ScreenText>([&](Entity, ScreenText& t) {
        const std::string& words = wordsOf(t, localization, storage);
        if (words.empty()) {
            return;
        }
        const Vec2 at{screen.x + t.anchor.x * screen.w + t.offset.x * ui,
                      screen.y + t.anchor.y * screen.h + t.offset.y * ui};
        text.drawScreen(words, at, t.pivot, styleOf(t, ui), t.layer);
    });

    if (view3D == nullptr) {
        return;
    }
    world.each<Label3D, Transform3D>([&](Entity e, Label3D& label, Transform3D& now) {
        const std::string& words = wordsOf(label, localization, storage);
        if (words.empty()) {
            return;
        }
        Vec3 position = now.position;
        if (const auto* prev = world.get<PreviousTransform3D>(e)) {
            position = lerp(prev->position, now.position, alpha);
        }
        const Vec3 point = position + label.offset;
        if (label.maxDistance > 0.0f && distance(point, view3D->eye) > label.maxDistance) {
            return;
        }
        const auto pixel = worldToScreen(view3D->viewProjection, point, view3D->viewport);
        if (!pixel) {
            return;
        }
        text.drawScreen(words, *pixel, label.pivot, styleOf(label, ui), label.layer);
    });
}

} // namespace splitter
