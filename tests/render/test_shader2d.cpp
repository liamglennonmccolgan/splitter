// Shaders that games bring for 2D: reading them, what they are given, and what they draw.
#include "TestUtil.hpp"
#include "render/ShaderText2D.hpp"
#ifndef __EMSCRIPTEN__
#include "render/ShaderCompiler.hpp"
#endif

#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/render/RenderSystem.hpp>
#include <splitter/render/Renderer2D.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/scene/Scene.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

using namespace splitter;

namespace {

constexpr const char* kPlain = "vec4 shade() { return texture(image, uv) * tint; }";

constexpr const char* kFull = R"(// uniform float notThis;
uniform float amount = 0.5;
uniform vec3 glow_color = vec3(1, 0.5, -0.25); /* uniform
int norThis; */
uniform highp vec2 shift;
uniform int steps = 3;
uniform sampler2D ramp;
uniform vec4 all = vec4(2.0);

float half_of(float x) { return x * 0.5; }

vec4 shade() {
    vec4 c = texture(image, uv + shift / imageSize) * tint;
    c.rgb += glow_color * half_of(amount) * float(steps) * all.rgb;
    return c * texture(ramp, (uv - region.xy) / region.zw) + 0.0 * vec4(pixel / screenSize, time, 0);
}
)";

/// Runs `test` on every way to draw with shaders that this machine has.
void withShaders(const std::function<void(Renderer2D&, const std::string&)>& test) {
    int found = 0;
    const auto run = [&](const char* driver) {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
        if (driver != nullptr) {
            SDL_SetHint(SDL_HINT_RENDER_DRIVER, driver);
        }
        if (SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            {
                SDL_Window* window = driver != nullptr
                                         ? SDL_CreateWindow("test", 64, 32, SDL_WINDOW_HIDDEN)
                                         : nullptr;
                Renderer2D renderer;
                const bool ready = driver == nullptr
                                       ? renderer.initOffscreen()
                                       : window != nullptr && renderer.init(window, false);
                if (ready && renderer.drawsShaders()) {
                    ++found;
                    MESSAGE("drawn by ", std::string(driver == nullptr ? "gpu" : driver));
                    const std::string name = driver == nullptr ? "gpu" : driver;
                    CAPTURE(name);
                    test(renderer, name);
                }
                renderer.shutdown();
                SDL_DestroyWindow(window);
            }
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        SDL_ResetHint(SDL_HINT_RENDER_DRIVER);
    };
    run(nullptr);
    run("opengles2");
    if (found == 0) {
        MESSAGE("skipped: nothing here draws with shaders");
    }
}

using Pixel = std::array<int, 4>;
Pixel at(const ImageData& image, int x, int y) {
    const auto i = static_cast<std::size_t>(y * image.width + x) * 4;
    return {image.rgba[i], image.rgba[i + 1], image.rgba[i + 2], image.rgba[i + 3]};
}
bool near(const Pixel& a, const Pixel& b) {
    for (std::size_t i = 0; i < 4; ++i) {
        if (std::abs(a.at(i) - b.at(i)) > 1) {
            MESSAGE("got ", a[0], " ", a[1], " ", a[2], " ", a[3]);
            return false;
        }
    }
    return true;
}

Shader2D shaderOf(Renderer2D& renderer, const std::string& code) {
    auto shader = renderer.createShader(code, "test.frag");
    REQUIRE(shader.has_value());
    return *shader;
}

Texture textureOf(Renderer2D& renderer, const std::vector<unsigned char>& rgba, int width) {
    auto texture =
        renderer.createTexture(rgba.data(), width, static_cast<int>(rgba.size()) / 4 / width);
    REQUIRE(texture.has_value());
    return std::move(*texture);
}

} // namespace

