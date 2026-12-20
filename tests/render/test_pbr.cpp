// Physically based materials: glTF loading, batching, and how each backend shades them.
#include "render/Backend3D.hpp"

#include <splitter/render/Model.hpp>
#include <splitter/render/Renderer3D.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <cstring>
#include <fstream>
#include <sstream>

using namespace splitter;

namespace {

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

std::string base64(const std::string& in) {
    static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    unsigned value = 0;
    int bits = -6;
    for (const char c : in) {
        value = (value << 8) + static_cast<unsigned char>(c);
        bits += 8;
        while (bits >= 0) {
            out += table[(value >> bits) & 0x3F];
            bits -= 6;
        }
    }
    if (bits > -6) {
        out += table[((value << 8) >> (bits + 8)) & 0x3F];
    }
    while (out.size() % 4 != 0) {
        out += '=';
    }
    return out;
}

/// A one-triangle glTF whose material uses every PBR input, all pointing at one image.
std::string pbrGltf() {
    const std::string png =
        readFile(std::string(SPLITTER_SOURCE_DIR) + "/apps/fps/assets/textures/tiles_normal.png");
    REQUIRE_FALSE(png.empty());
    const float positions[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    std::string bin(sizeof(positions), '\0');
    std::memcpy(bin.data(), positions, sizeof(positions));
    return R"({
      "asset": {"version": "2.0"},
      "extensionsUsed": ["KHR_materials_emissive_strength"],
      "scene": 0, "scenes": [{"nodes": [0]}],
      "nodes": [{"mesh": 0}],
      "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
      "materials": [{
        "pbrMetallicRoughness": {"baseColorFactor": [1, 0.5, 0.25, 1], "metallicFactor": 0.75,
                                 "roughnessFactor": 0.3, "metallicRoughnessTexture": {"index": 0}},
        "normalTexture": {"index": 0, "scale": 0.5},
        "occlusionTexture": {"index": 0, "strength": 0.7},
        "emissiveTexture": {"index": 0},
        "emissiveFactor": [1, 0.5, 0],
        "extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 4}}
      }, {}],
      "textures": [{"source": 0}],
      "images": [{"uri": "data:image/png;base64,)" +
           base64(png) + R"("}],
      "buffers": [{"uri": "data:application/octet-stream;base64,)" +
           base64(bin) +
           R"(", "byteLength": 36}],
      "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}],
      "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                     "min": [0, 0, 0], "max": [1, 1, 0]}]
    })";
}

View3D frontView(float aspect) {
    View3D v;
    v.eye = {0.0f, 0.0f, 3.0f};
    v.view = Mat4::lookAt(v.eye, {});
    v.projection = Mat4::perspective(degreesToRadians(50.0f), aspect, 0.1f, 50.0f);
    v.clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
    v.ambient = {0.05f, 0.05f, 0.05f, 1.0f};
    return v;
}

int brightness(const ImageData& image, int x, int y) {
    const auto i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) +
                    static_cast<std::size_t>(x)) *
                   4;
    return image.rgba[i] + image.rgba[i + 1] + image.rgba[i + 2];
}

/// Renders one cube face-on with the GPU backend, or returns nullopt without a GPU.
std::optional<ImageData> renderCube(const Material3D& material, Vec3 sunDirection) {
    Renderer3D r;
    if (!r.initOffscreen(160, 90)) {
        return std::nullopt;
    }
    const Mesh cube = r.createMesh(primitives::box());
    r.beginFrame(frontView(160.0f / 90.0f));
    SunLight sun;
    sun.direction = normalize(sunDirection);
    sun.shadows = false;
    r.setSun(sun);
    r.draw(cube, Mat4::identity(), material);
    r.endFrame();
    r.render();
    return r.readPixels();
}

} // namespace

TEST_CASE("glTF materials load metallic, roughness, emissive, and every map") {
    auto noFiles = [](std::string_view) -> std::optional<std::string> { return std::nullopt; };
    std::string error;
    const auto model = loadGltf(pbrGltf(), "pbr.gltf", noFiles, &error);
    REQUIRE_MESSAGE(model.has_value(), error);
    REQUIRE(model->parts.size() == 1);
    const ModelPart& part = model->parts[0];
    CHECK(part.pbr.metallic == doctest::Approx(0.75f));
    CHECK(part.pbr.roughness == doctest::Approx(0.3f));
    CHECK(part.pbr.normalScale == doctest::Approx(0.5f));
    CHECK(part.pbr.occlusionStrength == doctest::Approx(0.7f));
    CHECK(part.pbr.emissive.x == doctest::Approx(4.0f)); // times emissiveStrength
    CHECK(part.pbr.emissive.y == doctest::Approx(2.0f));
    // One image, shared by every map.
    REQUIRE(model->images.size() == 1);
    CHECK(model->images[0].width == 256);
    CHECK(part.image == -1);
    CHECK(part.normalImage == 0);
    CHECK(part.metallicRoughnessImage == 0);
    CHECK(part.occlusionImage == 0);
    CHECK(part.emissiveImage == 0);
}

