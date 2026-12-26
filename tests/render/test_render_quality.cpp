// Smooth edges (multisampling), particles that fade into what they touch and take on
// the scene's light, and ground textures that do not stretch down cliffs.
#include "TestUtil.hpp"

#include "render/Backend3D.hpp"

#include <splitter/assets/AssetManager.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/render/Mesh.hpp>
#include <splitter/render/Particles.hpp>
#include <splitter/render/RenderSystem3D.hpp>
#include <splitter/render/Renderer3D.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

using namespace splitter;

namespace {

constexpr int kSize = 96;

/// Looks along -Z from 6 m in front of the origin. White is exactly white.
View3D straightOn() {
    View3D view;
    view.eye = {0.0f, 0.0f, 6.0f};
    view.view = Mat4::lookAt(view.eye, {});
    view.projection = Mat4::perspective(degreesToRadians(50.0f), 1.0f, 0.1f, 60.0f);
    view.clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
    view.ambient = {0.0f, 0.0f, 0.0f, 1.0f};
    view.post.bloom = 0.0f;
    view.post.ambientOcclusion = 0.0f;
    view.post.antialiasing = PostProcess3D::Antialiasing::None;
    view.post.tonemap = PostProcess3D::Tonemap::None;
    return view;
}

/// Runs `body` with a small GPU renderer, or notes that it was skipped.
void withGpu(const std::function<void(Renderer3D&)>& body) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        MESSAGE("skipped: no video subsystem");
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        return;
    }
    {
        Renderer3D renderer;
        if (!renderer.initOffscreen(kSize, kSize)) {
            MESSAGE("skipped: no GPU device");
        } else {
            body(renderer);
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}

ImageData picture(Renderer3D& renderer, const View3D& view, const std::function<void()>& draw,
                  const SunLight* sun = nullptr) {
    renderer.beginFrame(view);
    if (sun != nullptr) {
        renderer.setSun(*sun);
    }
    draw();
    renderer.endFrame();
    renderer.render();
    auto image = renderer.readPixels();
    REQUIRE(image);
    return std::move(*image);
}

int red(const ImageData& image, int x, int y) {
    return image.rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) +
                       static_cast<std::size_t>(x)) *
                      4];
}

/// Pixels that are neither background nor fully covered.
int between(const ImageData& image) {
    int count = 0;
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            count += red(image, x, y) > 20 && red(image, x, y) < 235 ? 1 : 0;
        }
    }
    return count;
}

/// The middle of the picture.
int middle(const ImageData& image) {
    return red(image, image.width / 2, image.height / 2);
}

ParticleBatch3D puff(const Texture3D& texture, Vec3 position, float size) {
    ParticleBatch3D batch;
    batch.texture = texture.id();
    ParticleInstance p;
    p.position = position;
    p.size = size;
    p.color = {1.0f, 1.0f, 1.0f, 1.0f};
    batch.particles.push_back(p);
    return batch;
}

ImageData flatImage(std::uint8_t value, std::uint8_t alpha) {
    ImageData image{4, 4, {}};
    for (int i = 0; i < 16; ++i) {
        image.rgba.insert(image.rgba.end(), {value, value, value, alpha});
    }
    return image;
}

Material3D unlit(Color color) {
    Material3D material;
    material.color = color;
    material.unlit = true;
    material.castShadows = false;
    return material;
}

/// A wall of ground 4 m high facing +Z, as one steep slope of a terrain.
MeshData cliff() {
    MeshData mesh;
    for (const Vec3 p : {Vec3{-2, -2, 0}, Vec3{2, -2, 0}, Vec3{2, 2, 0}, Vec3{-2, 2, 0}}) {
        mesh.vertices.push_back({p, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}});
    }
    mesh.indices = {0, 1, 2, 0, 2, 3};
    mesh.computeBounds();
    return mesh;
}

/// Black and white bands, one above the other.
ImageData bands() {
    ImageData image{32, 32, {}};
    for (int y = 0; y < 32; ++y) {
        const std::uint8_t c = y < 16 ? 255 : 0;
        for (int x = 0; x < 32; ++x) {
            image.rgba.insert(image.rgba.end(), {c, c, c, 255});
        }
    }
    return image;
}

/// How much the middle column of a picture changes from top to bottom.
int changeDown(const std::function<int(int)>& at) {
    int low = 255;
    int high = 0;
    for (int y = 20; y < 76; ++y) {
        low = std::min(low, at(y));
        high = std::max(high, at(y));
    }
    return high - low;
}

} // namespace

TEST_CASE("PostProcess asks for samples per pixel, four unless told otherwise") {
    CHECK(PostProcess3D{}.msaa == 4);
    PostProcess post;
    CHECK(postProcess3D(post).msaa == 4);
    post.msaa = 0;
    CHECK(postProcess3D(post).msaa == 1);
    post.msaa = 100;
    CHECK(postProcess3D(post).msaa == 8);
}

