// What terrain looks like, drawn by the GPU backend when there is one.
#include "TestUtil.hpp"

#include <splitter/assets/AssetManager.hpp>
#include <splitter/ecs/Hierarchy.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/physics/Physics.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/render/RenderSystem3D.hpp>
#include <splitter/terrain/TerrainSystem.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <array>

using namespace splitter;

namespace {

/// The channel (0 red, 1 green, 2 blue) that clearly wins at a pixel, or -1.
int strongest(const ImageData& image, int x, int y) {
    const auto i = static_cast<std::size_t>(y * image.width + x) * 4;
    const std::array<int, 3> c{image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
    for (int k = 0; k < 3; ++k) {
        const auto at = [&](int o) { return c[static_cast<std::size_t>((k + o) % 3)]; };
        if (at(0) > 60 && at(0) > at(1) * 2 && at(0) > at(2) * 2) {
            return k;
        }
    }
    return -1;
}

/// Seen from straight above, red ground with a green layer painted on its east
/// side, a hole in its south-west, and blue foliage in its north-west.
void drawLand(Renderer3D& r) {
    test::TempDir dir("terrain-pixels");
    AssetManager assets(dir.path());
    TerrainSystem terrains(assets, true);
    World world;
    TerrainData data(32, 32, 1.0f);
    const int grass = data.addMask("grass");
    const int holes = data.addMask("holes");
    const int bushes = data.addMask("bushes");
    for (int z = 0; z <= 32; ++z) {
        for (int x = 0; x <= 32; ++x) {
            data.setMask(grass, x, z, x > 18 ? 1.0f : 0.0f);
            data.setMask(holes, x, z, x < 14 && z > 18 ? 1.0f : 0.0f);
            data.setMask(bushes, x, z, x < 14 && z < 14 ? 1.0f : 0.0f);
        }
    }
    terrains.setFile("land.terrain.json", std::move(data));

    const auto surface = [&](Entity e, Color color) -> MeshRenderer& {
        auto& mesh = world.add<MeshRenderer>(e);
        mesh.color = color;
        mesh.unlit = true;
        return mesh;
    };
    const Entity ground = world.create("ground");
    world.add<Transform3D>(ground);
    auto& terrain = world.add<Terrain>(ground);
    terrain.file = "land.terrain.json";
    terrain.holes = "holes";
    surface(ground, {1.0f, 0.0f, 0.0f, 1.0f});
    const auto child = [&](const char* name) {
        const Entity e = world.create(name);
        world.add<Transform3D>(e);
        REQUIRE(world.setParent(e, ground));
        return e;
    };
    const Entity layer = child("grass");
    world.add<TerrainLayer>(layer).mask = "grass";
    surface(layer, {0.0f, 1.0f, 0.0f, 1.0f});
    const Entity plants = child("bushes");
    auto& foliage = world.add<Foliage>(plants);
    foliage.mask = "bushes";
    foliage.density = 6.0f;
    foliage.sway = 0.0f;
    foliage.colorVariation = 0.0f;
    foliage.drawDistance = 200.0f;
    surface(plants, {0.0f, 0.0f, 1.0f, 1.0f}).mesh = "cube";
    terrains.update(world);

    RenderAssets3D models(r, assets);
    View3D view;
    view.eye = {0.0f, 40.0f, 0.0f};
    view.view = Mat4::lookAt(view.eye, {}, {0.0f, 0.0f, -1.0f});
    view.projection = Mat4::perspective(degreesToRadians(45.0f), 1.0f, 0.1f, 100.0f);
    view.clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
    renderWorld3D(world, r, models, 1.0f, &view);
    r.render();
    const auto image = r.readPixels();
    REQUIRE(image.has_value());
    CHECK(strongest(*image, 64, 64) == 0); // bare ground
    CHECK(strongest(*image, 96, 32) == 1); // the layer covers it, near and far
    CHECK(strongest(*image, 96, 96) == 1);
    CHECK(strongest(*image, 32, 96) == -1); // through the hole
    int blue = 0;
    for (int y = 24; y < 40; ++y) {
        for (int x = 24; x < 40; ++x) {
            blue += strongest(*image, x, y) == 2;
        }
    }
    CHECK(blue > 200); // of 256
}

} // namespace

TEST_CASE("the GPU backend draws ground, layers, holes, and foliage (skipped without a GPU)") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        MESSAGE("skipped: no video subsystem");
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        return;
    }
    {
        Renderer3D r;
        if (r.initOffscreen(128, 128)) {
            drawLand(r);
        } else {
            MESSAGE("skipped: no GPU device");
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}

TEST_CASE("low quality thins out plants, but not those that things run into") {
    test::TempDir dir("terrain-thin");
    AssetManager assets(dir.path());
    TerrainSystem terrains(assets, true);
    terrains.setFile("land.terrain.json", TerrainData(32, 32, 1.0f));
    World world;
    const Entity ground = world.create("ground");
    world.add<Transform3D>(ground);
    world.add<Terrain>(ground).file = "land.terrain.json";
    world.add<MeshRenderer>(ground);
    const Entity plants = world.create("plants");
    world.add<Transform3D>(plants);
    REQUIRE(world.setParent(plants, ground));
    world.add<Foliage>(plants).density = 4.0f;
    world.add<MeshRenderer>(plants).mesh = "cube";
    terrains.update(world);
    const auto copies = [&](float share) {
        Renderer3D r; // headless
        Quality3D quality;
        quality.foliage = share;
        r.setQuality(quality);
        RenderAssets3D models(r, assets);
        View3D view;
        view.eye = {0.0f, 40.0f, 0.0f};
        view.view = Mat4::lookAt(view.eye, {}, {0.0f, 0.0f, -1.0f});
        view.projection = Mat4::perspective(degreesToRadians(60.0f), 1.0f, 0.1f, 100.0f);
        renderWorld3D(world, r, models, 1.0f, &view);
        std::size_t count = 0;
        for (const auto& scatter : r.frame().scatters) {
            count += scatter.copies->size();
        }
        return static_cast<double>(count);
    };
    const double all = copies(1.0f);
    CHECK(all > 3000.0);
    CHECK(copies(0.6f) == doctest::Approx(0.6 * all).epsilon(0.05));
    CHECK(copies(0.0f) == 0.0);
    world.add<Collider>(plants).shape = "cylinder";
    CHECK(copies(0.6f) == all);
}
