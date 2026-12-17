#include "splitter/render/Mesh.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

void MeshData::computeBounds() {
    bounds = Aabb{};
    for (const Vertex3D& v : vertices) {
        bounds.add(v.position);
    }
}

void MeshData::append(const MeshData& other, const Mat4& transform) {
    const auto base = static_cast<std::uint32_t>(vertices.size());
    const Mat4 normalMatrix = transpose(inverse(transform));
    for (Vertex3D v : other.vertices) {
        v.position = transformPoint(transform, v.position);
        v.normal = normalize(transformDirection(normalMatrix, v.normal));
        vertices.push_back(v);
        bounds.add(v.position);
    }
    for (const std::uint32_t i : other.indices) {
        indices.push_back(base + i);
    }
}

namespace primitives {

namespace {

constexpr float kTwoPi = 2.0f * kPi;

/// Adds a quad from four corners in counter-clockwise order (seen from the front).
void addQuad(MeshData& mesh, Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 normal, Vec2 uvScale = {1, 1}) {
    const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back({a, normal, {0.0f, uvScale.y}});
    mesh.vertices.push_back({b, normal, {uvScale.x, uvScale.y}});
    mesh.vertices.push_back({c, normal, {uvScale.x, 0.0f}});
    mesh.vertices.push_back({d, normal, {0.0f, 0.0f}});
    for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) {
        mesh.indices.push_back(base + i);
    }
}

/// Indices for a (columns + 1) x (rows + 1) vertex grid laid out row by row.
void addGridIndices(MeshData& mesh, std::uint32_t base, int columns, int rows) {
    const auto stride = static_cast<std::uint32_t>(columns + 1);
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < columns; ++c) {
            const std::uint32_t i0 =
                base + static_cast<std::uint32_t>(r) * stride + static_cast<std::uint32_t>(c);
            const std::uint32_t i1 = i0 + 1;
            const std::uint32_t i2 = i0 + stride;
            const std::uint32_t i3 = i2 + 1;
            mesh.indices.insert(mesh.indices.end(), {i0, i2, i1, i1, i2, i3});
        }
    }
}

/// A disc cap at height y facing up (+1) or down (-1).
void addCap(MeshData& mesh, float radius, float y, float facing, int segments) {
    const auto center = static_cast<std::uint32_t>(mesh.vertices.size());
    const Vec3 normal{0.0f, facing, 0.0f};
    mesh.vertices.push_back({{0.0f, y, 0.0f}, normal, {0.5f, 0.5f}});
    for (int i = 0; i <= segments; ++i) {
        const float a = kTwoPi * static_cast<float>(i) / static_cast<float>(segments);
        const float x = std::cos(a);
        const float z = -std::sin(a);
        mesh.vertices.push_back(
            {{x * radius, y, z * radius}, normal, {0.5f + x * 0.5f, 0.5f - z * 0.5f}});
    }
    for (int i = 0; i < segments; ++i) {
        const std::uint32_t a = center + 1 + static_cast<std::uint32_t>(i);
        if (facing > 0.0f) {
            mesh.indices.insert(mesh.indices.end(), {center, a, a + 1});
        } else {
            mesh.indices.insert(mesh.indices.end(), {center, a + 1, a});
        }
    }
}

/// A ring band (sphere section) between two latitudes, used by sphere and capsule.
/// Latitudes run from +pi/2 (top) to -pi/2 (bottom); `yOffset` shifts the band.
void addLatitudeBand(MeshData& mesh, float radius, float latTop, float latBottom, int rings,
                     int segments, float yOffset, float vTop, float vBottom) {
    const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
    for (int r = 0; r <= rings; ++r) {
        const float t = static_cast<float>(r) / static_cast<float>(rings);
        const float lat = lerp(latTop, latBottom, t);
        const float y = std::sin(lat);
        const float ringRadius = std::cos(lat);
        for (int s = 0; s <= segments; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(segments);
            const float a = kTwoPi * u;
            const Vec3 n{ringRadius * std::cos(a), y, -ringRadius * std::sin(a)};
            mesh.vertices.push_back({{n.x * radius, n.y * radius + yOffset, n.z * radius},
                                     n,
                                     {u, lerp(vTop, vBottom, t)}});
        }
    }
    addGridIndices(mesh, base, segments, rings);
}

} // namespace

MeshData box(Vec3 size) {
    const Vec3 h = size * 0.5f;
    MeshData m;
    // +X, -X, +Y, -Y, +Z, -Z faces, each counter-clockwise seen from outside.
    addQuad(m, {h.x, -h.y, h.z}, {h.x, -h.y, -h.z}, {h.x, h.y, -h.z}, {h.x, h.y, h.z}, kRight);
    addQuad(m, {-h.x, -h.y, -h.z}, {-h.x, -h.y, h.z}, {-h.x, h.y, h.z}, {-h.x, h.y, -h.z}, -kRight);
    addQuad(m, {-h.x, h.y, h.z}, {h.x, h.y, h.z}, {h.x, h.y, -h.z}, {-h.x, h.y, -h.z}, kUp);
    addQuad(m, {-h.x, -h.y, -h.z}, {h.x, -h.y, -h.z}, {h.x, -h.y, h.z}, {-h.x, -h.y, h.z}, -kUp);
    addQuad(m, {-h.x, -h.y, h.z}, {h.x, -h.y, h.z}, {h.x, h.y, h.z}, {-h.x, h.y, h.z},
            {0.0f, 0.0f, 1.0f});
    addQuad(m, {h.x, -h.y, -h.z}, {-h.x, -h.y, -h.z}, {-h.x, h.y, -h.z}, {h.x, h.y, -h.z},
            {0.0f, 0.0f, -1.0f});
    m.computeBounds();
    return m;
}