TEST_CASE("multisampling smooths edges and leaves the rest alone (skipped without a GPU)") {
    withGpu([](Renderer3D& renderer) {
        const Mesh cube = renderer.createMesh(primitives::box());
        const Mat4 thin = Mat4::trs({}, Quat::axisAngle({0.0f, 0.0f, 1.0f}, 0.2f),
                                    {0.05f, 4.0f, 0.05f}); // less than a pixel wide
        const Mat4 block = Mat4::trs({1.5f, 0.0f, 0.0f}, {}, {1.0f, 1.0f, 1.0f});
        const auto draw = [&](int msaa) {
            View3D view = straightOn();
            view.post.msaa = msaa;
            return picture(renderer, view, [&] {
                renderer.draw(cube, thin, unlit({1.0f, 1.0f, 1.0f, 1.0f}));
                renderer.draw(cube, block, unlit({1.0f, 1.0f, 1.0f, 1.0f}));
            });
        };
        const ImageData jagged = draw(1);
        CHECK(between(jagged) == 0);
        for (const int samples : {4, 8, 4}) { // and back (2 is optional for a GPU)
            const ImageData smooth = draw(samples);
            CAPTURE(samples);
            CHECK(between(smooth) > 20);
            CHECK(red(smooth, 2, 2) == red(jagged, 2, 2));
            const int inside = kSize / 2 + 26;
            CHECK(red(jagged, inside, kSize / 2) > 250);
            CHECK(red(smooth, inside, kSize / 2) > 250);
        }
        CHECK(between(draw(1)) == 0);
    });
}

TEST_CASE("multisampling smooths holes in textures, and only those (skipped without a GPU)") {
    withGpu([](Renderer3D& renderer) {
        const Mesh cube = renderer.createMesh(primitives::box());
        // See-through toward the left.
        ImageData ramp{32, 32, {}};
        for (int i = 0; i < 32 * 32; ++i) {
            ramp.rgba.insert(ramp.rgba.end(),
                             {255, 255, 255, static_cast<std::uint8_t>((i % 32) * 8)});
        }
        const Texture3D holes = renderer.createTexture(ramp);
        const Texture3D faint = renderer.createTexture(flatImage(255, 90));
        const Mat4 turned =
            Mat4::trs({}, Quat::axisAngle({0.0f, 0.0f, 1.0f}, 0.2f), {3.0f, 3.0f, 0.1f});
        const auto draw = [&](const Texture3D& texture, float cutoff, int msaa) {
            View3D view = straightOn();
            view.post.msaa = msaa;
            Material3D material = unlit({1.0f, 1.0f, 1.0f, 1.0f});
            material.texture = &texture;
            material.alphaCutoff = cutoff;
            material.twoSided = true;
            return picture(renderer, view, [&] { renderer.draw(cube, turned, material); });
        };
        const auto edge = [](const ImageData& image) {
            int count = 0; // down the middle, away from the outline
            for (int y = 40; y < 56; ++y) {
                for (int x = 40; x < 56; ++x) {
                    count += red(image, x, y) > 20 && red(image, x, y) < 235 ? 1 : 0;
                }
            }
            return count;
        };
        CHECK(edge(draw(holes, 0.5f, 1)) == 0);
        CHECK(edge(draw(holes, 0.5f, 4)) >= 8);
        // Without a cutoff, a texture's alpha means nothing to an opaque surface.
        CHECK(middle(draw(faint, 0.0f, 1)) > 250);
        CHECK(middle(draw(faint, 0.0f, 4)) > 250);
    });
}

TEST_CASE("particle effects say how lit and how soft they are") {
    std::string error;
    auto effect = parseParticleEffect(R"({"lighting": 0.75, "softness": 2})", &error);
    REQUIRE(effect);
    CHECK(effect->lighting == 0.75f);
    CHECK(effect->softness == 2.0f);
    effect = parseParticleEffect(R"({"lighting": 3, "softness": -1})");
    REQUIRE(effect);
    CHECK(effect->lighting == 1.0f);
    CHECK(effect->softness == 0.0f);
    effect = parseParticleEffect("{}");
    REQUIRE(effect);
    CHECK(effect->lighting == 0.0f); // colors as they are, as before there was lighting
    CHECK(effect->softness == 0.5f);
    CHECK_FALSE(parseParticleEffect(R"({"softness": "very"})", &error));
    CHECK(error.find("softness") != std::string::npos);

    // They reach the renderer.
    test::TempDir dir("splitter_particle_quality");
    dir.write("smoke.json", R"({"rate": 100, "lighting": 1, "softness": 0.25})");
    AssetManager assets(dir.path());
    Renderer3D renderer;
    RenderAssets3D renderAssets(renderer, assets);
    ParticleSystem particles(assets);
    World world;
    registerParticleComponents(world.registry());
    const Entity e = world.create();
    world.add(e, Transform3D{});
    ParticleEmitter emitter;
    emitter.effect = "smoke.json";
    world.add(e, emitter);
    particles.step(world, 0.1f);
    renderer.beginFrame(straightOn());
    particles.draw3D(renderer, renderAssets);
    renderer.endFrame();
    REQUIRE(renderer.frame().particles.size() == 1);
    CHECK(renderer.frame().particles[0].lighting == 1.0f);
    CHECK(renderer.frame().particles[0].softness == 0.25f);
    particles.releaseTextures();
}

