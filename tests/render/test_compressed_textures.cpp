// Compressed (KTX2) textures: loading, unpacking for each GPU format, and drawing them.
// The files in render/data are 16x16 quadrants of red, green, blue, and yellow,
// written by splitter_cook at "high" and "small" quality.
#include "TestUtil.hpp"
#include "render/TextureData.hpp"

#include <splitter/assets/AssetManager.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/render/Model.hpp>
#include <splitter/render/Renderer2D.hpp>
#include <splitter/render/Renderer3D.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <array>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace splitter;

namespace {

std::string fixture(const std::string& name) {
    const auto bytes = fs::readFile(test::sourceDir() + "/tests/render/data/" + name);
    REQUIRE(bytes.has_value());
    return *bytes;
}

bool near(const std::uint8_t* pixel, std::array<int, 3> color, int tolerance) {
    return std::abs(pixel[0] - color[0]) <= tolerance &&
           std::abs(pixel[1] - color[1]) <= tolerance && std::abs(pixel[2] - color[2]) <= tolerance;
}

/// Checks the middle of each quadrant.
void checkQuadrants(const ImageData& image, int tolerance) {
    const auto at = [&](int x, int y) {
        return image.rgba.data() + (static_cast<std::size_t>(y * image.height / 4) *
                                        static_cast<std::size_t>(image.width) +
                                    static_cast<std::size_t>(x * image.width / 4)) *
                                       4;
    };
    CHECK(near(at(1, 1), {255, 0, 0}, tolerance));
    CHECK(near(at(3, 1), {0, 255, 0}, tolerance));
    CHECK(near(at(1, 3), {0, 0, 255}, tolerance));
    CHECK(near(at(3, 3), {255, 255, 0}, tolerance));
}

} // namespace

TEST_CASE("KTX2 images stay compressed when loaded and decode to the source's colors") {
    for (const std::string name : {"quadrants_high.ktx2", "quadrants_small.ktx2"}) {
        CAPTURE(name);
        const std::string bytes = fixture(name);
        const auto loaded = loadImage(bytes);
        REQUIRE(loaded.has_value());
        CHECK(loaded->width == 16);
        CHECK(loaded->height == 16);
        CHECK(loaded->rgba.empty());
        CHECK(loaded->ktx2.size() == bytes.size());

        const auto decoded = decodeImage(bytes);
        REQUIRE(decoded.has_value());
        CHECK(decoded->ktx2.empty());
        REQUIRE(decoded->rgba.size() == 16u * 16u * 4u);
        checkQuadrants(*decoded, 12);
    }
}

TEST_CASE("damaged and foreign KTX2 files are refused") {
    const std::string bytes = fixture("quadrants_high.ktx2");
    for (const std::size_t size : {std::size_t{12}, std::size_t{60}, bytes.size() / 2}) {
        CAPTURE(size);
        CHECK_FALSE(decodeImage(std::string_view(bytes).substr(0, size)).has_value());
    }
    std::string badHeader = bytes;
    std::memset(badHeader.data() + 12, 0xFF, 40);
    CHECK_FALSE(loadImage(badHeader).has_value());
    CHECK_FALSE(loadImage("not an image").has_value());
    CHECK_FALSE(loadImage("").has_value());
}

