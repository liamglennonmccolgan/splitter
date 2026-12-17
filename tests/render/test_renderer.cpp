#include "TestUtil.hpp"

#include <splitter/assets/AssetCache.hpp>
#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/render/RenderSystem.hpp>
#include <splitter/render/Renderer2D.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {
Transform2D at(float x, float y) {
    Transform2D t;
    t.position = {x, y};
    return t;
}
Sprite spriteOnLayer(int layer) {
    Sprite s;
    s.layer = layer;
    return s;
}
} // namespace

TEST_CASE("the camera maps world units to screen pixels, Y up to Y down") {
    Renderer2D renderer;
    renderer.setHeadlessSize(800, 600);
    renderer.beginFrame({{10.0f, 5.0f}, 6.0f, {}}); // 100 px per unit
    CHECK(renderer.pixelsPerUnit() == doctest::Approx(100.0f));
    CHECK(renderer.worldToScreen({10.0f, 5.0f}) == Vec2{400.0f, 300.0f});
    CHECK(renderer.worldToScreen({11.0f, 6.0f}) == Vec2{500.0f, 200.0f});
    const Vec2 back = renderer.screenToWorld({500.0f, 200.0f});
    CHECK(back.x == doctest::Approx(11.0f));
    CHECK(back.y == doctest::Approx(6.0f));

    renderer.drawQuad(nullptr, {}, {10.0f, 5.0f}, {1.0f, 2.0f}, {0.5f, 0.0f}, 0.0f, {}, false, 0);
    renderer.endFrame();
    REQUIRE(renderer.commands().size() == 1);
    const Rect dest = renderer.commands()[0].dest;
    CHECK(dest == Rect{350.0f, 100.0f, 100.0f, 200.0f}); // pivot at bottom-center
}

TEST_CASE("PNG textures load headless with their real size") {
    Renderer2D renderer;
    renderer.init(nullptr);
    const auto bytes =
        fs::readFile(test::sourceDir() + "/apps/platformer/assets/textures/tiles.png");
    REQUIRE(bytes.has_value());
    const auto texture = renderer.loadTexture(*bytes);
    REQUIRE(texture.has_value());
    CHECK(texture->width() == 64);
    CHECK(texture->height() == 16);
    CHECK(texture->gpu() == nullptr);
    CHECK_FALSE(renderer.loadTexture("not a png").has_value());
}

TEST_CASE("renderWorld draws visible tiles and sprites sorted by layer") {
    World world;
    registerRenderComponents(world.registry());
    AssetManager assets(".");
    Renderer2D renderer;
    renderer.setHeadlessSize(160, 160);
    AssetCache<Texture> textures(assets, [](const std::string&) { return std::nullopt; });

    const Entity camera = world.create("camera");
    world.add<Transform2D>(camera, at(2.0f, 2.0f));
    world.add<Camera2D>(camera, {4.0f, {}});

    const Entity map = world.create("map");
    world.add<Transform2D>(map, at(0.0f, 4.0f));
    Tilemap tiles;
    tiles.palette = "#";
    // 100 columns wide, but only the ones in view should be drawn.
    tiles.rows = {std::string(100, '.'), std::string(100, '.'), std::string(100, '.'),
                  std::string(100, '#')};
    world.add<Tilemap>(map, tiles);

    const Entity hero = world.create("hero");
    world.add<Transform2D>(hero, at(2.0f, 1.5f));
    world.add<Sprite>(hero, spriteOnLayer(5));

    renderWorld(world, renderer, textures, 1.0f);
    const auto& cmds = renderer.commands();
    REQUIRE(!cmds.empty());
    CHECK(cmds.size() < 10); // culled: about 5 tiles plus the sprite
    CHECK(cmds.back().layer == 5);
    CHECK(cmds.front().layer == -10);
}

TEST_CASE("rendering blends between the previous and current simulation step") {
    World world;
    registerRenderComponents(world.registry());
    AssetManager assets(".");
    Renderer2D renderer;
    renderer.setHeadlessSize(100, 100);
    AssetCache<Texture> textures(assets, [](const std::string&) { return std::nullopt; });

    const Entity camera = world.create();
    world.add<Transform2D>(camera);
    world.add<Camera2D>(camera, {10.0f, {}});
    const Entity box = world.create();
    world.add<Transform2D>(box, at(0.0f, 0.0f));
    world.add<Sprite>(box);

    snapshotTransforms(world);
    world.get<Transform2D>(box)->position.x = 2.0f;
    renderWorld(world, renderer, textures, 0.5f);
    // Halfway: x = 1 unit = 10 px right of center (50), minus half the 10 px width.
    CHECK(renderer.commands().back().dest.x == doctest::Approx(55.0f));
}
