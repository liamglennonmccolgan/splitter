// Lighting and post-processing: skies and image-based light, point and spot
// lights with shadows, tone mapping, bloom, and ambient occlusion.
#include "render/Backend3D.hpp"
#include "render/Tonemap.hpp"

#include <splitter/render/Components3D.hpp>
#include <splitter/render/RenderSystem3D.hpp>
#include <splitter/render/Renderer3D.hpp>
#include <splitter/render/Sky.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <cmath>
#include <string>

using namespace splitter;

namespace {

SkyImage solidSky(Vec3 color, int width = 64) {
    SkyImage sky;
    sky.width = width;
    sky.height = width / 2;
    for (int i = 0; i < sky.width * sky.height; ++i) {
        sky.rgb.insert(sky.rgb.end(), {color.x, color.y, color.z});
    }
    return sky;
}

/// A tiny Radiance .hdr: `width` x 1 pixels of one color, uncompressed RGBE.
std::string hdrFile(int width, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t e) {
    std::string file =
        "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X " + std::to_string(width) + "\n";
    for (int i = 0; i < width; ++i) {
        file += static_cast<char>(r);
        file += static_cast<char>(g);
        file += static_cast<char>(b);
        file += static_cast<char>(e);
    }
    return file;
}

View3D lookingDown(float aspect) {
    View3D v;
    v.eye = {0.0f, 6.0f, 6.0f};
    v.view = Mat4::lookAt(v.eye, {});
    v.projection = Mat4::perspective(degreesToRadians(50.0f), aspect, 0.1f, 60.0f);
    v.clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
    v.ambient = {0.0f, 0.0f, 0.0f, 1.0f};
    v.post.bloom = 0.0f;
    v.post.ambientOcclusion = 0.0f;
    v.post.antialiasing = PostProcess3D::Antialiasing::None;
    v.post.tonemap = PostProcess3D::Tonemap::None;
    return v;
}

int brightness(const ImageData& image, int x, int y) {
    const auto i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) +
                    static_cast<std::size_t>(x)) *
                   4;
    return image.rgba[i] + image.rgba[i + 1] + image.rgba[i + 2];
}

/// Where a world point lands on a 160x90 image of `view`.
std::pair<int, int> pixelOf(const View3D& view, Vec3 p) {
    const Vec4 c = view.projection * view.view * Vec4{p.x, p.y, p.z, 1.0f};
    return {static_cast<int>((c.x / c.w * 0.5f + 0.5f) * 160.0f),
            static_cast<int>((0.5f - c.y / c.w * 0.5f) * 90.0f)};
}

/// Runs `body` with the GPU available, or notes that it was skipped.
template <typename Body> void withGpu(Body body) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        MESSAGE("skipped: no video subsystem");
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        return;
    }
    {
        Renderer3D probe;
        if (!probe.initOffscreen(16, 16)) {
            MESSAGE("skipped: no GPU device");
        } else {
            body();
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}

} // namespace

