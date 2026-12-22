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
/// Most lengths "bend" makes, in case a spacing is far too small.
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

void finishProfile(Profile& profile);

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
    finishProfile(profile);
    return profile;
}

/// Works out the sides and the cap of an outline.
void finishProfile(Profile& profile) {
    const std::size_t n = profile.outline.size();
    if (n < 3) {
        profile.outline.clear();
        return;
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

std::vector<MeshData> sweepAlong(const SplineMesh& mesh, const SplineCurve& curve) {
    const Profile profile = makeProfile(mesh);
    if (profile.sides.empty() || curve.length() <= 0.0f) {
        return {};
    }
    // A texture that repeats every meter also meets itself around a loop.
    const float length = curve.length();
    const float vScale = curve.closed() ? std::max(std::round(length), 1.0f) / length : 1.0f;
    const bool caps = mesh.caps && !curve.closed();
    return {sweep(profile, ringsAlong(curve, mesh.maxAngle), vScale, caps, caps)};
}

/// The same shape as sweepAlong, as solid convex pieces: from each cross-section
/// to the next, for each convex part of the outline.
std::vector<MeshData> piecesAlong(const SplineMesh& mesh, const SplineCurve& curve) {
    const Profile whole = makeProfile(mesh);
    const std::vector<Ring> rings = ringsAlong(curve, mesh.maxAngle);
    std::vector<MeshData> out;
    constexpr std::size_t kMaxCorners = 64;
    for (const auto& corners : convexParts(whole.outline, whole.cap, kMaxCorners)) {
        Profile part;
        part.scaleHeight = whole.scaleHeight;
        for (const std::uint32_t i : corners) {
            part.outline.push_back(whole.outline[i]);
        }
        finishProfile(part);
        for (std::size_t i = 0; i + 1 < rings.size(); ++i) {
            if (rings[i].sample.distance != rings[i + 1].sample.distance) {
                out.push_back(sweep(part, std::span(rings).subspan(i, 2), 1.0f, true, true));
            }
        }
    }
    return out;
}

/// Cuts a mesh's triangles at each of `cuts` (ascending Z), so it has corners
/// there. Nothing about its shape changes.
MeshData cutAlongZ(const MeshData& mesh, std::span<const float> cuts) {
    MeshData out;
    const auto between = [](const Vertex3D& a, const Vertex3D& b, float z) {
        const float t = (z - a.position.z) / (b.position.z - a.position.z);
        Vertex3D v;
        v.position = lerp(a.position, b.position, t);
        v.position.z = z; // exactly, so neighbors meet
        v.normal = lerp(a.normal, b.normal, t);
        v.uv = lerp(a.uv, b.uv, t);
        return v;
    };
    const auto emit = [&](const std::vector<Vertex3D>& polygon) {
        const auto base = static_cast<std::uint32_t>(out.vertices.size());
        out.vertices.insert(out.vertices.end(), polygon.begin(), polygon.end());
        for (std::uint32_t i = 2; i < polygon.size(); ++i) {
            out.indices.insert(out.indices.end(), {base, base + i - 1, base + i});
        }
    };
    std::vector<Vertex3D> rest;
    std::vector<Vertex3D> below;
    std::vector<Vertex3D> above;
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        rest.clear();
        float low = mesh.vertices[mesh.indices[i]].position.z;
        float high = low;
        for (std::size_t k = 0; k < 3; ++k) {
            rest.push_back(mesh.vertices[mesh.indices[i + k]]);
            low = std::min(low, rest.back().position.z);
            high = std::max(high, rest.back().position.z);
        }
        for (auto cut = std::upper_bound(cuts.begin(), cuts.end(), low);
             cut != cuts.end() && *cut < high; ++cut) {
            below.clear();
            above.clear();
            for (std::size_t k = 0; k < rest.size(); ++k) {
                const Vertex3D& a = rest[k];
                const Vertex3D& b = rest[(k + 1) % rest.size()];
                if (a.position.z <= *cut) {
                    below.push_back(a);
                }
                if (a.position.z >= *cut) {
                    above.push_back(a);
                }
                if ((a.position.z < *cut) != (b.position.z < *cut) && a.position.z != *cut &&
                    b.position.z != *cut) {
                    below.push_back(between(a, b, *cut));
                    above.push_back(below.back());
                }
            }
            emit(below);
            rest.swap(above);
        }
        emit(rest);
    }
    return out;
}

/// Bends a model along the path, end to end as many times as fit.
std::vector<MeshData> bendAlong(const SplineMesh& mesh, const SplineCurve& curve,
                                std::span<const MeshData> source) {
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
    const float modelLength = bounds.max.z - bounds.min.z;
    float spacing = mesh.spacing > 0.0f ? mesh.spacing : modelLength;
    spacing = spacing > 1e-3f ? spacing : 1.0f;
    const float wanted = std::max(std::round(length / spacing), 1.0f);
    if (wanted > static_cast<float>(kMaxCopies)) {
        log::warn("SplineMesh: {} lengths of {} m is too many; making {}", wanted, spacing,
                  kMaxCopies);
    }
    const int copies = static_cast<int>(std::min(wanted, static_cast<float>(kMaxCopies)));
    const float step = length / static_cast<float>(copies);
    const bool mirrored = mesh.scale.x * mesh.scale.y * mesh.scale.z < 0.0f;
    const auto inverted = [](float n, float scale) { return scale != 0.0f ? n / scale : 0.0f; };

    // Scaled first, so everything after works in meters.
    std::vector<MeshData> parts(source.begin(), source.end());
    for (MeshData& part : parts) {
        for (Vertex3D& v : part.vertices) {
            v.position = mul(v.position, mesh.scale);
            v.normal = {inverted(v.normal.x, mesh.scale.x), inverted(v.normal.y, mesh.scale.y),
                        inverted(v.normal.z, mesh.scale.z)};
        }
    }

    const std::vector<Ring> rings = ringsAlong(curve, mesh.maxAngle);
    const auto beforeRing = [](const Ring& r, float d) { return r.sample.distance < d; };
    /// The cross-section `d` along the path; at a corner, the one on the side
    /// that `ahead` asks for.
    const auto ringAt = [&](float d, bool ahead) -> Ring {
        constexpr float kSame = 1e-4f;
        auto ring = std::lower_bound(rings.begin(), rings.end(), d - kSame, beforeRing);
        if (ring == rings.end() || ring->sample.distance > d + kSame) {
            const SplineSample s = curve.at(d);
            return {s, s.direction};
        }
        while (ahead && ring + 1 != rings.end() && (ring + 1)->sample.distance <= d + kSame) {
            ++ring;
        }
        return *ring;
    };

    std::vector<MeshData> out(source.size());
    std::vector<float> cuts;
    for (int copy = 0; copy < copies; ++copy) {
        const float start = static_cast<float>(copy) * step;
        // The model faces -Z, so its far end (largest Z) comes first.
        const auto distanceOf = [&](float z) {
            return modelLength > 0.0f ? start + (bounds.max.z - z) / modelLength * step : start;
        };
        cuts.clear();
        for (auto ring = std::lower_bound(rings.begin(), rings.end(), start + 1e-3f, beforeRing);
             ring != rings.end() && ring->sample.distance < start + step - 1e-3f; ++ring) {
            const float z = bounds.max.z - (ring->sample.distance - start) / step * modelLength;
            if (cuts.empty() || z < cuts.back()) {
                cuts.push_back(z);
            }
        }
        std::reverse(cuts.begin(), cuts.end());
        for (std::size_t p = 0; p < parts.size(); ++p) {
            MeshData cut;
            if (!cuts.empty()) {
                cut = cutAlongZ(parts[p], cuts);
            }
            const MeshData& part = cuts.empty() ? parts[p] : cut;
            // Which stretch of the path each vertex belongs to: the middle of
            // its triangle tells the two sides of a corner apart.
            std::vector<float> middle(part.vertices.size());
            for (std::size_t i = 0; i + 2 < part.indices.size(); i += 3) {
                float z = 0.0f;
                for (std::size_t k = 0; k < 3; ++k) {
                    z += part.vertices[part.indices[i + k]].position.z / 3.0f;
                }
                for (std::size_t k = 0; k < 3; ++k) {
                    middle[part.indices[i + k]] = z;
                }
            }
            const auto base = static_cast<std::uint32_t>(out[p].vertices.size());
            for (std::size_t i = 0; i < part.vertices.size(); ++i) {
                const Vertex3D& v = part.vertices[i];
                const Ring ring = ringAt(distanceOf(v.position.z), middle[i] < v.position.z);
                const SplineSample& s = ring.sample;
                Vertex3D placed = v;
                placed.position =
                    s.position + miter(s.right() * ((v.position.x + mesh.offset.x) * s.width) +
                                           s.up * (v.position.y + mesh.offset.y),
                                       ring);
                placed.normal = normalize(s.right() * v.normal.x + s.up * v.normal.y -
                                          s.direction * v.normal.z);
                out[p].vertices.push_back(placed);
            }
            for (std::size_t i = 0; i + 2 < part.indices.size(); i += 3) {
                const std::uint32_t a = base + part.indices[i];
                const std::uint32_t b = base + part.indices[i + 1];
                const std::uint32_t c = base + part.indices[i + 2];
                if (mirrored) {
                    out[p].indices.insert(out[p].indices.end(), {a, c, b});
                } else {
                    out[p].indices.insert(out[p].indices.end(), {a, b, c});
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
    return mesh.shape == "bend";
}

} // namespace

std::vector<MeshData> buildSplineMesh(const SplineMesh& mesh, const SplineCurve& curve,
                                      std::span<const MeshData> source) {
    return usesModel(mesh) ? bendAlong(mesh, curve, source) : sweepAlong(mesh, curve);
}

SplineSolid buildSplineSolid(const SplineMesh& mesh, const SplineCurve& curve,
                             std::span<const MeshData> source) {
    if (!usesModel(mesh)) {
        if (std::vector<MeshData> pieces = piecesAlong(mesh, curve); !pieces.empty()) {
            return {std::move(pieces), true};
        }
    }
    return {buildSplineMesh(mesh, curve, source), false};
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
    h.add(mesh->caps);
    h.add(mesh->maxAngle);
    if (const auto* renderer = world.get<MeshRenderer>(entity);
        renderer != nullptr && usesModel(*mesh)) {
        h.add(renderer->mesh);
    }
    addSpline(h, world, entity, owner, *spline);
    return h.value();
}

namespace {

/// Calls `build(mesh, curve, source)` with what an entity's SplineMesh needs.
template <typename Result, typename Build>
Result forEntity(World& world, Entity entity, const ModelLoader& load, Build build) {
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
    return build(*mesh, *curve, source);
}

} // namespace

std::vector<MeshData> entitySplineMesh(World& world, Entity entity, const ModelLoader& load) {
    return forEntity<std::vector<MeshData>>(world, entity, load, buildSplineMesh);
}

SplineSolid entitySplineSolid(World& world, Entity entity, const ModelLoader& load) {
    return forEntity<SplineSolid>(world, entity, load, buildSplineSolid);
}

} // namespace splitter