TEST_CASE("a 2D shader's uniforms are read from its text") {
    const auto shader = detail::readShader2D(kFull, "full.frag");
    REQUIRE(shader.has_value());
    REQUIRE(shader->parameters.size() == 5);
    CHECK(shader->parameters[0].name == "amount");
    CHECK(shader->parameters[0].initial == std::vector<float>{0.5f});
    CHECK(shader->parameters[1].name == "glow_color");
    CHECK(shader->parameters[1].initial == std::vector<float>{1.0f, 0.5f, -0.25f});
    CHECK(shader->parameters[2].components == 2);
    CHECK(shader->parameters[2].initial == std::vector<float>{0.0f, 0.0f});
    CHECK(shader->parameters[3].integer);
    CHECK(shader->parameters[4].initial == std::vector<float>{2.0f, 2.0f, 2.0f, 2.0f});
    CHECK(shader->textures == std::vector<std::string>{"ramp"});
    CHECK(shader->usesRegion);
    CHECK_FALSE(detail::readShader2D(kPlain, "plain.frag")->usesRegion);

    // What the GPU gets: a float, then a vec3 at the next multiple of 16, and so on (std140).
    std::vector<std::byte> bytes;
    detail::packUniforms(*shader, {}, {0.25f}, bytes);
    constexpr std::size_t kOwn = sizeof(detail::ShaderFrame2D);
    REQUIRE(bytes.size() == kOwn + 16 + 16 + 16 + 16);
    const auto number = [&bytes](std::size_t offset) {
        float value = 0.0f;
        std::memcpy(&value, bytes.data() + kOwn + offset, 4);
        return value;
    };
    CHECK(number(0) == 0.25f); // given
    CHECK(number(16) == 1.0f); // initial from here on
    CHECK(number(24) == -0.25f);
    int steps = 0;
    std::memcpy(&steps, bytes.data() + kOwn + 40, 4);
    CHECK(steps == 3);
    CHECK(number(48) == 2.0f);
}

TEST_CASE("mistakes in a 2D shader are refused") {
    for (const char* code : {
             "vec4 color() { return tint; }",                                   // no shade
             "uniform mat4 m; vec4 shade() { return tint; }",                   // a type
             "uniform float time; vec4 shade() { return tint; }",               // a taken name
             "uniform float a, b; vec4 shade() { return tint; }",               // two at once
             "uniform float a; uniform float a; vec4 shade() { return tint; }", // twice
             "uniform vec3 a = vec3(1, 2); vec4 shade() { return tint; }",      // too few
             "uniform float a = other; vec4 shade() { return tint; }",          // not a number
             "uniform vec2 a = vec2(1, 2; vec4 shade() { return tint; }",       // unclosed
             "uniform float a",                                                 // no end
             "uniform ;vec4 shade() { return tint; }",                          // nothing
             "uniform sampler2D a, b; vec4 shade() { return tint; }",
             "#version 450\nvec4 shade() { return tint; }",
         }) {
        CAPTURE(code);
        CHECK_FALSE(detail::readShader2D(code, "wrong.frag").has_value());
    }
    CHECK(detail::withFileName("ERROR: 0:12: 'x' : undeclared\n\nERROR: 1 errors\n", "a.frag") ==
          "a.frag:12: 'x' : undeclared");
}

#ifndef __EMSCRIPTEN__
TEST_CASE("2D shaders compile, and headless games notice mistakes") {
    const auto text = detail::readShader2D(kFull, "full.frag");
    REQUIRE(text.has_value());
    const auto spirv = detail::compileFragment(detail::vulkanFragment(*text), "full.frag");
    REQUIRE(spirv.has_value());
    CHECK(spirv->front() == 0x07230203u);

#ifndef __ANDROID__
    // The names and numbers that SDL and our vertex shader count on.
    const auto hlsl = detail::translateToHlsl(*spirv, "full.frag");
    REQUIRE(hlsl.has_value());
    for (const char* part : {"register(b0, space3)", "register(t0, space2)", "register(t1, space2)",
                             ": TEXCOORD0;", ": TEXCOORD1;"}) {
        CAPTURE(part);
        CHECK(hlsl->find(part) != std::string::npos);
    }
    CHECK(hlsl->find("TEXCOORD1;") < hlsl->find("SV_Position"));
    const auto metal = detail::translateToMetal(*spirv, "full.frag");
    REQUIRE(metal.has_value());
    for (const char* part : {"[[user(locn0)]]", "[[user(locn1)]]", "[[buffer(0)]]",
                             "[[texture(1)]]", "[[sampler(1)]]"}) {
        CAPTURE(part);
        CHECK(metal->find(part) != std::string::npos);
    }
#endif

    Renderer2D renderer;
    CHECK(renderer.createShader(kPlain, "plain.frag").has_value());
    CHECK_FALSE(renderer.createShader("vec4 shade() { return colour; }", "typo.frag").has_value());
    CHECK_FALSE(renderer.drawsShaders());
}
#endif

