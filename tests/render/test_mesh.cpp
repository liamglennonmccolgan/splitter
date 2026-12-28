#include <splitter/render/Mesh.hpp>
#include <splitter/render/Model.hpp>

#include <doctest/doctest.h>

#include <cstring>
#include <map>
#include <string>

using namespace splitter;

namespace {

/// Every triangle's winding agrees with its vertex normals (counter-clockwise from the front).
bool windingMatchesNormals(const MeshData& m) {
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const Vertex3D& a = m.vertices[m.indices[i]];
        const Vertex3D& b = m.vertices[m.indices[i + 1]];
        const Vertex3D& c = m.vertices[m.indices[i + 2]];
        const Vec3 face = cross(b.position - a.position, c.position - a.position);
        if (lengthSquared(face) < 1e-12f) {
            continue; // degenerate (sphere poles)
        }
        if (dot(face, a.normal + b.normal + c.normal) <= 0.0f) {
            return false;
        }
    }
    return true;
}

std::string base64(const std::string& in) {
    static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const auto n = (static_cast<unsigned>(static_cast<unsigned char>(in[i])) << 16) |
                       (static_cast<unsigned>(static_cast<unsigned char>(in[i + 1])) << 8) |
                       static_cast<unsigned>(static_cast<unsigned char>(in[i + 2]));
        out += table[(n >> 18) & 63];
        out += table[(n >> 12) & 63];
        out += table[(n >> 6) & 63];
        out += table[n & 63];
    }
    if (i < in.size()) {
        unsigned n = static_cast<unsigned>(static_cast<unsigned char>(in[i])) << 16;
        if (i + 1 < in.size()) {
            n |= static_cast<unsigned>(static_cast<unsigned char>(in[i + 1])) << 8;
        }
        out += table[(n >> 18) & 63];
        out += table[(n >> 12) & 63];
        out += i + 1 < in.size() ? table[(n >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

/// A one-triangle glTF whose node moves it up by 2 m, with its buffer in a .bin file.
std::map<std::string, std::string> triangleFiles() {
    const float positions[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const std::uint16_t indices[3] = {0, 1, 2};
    std::string bin(sizeof(positions) + sizeof(indices) + 2, '\0');
    std::memcpy(bin.data(), positions, sizeof(positions));
    std::memcpy(bin.data() + sizeof(positions), indices, sizeof(indices));
    const std::string gltf = R"({
      "asset": {"version": "2.0"},
      "scene": 0, "scenes": [{"nodes": [0]}],
      "nodes": [{"mesh": 0, "translation": [0, 2, 0]}],
      "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1, "material": 0}]}],
      "materials": [{"pbrMetallicRoughness": {"baseColorFactor": [1, 0, 0, 1]}}],
      "buffers": [{"uri": "tri.bin", "byteLength": 44}],
      "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36},
                      {"buffer": 0, "byteOffset": 36, "byteLength": 6}],
      "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
         "min": [0, 0, 0], "max": [1, 1, 0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}]
    })";
    return {{"models/tri.gltf", gltf}, {"models/tri.bin", bin}};
}

} // namespace

TEST_CASE("primitives have outward normals, consistent winding, and the right size") {
    for (const char* name : {"cube", "plane", "sphere", "cylinder", "capsule", "cone"}) {
        CAPTURE(name);
        const auto mesh = primitives::byName(name);
        REQUIRE(mesh.has_value());
        CHECK(mesh->indices.size() % 3 == 0);
        CHECK(windingMatchesNormals(*mesh));
        for (const std::uint32_t i : mesh->indices) {
            REQUIRE(i < mesh->vertices.size());
        }
    }
    const MeshData capsule = primitives::capsule(0.4f, 1.8f);
    CHECK(capsule.bounds.max.y == doctest::Approx(0.9f));
    CHECK(capsule.bounds.max.x == doctest::Approx(0.4f));
    CHECK_FALSE(primitives::byName("teapot").has_value());
}

TEST_CASE("meshes append with a transform") {
    MeshData level;
    level.append(primitives::box(), Mat4::translation({10.0f, 0.0f, 0.0f}));
    level.append(primitives::box());
    CHECK(level.vertices.size() == 48);
    CHECK(level.bounds.min.x == doctest::Approx(-0.5f));
    CHECK(level.bounds.max.x == doctest::Approx(10.5f));
}