TEST_CASE("soft particles fade out in front of what they run into (skipped without a GPU)") {
    withGpu([](Renderer3D& renderer) {
        const Mesh cube = renderer.createMesh(primitives::box());
        const Texture3D white = renderer.createTexture(flatImage(255, 255));
        const Mat4 wall = Mat4::trs({0.0f, 0.0f, -0.5f}, {}, {8.0f, 8.0f, 1.0f}); // front at z = 0
        enum class Behind { Wall, Portal, Liquid, Nothing };
        const auto draw = [&](Behind behind, int msaa, float away, float softness, float ao = 0) {
            View3D view = straightOn();
            view.post.msaa = msaa;
            view.post.ambientOcclusion = ao;
            const ImageData image = picture(renderer, view, [&] {
                Material3D dark = unlit({0.0f, 0.0f, 0.0f, 1.0f});
                if (behind == Behind::Portal) {
                    dark.clipRegion =
                        renderer.addClipRegion({Plane{{1.0f, 0.0f, 0.0f}, 0.5f}}); // x > -0.5
                } else if (behind == Behind::Liquid) {
                    dark.unlit = false;
                    dark.specular = 0.0f;
                    dark.liquid = Liquid3D{};
                    dark.liquid->clarity = 0.0f;
                }
                if (behind != Behind::Nothing) {
                    renderer.draw(cube, wall, dark);
                }
                ParticleBatch3D batch = puff(white, {0.0f, 0.0f, away}, 2.0f);
                batch.softness = softness;
                renderer.drawParticles(batch);
            });
            return image;
        };
        for (const int msaa : {1, 4}) {
            CAPTURE(msaa);
            for (const Behind behind : {Behind::Wall, Behind::Portal, Behind::Liquid}) {
                CAPTURE(static_cast<int>(behind));
                CHECK(middle(draw(behind, msaa, 0.05f, 0.0f)) > 240); // cut off
                CHECK(middle(draw(behind, msaa, 0.05f, 0.5f)) < 60);  // nearly gone
                const int half = middle(draw(behind, msaa, 0.5f, 0.5f));
                CHECK(half > 150);
                CHECK(half < 220);
                CHECK(middle(draw(behind, msaa, 1.2f, 0.5f)) > 240); // well in front
            }
            CHECK(middle(draw(Behind::Nothing, msaa, 0.05f, 0.5f)) > 240);
            // Ambient occlusion draws part of the depth already.
            CHECK(middle(draw(Behind::Wall, msaa, 0.05f, 0.5f, 0.6f)) < 60);
            // The clipped wall is only there on the right of x = -0.5.
            const ImageData clipped = draw(Behind::Portal, msaa, 0.05f, 0.5f);
            CHECK(red(clipped, kSize / 2 - 12, kSize / 2) > 240);
        }
    });
}

TEST_CASE("lit particles take on the scene's light and shadows (skipped without a GPU)") {
    withGpu([](Renderer3D& renderer) {
        const Mesh cube = renderer.createMesh(primitives::box());
        const Texture3D white = renderer.createTexture(flatImage(255, 255));
        SunLight sun;
        sun.direction = normalize(Vec3{0.0f, -0.2f, -1.0f}); // from behind the camera
        sun.intensity = 0.8f;
        const auto draw = [&](float lighting, float intensity, bool shaded, bool lamp) {
            const View3D view = straightOn();
            sun.intensity = intensity;
            return picture(
                renderer, view,
                [&] {
                    ParticleBatch3D batch = puff(white, {}, 2.0f);
                    batch.lighting = lighting;
                    renderer.drawParticles(batch);
                    if (shaded) { // above and behind the camera, so not in the picture
                        renderer.draw(cube, Mat4::trs({0.0f, 2.0f, 10.0f}, {}, {6.0f, 6.0f, 0.2f}));
                    }
                    if (lamp) {
                        LocalLight3D light;
                        light.position = {0.0f, 0.0f, 2.0f};
                        light.color = {1.0f, 0.0f, 0.0f, 1.0f};
                        light.intensity = 2.0f;
                        light.range = 6.0f;
                        renderer.addLight(light);
                    }
                },
                &sun);
        };
        CHECK(middle(draw(0.0f, 0.0f, false, false)) > 250); // not lit: always itself
        CHECK(middle(draw(1.0f, 0.0f, false, false)) < 10);  // no light at all
        const int half = middle(draw(0.5f, 0.0f, false, false));
        CHECK(half > 150);
        CHECK(half < 220);
        const int sunny = middle(draw(1.0f, 0.8f, false, false));
        CHECK(sunny > 150);
        CHECK(middle(draw(1.0f, 0.8f, true, false)) < 30); // in shadow
        const ImageData lamp = draw(1.0f, 0.0f, false, true);
        CHECK(middle(lamp) > 150);
        const std::size_t green = (static_cast<std::size_t>(kSize) * kSize / 2 + kSize / 2) * 4 + 1;
        CHECK(lamp.rgba[green] < 10);
    });
}

