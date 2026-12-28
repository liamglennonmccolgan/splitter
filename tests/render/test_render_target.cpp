#include <splitter/render/Renderer2D.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <vector>

using namespace splitter;

namespace {
/// A window that nobody sees, drawn by the processor, so that pixels can be checked anywhere.
/// `ready` is false where there is no such thing.
struct HiddenWindow {
    HiddenWindow() {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
        SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
        started = SDL_InitSubSystem(SDL_INIT_VIDEO);
        window = started ? SDL_CreateWindow("test", 64, 64, SDL_WINDOW_HIDDEN) : nullptr;
        ready = window != nullptr && renderer.init(window, false);
    }
    ~HiddenWindow() {
        renderer.shutdown();
        SDL_DestroyWindow(window);
        if (started) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        SDL_ResetHint(SDL_HINT_RENDER_DRIVER);
    }
    HiddenWindow(const HiddenWindow&) = delete;
    HiddenWindow& operator=(const HiddenWindow&) = delete;

    Renderer2D renderer;
    SDL_Window* window = nullptr;
    bool started = false;
    bool ready = false;
};

using Pixel = std::array<int, 4>;
Pixel at(const ImageData& image, int x, int y) {
    const auto i = static_cast<std::size_t>(y * image.width + x) * 4;
    return {image.rgba[i], image.rgba[i + 1], image.rgba[i + 2], image.rgba[i + 3]};
}
constexpr Pixel kClear{0, 0, 0, 0};
constexpr Pixel kRed{255, 0, 0, 255};
constexpr Pixel kGreen{0, 255, 0, 255};
constexpr Color red{1.0f, 0.0f, 0.0f, 1.0f};
constexpr Color green{0.0f, 1.0f, 0.0f, 1.0f};
} // namespace

TEST_CASE("drawing into a target leaves the frame around it alone") {
    Renderer2D renderer;
    renderer.setHeadlessSize(800, 600);
    renderer.beginFrame({{10.0f, 5.0f}, 6.0f, {}});
    renderer.drawScreenRect({1.0f, 2.0f, 3.0f, 4.0f}, red);

    CHECK(renderer.maxTextureSize() >= 8192);
    const auto target = renderer.createTarget(100, 50);
    REQUIRE(target.has_value());
    CHECK_FALSE(renderer.createTarget(0, 50).has_value());
    REQUIRE(renderer.beginTarget(*target, std::nullopt, {{0.0f, 0.0f}, 5.0f, {}}));
    CHECK(renderer.drawingToTarget());
    CHECK_FALSE(renderer.beginTarget(*target)); // not inside itself
    CHECK(renderer.outputSize() == Vec2{100.0f, 50.0f});
    renderer.drawScreenRect({0.0f, 0.0f, 1.0f, 1.0f}, red, 5);
    renderer.drawQuad(nullptr, {}, {0.0f, 0.0f}, {1.0f, 1.0f}, {0.5f, 0.5f}, 0.0f, {}, false, 1);
    renderer.endTarget();

    CHECK_FALSE(renderer.drawingToTarget());
    CHECK(renderer.outputSize() == Vec2{800.0f, 600.0f});
    CHECK(renderer.pixelsPerUnit() == doctest::Approx(100.0f));
    REQUIRE(renderer.targetCommands().size() == 2);
    CHECK(renderer.targetCommands()[0].dest == Rect{45.0f, 20.0f, 10.0f, 10.0f}); // lower layer

    renderer.endFrame();
    REQUIRE(renderer.commands().size() == 1);
    CHECK(renderer.commands()[0].dest == Rect{1.0f, 2.0f, 3.0f, 4.0f});
}

TEST_CASE("a target keeps its picture, and draws clip, blend, flip, and turn") {
    HiddenWindow hidden;
    if (!hidden.ready) {
        MESSAGE("no hidden window here: skipped");
        return;
    }
    Renderer2D& renderer = hidden.renderer;
    const auto target = renderer.createTarget(16, 8);
    REQUIRE(target.has_value());
    CHECK(at(*renderer.readTarget(*target), 5, 5) == kClear);

    REQUIRE(renderer.beginTarget(*target));
    DrawCommand clipped;
    clipped.dest = {0.0f, 0.0f, 16.0f, 8.0f};
    clipped.color = red;
    clipped.clipped = true;
    clipped.clip = {0.0f, 0.0f, 4.0f, 8.0f};
    renderer.draw(clipped);
    renderer.endTarget();

    REQUIRE(renderer.beginTarget(*target)); // on top of what is there
    renderer.drawScreenRect({8.0f, 0.0f, 4.0f, 8.0f}, green);
    DrawCommand hole;
    hole.dest = {0.0f, 0.0f, 1.0f, 1.0f};
    hole.color = {0.0f, 0.0f, 0.0f, 0.0f};
    hole.blend = Blend2D::Replace;
    renderer.draw(hole);
    renderer.endTarget();

    auto image = renderer.readTarget(*target);
    REQUIRE(image.has_value());
    CHECK(at(*image, 0, 0) == kClear);
    CHECK(at(*image, 3, 3) == kRed);
    CHECK(at(*image, 4, 3) == kClear);
    CHECK(at(*image, 9, 3) == kGreen);

    // A 2x2 texture whose top left texel, then its bottom right one, is green.
    std::vector<unsigned char> pixels(16, 0);
    const auto texture = renderer.createTexture(pixels.data(), 2, 2);
    REQUIRE(texture.has_value());
    CHECK_FALSE(renderer.beginTarget(*texture));
    constexpr std::array<unsigned char, 4> texel{0, 255, 0, 255};
    REQUIRE(renderer.updateTexture(*texture, {0.0f, 0.0f, 1.0f, 1.0f}, texel.data(), 4));
    CHECK_FALSE(renderer.updateTexture(*texture, {2.0f, 0.0f, 1.0f, 1.0f}, texel.data(), 4));
    REQUIRE(renderer.beginTarget(*target, Color{0.0f, 0.0f, 0.0f, 0.0f}));
    DrawCommand picture;
    picture.texture = &*texture;
    picture.source = {0.0f, 0.0f, 2.0f, 2.0f};
    picture.dest = {0.0f, 0.0f, 4.0f, 4.0f};
    picture.flipY = true;
    renderer.draw(picture);
    picture.dest = {8.0f, 0.0f, 4.0f, 4.0f};
    picture.flipX = true;
    renderer.draw(picture);
    renderer.endTarget();
    image = renderer.readTarget(*target);
    CHECK(at(*image, 0, 0) == kClear);
    CHECK(at(*image, 0, 3) == kGreen);
    CHECK(at(*image, 8, 3) == kClear);
    CHECK(at(*image, 11, 3) == kGreen);

    // A quarter turn, clockwise: the left column becomes the top row, to the pixel.
    REQUIRE(renderer.updateTexture(*texture, {0.0f, 1.0f, 1.0f, 1.0f}, texel.data(), 4));
    REQUIRE(renderer.beginTarget(*target, Color{0.0f, 0.0f, 0.0f, 0.0f}));
    DrawCommand turned;
    turned.texture = &*texture;
    turned.source = {0.0f, 0.0f, 2.0f, 1.0f};
    turned.dest = {0.0f, 0.0f, 2.0f, 2.0f};
    turned.rotation = -1.57079633f;
    renderer.draw(turned);
    renderer.endTarget();
    image = renderer.readTarget(*target);
    CHECK(at(*image, 0, 0) == kGreen);
    CHECK(at(*image, 1, 0) == kGreen);
    CHECK(at(*image, 0, 1) == kClear);
    CHECK(at(*image, 1, 1) == kClear);
}
