// Graphics quality: what caps the work of a 3D picture, and the resolution that follows the frame
// rate.
#include "TestUtil.hpp"

#include <splitter/render/Mesh.hpp>
#include <splitter/render/Quality3D.hpp>
#include <splitter/render/Renderer3D.hpp>
#include <splitter/runtime/Game.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

using namespace splitter;

namespace {

/// Plays `seconds` of a game whose GPU needs `cost(lines)` seconds a frame, on a 60 Hz screen
/// that every frame waits for. Returns how often the resolution changed.
int play(ResolutionGovernor& governor, double seconds, const std::function<double(int)>& cost) {
    int changes = 0;
    for (double at = 0.0; at < seconds;) {
        constexpr double kScreen = 1.0 / 60.0;
        const double frame = std::ceil(cost(governor.lines()) / kScreen - 1e-9) * kScreen;
        changes += governor.frame(frame, frame - 0.004) ? 1 : 0;
        at += frame;
    }
    return changes;
}

/// Like a GPU that draws `lines` lines (of a wide screen) in 1/60 s.
std::function<double(int)> keepsUpWith(int lines) {
    return [lines](int drawn) {
        const double share = static_cast<double>(drawn) / lines;
        return share * share / 60.0;
    };
}

void withGpu(const Quality3D& quality, int width, int height,
             const std::function<void(Renderer3D&)>& body) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        MESSAGE("skipped: no video subsystem");
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        return;
    }
    {
        Renderer3D renderer;
        renderer.setQuality(quality);
        if (!renderer.initOffscreen(width, height)) {
            MESSAGE("skipped: no GPU device");
        } else {
            body(renderer);
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}

/// A floor in the sun with a box over it, and a pool beside it.
ImageData picture(Renderer3D& renderer) {
    const Mesh box = renderer.createMesh(primitives::box());
    View3D view;
    view.eye = {0.0f, 9.0f, 0.01f};
    view.view = Mat4::lookAt(view.eye, {}, {0.0f, 0.0f, -1.0f});
    view.projection = Mat4::perspective(degreesToRadians(60.0f), 2.0f, 0.1f, 60.0f);
    renderer.beginFrame(view);
    SunLight sun;
    sun.direction = normalize(Vec3{0.8f, -1.0f, 0.0f});
    renderer.setSun(sun);
    renderer.draw(box, Mat4::translation({0.0f, -0.5f, 0.0f}) * Mat4::scaling({30, 1, 30}));
    renderer.draw(box, Mat4::translation({-3.0f, 1.5f, 0.0f}));
    Material3D water;
    water.color = {0.0f, 0.1f, 0.3f, 1.0f};
    water.liquid = Liquid3D{};
    water.castShadows = false;
    renderer.draw(box, Mat4::translation({5.0f, 0.5f, 0.0f}) * Mat4::scaling({3, 1, 3}), water);
    renderer.endFrame();
    renderer.render();
    auto image = renderer.readPixels();
    REQUIRE(image);
    return std::move(*image);
}

/// Red and blue at a place, from 0 to 1 across the picture.
std::pair<int, int> at(const ImageData& image, float x, float y) {
    const auto px = static_cast<std::size_t>(x * static_cast<float>(image.width));
    const auto py = static_cast<std::size_t>(y * static_cast<float>(image.height));
    const std::size_t i = (py * static_cast<std::size_t>(image.width) + px) * 4;
    return {image.rgba[i], image.rgba[i + 2]};
}

} // namespace

TEST_CASE("the resolution falls until the GPU keeps up, and settles there") {
    ResolutionGovernor governor;
    governor.reset(400, 1080, 1.0 / 60.0);
    CHECK(governor.lines() == 1080);
    play(governor, 10.0, keepsUpWith(700));
    CHECK(governor.lines() <= 700);
    CHECK(governor.lines() >= 500);
    // It looks for more now and then, and less and less often where there is none.
    play(governor, 300.0, keepsUpWith(700));
    const int changes = play(governor, 120.0, keepsUpWith(700));
    CHECK(changes <= 4);
    // It never goes below the least, however slow the GPU is.
    play(governor, 30.0, keepsUpWith(100));
    CHECK(governor.lines() == 400);
}

