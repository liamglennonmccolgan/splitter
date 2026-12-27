// Cooking: which textures get compressed and how, models with images inside,
// cooking again, and folders it must not touch.
#include "TestUtil.hpp"
#include "cook/GltfImages.hpp"

#include <splitter/cook/Cook.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/render/Model.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

using namespace splitter;
using cook::TextureQuality;
using cook::TextureUsage;

namespace {

std::string sample(const std::string& path) {
    const auto bytes = fs::readFile(test::sourceDir() + "/apps/" + path);
    REQUIRE(bytes.has_value());
    return *bytes;
}

std::string normalPng() {
    return sample("fps/assets/textures/tiles_normal.png");
}

/// A 48x16 sprite sheet.
std::string spritePng() {
    return sample("platformer/assets/textures/sprites.png");
}

ImageData gradient(int width, int height) {
    ImageData image{width, height, {}};
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            image.rgba.push_back(static_cast<std::uint8_t>(x * 255 / width));
            image.rgba.push_back(static_cast<std::uint8_t>(y * 255 / height));
            image.rgba.push_back(128);
            image.rgba.push_back(255);
        }
    }
    return image;
}

ImageData decode(const std::vector<std::uint8_t>& file) {
    auto image = decodeImage({reinterpret_cast<const char*>(file.data()), file.size()});
    REQUIRE(image.has_value());
    return *image;
}

double averageError(const ImageData& a, const ImageData& b) {
    REQUIRE(a.rgba.size() == b.rgba.size());
    double sum = 0.0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i) {
        sum += std::abs(a.rgba[i] - b.rgba[i]);
    }
    return sum / static_cast<double>(a.rgba.size());
}

void append(std::string& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out += static_cast<char>(value >> (8 * i) & 0xFF);
    }
}

/// A .glb with one triangle on each side of an image stored inside it.
std::string glbWithImage() {
    const std::string png = normalPng();
    const float triangle[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    std::string positions(sizeof(triangle), '\0');
    std::memcpy(positions.data(), triangle, sizeof(triangle));
    std::string bin = positions + std::string(4, '\0') + png;
    bin.resize((bin.size() + 7) / 8 * 8, '\0');
    const std::size_t second = bin.size();
    const float moved[9] = {5, 0, 0, 6, 0, 0, 5, 1, 0};
    std::string more(sizeof(moved), '\0');
    std::memcpy(more.data(), moved, sizeof(moved));
    bin += more;
    std::string json = R"({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
      "nodes": [{"mesh": 0}],
      "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0},
                                 {"attributes": {"POSITION": 1}, "material": 0}]}],
      "materials": [{"normalTexture": {"index": 0}}],
      "textures": [{"source": 0}], "images": [{"bufferView": 1, "mimeType": "image/png"}],
      "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
         "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3",
         "min": [5, 0, 0], "max": [6, 1, 0]}],
      "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36},
                      {"buffer": 0, "byteOffset": 40, "byteLength": )" +
                       std::to_string(png.size()) + R"(},
                      {"buffer": 0, "byteOffset": )" +
                       std::to_string(second) + R"(, "byteLength": 36}],
      "buffers": [{"byteLength": )" +
                       std::to_string(bin.size()) + "}]}";
    json.resize((json.size() + 3) / 4 * 4, ' ');
    bin.resize((bin.size() + 3) / 4 * 4, '\0');
    std::string out = "glTF";
    append(out, 2);
    append(out, static_cast<std::uint32_t>(28 + json.size() + bin.size()));
    append(out, static_cast<std::uint32_t>(json.size()));
    out += "JSON" + json;
    append(out, static_cast<std::uint32_t>(bin.size()));
    out += std::string("BIN\0", 4) + bin;
    return out;
}

const cook::CookReport::Texture* find(const cook::CookReport& report, std::string_view path) {
    const auto it = std::find_if(report.textures.begin(), report.textures.end(),
                                 [&](const auto& t) { return t.path == path; });
    return it != report.textures.end() ? &*it : nullptr;
}

cook::CookReport cookOk(const test::TempDir& source, const std::string& output) {
    std::string error;
    auto report = cook::cookAssets(source.path(), output, &error);
    REQUIRE_MESSAGE(report.has_value(), error);
    return *report;
}

} // namespace

