#include "render/Backend3D.hpp"

#include <splitter/render/Renderer3D.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <cstdlib>
#include <fstream>

using namespace splitter;

namespace {

/// A camera at (0, 4, 10) looking at the origin.
View3D testView(float aspect = 16.0f / 9.0f) {
    View3D v;
    v.eye = {0.0f, 4.0f, 10.0f};
    v.view = Mat4::lookAt(v.eye, {});
    v.projection = Mat4::perspective(degreesToRadians(60.0f), aspect, 0.1f, 100.0f);
    v.clearColor = {0.0f, 0.0f, 1.0f, 1.0f};
    return v;
}

/// Writes an image as a binary PPM when SPLITTER_SAVE_RENDERS names a folder.
void maybeSave(const ImageData& image, const char* name) {
    const char* dir = SDL_getenv("SPLITTER_SAVE_RENDERS");
    if (dir == nullptr) {
        return;
    }
    std::ofstream out(std::string(dir) + "/" + name + ".ppm", std::ios::binary);
    out << "P6\n" << image.width << " " << image.height << "\n255\n";
    for (std::size_t i = 0; i < image.rgba.size(); i += 4) {
        out.write(reinterpret_cast<const char*>(&image.rgba[i]), 3);
    }
}

struct Rgb {
    int r, g, b;
};

Rgb pixel(const ImageData& image, int x, int y) {
    const auto i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) +
                    static_cast<std::size_t>(x)) *
                   4;
    return {image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
}

/// The same small scene for every backend: a gray floor, a red cube, a sun.
void submitScene(Renderer3D& r, const Mesh& floor, const Mesh& cube) {
    r.beginFrame(testView(r.outputSize().x / r.outputSize().y));
    SunLight sun;
    sun.direction = normalize(Vec3{1.0f, -1.0f, 0.0f}); // low sun from the left
    r.setSun(sun);
    Material3D gray;
    gray.color = {0.6f, 0.6f, 0.6f, 1.0f};
    r.draw(floor, Mat4::identity(), gray);
    Material3D red;
    red.color = {0.9f, 0.1f, 0.1f, 1.0f};
    r.draw(cube, Mat4::trs({0.0f, 1.0f, 0.0f}, Quat{}, {2.0f, 2.0f, 2.0f}), red);
    r.endFrame();
}

} // namespace

TEST_CASE("headless 3D frames cull, batch by mesh and material, and count shadow casters") {
    Renderer3D r; // no init: headless
    CHECK(r.backend() == Renderer3D::Backend::None);
    const Mesh cube = r.createMesh(primitives::box());
    const Mesh ball = r.createMesh(primitives::sphere());
    CHECK(cube.valid());
    CHECK(cube.id() != ball.id());

    r.beginFrame(testView());
    r.setSun({});
    r.draw(cube, Mat4::translation({-2.0f, 0.0f, 0.0f}));
    r.draw(cube, Mat4::translation({2.0f, 0.0f, 0.0f}));
    r.draw(cube, Mat4::translation({0.0f, 0.0f, 30.0f})); // behind the camera
    r.draw(ball, Mat4::identity());
    Material3D glass;
    glass.color.a = 0.5f;
    r.draw(cube, Mat4::identity(), glass);
    r.endFrame();

    const RenderStats3D& s = r.stats();
    CHECK(s.submitted == 5);
    CHECK(s.visible == 4);
    CHECK(s.batches == 3); // two cubes in one batch, the ball, the glass cube
    const auto& batches = r.frame().batches;
    CHECK(batches[0].instances.size() == 2);
    CHECK(batches.back().transparent); // transparent draws come last
    // The cube behind the camera is outside the view but may still cast a
    // shadow into it; the transparent cube never casts.
    CHECK(s.shadowCasters >= 3);
    CHECK(s.shadowCasters <= 4);
}

TEST_CASE("only the nearest visible point lights are kept") {
    Renderer3D r;
    r.beginFrame(testView());
    for (int i = 0; i < 12; ++i) {
        r.addPointLight({{static_cast<float>(i), 0.0f, 0.0f}, {}, 1.0f, 2.0f});
    }
    r.addPointLight({{0.0f, 0.0f, 50.0f}, {}, 1.0f, 2.0f}); // behind the camera
    r.endFrame();
    CHECK(r.stats().pointLights == Renderer3D::kMaxPointLights);
    CHECK(r.frame().pointLights[0].position.x == doctest::Approx(0.0f));
}

