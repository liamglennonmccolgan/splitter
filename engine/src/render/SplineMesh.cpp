#include "splitter/render/SplineMesh.hpp"

#include "render/SplineRings.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/spline/Polygon.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace splitter {

void registerSplineRenderComponents(ComponentRegistry& registry) {
    registry.add<SplineMesh>("SplineMesh")
        .field("spline", &SplineMesh::spline)
        .field("shape", &SplineMesh::shape)
        .field("size", &SplineMesh::size)
        .field("outline", &SplineMesh::outline)
        .field("offset", &SplineMesh::offset)
        .field("spacing", &SplineMesh::spacing)
        .field("scale", &SplineMesh::scale)
        .field("upright", &SplineMesh::upright)
        .field("caps", &SplineMesh::caps)
        .angle("maxAngle", &SplineMesh::maxAngle);
    registry.add<SplineShape2D>("SplineShape2D")
        .field("spline", &SplineShape2D::spline)
        .field("width", &SplineShape2D::width)
        .field("texture", &SplineShape2D::texture)
        .field("color", &SplineShape2D::color)
        .field("filled", &SplineShape2D::filled)
        .field("fillTexture", &SplineShape2D::fillTexture)
        .field("fillTextureSize", &SplineShape2D::fillTextureSize)
        .field("fillColor", &SplineShape2D::fillColor)
        .field("layer", &SplineShape2D::layer);
}

namespace detail {

std::vector<Ring> ringsAlong(const SplineCurve& curve, float maxAngle) {
    std::vector<Ring> rings;
    for (const SplineSample& s : curve.reduced(maxAngle)) {
        Ring ring{s, s.direction};
        if (!rings.empty() && rings.back().sample.distance == s.distance) {
            ring.other = rings.back().sample.direction;
            rings.back().other = s.direction;
        }
        rings.push_back(ring);
    }
    if (curve.closed() && rings.size() > 1) {
        rings.front().other = rings.back().sample.direction;
        rings.back().other = rings.front().sample.direction;
    }
    return rings;
}

Vec3 miter(Vec3 offset, const Ring& ring) {
    const Vec3 direction = ring.sample.direction;
    const Vec3 half = normalize(direction + ring.other);
    const float along = dot(direction, half);
    if (along > 0.9999f || along < 0.2f) { // no corner, or a near U-turn
        return offset;
    }
    return offset - direction * (dot(offset, half) / along);
}

void addSpline(Hash& h, World& world, Entity user, Entity owner, const Spline& spline) {
    h.add(spline.points);
    h.add(spline.closed);
    h.add(spline.mode);
    h.add(spline.modes);
    h.add(spline.handlesIn);
    h.add(spline.handlesOut);
    h.add(spline.rolls);
    h.add(spline.widths);
    h.add(spline.frame);
    if (owner != user) {
        const Mat4 relative = inverse(worldTransform3D(world, user).matrix()) *
                              worldTransform3D(world, owner).matrix();
        for (const float f : relative.m) {
            // Rounded, so two entities moving together do not rebuild over float noise.
            h.add(std::round(f * 1000.0f) + 0.0f);
        }
    }
}

} // namespace detail

using namespace detail;