TEST_CASE("ground textures lie on cliffs from the side (skipped without a GPU)") {
    withGpu([](Renderer3D& renderer) {
        const Mesh ground = renderer.createMesh(cliff());
        const Texture3D texture = renderer.createTexture(bands());
        const auto draw = [&](bool sides) {
            return picture(renderer, straightOn(), [&] {
                Material3D material = unlit({1.0f, 1.0f, 1.0f, 1.0f});
                material.texture = &texture;
                material.groundLayer = 0;
                material.groundSides = sides;
                material.uvScale = {0.5f, 0.5f};
                renderer.draw(ground, Mat4::identity(), material);
            });
        };
        const ImageData stretched = draw(false);
        CHECK(changeDown([&](int y) { return red(stretched, kSize / 2, y); }) < 10);
        const ImageData even = draw(true);
        CHECK(changeDown([&](int y) { return red(even, kSize / 2, y); }) > 200);
        // The image's top half (white) is up: from y = 0 down to -1 m comes its top.
        CHECK(red(even, kSize / 2, kSize / 2 + 8) > 200);
        CHECK(red(even, kSize / 2, kSize / 2 - 8) < 50);
    });
}

TEST_CASE("the software backend lights particles and lays ground textures on cliffs") {
    SDL_Surface* surface = SDL_CreateSurface(kSize, kSize, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer* sdl = SDL_CreateSoftwareRenderer(surface);
    REQUIRE(sdl != nullptr);
    const auto at = [&](int x, int y) {
        return static_cast<int>(
            static_cast<const std::uint8_t*>(surface->pixels)[y * surface->pitch + x * 4]);
    };
    auto backend = detail::createSoftwareBackend(sdl);
    Frame3D frame;
    frame.view = straightOn();
    frame.sun.direction = {0.0f, 0.0f, -1.0f};
    const auto lit = [&](float lighting, float intensity) {
        frame.sun.intensity = intensity;
        ParticleBatch3D batch;
        ParticleInstance p;
        p.size = 2.0f;
        p.color = {0.8f, 0.8f, 0.8f, 1.0f};
        batch.particles.push_back(p);
        batch.lighting = lighting;
        frame.particles = {batch};
        backend->render(frame);
        SDL_FlushRenderer(sdl);
        return at(kSize / 2, kSize / 2);
    };
    const int plain = lit(0.0f, 0.0f);
    CHECK(plain > 200);
    CHECK(lit(1.0f, 0.0f) < 10);
    CHECK(lit(1.0f, 1.5f) == doctest::Approx(plain).epsilon(0.02));
    frame.particles.clear();

    const detail::TextureData texture{TextureFormat::Rgba8, 32, 32, {bands().rgba}};
    REQUIRE(backend->createMesh(1, std::make_shared<MeshData>(cliff())));
    REQUIRE(backend->createTexture(1, texture));
    Batch3D ground;
    ground.mesh = 1;
    ground.surface.texture = 1;
    ground.surface.unlit = true;
    ground.surface.groundLayer = 0;
    ground.surface.uvScale = {0.5f, 0.5f};
    ground.instances.push_back({Mat4::identity(), {1.0f, 1.0f, 1.0f, 1.0f}});
    const auto change = [&](bool sides) {
        ground.surface.groundSides = sides;
        frame.batches = {ground};
        backend->render(frame);
        SDL_FlushRenderer(sdl);
        return changeDown([&](int y) { return at(kSize / 2, y); });
    };
    CHECK(change(false) < 10);
    CHECK(change(true) > 200);
    backend.reset();
    SDL_DestroyRenderer(sdl);
    SDL_DestroySurface(surface);
}