MeshData plane(Vec2 size) {
    // About one quad per meter (up to 64 a side), so per-vertex lighting in
    // the software renderer and point lights still look right on big floors.
    const int columns = std::clamp(static_cast<int>(std::ceil(size.x)), 1, 64);
    const int rows = std::clamp(static_cast<int>(std::ceil(size.y)), 1, 64);
    MeshData m;
    for (int r = 0; r <= rows; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(rows);
        for (int c = 0; c <= columns; ++c) {
            const float u = static_cast<float>(c) / static_cast<float>(columns);
            // Rows run from -Z (far) to +Z (near), so the grid winds counter-clockwise from above.
            m.vertices.push_back(
                {{(u - 0.5f) * size.x, 0.0f, (v - 0.5f) * size.y}, kUp, {u * size.x, v * size.y}});
        }
    }
    addGridIndices(m, 0, columns, rows);
    m.computeBounds();
    return m;
}

MeshData sphere(float radius, int segments, int rings) {
    MeshData m;
    addLatitudeBand(m, radius, kPi * 0.5f, -kPi * 0.5f, rings, segments, 0.0f, 0.0f, 1.0f);
    m.computeBounds();
    return m;
}

MeshData cylinder(float radius, float height, int segments) {
    MeshData m;
    const float h = height * 0.5f;
    const auto base = static_cast<std::uint32_t>(m.vertices.size());
    for (int r = 0; r <= 1; ++r) {
        const float y = r == 0 ? h : -h;
        for (int s = 0; s <= segments; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(segments);
            const float a = kTwoPi * u;
            const Vec3 n{std::cos(a), 0.0f, -std::sin(a)};
            m.vertices.push_back({{n.x * radius, y, n.z * radius}, n, {u, static_cast<float>(r)}});
        }
    }
    addGridIndices(m, base, segments, 1);
    addCap(m, radius, h, 1.0f, segments);
    addCap(m, radius, -h, -1.0f, segments);
    m.computeBounds();
    return m;
}

MeshData capsule(float radius, float height, int segments) {
    MeshData m;
    const float body = std::fmax(0.0f, height - 2.0f * radius) * 0.5f;
    const int rings = std::max(2, segments / 2);
    addLatitudeBand(m, radius, kPi * 0.5f, 0.0f, rings, segments, body, 0.0f, 0.25f);
    // The straight middle section.
    const auto base = static_cast<std::uint32_t>(m.vertices.size());
    for (int r = 0; r <= 1; ++r) {
        const float y = r == 0 ? body : -body;
        for (int s = 0; s <= segments; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(segments);
            const float a = kTwoPi * u;
            const Vec3 n{std::cos(a), 0.0f, -std::sin(a)};
            m.vertices.push_back({{n.x * radius, y, n.z * radius}, n, {u, r == 0 ? 0.25f : 0.75f}});
        }
    }
    addGridIndices(m, base, segments, 1);
    addLatitudeBand(m, radius, 0.0f, -kPi * 0.5f, rings, segments, -body, 0.75f, 1.0f);
    m.computeBounds();
    return m;
}

MeshData cone(float radius, float height, int segments) {
    MeshData m;
    const float h = height * 0.5f;
    const float slope = radius / height;
    for (int s = 0; s < segments; ++s) {
        // One triangle per segment with its own apex vertex, so normals stay smooth around.
        const auto base = static_cast<std::uint32_t>(m.vertices.size());
        for (int k = 0; k <= 1; ++k) {
            const float u = static_cast<float>(s + k) / static_cast<float>(segments);
            const float a = kTwoPi * u;
            const Vec3 n = normalize(Vec3{std::cos(a), slope, -std::sin(a)});
            m.vertices.push_back({{std::cos(a) * radius, -h, -std::sin(a) * radius}, n, {u, 1.0f}});
        }
        const float mid = kTwoPi * (static_cast<float>(s) + 0.5f) / static_cast<float>(segments);
        const Vec3 apexNormal = normalize(Vec3{std::cos(mid), slope, -std::sin(mid)});
        m.vertices.push_back(
            {{0.0f, h, 0.0f},
             apexNormal,
             {(static_cast<float>(s) + 0.5f) / static_cast<float>(segments), 0.0f}});
        m.indices.insert(m.indices.end(), {base, base + 1, base + 2});
    }
    addCap(m, radius, -h, -1.0f, segments);
    m.computeBounds();
    return m;
}

std::optional<MeshData> byName(std::string_view name) {
    if (name == "cube") {
        return box();
    }
    if (name == "plane") {
        return plane({1.0f, 1.0f});
    }
    if (name == "sphere") {
        return sphere();
    }
    if (name == "cylinder") {
        return cylinder();
    }
    if (name == "capsule") {
        return capsule(0.5f, 2.0f);
    }
    if (name == "cone") {
        return cone();
    }
    return std::nullopt;
}

} // namespace primitives

} // namespace splitter