namespace {

constexpr int kTubeSides = 16;
/// Most copies "bend" and "repeat" make, in case a spacing is far too small.
constexpr int kMaxCopies = 4096;

/// One straight side of an outline, with what its two ends need.
struct Side {
    Vec2 a, b;
    Vec2 normalA, normalB;
    float uA = 0.0f;
    float uB = 0.0f;
};

struct Profile {
    /// Counter-clockwise, seen looking along the path.
    std::vector<Vec2> outline;
    std::vector<Side> sides;
    std::vector<std::uint32_t> cap;
    /// Widths scale the height too (tubes).
    bool scaleHeight = false;
};

Profile makeProfile(const SplineMesh& mesh) {
    Profile profile;
    const float x = std::abs(mesh.size.x) * 0.5f;
    const float y = std::abs(mesh.size.y);
    if (mesh.shape == "tube") {
        profile.scaleHeight = true;
        for (int i = 0; i < kTubeSides; ++i) {
            const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(kTubeSides);
            profile.outline.push_back({x * std::cos(a), y * 0.5f * std::sin(a)});
        }
    } else if (mesh.shape == "outline") {
        profile.outline = mesh.outline;
        if (signedArea(profile.outline) < 0.0f) {
            std::reverse(profile.outline.begin(), profile.outline.end());
        }
    } else if (y <= 0.0f) {
        const Vec2 up{0.0f, 1.0f};
        profile.sides.push_back(
            {mesh.offset + Vec2{x, 0.0f}, mesh.offset + Vec2{-x, 0.0f}, up, up, 2.0f * x, 0.0f});
        return profile;
    } else {
        // The top comes last, so its texture starts at the left edge.
        profile.outline = {{-x, 0.0f}, {-x, -y}, {x, -y}, {x, 0.0f}};
    }
    for (Vec2& p : profile.outline) {
        p += mesh.offset;
    }
    const std::size_t n = profile.outline.size();
    if (n < 3) {
        profile.outline.clear();
        return profile;
    }
    std::vector<Vec2> normals(n);
    std::vector<float> starts(n + 1, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 d = profile.outline[(i + 1) % n] - profile.outline[i];
        const float len = std::hypot(d.x, d.y);
        normals[i] = len > 0.0f ? Vec2{d.y / len, -d.x / len} : Vec2{0.0f, 1.0f};
        starts[i + 1] = starts[i] + len;
    }
    // Sides that turn less than this look like one rounded surface.
    const float smooth = std::cos(degreesToRadians(40.0f));
    const auto joined = [&](std::size_t i, std::size_t j) {
        const Vec2 sum = normals[i] + normals[j];
        const float len = std::hypot(sum.x, sum.y);
        const bool round = normals[i].x * normals[j].x + normals[i].y * normals[j].y > smooth;
        return round ? sum * (1.0f / len) : normals[i];
    };
    for (std::size_t i = 0; i < n; ++i) {
        profile.sides.push_back({profile.outline[i], profile.outline[(i + 1) % n],
                                 joined(i, (i + n - 1) % n), joined(i, (i + 1) % n),
                                 starts[n] - starts[i], starts[n] - starts[i + 1]});
    }
    profile.cap = triangulate(profile.outline);
    return profile;
}

/// Sweeps a profile along the rings from `first` to `last`.
MeshData sweep(const Profile& profile, std::span<const Ring> rings, float vScale, bool startCap,
               bool endCap) {
    MeshData mesh;
    const auto across = [&](const Ring& ring, Vec2 p) {
        const SplineSample& s = ring.sample;
        const float height = profile.scaleHeight ? s.width : 1.0f;
        return s.position + miter(s.right() * (p.x * s.width) + s.up * (p.y * height), ring);
    };
    const auto turned = [](const SplineSample& s, Vec2 n) {
        return normalize(s.right() * n.x + s.up * n.y);
    };
    for (const Side& side : profile.sides) {
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        for (const Ring& ring : rings) {
            // Images have their first row on top, so v runs backwards along the path.
            const float v = -ring.sample.distance * vScale;
            mesh.vertices.push_back(
                {across(ring, side.a), turned(ring.sample, side.normalA), {side.uA, v}});
            mesh.vertices.push_back(
                {across(ring, side.b), turned(ring.sample, side.normalB), {side.uB, v}});
        }
        for (std::size_t i = 0; i + 1 < rings.size(); ++i) {
            if (rings[i].sample.distance == rings[i + 1].sample.distance) {
                continue; // both sides of a corner
            }
            const std::uint32_t a = base + static_cast<std::uint32_t>(2 * i);
            mesh.indices.insert(mesh.indices.end(), {a, a + 3, a + 1, a, a + 2, a + 3});
        }
    }
    const auto cap = [&](const Ring& ring, bool start) {
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        const Vec3 normal = start ? -ring.sample.direction : ring.sample.direction;
        for (const Vec2 p : profile.outline) {
            mesh.vertices.push_back({across(ring, p), normal, {start ? p.x : -p.x, -p.y}});
        }
        for (std::size_t i = 0; i + 2 < profile.cap.size(); i += 3) {
            const std::uint32_t a = base + profile.cap[i];
            const std::uint32_t b = base + profile.cap[i + 1];
            const std::uint32_t c = base + profile.cap[i + 2];
            if (start) {
                mesh.indices.insert(mesh.indices.end(), {a, b, c});
            } else {
                mesh.indices.insert(mesh.indices.end(), {a, c, b});
            }
        }
    };
    if (startCap && !rings.empty()) {
        cap(rings.front(), true);
    }
    if (endCap && !rings.empty()) {
        cap(rings.back(), false);
    }
    mesh.computeBounds();
    return mesh;
}

std::vector<MeshData> sweepAlong(const SplineMesh& mesh, const SplineCurve& curve, bool pieces) {
    const Profile profile = makeProfile(mesh);
    if (profile.sides.empty() || curve.length() <= 0.0f) {
        return {};
    }
    const std::vector<Ring> rings = ringsAlong(curve, mesh.maxAngle);
    // A texture that repeats every meter also meets itself around a loop.
    const float length = curve.length();
    const float vScale = curve.closed() ? std::max(std::round(length), 1.0f) / length : 1.0f;
    if (!pieces) {
        const bool caps = mesh.caps && !curve.closed();
        return {sweep(profile, rings, vScale, caps, caps)};
    }
    std::vector<MeshData> out;
    for (std::size_t i = 0; i + 1 < rings.size(); ++i) {
        if (rings[i].sample.distance != rings[i + 1].sample.distance) {
            out.push_back(sweep(profile, std::span(rings).subspan(i, 2), vScale, true, true));
        }
    }
    return out;
}

/// Bends or places copies of a model along the path.
std::vector<MeshData> copiesAlong(const SplineMesh& mesh, const SplineCurve& curve,
                                  std::span<const MeshData> source, bool pieces) {
    Aabb bounds;
    for (const MeshData& part : source) {
        for (const Vertex3D& v : part.vertices) {
            bounds.add(mul(v.position, mesh.scale));
        }
    }
    const float length = curve.length();
    if (bounds.empty() || length <= 0.0f) {
        return {};
    }
    const bool bend = mesh.shape == "bend";
    const float modelLength = bounds.max.z - bounds.min.z;
    float spacing = mesh.spacing > 0.0f ? mesh.spacing : modelLength;
    spacing = spacing > 1e-3f ? spacing : 1.0f;
    const float wanted = std::max(std::round(length / spacing), 1.0f);
    if (wanted > static_cast<float>(kMaxCopies)) {
        log::warn("SplineMesh: {} copies every {} m is too many; making {}", wanted, spacing,
                  kMaxCopies);
    }
    const int lengths = static_cast<int>(std::min(wanted, static_cast<float>(kMaxCopies)));
    const float step = length / static_cast<float>(lengths);
    // Fence posts: one more than the gaps between them, unless they go around.
    const int copies = bend || curve.closed() ? lengths : lengths + 1;
    const bool mirrored = mesh.scale.x * mesh.scale.y * mesh.scale.z < 0.0f;

    std::vector<MeshData> out(pieces ? 0 : source.size());
    for (std::size_t p = 0; p < source.size(); ++p) {
        const MeshData& part = source[p];
        // Vertices share few distances along the model; look each up once per copy.
        std::vector<float> stops;
        std::vector<std::size_t> stopOf(part.vertices.size(), 0);
        if (bend) {
            for (const Vertex3D& v : part.vertices) {
                stops.push_back(v.position.z * mesh.scale.z);
            }
            std::sort(stops.begin(), stops.end());
            stops.erase(std::unique(stops.begin(), stops.end()), stops.end());
            for (std::size_t i = 0; i < part.vertices.size(); ++i) {
                stopOf[i] = static_cast<std::size_t>(
                    std::lower_bound(stops.begin(), stops.end(),
                                     part.vertices[i].position.z * mesh.scale.z) -
                    stops.begin());
            }
        } else {
            stops.push_back(0.0f);
        }
        std::vector<SplineSample> samples(stops.size());
        for (int copy = 0; copy < copies; ++copy) {
            const float start = static_cast<float>(copy) * step;
            for (std::size_t i = 0; i < stops.size(); ++i) {
                // The model faces -Z, so its far end (largest Z) comes first.
                const float along =
                    bend && modelLength > 0.0f ? (bounds.max.z - stops[i]) / modelLength : 0.0f;
                SplineSample& s = samples[i];
                s = curve.at(start + along * step);
                if (!bend && mesh.upright) {
                    const Vec3 flat{s.direction.x, 0.0f, s.direction.z};
                    s.direction = lengthSquared(flat) > 1e-8f ? normalize(flat) : kForward;
                    s.up = kUp;
                }
            }
            MeshData& mesh3 = pieces ? out.emplace_back() : out[p];
            const auto base = static_cast<std::uint32_t>(mesh3.vertices.size());
            for (std::size_t i = 0; i < part.vertices.size(); ++i) {
                const Vertex3D& v = part.vertices[i];
                const SplineSample& s = samples[stopOf[i]];
                const Vec3 right = s.right();
                const Vec3 q = mul(v.position, mesh.scale);
                // Bent models widen sideways, as roads do; copies grow evenly.
                const float size = bend ? 1.0f : s.width;
                Vertex3D placed = v;
                placed.position = s.position + right * ((q.x + mesh.offset.x) * s.width) +
                                  s.up * ((q.y + mesh.offset.y) * size) -
                                  s.direction * (bend ? 0.0f : q.z * size);
                const auto inverted = [](float n, float scale) {
                    return scale != 0.0f ? n / scale : 0.0f;
                };
                placed.normal = normalize(right * inverted(v.normal.x, mesh.scale.x) +
                                          s.up * inverted(v.normal.y, mesh.scale.y) -
                                          s.direction * inverted(v.normal.z, mesh.scale.z));
                mesh3.vertices.push_back(placed);
            }
            for (std::size_t i = 0; i + 2 < part.indices.size(); i += 3) {
                const std::uint32_t a = base + part.indices[i];
                const std::uint32_t b = base + part.indices[i + 1];
                const std::uint32_t c = base + part.indices[i + 2];
                if (mirrored) {
                    mesh3.indices.insert(mesh3.indices.end(), {a, c, b});
                } else {
                    mesh3.indices.insert(mesh3.indices.end(), {a, b, c});
                }
            }
        }
    }
    for (MeshData& m : out) {
        m.computeBounds();
    }
    return out;
}

bool usesModel(const SplineMesh& mesh) {
    return mesh.shape == "bend" || mesh.shape == "repeat";
}

} // namespace