TEST_CASE("textures unpack to the best format the GPU has") {
    const auto high = loadImage(fixture("quadrants_high.ktx2"));
    const auto small = loadImage(fixture("quadrants_small.ktx2"));
    REQUIRE(high.has_value());
    REQUIRE(small.has_value());
    const auto desktop = [](TextureFormat f) { return f != TextureFormat::Astc4x4; };
    const auto mobile = [](TextureFormat f) { return f == TextureFormat::Astc4x4; };
    const auto neither = [](TextureFormat) { return false; };

    const auto bc7 = detail::transcode(*high, desktop);
    REQUIRE(bc7.has_value());
    CHECK(bc7->format == TextureFormat::Bc7);
    REQUIRE(bc7->levels.size() == 5); // 16, 8, 4, 2, 1
    CHECK(bc7->levels[0].size() == 256);
    CHECK(bc7->levels[4].size() == 16); // one block

    const auto bc1 = detail::transcode(*small, desktop);
    REQUIRE(bc1.has_value());
    CHECK(bc1->format == TextureFormat::Bc1);
    CHECK(bc1->levels[0].size() == 128);

    const auto astc = detail::transcode(*high, mobile);
    REQUIRE(astc.has_value());
    CHECK(astc->format == TextureFormat::Astc4x4);
    CHECK(astc->bytes() == bc7->bytes());

    const auto plain = detail::transcode(*high, neither);
    REQUIRE(plain.has_value());
    CHECK(plain->format == TextureFormat::Rgba8);
    REQUIRE(plain->levels.size() == 5);
    CHECK(plain->levels[0].size() == 1024);
}

TEST_CASE("an image that is not there is read from its compressed version") {
    const test::TempDir dir("compressed-assets");
    dir.write("a.png.ktx2", "compressed a");
    dir.write("b.png", "source b");
    dir.write("b.png.ktx2", "compressed b");
    const AssetManager assets(dir.path());
    CHECK(assets.readImage("a.png") == "compressed a");
    CHECK(assets.readImage("b.png") == "source b"); // an old build output never hides the source
    CHECK(assets.readImage("a.png.ktx2") == "compressed a");
    CHECK_FALSE(assets.readImage("c.png").has_value());
}

TEST_CASE("compressed textures load headless in 2D") {
    Renderer2D renderer;
    REQUIRE(renderer.init(nullptr, false));
    const auto texture = renderer.loadTexture(fixture("quadrants_high.ktx2"));
    REQUIRE(texture.has_value());
    CHECK(texture->width() == 16);
    CHECK(texture->height() == 16);
}

TEST_CASE("the GPU draws compressed textures like uncompressed ones, in less memory (skipped "
          "without a GPU)") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        MESSAGE("skipped: no video subsystem");
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        return;
    }
    {
        Renderer3D r;
        if (!r.initOffscreen(128, 128)) {
            MESSAGE("skipped: no GPU device");
        } else {
            const Mesh cube = r.createMesh(primitives::box());
            const auto draw = [&](const Texture3D& texture) {
                View3D view;
                view.eye = {0.0f, 0.0f, 3.0f};
                view.view = Mat4::lookAt(view.eye, {});
                view.projection = Mat4::orthographic(-0.5f, 0.5f, -0.5f, 0.5f, 0.1f, 50.0f);
                Material3D material;
                material.texture = &texture;
                material.unlit = true;
                r.beginFrame(view);
                r.draw(cube, Mat4::identity(), material);
                r.endFrame();
                r.render();
                auto image = r.readPixels();
                REQUIRE(image.has_value());
                return *image;
            };
            for (const std::string name : {"quadrants_high.ktx2", "quadrants_small.ktx2"}) {
                CAPTURE(name);
                const Texture3D plain = r.createTexture(*decodeImage(fixture(name)));
                const Texture3D packed = r.createTexture(*loadImage(fixture(name)));
                CHECK(plain.format() == TextureFormat::Rgba8);
                CHECK(plain.bytes() == (256u + 64u + 16u + 4u + 1u) * 4u);
                MESSAGE(name << " is " << std::string(textureFormatName(packed.format())) << " on "
                             << r.backendName() << ", " << packed.bytes() << " bytes instead of "
                             << plain.bytes());
                if (packed.format() != TextureFormat::Rgba8) {
                    CHECK(packed.bytes() * 2 < plain.bytes());
                }
                const ImageData a = draw(plain);
                const ImageData b = draw(packed);
                int worst = 0;
                for (std::size_t i = 0; i < a.rgba.size(); ++i) {
                    worst = std::max(worst, std::abs(a.rgba[i] - b.rgba[i]));
                }
                CHECK(worst <= 12);
            }
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}