TEST_CASE("sky images: directions, gradients, blur levels, and diffuse light") {
    // Texture coordinates and directions are inverses; up is v = 0, forward (-Z) is u = 0.5.
    for (const Vec3 d : {Vec3{0, 0, -1}, Vec3{1, 0, 0}, Vec3{0.3f, 0.8f, 0.5f}}) {
        const Vec3 back = skyDirection(skyUv(d));
        CHECK(dot(back, normalize(d)) == doctest::Approx(1.0f).epsilon(1e-4));
    }
    CHECK(skyUv({0, 1, 0}).y == doctest::Approx(0.0f));
    CHECK(skyUv({0, 0, -1}).x == doctest::Approx(0.5f));

    // A uniformly white sky lights a white surface to exactly white from any side.
    const EnvironmentData white = buildEnvironment(solidSky({1, 1, 1}));
    for (const Vec3 n : {Vec3{0, 1, 0}, Vec3{0, -1, 0}, Vec3{1, 0, 0}, Vec3{0.6f, 0, 0.8f}}) {
        const Vec3 e = irradianceAt(white.irradiance, n);
        CHECK(e.x == doctest::Approx(1.0f).epsilon(0.02));
    }
    // Each level halves, down to 8 wide.
    REQUIRE(white.levels.size() == 4);
    CHECK(white.levels[0].width == 64);
    CHECK(white.levels[3].width == 8);
    CHECK(sampleEnvironment(white, {0, 0, -1}, 1.5f).y == doctest::Approx(1.0f));

    // A gradient sky: bright zenith, dark ground, and a sun disk where the light comes from.
    SkyGradient gradient;
    gradient.sunDirection = normalize(Vec3{0.0f, -1.0f, -1.0f}); // sun up ahead, behind -Z
    const SkyImage sky = makeGradientSky(gradient, 256);
    const EnvironmentData env = buildEnvironment(sky);
    const Vec3 up = sampleEnvironment(env, {0, 1, 0}, 0);
    const Vec3 down = sampleEnvironment(env, {0, -1, 0}, 0);
    const Vec3 sun = sampleEnvironment(env, {0, 1, 1}, 0);
    CHECK(up.z > down.z);
    CHECK(sun.x > 10.0f);
    // Diffuse light from above is brighter (and bluer) than from below.
    const Vec3 fromAbove = irradianceAt(env.irradiance, {0, 1, 0});
    const Vec3 fromBelow = irradianceAt(env.irradiance, {0, -1, 0});
    CHECK(fromAbove.z > fromBelow.z);

    // Rotation turns the sky about the vertical: the sun moves around the horizon.
    const EnvironmentData turned = buildEnvironment(sky, 90.0f);
    CHECK(sampleEnvironment(turned, {0, 1, 1}, 0).x < 2.0f);
    CHECK(sampleEnvironment(turned, {-1, 1, 0}, 0).x > 10.0f);

    // The plain ambient's hemisphere: full from above, 30% from below.
    const auto hemi = hemisphereIrradiance({1.0f, 1.0f, 1.0f, 1.0f});
    CHECK(irradianceAt(hemi, {0, 1, 0}).x == doctest::Approx(1.0f));
    CHECK(irradianceAt(hemi, {0, -1, 0}).x == doctest::Approx(0.3f));
    CHECK(irradianceAt(hemi, {1, 0, 0}).x == doctest::Approx(0.65f));
}