TEST_CASE("models draw every part with their own colors, tinted") {
    Renderer3D r;
    ModelData data;
    data.parts.push_back({primitives::box(), {1.0f, 0.5f, 0.5f, 1.0f}, -1});
    data.parts.push_back({primitives::sphere(), {0.5f, 1.0f, 1.0f, 1.0f}, -1});
    data.bounds = {{-1, -1, -1}, {1, 1, 1}};
    const Model model = r.createModel(data);
    r.beginFrame(testView());
    Material3D tint;
    tint.color = {0.5f, 0.5f, 0.5f, 1.0f};
    r.draw(model, Mat4::identity(), tint);
    r.endFrame();
    REQUIRE(r.frame().batches.size() == 2);
    CHECK(r.frame().batches[0].instances[0].color == Color{0.5f, 0.25f, 0.25f, 1.0f});
}

TEST_CASE("the software backend draws lit triangles with SDL's software renderer") {
    SDL_Surface* surface = SDL_CreateSurface(320, 180, SDL_PIXELFORMAT_RGBA32);
    REQUIRE(surface != nullptr);
    SDL_Renderer* sdl = SDL_CreateSoftwareRenderer(surface);
    REQUIRE(sdl != nullptr);
    {
        auto backend = detail::createSoftwareBackend(sdl);
        CHECK(backend->name() == "software");
        CHECK(backend->outputSize() == Vec2{320.0f, 180.0f});
        auto floor = std::make_shared<const MeshData>(primitives::plane({20.0f, 20.0f}));
        auto cube = std::make_shared<const MeshData>(primitives::box({2.0f, 2.0f, 2.0f}));
        backend->createMesh(1, floor);
        backend->createMesh(2, cube);

        Frame3D frame;
        frame.view = testView(320.0f / 180.0f);
        frame.sun.direction = normalize(Vec3{0.3f, -1.0f, -0.4f});
        Batch3D floorBatch;
        floorBatch.mesh = 1;
        floorBatch.instances.push_back({Mat4::identity(), {0.6f, 0.6f, 0.6f, 1.0f}});
        Batch3D cubeBatch;
        cubeBatch.mesh = 2;
        cubeBatch.instances.push_back({Mat4::translation({0, 1, 0}), {0.9f, 0.1f, 0.1f, 1.0f}});
        frame.batches = {floorBatch, cubeBatch};
        backend->render(frame);
        SDL_FlushRenderer(sdl);
    }
    ImageData image{320, 180, {}};
    image.rgba.assign(static_cast<const std::uint8_t*>(surface->pixels),
                      static_cast<const std::uint8_t*>(surface->pixels) + 320 * 180 * 4);
    maybeSave(image, "software");
    const Rgb sky = pixel(image, 5, 5);
    CHECK(sky.b > 200); // clear color (blue) at the top
    CHECK(sky.r < 30);
    const Rgb cube = pixel(image, 160, 80);
    CHECK(cube.r > cube.g + 60); // the red cube in the middle
    const Rgb floor = pixel(image, 160, 170);
    CHECK(floor.r == doctest::Approx(floor.g).epsilon(0.1)); // gray floor at the bottom
    CHECK(floor.r > 60);
    SDL_DestroyRenderer(sdl);
    SDL_DestroySurface(surface);
}