TEST_CASE("encoded textures look like their source, at either quality") {
    const ImageData source = gradient(64, 32);
    cook::TextureSettings settings;
    const auto high = cook::encodeTexture(source, settings);
    settings.quality = TextureQuality::Small;
    const auto small = cook::encodeTexture(source, settings);
    REQUIRE(high.has_value());
    REQUIRE(small.has_value());
    CHECK(averageError(source, decode(*high)) < 1.5);
    CHECK(averageError(source, decode(*small)) < 4.0);
    CHECK(small->size() < high->size());
}

TEST_CASE("encoding rounds sizes to whole blocks and obeys maxSize") {
    cook::TextureSettings settings;
    const auto odd = cook::encodeTexture(gradient(30, 17), settings);
    REQUIRE(odd.has_value());
    CHECK(decode(*odd).width == 32);
    CHECK(decode(*odd).height == 16);
    settings.maxSize = 32;
    const auto shrunk = cook::encodeTexture(gradient(128, 64), settings);
    REQUIRE(shrunk.has_value());
    CHECK(decode(*shrunk).width == 32);
    CHECK(decode(*shrunk).height == 16);
    std::string error;
    CHECK_FALSE(cook::encodeTexture(ImageData{4, 4, {1, 2, 3}}, settings, &error).has_value());
    CHECK_FALSE(error.empty());
}

TEST_CASE("cooking compresses what 3D materials use and copies the rest") {
    const test::TempDir source("cook-source");
    const test::TempDir output("cook-output");
    source.write("scenes/a.json", R"({"entities": [{"name": "parent", "children": [
        {"MeshRenderer": {"normalMap": "n.png", "metallicRoughnessMap": "orm.png"}},
        {"Sprite": {"texture": "sprite.png"}}]}]})");
    source.write("n.png", normalPng());
    source.write("orm.png", normalPng());
    source.write("sprite.png", spritePng());
    source.write("scripts/a.lua", "-- hello");
    source.write(".hidden", "x");

    const auto report = cookOk(source, output.path());
    REQUIRE(report.textures.size() == 2);
    REQUIRE(find(report, "n.png") != nullptr);
    CHECK(find(report, "n.png")->settings.usage == TextureUsage::Normal);
    REQUIRE(find(report, "orm.png") != nullptr);
    CHECK(find(report, "orm.png")->settings.usage == TextureUsage::Data);

    const std::filesystem::path out = output.path();
    CHECK(std::filesystem::exists(out / "n.png.ktx2"));
    CHECK_FALSE(std::filesystem::exists(out / "n.png"));
    CHECK_FALSE(std::filesystem::exists(out / ".hidden"));
    CHECK(fs::readFile((out / "sprite.png").generic_string()) == spritePng());
    CHECK(fs::readFile((out / "scripts/a.lua").generic_string()) == "-- hello");
}

TEST_CASE("a texture's version in another language is cooked like the one it replaces") {
    const test::TempDir source("cook-language");
    const test::TempDir output("cook-language-output");
    source.write("scene.json", R"({"MeshRenderer": {"texture": "sign.png"}})");
    source.write("locales/fr.json",
                 R"({"assets": {"sign.png": "sign.fr.png", "icon.png": "icon.fr.png"}})");
    for (const char* name : {"sign.png", "sign.fr.png", "icon.png", "icon.fr.png"}) {
        source.write(name, spritePng());
    }
    const auto report = cookOk(source, output.path());
    CHECK(report.textures.size() == 2);
    CHECK(find(report, "sign.fr.png") != nullptr);
}

TEST_CASE("cook.json rules choose textures and settings, the last match winning") {
    const test::TempDir source("cook-rules");
    const test::TempDir output("cook-rules-output");
    source.write("scene.json", R"({"MeshRenderer": {"texture": "keep.png"}})");
    source.write("keep.png", normalPng());
    source.write("ui/sheet.png", spritePng());
    source.write("ui/other.png", spritePng());
    source.write("cook.json", R"({"textures": [
        {"match": "ui/*", "compress": true, "quality": "small", "mipmaps": false},
        {"match": "ui/other.png", "compress": false},
        {"match": "keep.png", "compress": false}]})");
    const auto report = cookOk(source, output.path());
    REQUIRE(report.textures.size() == 1);
    CHECK(report.textures[0].path == "ui/sheet.png");
    CHECK(report.textures[0].settings.quality == TextureQuality::Small);
    CHECK_FALSE(report.textures[0].settings.mipmaps);
    CHECK_FALSE(std::filesystem::exists(output.path() + "/cook.json"));

    std::string error;
    source.write("cook.json", R"({"textures": [{"match": "*", "qualty": "small"}]})");
    CHECK_FALSE(cook::cookAssets(source.path(), output.path(), &error).has_value());
    CHECK(error.find("qualty") != std::string::npos);
}

