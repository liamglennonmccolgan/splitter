// The 2D half of SplineMesh.hpp: ribbons, fills, and drawing them.
#include "render/SplineRings.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/render/RenderSystem.hpp"
#include "splitter/render/Renderer2D.hpp"
#include "splitter/render/SplineMesh.hpp"
#include "splitter/spline/Polygon.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

using namespace detail;

namespace {

constexpr float kMaxAngle = degreesToRadians(5.0f);

/// The point `aside` units to the left of the path at a ring (right if negative).
Vec2 beside(const Ring& ring, float aside) {
    const Vec3 d = ring.sample.direction;
    const Vec3 offset = miter(Vec3{-d.y, d.x, 0.0f} * aside, ring);
    return {ring.sample.position.x + offset.x, ring.sample.position.y + offset.y};
}

} // namespace

Shape2D buildRibbon(const SplineCurve& curve, float width) {
    Shape2D shape;
    if (curve.length() <= 0.0f || width <= 0.0f) {
        return shape;
    }
    const std::vector<Ring> rings = ringsAlong(curve, kMaxAngle);
    std::vector<Vec2> left;
    std::vector<Vec2> right;
    for (std::size_t i = 0; i < rings.size(); ++i) {
        const SplineSample& s = rings[i].sample;
        const float half = 0.5f * width * s.width;
        left.push_back(beside(rings[i], half));
        right.push_back(beside(rings[i], -half));
        shape.points.insert(shape.points.end(), {left.back(), right.back()});
        shape.uvs.insert(shape.uvs.end(), {Vec2{s.distance, 0.0f}, Vec2{s.distance, 1.0f}});
        if (i > 0 && s.distance != rings[i - 1].sample.distance) {
            const auto b = static_cast<std::uint32_t>(2 * i);
            shape.indices.insert(shape.indices.end(), {b - 2, b - 1, b + 1, b - 2, b + 1, b});
        }
    }
    std::reverse(left.begin(), left.end());
    if (curve.closed()) {
        shape.edges = {std::move(right), std::move(left)};
    } else {
        right.insert(right.end(), left.begin(), left.end());
        shape.edges = {std::move(right)};
    }
    return shape;
}

Shape2D buildFill(const SplineCurve& curve, float grow) {
    Shape2D shape;
    std::vector<Ring> rings = ringsAlong(curve, kMaxAngle);
    std::vector<Vec2> middle;
    for (const Ring& ring : rings) {
        middle.push_back({ring.sample.position.x, ring.sample.position.y});
    }
    const bool leftIsInside = signedArea(middle) >= 0.0f;
    for (const Ring& ring : rings) {
        const float aside = grow * ring.sample.width * (leftIsInside ? -1.0f : 1.0f);
        const Vec2 p = beside(ring, aside);
        const auto same = [&](Vec2 q) { return std::hypot(p.x - q.x, p.y - q.y) < 1e-4f; };
        if (!shape.points.empty() && (same(shape.points.back()) || same(shape.points.front()))) {
            continue;
        }
        shape.points.push_back(p);
    }
    if (shape.points.size() < 3) {
        return {};
    }
    if (!leftIsInside) {
        std::reverse(shape.points.begin(), shape.points.end());
    }
    for (const Vec2 p : shape.points) {
        shape.uvs.push_back({p.x, -p.y});
    }
    shape.indices = triangulate(shape.points);
    shape.edges = {shape.points};
    return shape;
}

std::uint64_t splineShapeVersion(World& world, Entity entity) {
    const auto* shape = world.get<SplineShape2D>(entity);
    const Entity owner =
        findSpline(world, entity, shape != nullptr ? std::string_view(shape->spline) : "");
    const auto* spline = world.get<Spline>(owner);
    if (spline == nullptr || spline->points.empty()) {
        return 0;
    }
    Hash h;
    h.add(shape != nullptr);
    if (shape != nullptr) {
        h.add(shape->width);
        h.add(shape->filled);
    }
    addSpline(h, world, entity, owner, *spline);
    return h.value();
}

Shape2D splineColliderShape(World& world, Entity entity, float radius) {
    const auto* shape = world.get<SplineShape2D>(entity);
    const auto curve = localSplineCurve(
        world, entity, shape != nullptr ? std::string_view(shape->spline) : std::string_view());
    if (!curve) {
        return {};
    }
    if (shape != nullptr) {
        return shape->filled ? buildFill(*curve, shape->width * 0.5f)
                             : buildRibbon(*curve, shape->width);
    }
    return curve->closed() ? buildFill(*curve) : buildRibbon(*curve, 2.0f * radius);
}

// --- Drawing in 2D -----------------------------------------------------------------------

void SplineShapes2D::draw(World& world, Renderer2D& renderer, AssetCache<Texture>& textures,
                          float alpha) {
    for (auto& [id, built] : m_built) {
        built.seen = false;
    }
    world.each<SplineShape2D, Transform2D>([&](Entity e, SplineShape2D& s, Transform2D& now) {
        const std::uint64_t version = splineShapeVersion(world, e);
        if (version == 0) {
            return;
        }
        Built& built = m_built[e.toBits()];
        built.seen = true;
        if (built.version != version) {
            built.version = version;
            const auto curve = localSplineCurve(world, e, s.spline);
            built.ribbon = buildRibbon(*curve, s.width);
            built.fill = s.filled ? buildFill(*curve) : Shape2D{};
        }
        Vec2 position = now.position;
        float rotation = now.rotation;
        if (const auto* previous = world.get<PreviousTransform2D>(e)) {
            position = lerp(previous->position, now.position, alpha);
            rotation = lerp(previous->rotation, now.rotation, alpha);
        }
        const float c = std::cos(rotation);
        const float sn = std::sin(rotation);
        const auto submit = [&](const Shape2D& shape, const std::string& path, Color color,
                                auto uvOf) {
            if (shape.indices.empty() || color.a <= 0.0f) {
                return;
            }
            const Texture* texture = path.empty() ? nullptr : textures.get(path);
            std::vector<Vertex2D> vertices;
            vertices.reserve(shape.points.size());
            for (std::size_t i = 0; i < shape.points.size(); ++i) {
                const Vec2 p{shape.points[i].x * now.scale.x, shape.points[i].y * now.scale.y};
                const Vec2 at = position + Vec2{p.x * c - p.y * sn, p.x * sn + p.y * c};
                vertices.push_back(
                    {renderer.worldToScreen(at), color, uvOf(shape.uvs[i], texture)});
            }
            const std::vector<int> indices(shape.indices.begin(), shape.indices.end());
            renderer.drawScreenGeometry(texture, vertices, indices, {}, std::nullopt, s.layer);
        };
        submit(built.fill, s.fillTexture, s.fillColor, [&](Vec2 uv, const Texture*) {
            return uv * (1.0f / std::max(s.fillTextureSize, 1e-3f));
        });
        submit(built.ribbon, s.texture, s.color, [&](Vec2 uv, const Texture* texture) {
            // The image keeps its proportions: as long as the ribbon is wide.
            const float aspect =
                texture != nullptr && texture->height() > 0
                    ? static_cast<float>(texture->width()) / static_cast<float>(texture->height())
                    : 1.0f;
            return Vec2{uv.x / std::max(s.width * aspect, 1e-3f), uv.y};
        });
    });
    std::erase_if(m_built, [](const auto& item) { return !item.second.seen; });
}

} // namespace splitter