TEST_CASE("the resolution comes back when a heavy scene is over") {
    ResolutionGovernor governor;
    governor.reset(400, 1080, 1.0 / 60.0);
    play(governor, 10.0, keepsUpWith(500));
    CHECK(governor.lines() <= 500);
    play(governor, 150.0, keepsUpWith(2000));
    CHECK(governor.lines() == 1080);
}

TEST_CASE("the resolution stays when fewer pixels would not help") {
    ResolutionGovernor governor;
    governor.reset(400, 1080, 1.0 / 60.0);
    for (int i = 0; i < 300; ++i) {
        governor.frame(0.033, 0.001); // the CPU is what is slow
    }
    CHECK(governor.lines() == 1080);
    for (int i = 0; i < 20; ++i) {
        governor.frame(0.016, 0.01);
        governor.frame(1.5, 1.4); // loading
    }
    CHECK(governor.lines() == 1080);
    governor.reset(0, 1080, 1.0 / 60.0); // not asked to follow anything
    play(governor, 10.0, keepsUpWith(300));
    CHECK(governor.lines() == 1080);
}

TEST_CASE("game.json sets the quality for computers and for phones") {
    test::TempDir dir("quality-settings");
    const auto load = [&](const std::string& json, std::string* error = nullptr) {
        dir.write("game.json", json);
        return GameSettings::load(dir.path(), error);
    };
    CHECK(load("{}")->quality == GameSettings::defaultQuality());
    CHECK(load(R"({"quality": "medium"})")->quality == *Quality3D::preset("medium"));
    CHECK(load(R"({"phoneQuality": "low"})")->quality == GameSettings::defaultQuality());
    const auto custom = load(R"({"quality": {"preset": "low", "lines": 900, "msaa": 2}})");
    REQUIRE(custom);
    Quality3D expected = *Quality3D::preset("low");
    expected.lines = 900;
    expected.msaa = 2;
    CHECK(custom->quality == expected);
    for (const char* wrong :
         {R"({"quality": "best"})", R"({"quality": 3})", R"({"phoneQuality": {"lines": "all"}})",
          R"({"quality": {"line": 3}})", R"({"quality": {"sunShadowSize": 1000}})",
          R"({"quality": {"targetFps": 0}})", R"({"quality": {"foliage": 2}})",
          R"({"quality": {"gpuParticles": -1}})"}) {
        std::string error;
        CAPTURE(wrong);
        CHECK_FALSE(load(wrong, &error));
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("low quality draws fewer pixels, and still shadows and liquids (skipped without a GPU)") {
    ImageData full;
    withGpu(*Quality3D::preset("high"), 512, 256,
            [&](Renderer3D& renderer) { full = picture(renderer); });
    if (full.rgba.empty()) {
        return;
    }
    CHECK(full.width == 512);
    Quality3D low = *Quality3D::preset("low");
    low.lines = 192;
    low.minLines = 96;
    withGpu(low, 512, 256, [&](Renderer3D& renderer) {
        const auto compare = [&](const ImageData& image) {
            // Lit floor, shadow, box, and pool look about the same.
            for (const float x : {0.1f, 0.3f, 0.4f, 0.55f, 0.9f}) {
                CAPTURE(x);
                const auto [red, blue] = at(image, x, 0.5f);
                const auto [fullRed, fullBlue] = at(full, x, 0.5f);
                CHECK(std::abs(red - fullRed) < 30);
                CHECK(std::abs(blue - fullBlue) < 30);
            }
        };
        const ImageData image = picture(renderer);
        CHECK(image.width == 384);
        CHECK(image.height == 192);
        CHECK(renderer.outputSize().x == 512.0f); // what games see stays
        compare(image);
        renderer.setLines(96);
        CHECK(picture(renderer).height == 96);
        renderer.setLines(1000); // no more than the quality allows
        CHECK(picture(renderer).height == 192);
        // Changes while it runs, as from a menu.
        renderer.setQuality(*Quality3D::preset("high"));
        const ImageData again = picture(renderer);
        CHECK(again.width == 512);
        compare(again);
    });
}