TEST_CASE("cooking again redoes only what changed and removes what is gone") {
    const test::TempDir source("cook-again");
    const test::TempDir output("cook-again-output");
    source.write("scene.json", R"({"MeshRenderer": {"normalMap": "n.png", "texture": "c.png"}})");
    source.write("n.png", normalPng());
    source.write("c.png", spritePng());
    source.write("notes.txt", "one");
    CHECK(cookOk(source, output.path()).textures.size() == 2);

    auto again = cookOk(source, output.path());
    CHECK(again.textures.empty());
    CHECK(again.copied == 0);
    CHECK(again.unchanged == 4);

    source.write("n.png", spritePng());
    std::filesystem::remove(source.path() + "/notes.txt");
    again = cookOk(source, output.path());
    CHECK(again.textures.size() == 1);
    CHECK(again.unchanged == 2);
    CHECK(again.removed == 1);
    CHECK_FALSE(std::filesystem::exists(output.path() + "/notes.txt"));
}

TEST_CASE("cooking refuses folders that hold anything else") {
    const test::TempDir source("cook-safe");
    const test::TempDir other("cook-safe-other");
    source.write("a.txt", "a");
    other.write("precious.txt", "keep me");
    std::string error;
    CHECK_FALSE(cook::cookAssets(source.path(), other.path(), &error).has_value());
    CHECK(error.find("already holds") != std::string::npos);
    CHECK_FALSE(cook::cookAssets(source.path(), source.path() + "/out", &error).has_value());
    CHECK_FALSE(cook::cookAssets(source.path(), source.path(), &error).has_value());
    CHECK_FALSE(cook::cookAssets(source.path() + "/missing", other.path(), &error).has_value());
    CHECK(fs::readFile(other.path() + "/precious.txt") == "keep me");
}

TEST_CASE("images inside .glb files are compressed in place") {
    const auto noFiles = [](std::string_view) -> std::optional<std::string> {
        return std::nullopt;
    };
    const test::TempDir source("cook-glb");
    const test::TempDir output("cook-glb-output");
    const std::string glb = glbWithImage();
    std::string error;
    const auto before = loadGltf(glb, "m.glb", noFiles, &error);
    REQUIRE_MESSAGE(before.has_value(), error);
    source.write("m.glb", glb);
    const auto report = cookOk(source, output.path());
    REQUIRE(report.textures.size() == 1);
    CHECK(report.textures[0].path == "m.glb#0");
    CHECK(report.textures[0].settings.usage == TextureUsage::Normal);

    const auto cooked = fs::readFile(output.path() + "/m.glb");
    REQUIRE(cooked.has_value());
    const auto after = loadGltf(*cooked, "m.glb", noFiles, &error);
    REQUIRE_MESSAGE(after.has_value(), error);
    REQUIRE(after->images.size() == 1);
    CHECK(after->images[0].width == 256);
    CHECK_FALSE(after->images[0].ktx2.empty());
    REQUIRE(after->parts.size() == 2);
    CHECK(after->parts[0].normalImage == 0);
    // The geometry around the image moved with it and is intact.
    CHECK(after->parts[0].mesh.bounds.max.x == 1.0f);
    CHECK(after->parts[1].mesh.bounds.min.x == 5.0f);
    CHECK(after->parts[1].mesh.vertices[1].position.x == 6.0f);
}

TEST_CASE("models that keep images in files find the compressed ones") {
    const test::TempDir source("cook-gltf");
    const test::TempDir output("cook-gltf-output");
    source.write("models/m.gltf", R"({"asset": {"version": "2.0"},
        "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}],
        "textures": [{"source": 0}], "images": [{"uri": "../my%20wall.png"}]})");
    source.write("my wall.png", normalPng());
    const auto report = cookOk(source, output.path());
    REQUIRE(report.textures.size() == 1);
    CHECK(report.textures[0].path == "my wall.png");
    CHECK(report.textures[0].settings.usage == TextureUsage::Color);
}