TEST_CASE("draws remember the shader they were made with") {
    Renderer2D renderer;
    const Shader2D shader =
        shaderOf(renderer, "uniform float a; vec4 shade() { return tint * a; }");
    const std::array<float, 1> one{1.0f};
    const std::array<float, 1> two{2.0f};
    renderer.beginFrame({});
    renderer.drawScreenRect({0, 0, 1, 1}, {});
    renderer.setShader(shader, one);
    renderer.drawScreenRect({0, 0, 1, 1}, {});
    renderer.setShader(shader, two);
    renderer.drawScreenRect({0, 0, 1, 1}, {});
    const auto target = renderer.createTarget(4, 4);
    REQUIRE(renderer.beginTarget(*target));
    renderer.drawScreenRect({0, 0, 1, 1}, {}); // a target starts without
    renderer.endTarget();
    CHECK(renderer.targetCommands()[0].shader == -1);
    renderer.setShader(shader, one); // the same as before, so they can be drawn together
    renderer.drawScreenRect({0, 0, 1, 1}, {});
    renderer.resetShader();
    renderer.drawScreenRect({0, 0, 1, 1}, {});
    renderer.setShader(shader, one);
    renderer.endFrame();
    std::vector<int> used;
    for (const DrawCommand& c : renderer.commands()) {
        used.push_back(c.shader);
    }
    CHECK(used == std::vector<int>{-1, 0, 1, 0, -1});
    CHECK(renderer.shaderUses()[1].values == std::vector<float>{2.0f});

    renderer.beginFrame({});
    renderer.drawScreenRect({0, 0, 1, 1}, {});
    renderer.endFrame();
    CHECK(renderer.commands()[0].shader == -1); // not left over from the last frame
}