TEST_CASE("glTF files load with external buffers, node transforms, and materials") {
    const auto files = triangleFiles();
    auto reader = [&](std::string_view path) -> std::optional<std::string> {
        const auto it = files.find(std::string(path));
        return it == files.end() ? std::nullopt : std::optional<std::string>(it->second);
    };
    std::string error;
    const auto model = loadGltf(files.at("models/tri.gltf"), "models/tri.gltf", reader, &error);
    REQUIRE_MESSAGE(model.has_value(), error);
    REQUIRE(model->parts.size() == 1);
    const ModelPart& part = model->parts[0];
    CHECK(part.mesh.vertices.size() == 3);
    CHECK(part.mesh.vertices[2].position.y == doctest::Approx(3.0f)); // node moved it up 2 m
    CHECK(part.mesh.vertices[0].normal.z == doctest::Approx(1.0f));   // generated normal
    CHECK(part.color == Color{1.0f, 0.0f, 0.0f, 1.0f});
    CHECK(model->bounds.min.y == doctest::Approx(2.0f));

    // The same model with its buffer embedded as a data URI needs no other files.
    std::string embedded = files.at("models/tri.gltf");
    const std::string uri =
        "data:application/octet-stream;base64," + base64(files.at("models/tri.bin"));
    embedded.replace(embedded.find("tri.bin"), 7, uri);
    CHECK(loadGltf(embedded, "x.gltf", reader).has_value());

    CHECK_FALSE(loadGltf("{}", "bad.gltf", reader, &error).has_value());
    CHECK_FALSE(error.empty());
    auto noFiles = [](std::string_view) -> std::optional<std::string> { return std::nullopt; };
    CHECK_FALSE(loadGltf(files.at("models/tri.gltf"), "models/tri.gltf", noFiles).has_value());
}

TEST_CASE("one node of a model is a model of its own, around the node's origin") {
    CHECK(splitModelPath("models/truck.glb").file == "models/truck.glb");
    CHECK(splitModelPath("models/truck.glb").node.empty());
    CHECK(splitModelPath("models/truck.glb#wheel").file == "models/truck.glb");
    CHECK(splitModelPath("models/truck.glb#wheel").node == "wheel");

    // A cart 5 m along, with a wheel on it 2 m up and a hubcap 1 m out from that.
    auto files = triangleFiles();
    std::string gltf = files.at("models/tri.gltf");
    const std::string nodes = R"([{"mesh": 0, "translation": [0, 2, 0]}])";
    gltf.replace(gltf.find(nodes), nodes.size(), R"([
        {"name": "cart", "mesh": 0, "translation": [5, 0, 0], "children": [1]},
        {"name": "wheel", "mesh": 0, "translation": [0, 2, 0], "children": [2]},
        {"name": "hubcap", "mesh": 0, "translation": [0, 0, 1]}])");
    auto reader = [&](std::string_view path) -> std::optional<std::string> {
        const auto it = files.find(std::string(path));
        return it == files.end() ? std::nullopt : std::optional<std::string>(it->second);
    };
    std::string error;
    const auto model = loadGltf(gltf, "models/tri.gltf", reader, &error);
    REQUIRE_MESSAGE(model.has_value(), error);
    REQUIRE(model->parts.size() == 3);

    const auto wheel = modelNode(*model, "wheel", &error);
    REQUIRE_MESSAGE(wheel.has_value(), error);
    CHECK(wheel->parts.size() == 2); // with the hubcap, without the cart
    CHECK(wheel->bounds.min.x == doctest::Approx(0.0f));
    CHECK(wheel->bounds.min.y == doctest::Approx(0.0f));
    CHECK(wheel->bounds.max.y == doctest::Approx(1.0f));
    CHECK(wheel->bounds.max.z == doctest::Approx(1.0f));
    CHECK(wheel->parts[0].color == Color{1.0f, 0.0f, 0.0f, 1.0f});

    CHECK_FALSE(modelNode(*model, "door", &error).has_value());
    CHECK(error.find("hubcap") != std::string::npos); // says what there is
}