std::vector<MeshData> buildSplineMesh(const SplineMesh& mesh, const SplineCurve& curve,
                                      std::span<const MeshData> source, bool pieces) {
    return usesModel(mesh) ? copiesAlong(mesh, curve, source, pieces)
                           : sweepAlong(mesh, curve, pieces);
}

std::uint64_t splineMeshVersion(World& world, Entity entity) {
    const auto* mesh = world.get<SplineMesh>(entity);
    if (mesh == nullptr) {
        return 0;
    }
    const Entity owner = findSpline(world, entity, mesh->spline);
    const auto* spline = world.get<Spline>(owner);
    if (spline == nullptr || spline->points.empty()) {
        return 0;
    }
    Hash h;
    h.add(mesh->shape);
    h.add(mesh->size);
    h.add(mesh->outline);
    h.add(mesh->offset);
    h.add(mesh->spacing);
    h.add(mesh->scale);
    h.add(mesh->upright);
    h.add(mesh->caps);
    h.add(mesh->maxAngle);
    if (const auto* renderer = world.get<MeshRenderer>(entity);
        renderer != nullptr && usesModel(*mesh)) {
        h.add(renderer->mesh);
    }
    addSpline(h, world, entity, owner, *spline);
    return h.value();
}

std::vector<MeshData>
entitySplineMesh(World& world, Entity entity,
                 const std::function<std::vector<MeshData>(std::string_view name)>& load,
                 bool pieces) {
    const auto* mesh = world.get<SplineMesh>(entity);
    if (mesh == nullptr) {
        return {};
    }
    const auto curve = localSplineCurve(world, entity, mesh->spline);
    if (!curve) {
        return {};
    }
    std::vector<MeshData> source;
    if (usesModel(*mesh)) {
        const auto* renderer = world.get<MeshRenderer>(entity);
        const std::string name = renderer != nullptr ? renderer->mesh : MeshRenderer{}.mesh;
        if (load) {
            source = load(name);
        }
        if (source.empty()) {
            if (auto primitive = primitives::byName(name)) {
                source.push_back(std::move(*primitive));
            }
        }
    }
    return buildSplineMesh(*mesh, *curve, source, pieces);
}

} // namespace splitter