TEST_CASE("a 2D shader decides the color of pictures, rectangles, and geometry") {
    withShaders([](Renderer2D& renderer, const std::string&) {
        const auto target = renderer.createTarget(32, 16);
        REQUIRE(target.has_value());
        const Texture image = textureOf(
            renderer, {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255}, 2);
        const Texture ramp = textureOf(renderer, {0, 0, 0, 255, 255, 0, 255, 255}, 2);
        const Shader2D swap = shaderOf(renderer, R"(
            uniform float amount = 1.0;
            vec4 shade() { return mix(vec4(1), texture(image, uv).bgra, amount) * tint; })");
        const Shader2D looksUp = shaderOf(renderer, R"(
            uniform sampler2D ramp;
            vec4 shade() { return texture(ramp, vec2(texture(image, uv).g, 0.5)); })");
        const Shader2D place = shaderOf(renderer, R"(
            vec4 shade() {
                vec2 inside = (uv - region.xy) / region.zw;
                return vec4(floor(inside * 2.0), pixel.x / screenSize.x, 1.0);
            })");

        REQUIRE(renderer.beginTarget(*target, Color{0, 0, 0, 1}));
        renderer.setShader(swap);
        renderer.drawScreenImage(&image, {0, 0, 1, 1}, {0, 0, 4, 4}, {});
        renderer.drawScreenRect({4, 0, 4, 4}, {0, 1, 0, 0.5f}); // white under the tint, blended
        const std::array<float, 1> half{0.5f};
        renderer.setShader(swap, half);
        renderer.drawScreenImage(&image, {0, 0, 1, 1}, {8, 0, 4, 4}, {});
        renderer.resetShader();
        renderer.drawScreenImage(&image, {0, 0, 1, 1}, {12, 0, 4, 4}, {}); // as it is
        const std::array<const Texture*, 1> ramps{&ramp};
        renderer.setShader(looksUp, {}, ramps);
        renderer.drawScreenImage(&image, {0, 0, 2, 1}, {16, 0, 8, 4}, {});
        renderer.setShader(place);
        renderer.drawScreenImage(&image, {1, 1, 1, 1}, {24, 0, 8, 8}, {});
        DrawCommand turned;
        turned.texture = &image;
        turned.source = {0, 0, 2, 2};
        turned.dest = {0, 8, 8, 8};
        turned.rotation = -kPi / 2.0f; // clockwise
        turned.clipped = true;
        turned.clip = {0, 8, 8, 4};
        const Shader2D plain = shaderOf(renderer, kPlain);
        renderer.setShader(plain);
        renderer.draw(turned);
        const std::array<Vertex2D, 3> corners{{{{16, 8}, {1, 1, 1, 1}, {0, 0}},
                                               {{32, 8}, {1, 1, 1, 1}, {0, 0}},
                                               {{16, 24}, {1, 1, 1, 1}, {0, 0}}}};
        const std::array<int, 3> indices{0, 1, 2};
        renderer.setShader(swap);
        renderer.drawScreenGeometry(&image, corners, indices, {}, std::nullopt, 0);
        renderer.endTarget();

        const auto shown = renderer.readTarget(*target);
        REQUIRE(shown.has_value());
        CHECK(near(at(*shown, 1, 1), {0, 0, 255, 255})); // red became blue
        CHECK(near(at(*shown, 5, 1), {0, 128, 0, 255}));
        CHECK(near(at(*shown, 9, 1), {128, 128, 255, 255})); // half way
        CHECK(near(at(*shown, 13, 1), {255, 0, 0, 255}));
        CHECK(near(at(*shown, 17, 1), {0, 0, 0, 255})); // no green in it: the ramp's start
        CHECK(near(at(*shown, 22, 1), {255, 0, 255, 255}));
        CHECK(near(at(*shown, 25, 1), {0, 0, 203, 255}));     // top left; (25 + 0.5) / 32
        CHECK(near(at(*shown, 30, 6), {255, 255, 243, 255})); // bottom right
        CHECK(near(at(*shown, 1, 9), {0, 0, 255, 255}));      // bottom left came to the top left
        CHECK(near(at(*shown, 6, 9), {255, 0, 0, 255}));      // and that to the top right
        CHECK(near(at(*shown, 1, 14), {0, 0, 0, 255}));       // clipped
        CHECK(near(at(*shown, 17, 9), {0, 0, 255, 255}));

        // TEMPORARY: which part of the clipped draw is lost on GitHub's Linux machine?
        const auto dump = [](const char* label, const ImageData& picture) {
            std::string text;
            for (int y = 0; y < picture.height; ++y) {
                for (int x = 0; x < picture.width; ++x) {
                    const Pixel p = at(picture, x, y);
                    text += static_cast<char>('0' + (p[0] > 99 ? 4 : 0) + (p[1] > 99 ? 2 : 0) +
                                              (p[2] > 99 ? 1 : 0));
                }
                text += '\n';
            }
            std::cout << "DIAG " << label << '\n' << text;
        };
        if (const char* always = std::getenv("SPLITTER_DIAG");
            always == nullptr && near(at(*shown, 1, 9), {0, 0, 255, 255})) {
            return;
        }
        std::ifstream cpu("/proc/cpuinfo");
        for (std::string line; std::getline(cpu, line) && !line.empty();) {
            if (line.starts_with("model name") || line.starts_with("flags")) {
                std::cout << "DIAG " << line << '\n';
            }
        }
        dump("whole", *shown);
        volatile float angle = -kPi / 2.0f;
        std::cout << "DIAG sine " << SDL_sinf(angle) << ' ' << SDL_cosf(angle) << ' '
                  << std::sin(angle) << ' ' << std::cos(angle) << '\n';
        for (const float slant : {0.0f, 1e-6f, 0.5f}) {
            const auto small = renderer.createTarget(16, 16);
            const std::array<Vertex2D, 4> quad{{{{0 + slant, 8}, {1, 1, 1, 1}, {0, 1}},
                                                {{0, 0 + slant}, {1, 1, 1, 1}, {0, 0}},
                                                {{8 - slant, 0}, {1, 1, 1, 1}, {1, 0}},
                                                {{8, 8 - slant}, {1, 1, 1, 1}, {1, 1}}}};
            const std::array<int, 6> order{0, 1, 2, 0, 2, 3};
            REQUIRE(renderer.beginTarget(*small, Color{0, 0, 0, 1}));
            renderer.resetShader();
            renderer.drawScreenGeometry(&image, quad, order, {}, std::nullopt, 0);
            renderer.endTarget();
            dump(("geometry " + std::to_string(slant)).c_str(), *renderer.readTarget(*small));
        }
        for (int variant = 0; variant < 10; ++variant) {
            const auto small = renderer.createTarget(16, 16);
            DrawCommand command = turned;
            std::string label = "again";
            const Shader2D* shader = &plain;
            if (variant == 1) {
                label = "no clip";
                command.clipped = false;
            } else if (variant == 2) {
                label = "no rotation";
                command.rotation = 0.0f;
            } else if (variant == 3) {
                label = "no shader";
                shader = nullptr;
            } else if (variant == 4) {
                label = "other shader";
                shader = &swap;
            } else if (variant == 5) {
                label = "clip whole";
                command.clip = {0, 8, 8, 8};
            } else if (variant == 6) {
                label = "slight rotation";
                command.rotation = 0.1f;
            } else if (variant == 7) {
                label = "neither";
                command.rotation = 0.0f;
                command.clipped = false;
            } else if (variant == 8) {
                label = "no shader, no clip";
                shader = nullptr;
                command.clipped = false;
            }
            REQUIRE(renderer.beginTarget(*small, Color{0, 0, 0, 1}));
            if (shader != nullptr) {
                renderer.setShader(*shader);
            } else {
                renderer.resetShader();
            }
            renderer.draw(command);
            renderer.endTarget();
            dump(label.c_str(), *renderer.readTarget(*small));
        }
    });
}