TEST_CASE("the GPU backend renders lit, shadowed meshes off screen (skipped without a GPU)") {
    // An off-screen video driver lets Vulkan start without a display.
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        MESSAGE("skipped: no video subsystem: " << SDL_GetError());
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        return;
    }
    {
        Renderer3D r;
        if (!r.initOffscreen(320, 180)) {
            MESSAGE("skipped: no GPU device");
        } else {
            MESSAGE("GPU driver: " << r.backendName());
            const Mesh floor = r.createMesh(primitives::plane({20.0f, 20.0f}));
            const Mesh cube = r.createMesh(primitives::box());
            submitScene(r, floor, cube);
            r.render();
            const auto image = r.readPixels();
            REQUIRE(image.has_value());
            CHECK(image->width == 320);
            maybeSave(*image, "gpu");
            const Rgb sky = pixel(*image, 5, 5);
            CHECK(sky.b > 200);
            const Rgb cubeColor = pixel(*image, 160, 80);
            CHECK(cubeColor.r > cubeColor.g + 60);
            // The sun is low on the left, so the cube's shadow falls to its right:
            // the floor there is darker than further right on the same row.
            const Rgb shadowed = pixel(*image, 190, 90);
            const Rgb lit = pixel(*image, 250, 90);
            CHECK(lit.r > shadowed.r + 20);
            CHECK(r.stats().shadowCasters == 2);
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}

TEST_CASE("clip regions cull and batch draws separately and never cast shadows") {
    Renderer3D r;
    const Mesh cube = r.createMesh(primitives::box());
    r.beginFrame(testView());
    r.setSun({});
    // Keep x >= 0.
    const std::uint32_t right = r.addClipRegion({Plane{{1.0f, 0.0f, 0.0f}, 0.0f}});
    CHECK(right == 1);
    Material3D clipped;
    clipped.clipRegion = right;
    r.draw(cube, Mat4::translation({2.0f, 0.0f, 0.0f}), clipped);  // inside
    r.draw(cube, Mat4::translation({-2.0f, 0.0f, 0.0f}), clipped); // wholly outside: culled
    r.draw(cube, Mat4::translation({0.0f, 0.0f, 0.0f}), clipped);  // straddles: kept
    r.draw(cube, Mat4::translation({-2.0f, 0.0f, 0.0f}));          // unclipped
    r.endFrame();
    CHECK(r.stats().visible == 3);
    CHECK(r.stats().batches == 2); // the clipped cubes and the plain one
    CHECK(r.frame().clipRegions.size() == 1);
    int clippedBatches = 0;
    for (const Batch3D& b : r.frame().batches) {
        clippedBatches += b.clipRegion == right ? 1 : 0;
    }
    CHECK(clippedBatches == 1);
    CHECK(r.stats().shadowCasters == 1); // only the unclipped cube

    // Too many planes are trimmed; a new frame starts with no regions.
    r.beginFrame(testView());
    std::vector<Plane> many(Renderer3D::kMaxClipPlanes + 5, Plane{{0.0f, 1.0f, 0.0f}, 10.0f});
    r.addClipRegion(many);
    CHECK(r.frame().clipRegions.back().planes.size() == Renderer3D::kMaxClipPlanes);
}

TEST_CASE("clip regions with only holes still cast shadows, and keep holes within budget") {
    Renderer3D r;
    const Mesh cube = r.createMesh(primitives::box());
    r.beginFrame(testView());
    r.setSun({});
    const std::vector<Plane> hole{Plane{{1.0f, 0.0f, 0.0f}, 1.0f},
                                  Plane{{-1.0f, 0.0f, 0.0f}, 1.0f}};
    const std::uint32_t holed = r.addClipRegion({}, {hole});
    Material3D material;
    material.clipRegion = holed;
    r.draw(cube, Mat4::translation({0.0f, 0.0f, 0.0f}), material);
    r.endFrame();
    CHECK(r.stats().visible == 1);
    CHECK(r.stats().shadowCasters == 1);
    REQUIRE(r.frame().clipRegions.size() == 1);
    CHECK(r.frame().clipRegions[0].holes.size() == 1);

    // A clipped copy marked as the real one casts shadows too.
    r.beginFrame(testView());
    r.setSun({});
    const std::uint32_t window = r.addClipRegion({Plane{{1.0f, 0.0f, 0.0f}, 0.0f}});
    Material3D real;
    real.clipRegion = window;
    real.shadowsWhenClipped = true;
    r.draw(cube, Mat4::translation({2.0f, 0.0f, 0.0f}), real);
    Material3D copy;
    copy.clipRegion = window;
    r.draw(cube, Mat4::translation({3.0f, 0.0f, 0.0f}), copy);
    r.endFrame();
    CHECK(r.stats().shadowCasters == 1);

    // Extra holes are dropped, and so is a hole with too many planes (cutting
    // it down would make it bigger).
    r.beginFrame(testView());
    std::vector<std::vector<Plane>> many(Renderer3D::kMaxClipHoles + 2, hole);
    many.insert(many.begin(), std::vector<Plane>(Renderer3D::kMaxHolePlanes + 1, hole[0]));
    r.addClipRegion({}, many);
    CHECK(r.frame().clipRegions.back().holes.size() == Renderer3D::kMaxClipHoles);
    CHECK(r.frame().clipRegions.back().holes[0].size() == 2);
}

TEST_CASE("the software backend leaves out what lies inside a clip region's holes") {
    SDL_Surface* surface = SDL_CreateSurface(320, 180, SDL_PIXELFORMAT_RGBA32);
    REQUIRE(surface != nullptr);
    SDL_Renderer* sdl = SDL_CreateSoftwareRenderer(surface);
    REQUIRE(sdl != nullptr);
    {
        auto backend = detail::createSoftwareBackend(sdl);
        backend->createMesh(1, std::make_shared<const MeshData>(primitives::plane({20.0f, 20.0f})));
        Frame3D frame;
        frame.view = testView(320.0f / 180.0f);
        // A hole where -2 <= x <= 2.
        frame.clipRegions.push_back(
            {{},
             {{Plane{{1.0f, 0.0f, 0.0f}, 2.0f}, Plane{{-1.0f, 0.0f, 0.0f}, 2.0f}}},
             Mat4::identity()});
        Batch3D floorBatch;
        floorBatch.mesh = 1;
        floorBatch.unlit = true;
        floorBatch.clipRegion = 1;
        floorBatch.instances.push_back({Mat4::identity(), {0.6f, 0.6f, 0.6f, 1.0f}});
        frame.batches = {floorBatch};
        backend->render(frame);
        SDL_FlushRenderer(sdl);
    }
    ImageData image{320, 180, {}};
    image.rgba.assign(static_cast<const std::uint8_t*>(surface->pixels),
                      static_cast<const std::uint8_t*>(surface->pixels) + 320 * 180 * 4);
    maybeSave(image, "software-hole");
    const Rgb middle = pixel(image, 160, 170);
    CHECK(middle.b > 200); // the clear color, seen through the hole
    CHECK(middle.r < 30);
    CHECK(pixel(image, 20, 170).r > 100); // floor on both sides
    CHECK(pixel(image, 300, 170).r > 100);
    SDL_DestroyRenderer(sdl);
    SDL_DestroySurface(surface);
}

TEST_CASE("the software backend clips triangles to a draw's clip region") {
    SDL_Surface* surface = SDL_CreateSurface(320, 180, SDL_PIXELFORMAT_RGBA32);
    REQUIRE(surface != nullptr);
    SDL_Renderer* sdl = SDL_CreateSoftwareRenderer(surface);
    REQUIRE(sdl != nullptr);
    {
        auto backend = detail::createSoftwareBackend(sdl);
        backend->createMesh(1, std::make_shared<const MeshData>(primitives::plane({20.0f, 20.0f})));
        Frame3D frame;
        frame.view = testView(320.0f / 180.0f);
        frame.clipRegions.push_back(
            {{Plane{{1.0f, 0.0f, 0.0f}, 0.0f}}, {}, Mat4::identity()}); // keep x >= 0
        Batch3D floorBatch;
        floorBatch.mesh = 1;
        floorBatch.unlit = true;
        floorBatch.clipRegion = 1;
        floorBatch.instances.push_back({Mat4::identity(), {0.6f, 0.6f, 0.6f, 1.0f}});
        frame.batches = {floorBatch};
        backend->render(frame);
        SDL_FlushRenderer(sdl);
    }
    ImageData image{320, 180, {}};
    image.rgba.assign(static_cast<const std::uint8_t*>(surface->pixels),
                      static_cast<const std::uint8_t*>(surface->pixels) + 320 * 180 * 4);
    maybeSave(image, "software-clip");
    const Rgb left = pixel(image, 60, 170);
    const Rgb rightSide = pixel(image, 260, 170);
    CHECK(left.b > 200); // the clear color: the floor's left half was clipped away
    CHECK(left.r < 30);
    CHECK(rightSide.r > 100); // gray floor
    CHECK(rightSide.r == doctest::Approx(rightSide.b).epsilon(0.1));
    SDL_DestroyRenderer(sdl);
    SDL_DestroySurface(surface);
}

TEST_CASE("draws in a clip region are lit where its lightFrom puts them") {
    // The same lit floor twice: as it is, and in a region whose lights see
    // it turned upside down (facing away from the sun), so it is darker.
    auto render = [](const Mat4& lightFrom) {
        SDL_Surface* surface = SDL_CreateSurface(320, 180, SDL_PIXELFORMAT_RGBA32);
        REQUIRE(surface != nullptr);
        SDL_Renderer* sdl = SDL_CreateSoftwareRenderer(surface);
        REQUIRE(sdl != nullptr);
        {
            auto backend = detail::createSoftwareBackend(sdl);
            backend->createMesh(
                1, std::make_shared<const MeshData>(primitives::plane({20.0f, 20.0f})));
            Frame3D frame;
            frame.view = testView(320.0f / 180.0f);
            frame.sun.direction = -kUp;
            frame.sun.intensity = 1.0f;
            frame.clipRegions.push_back({{}, {}, lightFrom});
            Batch3D floorBatch;
            floorBatch.mesh = 1;
            floorBatch.clipRegion = 1;
            floorBatch.instances.push_back({Mat4::identity(), {0.6f, 0.6f, 0.6f, 1.0f}});
            frame.batches = {floorBatch};
            backend->render(frame);
            SDL_FlushRenderer(sdl);
        }
        const auto* px = static_cast<const std::uint8_t*>(surface->pixels);
        const int red = px[(170 * 320 + 160) * 4];
        SDL_DestroyRenderer(sdl);
        SDL_DestroySurface(surface);
        return red;
    };
    const int direct = render(Mat4::identity());
    const int flipped = render(Mat4::rotation(Quat::axisAngle({0.0f, 0.0f, 1.0f}, kPi)));
    CHECK(direct > flipped + 40);
}

TEST_CASE("the far end of a portal gets its own shadow map, fitted where it really is") {
    Renderer3D r;
    const Mesh cube = r.createMesh(primitives::box());
    r.beginFrame(testView());
    r.setSun({});
    // A copy seen through a portal that really stands 200 meters away.
    const Mat4 farAway = Mat4::translation({200.0f, 0.0f, 0.0f});
    const std::uint32_t window = r.addClipRegion({Plane{{0.0f, 0.0f, 1.0f}, 5.0f}}, {}, farAway);
    const std::uint32_t other = r.addClipRegion({Plane{{1.0f, 0.0f, 0.0f}, 5.0f}}, {}, farAway);
    const std::uint32_t near = r.addClipRegion({Plane{{1.0f, 0.0f, 0.0f}, 5.0f}});
    r.setFarShadow(window);
    r.draw(cube, Mat4::identity());                        // here
    r.draw(cube, Mat4::translation({200.0f, 0.0f, 0.0f})); // there: casts for the copy
    Material3D copy;
    copy.clipRegion = window;
    r.draw(cube, Mat4::identity(), copy);
    r.endFrame();
    const Frame3D& f = r.frame();
    CHECK(f.farShadow);
    CHECK(f.clipRegions[window - 1].farShadow);
    CHECK(f.clipRegions[other - 1].farShadow); // same far end
    CHECK_FALSE(f.clipRegions[near - 1].farShadow);
    // Each map holds only the casters around its own end.
    auto count = [](const std::vector<Batch3D>& batches) {
        std::size_t n = 0;
        for (const Batch3D& b : batches) {
            n += b.instances.size();
        }
        return n;
    };
    CHECK(count(f.shadowBatches) == 1);
    REQUIRE(count(f.farShadowBatches) == 1);
    CHECK(f.farShadowBatches[0].instances[0].world.m[12] == doctest::Approx(200.0f));

    // Without a request there is no far map.
    r.beginFrame(testView());
    r.setSun({});
    r.draw(cube, Mat4::identity());
    r.endFrame();
    CHECK_FALSE(r.frame().farShadow);
    CHECK(r.frame().farShadowBatches.empty());
}
