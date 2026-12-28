// Drawing liquids: their meshes, their place in the frame, and how both backends show them.
#include "render/Backend3D.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/fluid/FluidSystem.hpp>
#include <splitter/fluid/WaterSurface.hpp>
#include <splitter/render/FluidScene.hpp>
#include <splitter/render/Renderer3D.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <array>

using namespace splitter;

namespace {

/// The mean color around a pixel.
std::array<int, 3> colorAt(const ImageData& image, int x, int y) {
    std::array<int, 3> sum{};
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            const auto i = static_cast<std::size_t>((y + dy) * image.width + x + dx) * 4;
            for (std::size_t c = 0; c < 3; ++c) {
                sum[c] += image.rgba[i + c];
            }
        }
    }
    return {sum[0] / 25, sum[1] / 25, sum[2] / 25};
}

View3D fromAbove() {
    View3D v;
    v.eye = {0.0f, 6.0f, 1.0f};
    v.view = Mat4::lookAt(v.eye, {});
    v.projection = Mat4::perspective(degreesToRadians(50.0f), 160.0f / 90.0f, 0.1f, 60.0f);
    v.clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
    v.ambient = {0.6f, 0.6f, 0.6f, 1.0f};
    v.post.bloom = 0.0f;
    v.post.ambientOcclusion = 0.0f;
    v.post.antialiasing = PostProcess3D::Antialiasing::None;
    v.post.tonemap = PostProcess3D::Tonemap::None;
    return v;
}

Material3D liquidLook(float clarity) {
    Material3D m;
    m.color = {0.0f, 0.3f, 0.9f, 1.0f};
    m.roughness = 0.05f;
    m.castShadows = false;
    Liquid3D liquid;
    liquid.clarity = clarity;
    liquid.ripples = 0.0f;
    m.liquid = liquid;
    return m;
}

/// A white floor 2 m under a sheet of liquid that covers its right half.
void drawPool(Renderer3D& r, const Mesh& plane, float clarity) {
    r.beginFrame(fromAbove());
    Material3D floor;
    floor.roughness = 1.0f;
    // Asked for first, but drawn after what is under it.
    r.draw(plane, Mat4::translation({5.0f, 0.0f, 0.0f}), liquidLook(clarity));
    r.draw(plane, Mat4::translation({0.0f, -2.0f, 0.0f}), floor);
    r.endFrame();
}

} // namespace

TEST_CASE("the surface of water covers it, follows its level, and gets waves") {
    World world;
    const Entity lake = world.create("lake");
    world.add<Transform3D>(lake).position = {3, 2, 1};
    Water& water = world.add<Water>(lake);
    water.size = {8, 4};
    water.depth = 2.0f;
    FluidSystem fluids;
    fluids.step(world, {}, 1.0f / 60.0f);
    REQUIRE(fluids.water(lake) != nullptr);
    FluidMesh mesh;
    buildWaterSurface(*fluids.water(lake), 0.0f, mesh);
    REQUIRE(mesh.indices.size() % 3 == 0);
    REQUIRE_FALSE(mesh.indices.empty());
    Aabb box;
    for (const Vec3 p : mesh.positions) {
        box.add(p);
        CHECK(p.y == doctest::Approx(2.0f).epsilon(0.001));
    }
    CHECK(box.min.x == doctest::Approx(-1.0f).epsilon(0.02));
    CHECK(box.max.x == doctest::Approx(7.0f).epsilon(0.02));
    CHECK(box.max.z == doctest::Approx(3.0f).epsilon(0.02));
    for (const Vec3 n : mesh.normals) {
        CHECK(n.y > 0.99f);
    }
    for (const auto i : mesh.indices) {
        REQUIRE(i < mesh.positions.size());
    }

    water.waveHeight = 0.4f;
    fluids.step(world, {}, 1.0f / 60.0f);
    buildWaterSurface(*fluids.water(lake), 0.0f, mesh);
    box = {};
    for (const Vec3 p : mesh.positions) {
        box.add(p);
    }
    CHECK(box.max.y - box.min.y > 0.1f);
    CHECK(box.max.y - box.min.y < 0.45f);
}