TEST_CASE("many settings of one 2D shader in a frame, and frame after frame") {
    withShaders([](Renderer2D& renderer, const std::string&) {
        const auto target = renderer.createTarget(20, 1);
        const Shader2D shader =
            shaderOf(renderer, "uniform float red; vec4 shade() { return vec4(red, time, 0, 1); }");
        for (int frame = 0; frame < 3; ++frame) {
            renderer.setShaderTime(static_cast<float>(frame) * 0.4f);
            REQUIRE(renderer.beginTarget(*target, Color{}));
            for (int i = 0; i < 20; ++i) {
                const std::array<float, 1> red{static_cast<float>((i + frame) % 20) / 20.0f};
                renderer.setShader(shader, red);
                renderer.drawScreenRect({static_cast<float>(i), 0, 1, 1}, {});
            }
            renderer.endTarget();
            const auto shown = renderer.readTarget(*target);
            REQUIRE(shown.has_value());
            for (int i = 0; i < 20; ++i) {
                CAPTURE(frame);
                CAPTURE(i);
                CHECK(near(at(*shown, i, 0), {(i + frame) % 20 * 255 / 20, frame * 102, 0, 255}));
            }
        }
    });
}

TEST_CASE("SpriteShader reads its settings from scenes and draws sprites, batches, and tiles") {
    test::TempDir dir("sprite-shader");
    dir.write("tint.frag",
              "uniform float amount = 0.5;\nuniform vec2 way;\nuniform sampler2D ramp;\n"
              "vec4 shade() { return texture(ramp, way) * amount; }");
    AssetManager assets(dir.path());
    Renderer2D renderer;
    AssetCache<Texture> textures(
        assets, [&](const std::string&) { return std::optional<Texture>(Texture(2, 2, nullptr)); });
    AssetCache<Shader2D> shaders(assets, [&](const std::string& path) {
        return renderer.createShader(*assets.readText(path), path);
    });
    World world;
    registerCoreComponents(world.registry());
    registerRenderComponents(world.registry());
    const std::string text = R"({
  "entities": [
    {
      "name": "one",
      "Transform2D": {},
      "Sprite": {},
      "SpriteShader": {
        "file": "tint.frag",
        "values": {"amount": 0.75, "ramp": "ramp.png", "way": [1.0, 0.25]}
      }
    }
  ]
}
)";
    std::string error;
    REQUIRE_MESSAGE(scene::load(world, text, &error), error);
    CHECK(scene::save(world) == text);

    const auto plain = world.create();
    world.add(plain, Transform2D{});
    world.add(plain, Sprite{});
    const auto tiles = world.create();
    world.add(tiles, Transform2D{});
    Tilemap map;
    map.palette = "#";
    map.rows = {"##"};
    world.add(tiles, map);
    world.add(tiles, SpriteShader{"tint.frag", {{"way", std::string("not numbers")}}});

    renderWorld(world, renderer, textures, 1.0f, {}, nullptr, &shaders);
    REQUIRE(renderer.commands().size() == 4);
    REQUIRE(renderer.shaderUses().size() == 2);
    const auto& tile = renderer.commands()[0]; // lower layer
    CHECK(renderer.commands()[1].shader == tile.shader);
    CHECK(renderer.shaderUses()[static_cast<std::size_t>(tile.shader)].values ==
          std::vector<float>{0.5f, 0.0f, 0.0f});
    const auto& sprite = renderer.commands()[2];
    REQUIRE(sprite.shader >= 0);
    const ShaderUse2D& use = renderer.shaderUses()[static_cast<std::size_t>(sprite.shader)];
    CHECK(use.values == std::vector<float>{0.75f, 1.0f, 0.25f});
    REQUIRE(use.textures.size() == 1);
    CHECK(use.textures[0] == textures.get("ramp.png"));
    CHECK(renderer.commands()[3].shader == -1);
}