TEST_CASE("surfaces batch by every PBR value, and models keep their own unless told not to") {
    Renderer3D r;
    const Mesh cube = r.createMesh(primitives::box());
    View3D view = frontView(16.0f / 9.0f);
    r.beginFrame(view);
    Material3D plastic;
    Material3D metal;
    metal.metallic = 1.0f;
    metal.roughness = 0.2f;
    r.draw(cube, Mat4::translation({-1, 0, 0}), plastic);
    r.draw(cube, Mat4::translation({1, 0, 0}), plastic);
    r.draw(cube, Mat4::translation({0, 1, 0}), metal);
    Material3D tiled = plastic;
    tiled.uvScale = {4.0f, 4.0f};
    r.draw(cube, Mat4::translation({0, -1, 0}), tiled);
    r.endFrame();
    REQUIRE(r.frame().batches.size() == 3);
    CHECK(r.frame().batches[0].instances.size() == 2);
    CHECK(r.frame().batches[1].surface.pbr.metallic == 1.0f);
    CHECK(r.frame().batches[2].surface.uvScale.x == 4.0f);

    ModelData data;
    ModelPart part;
    part.mesh = primitives::box();
    part.pbr.metallic = 0.9f;
    part.pbr.emissive = {1.0f, 0.0f, 0.0f};
    data.parts.push_back(part);
    data.bounds = part.mesh.bounds;
    const Model model = r.createModel(data);
    r.beginFrame(view);
    r.draw(model, Mat4::identity(), plastic);
    Material3D override = metal;
    override.useModelFactors = false;
    r.draw(model, Mat4::translation({2, 0, 0}), override);
    r.endFrame();
    REQUIRE(r.frame().batches.size() == 2);
    CHECK(r.frame().batches[0].surface.pbr.metallic == doctest::Approx(0.9f));
    CHECK(r.frame().batches[0].surface.pbr.emissive.x == 1.0f);
    CHECK(r.frame().batches[1].surface.pbr.metallic == 1.0f);
    CHECK(r.frame().batches[1].surface.pbr.roughness == doctest::Approx(0.2f));
    CHECK(r.frame().batches[1].surface.pbr.emissive.x == 0.0f);
}

TEST_CASE("the software backend shades metals, rough and smooth surfaces, and glow") {
    SDL_Surface* surface = SDL_CreateSurface(160, 90, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer* sdl = SDL_CreateSoftwareRenderer(surface);
    REQUIRE(sdl != nullptr);
    auto render = [&](const Surface3D& s) {
        auto backend = detail::createSoftwareBackend(sdl);
        backend->createMesh(1, std::make_shared<const MeshData>(primitives::box()));
        Frame3D frame;
        frame.view = frontView(160.0f / 90.0f);
        frame.sun.direction = normalize(Vec3{0.0f, 0.0f, -1.0f}); // from behind the camera
        Batch3D batch;
        batch.mesh = 1;
        batch.surface = s;
        batch.instances.push_back({Mat4::identity(), {0.8f, 0.8f, 0.8f, 1.0f}});
        frame.batches = {batch};
        backend->render(frame);
        SDL_FlushRenderer(sdl);
        ImageData image{160, 90, {}};
        image.rgba.assign(static_cast<const std::uint8_t*>(surface->pixels),
                          static_cast<const std::uint8_t*>(surface->pixels) + 160 * 90 * 4);
        return brightness(image, 80, 45);
    };
    Surface3D plastic;
    plastic.pbr.roughness = 0.9f;
    Surface3D metal = plastic;
    metal.pbr.metallic = 1.0f;
    Surface3D glossy = plastic;
    glossy.pbr.roughness = 0.1f;
    Surface3D glowing = plastic;
    glowing.pbr.emissive = {2.0f, 2.0f, 2.0f};
    const int p = render(plastic);
    // Head-on light: a rough metal reflects much less than a white diffuse surface.
    CHECK(render(metal) < p - 60);
    // Lighting is per vertex here, so a tight highlight between the corners is lost;
    // a smooth surface must still shade differently from a rough one.
    CHECK(render(glossy) != p);
    CHECK(render(glowing) >= 3 * 250);
    SDL_DestroyRenderer(sdl);
    SDL_DestroySurface(surface);
}

TEST_CASE("the GPU backend applies normal, emissive, and metallic-roughness maps (skipped "
          "without a GPU)") {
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
            // Light grazing down the cube's front face from above.
            const Vec3 fromAbove{0.0f, -1.0f, -0.15f};
            Material3D plain;
            plain.roughness = 1.0f;
            const auto flat = renderCube(plain, fromAbove);
            REQUIRE(flat.has_value());
            const int base = brightness(*flat, 80, 45);

            // A 1x1 normal map tilting every normal up the image (green high) turns the
            // face toward the light; tilting it down turns it away.
            auto withNormal = [&](std::uint8_t g) {
                Renderer3D r;
                REQUIRE(r.initOffscreen(160, 90));
                const Texture3D tex = r.createTexture({1, 1, {128, g, 200, 255}});
                Material3D m = plain;
                m.normalTexture = &tex;
                const Mesh cube = r.createMesh(primitives::box());
                r.beginFrame(frontView(160.0f / 90.0f));
                SunLight sun;
                sun.direction = normalize(fromAbove);
                sun.shadows = false;
                r.setSun(sun);
                r.draw(cube, Mat4::identity(), m);
                r.endFrame();
                r.render();
                return brightness(*r.readPixels(), 80, 45);
            };
            CHECK(withNormal(230) > base + 60);
            CHECK(withNormal(26) < base);

            Material3D glow = plain;
            glow.emissive = {3.0f, 0.0f, 0.0f};
            const auto glowing = renderCube(glow, fromAbove);
            const auto i = (45u * 160u + 80u) * 4u;
            CHECK(glowing->rgba[i] >= 245); // tone mapping rolls off just below white

            Material3D metal = plain;
            metal.metallic = 1.0f;
            const auto dark = renderCube(metal, Vec3{0.0f, 0.0f, -1.0f});
            const auto lit = renderCube(plain, Vec3{0.0f, 0.0f, -1.0f});
            CHECK(brightness(*dark, 80, 45) < brightness(*lit, 80, 45) - 60);
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}