TEST_CASE("the section of 2D water reaches from its ground to its surface") {
    World world;
    const Entity pool = world.create("pool");
    world.add<Transform2D>(pool).position = {1, 3};
    Water& water = world.add<Water>(pool);
    water.size = {6, 1};
    water.depth = 2.0f;
    FluidSystem fluids;
    fluids.step(world, {}, 1.0f / 60.0f);
    REQUIRE(fluids.water(pool) != nullptr);
    FluidMesh mesh;
    buildWaterSection(*fluids.water(pool), 0.0f, mesh);
    float area = 0.0f;
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const Vec3 a = mesh.positions[mesh.indices[i]];
        const Vec3 b = mesh.positions[mesh.indices[i + 1]] - a;
        const Vec3 c = mesh.positions[mesh.indices[i + 2]] - a;
        area += 0.5f * std::abs(b.x * c.y - b.y * c.x);
    }
    CHECK(area == doctest::Approx(12.0f).epsilon(0.05));
}

TEST_CASE("liquids are batched after everything opaque and before see-through things") {
    Renderer3D r; // headless
    const Mesh plane = r.createMesh(primitives::plane({10, 10}));
    r.beginFrame(fromAbove());
    Material3D glass;
    glass.color.a = 0.5f;
    r.draw(plane, Mat4::translation({0, 1, 0}), glass);
    r.draw(plane, Mat4::identity(), liquidLook(2.0f));
    r.draw(plane, Mat4::translation({0, -1, 0}), Material3D{});
    r.endFrame();
    const auto& batches = r.frame().batches;
    REQUIRE(batches.size() == 3);
    CHECK_FALSE(batches[0].liquid());
    CHECK(batches[1].liquid());
    CHECK_FALSE(batches[2].liquid());
}

TEST_CASE("a camera inside a liquid sees its color all around") {
    World world;
    const Entity lake = world.create("lake");
    world.add<Transform3D>(lake);
    Water& water = world.add<Water>(lake);
    water.size = {8, 8};
    water.depth = 4.0f;
    world.add<LiquidSurface>(lake);
    FluidSystem fluids;
    fluids.step(world, {}, 1.0f / 60.0f);
    Renderer3D r; // headless
    FluidScene scene;
    for (const float y : {-2.0f, 2.0f}) {
        View3D view = fromAbove();
        view.eye = {0, y, 0};
        r.beginFrame(view);
        scene.draw3D(world, fluids, r, 1.0f, 0.0);
        r.endFrame();
        CHECK((r.frame().view.fogDensity > 0.05f) == (y < 0.0f));
    }
    scene.releaseMeshes();
}

TEST_CASE("water out of sight is not built, unless it can cast a shadow") {
    World world;
    const Entity lake = world.create("lake");
    world.add<Transform3D>(lake).position = {0, -1, 0};
    Water& water = world.add<Water>(lake);
    water.size = {4, 4};
    water.depth = 1.0f;
    water.waveHeight = 0.2f;
    LiquidSurface& look = world.add<LiquidSurface>(lake);
    look.clarity = 2.0f;
    FluidSystem fluids;
    fluids.step(world, {}, 1.0f / 60.0f);

    FluidMesh mesh;
    buildWaterSurface(*fluids.water(lake), 0.0f, mesh);
    const Aabb box = waterSurfaceBounds(*fluids.water(lake));
    for (const Vec3 p : mesh.positions) {
        CHECK(box.contains(p));
    }

    Renderer3D r; // headless
    FluidScene scene;
    const auto drawn = [&](float eyeX) {
        View3D view = fromAbove();
        view.eye.x = eyeX;
        view.view = Mat4::lookAt(view.eye, {eyeX, 0.0f, 0.0f});
        r.beginFrame(view);
        scene.draw3D(world, fluids, r, 1.0f, 0.0);
        r.endFrame();
        return r.stats().submitted;
    };
    CHECK(drawn(100.0f) == 0);
    CHECK(drawn(0.0f) == 1);
    CHECK(drawn(100.0f) == 0);
    CHECK(drawn(0.0f) == 1);
    look.clarity = 0.0f;
    CHECK(drawn(100.0f) == 1);
    scene.releaseMeshes();
}