TEST_CASE("sky images decode from Radiance .hdr (linear) and PNG (sRGB)") {
    // RGBE (128, 64, 32, 129): mantissa / 256 * 2^(129 - 128).
    const std::string hdr = hdrFile(4, 128, 64, 32, 129);
    const auto image = decodeSkyImage(hdr);
    REQUIRE(image.has_value());
    CHECK(image->width == 4);
    CHECK(image->height == 1);
    CHECK(image->at(0, 0).x == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(image->at(3, 0).y == doctest::Approx(0.5f).epsilon(0.01));
    CHECK_FALSE(decodeSkyImage(std::string("not an image")).has_value());
}

TEST_CASE("tone mapping: neutral keeps mid-tones, every curve rolls highlights under white") {
    PostProcess3D post;
    post.tonemap = PostProcess3D::Tonemap::Neutral;
    const Vec3 mid = detail::tonemap({0.5f, 0.3f, 0.2f}, post);
    CHECK(mid.x == doctest::Approx(0.46f).epsilon(0.01)); // only the small black offset
    CHECK(mid.y == doctest::Approx(0.26f).epsilon(0.01));
    for (const auto curve : {PostProcess3D::Tonemap::Neutral, PostProcess3D::Tonemap::Aces,
                             PostProcess3D::Tonemap::Reinhard}) {
        post.tonemap = curve;
        const float bright = detail::tonemap({4.0f, 4.0f, 4.0f}, post).x;
        const float brighter = detail::tonemap({16.0f, 16.0f, 16.0f}, post).x;
        CHECK(bright < 1.0f);
        CHECK(brighter > bright);
    }
    post.tonemap = PostProcess3D::Tonemap::None;
    post.exposure = 2.0f;
    CHECK(detail::tonemap({0.25f, 0.0f, 0.0f}, post).x == doctest::Approx(0.5f));
    CHECK(detail::tonemap({4.0f, 0.0f, 0.0f}, post).x == doctest::Approx(1.0f));

    // The PostProcess component's names map onto the renderer's settings.
    PostProcess component;
    component.tonemap = "aces";
    component.antialiasing = "none";
    component.ambientOcclusion = 3.0f;
    const PostProcess3D mapped = postProcess3D(component);
    CHECK(mapped.tonemap == PostProcess3D::Tonemap::Aces);
    CHECK(mapped.antialiasing == PostProcess3D::Antialiasing::None);
    CHECK(mapped.ambientOcclusion == 1.0f); // clamped
}

TEST_CASE("point and spot lights get shadow tiles nearest first, with their own casters") {
    Renderer3D r; // headless: culling and shadow views still happen
    const Mesh cube = r.createMesh(primitives::box());
    View3D view = lookingDown(16.0f / 9.0f);
    r.beginFrame(view);
    LocalLight3D spot;
    spot.position = {0.0f, 4.0f, 0.0f};
    spot.direction = {0.0f, -1.0f, 0.0f};
    spot.outerAngle = 30.0f;
    spot.innerAngle = 50.0f; // clamped to the outer angle
    spot.range = 10.0f;
    spot.shadows = true;
    r.addLight(spot);
    LocalLight3D point;
    point.position = {5.0f, 1.0f, 0.0f};
    point.range = 3.0f;
    point.shadows = true;
    r.addLight(point);
    LocalLight3D unshadowed;
    unshadowed.position = {-3.0f, 1.0f, 0.0f};
    r.addLight(unshadowed);
    r.draw(cube, Mat4::identity());                        // under the spot
    r.draw(cube, Mat4::translation({5.0f, 0.0f, -1.5f}));  // next to the point light
    r.draw(cube, Mat4::translation({-20.0f, 0.0f, 0.0f})); // out of every light's reach
    r.endFrame();

    const Frame3D& frame = r.frame();
    REQUIRE(frame.lights.size() == 3);
    CHECK(r.stats().shadowViews == 7); // 1 spot + 6 cube faces
    REQUIRE(frame.localShadows.size() == 7);
    for (std::size_t i = 0; i < frame.localShadows.size(); ++i) {
        CHECK(frame.localShadows[i].tile == static_cast<int>(i));
    }
    for (const LocalLight3D& l : frame.lights) {
        if (l.spot()) {
            CHECK(l.innerAngle == doctest::Approx(30.0f));
            CHECK(l.shadowView >= 0);
            // The spot's view sees only the cube below it.
            const auto& batches =
                frame.localShadows[static_cast<std::size_t>(l.shadowView)].batches;
            REQUIRE(batches.size() == 1);
            CHECK(batches[0].instances.size() == 1);
        } else if (l.shadows) {
            CHECK(l.shadowView >= 0);
            std::size_t casters = 0;
            for (int f = 0; f < 6; ++f) {
                for (const Batch3D& b :
                     frame.localShadows[static_cast<std::size_t>(l.shadowView + f)].batches) {
                    casters += b.instances.size();
                }
            }
            CHECK(casters >= 1);
        } else {
            CHECK(l.shadowView == -1);
        }
    }

    // The atlas runs out: only two point lights (12 tiles) of four get shadows after 4 spots.
    r.beginFrame(view);
    for (int i = 0; i < 4; ++i) {
        LocalLight3D s = spot;
        s.position.x = static_cast<float>(i) * 0.1f;
        r.addLight(s);
    }
    for (int i = 0; i < 4; ++i) {
        LocalLight3D p = point;
        p.position = {static_cast<float>(i), 1.0f, 1.0f + static_cast<float>(i)};
        r.addLight(p);
    }
    r.endFrame();
    CHECK(r.stats().shadowViews == 16);
    int shadowed = 0;
    for (const LocalLight3D& l : r.frame().lights) {
        shadowed += l.shadowView >= 0 ? 1 : 0;
    }
    CHECK(shadowed == 6);
}

TEST_CASE("the software backend lights spot cones, uses sky light, and tone maps") {
    SDL_Surface* surface = SDL_CreateSurface(160, 90, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer* sdl = SDL_CreateSoftwareRenderer(surface);
    REQUIRE(sdl != nullptr);
    auto render = [&](const Frame3D& frame, Vec3 at) {
        auto backend = detail::createSoftwareBackend(sdl);
        backend->createMesh(1, std::make_shared<const MeshData>(primitives::plane({20, 20})));
        backend->createEnvironment(
            7, std::make_shared<const EnvironmentData>(buildEnvironment(solidSky({0.5f, 0, 0}))));
        backend->render(frame);
        SDL_FlushRenderer(sdl);
        ImageData image{160, 90, {}};
        image.rgba.assign(static_cast<const std::uint8_t*>(surface->pixels),
                          static_cast<const std::uint8_t*>(surface->pixels) + 160 * 90 * 4);
        const auto [x, y] = pixelOf(frame.view, at);
        return std::pair{
            brightness(image, x, y),
            image.rgba[(static_cast<std::size_t>(y) * 160u + static_cast<std::size_t>(x)) * 4u]};
    };
    Frame3D frame;
    frame.view = lookingDown(160.0f / 90.0f);
    frame.sun.intensity = 0.0f;
    Batch3D floor;
    floor.mesh = 1;
    floor.surface.pbr.roughness = 1.0f;
    floor.instances.push_back({Mat4::identity(), {0.8f, 0.8f, 0.8f, 1.0f}});
    frame.batches = {floor};

    LocalLight3D spot;
    spot.position = {0.0f, 3.0f, 0.0f};
    spot.direction = {0.0f, -1.0f, 0.0f};
    spot.outerAngle = 25.0f;
    spot.innerAngle = 20.0f;
    spot.range = 10.0f;
    frame.lights = {spot};
    const int inside = render(frame, {0.0f, 0.0f, 0.0f}).first;
    const int outside = render(frame, {3.0f, 0.0f, 3.0f}).first;
    CHECK(inside > 300);
    CHECK(outside < 30);

    // A red sky lights the floor red.
    frame.lights.clear();
    frame.view.environment = 7;
    const auto [skyLit, red] = render(frame, {0.0f, 0.0f, 0.0f});
    CHECK(red > 100);
    CHECK(skyLit < red + 60); // little green or blue

    // Exposure brightens.
    frame.view.post.exposure = 2.0f;
    CHECK(render(frame, {0.0f, 0.0f, 0.0f}).second > red + 30);
    SDL_DestroyRenderer(sdl);
    SDL_DestroySurface(surface);
}

TEST_CASE("the GPU backend draws spot light shadows, skies, bloom, and ambient occlusion "
          "(skipped without a GPU)") {
    withGpu([] {
        const View3D base = lookingDown(160.0f / 90.0f);
        struct Options {
            LocalLight3D light;
            bool blocker = false;
            bool resting = false; // a cube standing on the floor
            bool glow = false;
            std::uint32_t environment = 0;
            PostProcess3D post;
            Vec3 ambient;
        };
        const auto render = [&](const Options& o) {
            Renderer3D r;
            REQUIRE(r.initOffscreen(160, 90));
            const Mesh floor = r.createMesh(primitives::plane({20, 20}));
            const Mesh cube = r.createMesh(primitives::box());
            EnvironmentMap3D sky;
            View3D view = base;
            view.post = o.post;
            view.ambient = {o.ambient.x, o.ambient.y, o.ambient.z, 1.0f};
            if (o.environment != 0) {
                sky = r.createEnvironment(std::make_shared<const EnvironmentData>(
                    buildEnvironment(solidSky({0.0f, 0.0f, 0.6f}))));
                view.environment = sky.id();
            }
            r.beginFrame(view);
            if (o.light.range > 0.0f) {
                r.addLight(o.light);
            }
            Material3D matte;
            matte.roughness = 1.0f;
            r.draw(floor, Mat4::identity(), matte);
            if (o.blocker) {
                r.draw(cube, Mat4::translation({0.0f, 1.5f, 0.0f}), matte);
            }
            if (o.resting) {
                r.draw(cube, Mat4::translation({0.0f, 0.5f, 0.0f}), matte);
            }
            if (o.glow) {
                Material3D glow = matte;
                glow.color = {0, 0, 0, 1};
                glow.emissive = {20.0f, 20.0f, 20.0f};
                r.draw(cube, Mat4::trs({2.0f, 0.5f, 0.0f}, {}, {0.3f, 0.3f, 0.3f}), glow);
            }
            r.endFrame();
            r.render();
            return *r.readPixels();
        };
        Options spotOptions;
        spotOptions.light.position = {0.0f, 4.0f, 0.0f};
        spotOptions.light.direction = {0.0f, -1.0f, 0.0f};
        spotOptions.light.outerAngle = 35.0f;
        spotOptions.light.innerAngle = 30.0f;
        spotOptions.light.range = 12.0f;
        spotOptions.light.intensity = 2.0f;
        spotOptions.light.shadows = true;
        spotOptions.post = base.post;

        // The cube between the spot and the floor shadows the floor's center.
        const auto [cx, cy] = pixelOf(base, {0.0f, 0.0f, 0.6f}); // floor just past the cube's foot
        const auto [ox, oy] = pixelOf(base, {2.5f, 0.0f, 0.5f}); // lit floor inside the cone
        const auto [fx, fy] = pixelOf(base, {6.0f, 0.0f, 1.0f}); // outside the cone
        const ImageData open = render(spotOptions);
        Options blocked = spotOptions;
        blocked.blocker = true;
        const ImageData shadowed = render(blocked);
        CHECK(brightness(open, ox, oy) > 150);
        CHECK(brightness(open, fx, fy) < 20);
        CHECK(brightness(shadowed, ox, oy) > 150);
        CHECK(brightness(shadowed, cx, cy) < brightness(open, cx, cy) / 3);

        // A point light shadows in every direction too.
        Options pointOptions = spotOptions;
        pointOptions.light.outerAngle = 0.0f;
        pointOptions.light.position = {0.0f, 3.5f, 0.0f};
        pointOptions.blocker = true;
        const ImageData pointShadowed = render(pointOptions);
        CHECK(brightness(pointShadowed, ox, oy) > 100);
        CHECK(brightness(pointShadowed, cx, cy) < brightness(pointShadowed, ox, oy) / 3);

        // An environment map is drawn behind the scene and lights it blue.
        Options skyOptions;
        skyOptions.post = base.post;
        skyOptions.environment = 1;
        const ImageData skyLit = render(skyOptions);
        const auto blueAt = [&](const ImageData& image, int x, int y) {
            return image
                .rgba[(static_cast<std::size_t>(y) * 160u + static_cast<std::size_t>(x)) * 4u + 2u];
        };
        CHECK(blueAt(skyLit, 80, 2) > 180);  // the sky at the top of the image
        CHECK(blueAt(skyLit, ox, oy) > 120); // the floor, lit by it
        CHECK(
            skyLit.rgba[(static_cast<std::size_t>(oy) * 160u + static_cast<std::size_t>(ox)) * 4u] <
            20);

        // Bloom spreads a bright light onto the pixels around it.
        Options glowOptions;
        glowOptions.post = base.post;
        glowOptions.glow = true;
        const auto [gx, gy] = pixelOf(base, {2.0f, 0.5f, 0.0f});
        const ImageData sharp = render(glowOptions);
        glowOptions.post.bloom = 0.3f;
        const ImageData bloomed = render(glowOptions);
        CHECK(brightness(bloomed, gx, gy + 12) > brightness(sharp, gx, gy + 12) + 30);

        // Ambient occlusion darkens the floor around the foot of a cube, not far from it.
        Options aoOptions;
        aoOptions.post = base.post;
        aoOptions.ambient = {0.6f, 0.6f, 0.6f};
        aoOptions.resting = true;
        aoOptions.post.aoRadius = 1.0f;
        const auto [ax, ay] = pixelOf(base, {0.0f, 0.5f, 0.0f}); // the cube's center
        const ImageData flat = render(aoOptions);
        aoOptions.post.ambientOcclusion = 1.0f;
        const ImageData occluded = render(aoOptions);
        // The floor in a ring around the cube (2 to 9 pixels out) gets darker.
        int darker = 0;
        for (int y = ay - 9; y <= ay + 9; ++y) {
            for (int x = ax - 9; x <= ax + 9; ++x) {
                if (std::abs(x - ax) > 6 || std::abs(y - ay) > 6) {
                    darker += brightness(flat, x, y) - brightness(occluded, x, y) > 12 ? 1 : 0;
                }
            }
        }
        CHECK(darker > 20);
        CHECK(brightness(occluded, fx, fy) > brightness(flat, fx, fy) - 15);
    });
}