TEST_CASE("a river that only passes the corner of the view is not drawn") {
    World world;
    const Entity river = world.create("river");
    world.add<Transform3D>(river).position = {0, -1, 0};
    Water& water = world.add<Water>(river);
    water.size = {60, 2};
    water.depth = 1.0f;
    FluidSystem fluids;
    fluids.step(world, {}, 1.0f / 60.0f);
    const WaterBody& body = *fluids.water(river);
    // A square view, turned by 45 degrees, beside the river: a box around all of the river
    // reaches into it from each of the view's sides.
    const auto seen = [&](float eyeZ, bool blocks) {
        const Vec3 eye{0.0f, 20.0f, eyeZ};
        const Mat4 view = Mat4::lookAt(eye, {0.0f, 0.0f, eyeZ}, {1.0f, 0.0f, 1.0f});
        const Frustum frustum =
            Frustum::fromMatrix(Mat4::orthographic(-5.0f, 5.0f, -5.0f, 5.0f, 0.1f, 50.0f) * view);
        return blocks ? waterSurfaceInView(body, frustum)
                      : frustum.intersects(waterSurfaceBounds(body));
    };
    CHECK(seen(0.0f, true));
    CHECK(seen(6.0f, true));
    CHECK(seen(20.0f, false));
    CHECK_FALSE(seen(20.0f, true));
}

TEST_CASE("the GPU backend shows what is in clear liquid and hides what is in murky liquid "
          "(skipped without a GPU)") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        MESSAGE("skipped: no video subsystem");
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        return;
    }
    {
        Renderer3D r; // headless
        if (!r.initOffscreen(160, 90)) {
            MESSAGE("skipped: no GPU device");
        } else {
            const Mesh plane = r.createMesh(primitives::plane({10, 10}));
            const auto shot = [&](float clarity) {
                drawPool(r, plane, clarity);
                r.render();
                return *r.readPixels();
            };
            const ImageData clear = shot(50.0f);
            const ImageData murky = shot(0.3f);
            // The floor beside the liquid is the same either way.
            const auto dry = colorAt(clear, 60, 45);
            CHECK(dry[0] > 100);
            CHECK(std::abs(dry[0] - colorAt(murky, 60, 45)[0]) < 4);
            // Through clear liquid it is nearly as bright; through murky, only its color is left.
            const auto through = colorAt(clear, 100, 45);
            const auto hidden = colorAt(murky, 100, 45);
            CHECK(through[0] > dry[0] / 2);
            CHECK(hidden[0] < through[0] / 2);
            CHECK(hidden[2] > hidden[0] + 30);
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}

TEST_CASE("the software backend blends liquids over what is under them") {
    SDL_Surface* surface = SDL_CreateSurface(160, 90, SDL_PIXELFORMAT_RGBA32);
    REQUIRE(surface != nullptr);
    SDL_Renderer* sdl = SDL_CreateSoftwareRenderer(surface);
    REQUIRE(sdl != nullptr);
    Renderer3D r; // headless
    const Mesh plane = r.createMesh(primitives::plane({10, 10}));
    const auto shot = [&](float clarity) {
        drawPool(r, plane, clarity);
        auto backend = detail::createSoftwareBackend(sdl);
        backend->createMesh(r.frame().batches[0].mesh,
                            std::make_shared<const MeshData>(primitives::plane({10, 10})));
        backend->render(r.frame());
        SDL_FlushRenderer(sdl);
        ImageData image{160, 90, {}};
        const auto* pixels = static_cast<const std::uint8_t*>(surface->pixels);
        image.rgba.assign(pixels, pixels + 160 * 90 * 4);
        return image;
    };
    const ImageData clear = shot(5.0f);
    const ImageData murky = shot(0.1f);
    CHECK(colorAt(clear, 60, 45)[0] > 100);
    CHECK(colorAt(clear, 100, 45)[0] > colorAt(murky, 100, 45)[0] + 20);
    CHECK(colorAt(murky, 100, 45)[2] > colorAt(murky, 100, 45)[0] + 30);
    SDL_DestroyRenderer(sdl);
    SDL_DestroySurface(surface);
}
