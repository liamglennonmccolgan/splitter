#include "physics/Box2DFluidSolids.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>

namespace splitter {

namespace {

Vec3 fromB2(b2Vec2 v) {
    return {v.x, v.y, 0.0f};
}
b2Vec2 toB2(Vec3 v) {
    return {v.x, v.y};
}

/// The surface of a shape next to a point, in the space of its body.
struct Near {
    b2Vec2 point;
    b2Vec2 normal;
    bool found = false;
};

Near nearSegment(b2Vec2 a, b2Vec2 b, float radius, b2Vec2 p) {
    const b2Vec2 along = b2Sub(b, a);
    const float length2 = b2Dot(along, along);
    const float t =
        length2 > 0.0f ? std::clamp(b2Dot(b2Sub(p, a), along) / length2, 0.0f, 1.0f) : 0.0f;
    const b2Vec2 core = b2MulAdd(a, t, along);
    float distance = 0.0f;
    b2Vec2 normal = b2GetLengthAndNormalize(&distance, b2Sub(p, core));
    if (distance <= FLT_EPSILON) {
        normal = {0.0f, 1.0f};
    }
    return {b2MulAdd(core, radius, normal), normal, true};
}

template <class OnSurface>
Near nearPolygon(const b2Polygon& polygon, b2Vec2 p, const OnSurface& onSurface) {
    // Inside, the nearest side is the way out. Outside, the nearest point is.
    int side = -1;
    float deepest = -FLT_MAX;
    bool inside = true;
    for (int i = 0; i < polygon.count; ++i) {
        const float distance = b2Dot(polygon.normals[i], b2Sub(p, polygon.vertices[i]));
        inside = inside && distance <= 0.0f;
        if (distance > deepest && onSurface(polygon.normals[i])) {
            deepest = distance;
            side = i;
        }
    }
    if (inside) {
        if (side < 0) {
            return {};
        }
        const b2Vec2 n = polygon.normals[side];
        return {b2MulAdd(p, polygon.radius - deepest, n), n, true};
    }
    Near best;
    float closest = FLT_MAX;
    for (int i = 0; i < polygon.count; ++i) {
        const Near near =
            nearSegment(polygon.vertices[i], polygon.vertices[(i + 1) % polygon.count], 0.0f, p);
        const float distance = b2DistanceSquared(near.point, p);
        if (distance < closest) {
            closest = distance;
            best = near;
        }
    }
    best.point = b2MulAdd(best.point, polygon.radius, best.normal);
    best.found = onSurface(best.normal);
    return best;
}

/// The part of a polygon below a line, as its area and center.
struct Cut {
    float area = 0.0f;
    b2Vec2 center{};
};

Cut below(const std::vector<b2Vec2>& corners, const Plane& surface) {
    std::vector<b2Vec2> under;
    const auto height = [&](b2Vec2 p) { return surface.distanceTo(fromB2(p)); };
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const b2Vec2 a = corners[i];
        const b2Vec2 b = corners[(i + 1) % corners.size()];
        const float ha = height(a);
        const float hb = height(b);
        if (ha <= 0.0f) {
            under.push_back(a);
        }
        if ((ha <= 0.0f) != (hb <= 0.0f)) {
            under.push_back(b2Lerp(a, b, ha / (ha - hb)));
        }
    }
    Cut cut;
    for (std::size_t i = 2; i < under.size(); ++i) {
        const b2Vec2 e1 = b2Sub(under[i - 1], under[0]);
        const b2Vec2 e2 = b2Sub(under[i], under[0]);
        const float area = 0.5f * b2Cross(e1, e2);
        const b2Vec2 center = b2MulAdd(under[0], 1.0f / 3.0f, b2Add(e1, e2));
        cut.area += area;
        cut.center = b2MulAdd(cut.center, area, center);
    }
    if (cut.area > 0.0f) {
        cut.center = b2MulSV(1.0f / cut.area, cut.center);
    }
    return cut;
}

/// The outline of a shape in world space, with circles as polygons of the same area.
std::vector<b2Vec2> outlineOf(b2ShapeId shape) {
    constexpr int kSides = 16;
    std::vector<b2Vec2> corners;
    const auto arc = [&](b2Vec2 center, float radius, float from, float turn, int sides) {
        const float step = turn / static_cast<float>(sides);
        const float grown = radius * std::sqrt(step / std::sin(step));
        for (int i = 0; i <= sides; ++i) {
            const float angle = from + step * static_cast<float>(i);
            corners.push_back(
                {center.x + grown * std::cos(angle), center.y + grown * std::sin(angle)});
        }
    };
    switch (b2Shape_GetType(shape)) {
    case b2_circleShape: {
        const b2Circle circle = b2Shape_GetCircle(shape);
        arc(circle.center, circle.radius, 0.0f, 2.0f * kPi, kSides);
        corners.pop_back();
        break;
    }
    case b2_capsuleShape: {
        const b2Capsule capsule = b2Shape_GetCapsule(shape);
        const b2Vec2 along = b2Sub(capsule.center2, capsule.center1);
        const float angle = std::atan2(along.y, along.x);
        arc(capsule.center1, capsule.radius, angle + 0.5f * kPi, kPi, kSides / 2);
        arc(capsule.center2, capsule.radius, angle - 0.5f * kPi, kPi, kSides / 2);
        break;
    }
    case b2_polygonShape: {
        const b2Polygon polygon = b2Shape_GetPolygon(shape);
        corners.assign(polygon.vertices, polygon.vertices + polygon.count);
        break;
    }
    default:
        break;
    }
    const b2BodyId body = b2Shape_GetBody(shape);
    for (b2Vec2& corner : corners) {
        const b2Pos p = b2Body_GetWorldPoint(body, corner);
        corner = {p.x, p.y};
    }
    return corners;
}

} // namespace

std::vector<b2ShapeId> Box2DFluidSolids::shapesIn(const Aabb& box) const {
    std::vector<b2ShapeId> shapes;
    const auto collect = [](b2ShapeId shape, void* context) {
        if (!b2Shape_IsSensor(shape)) {
            static_cast<std::vector<b2ShapeId>*>(context)->push_back(shape);
        }
        return true;
    };
    b2World_OverlapAABB(m_hooks.world, b2Pos{}, {toB2(box.min), toB2(box.max)}, m_hooks.filter,
                        collect, &shapes);
    std::ranges::sort(shapes, {}, [](b2ShapeId s) { return s.index1; });
    return shapes;
}

FluidBody Box2DFluidSolids::describe(b2ShapeId shape) const {
    const b2BodyId body = b2Shape_GetBody(shape);
    FluidBody out;
    out.id = b2StoreBodyId(body);
    out.entity = m_hooks.entityOf(shape);
    const b2Pos center = b2Body_GetWorldCenter(body);
    out.center = {center.x, center.y, 0.0f};
    if (const auto velocity = m_hooks.characterVelocity(out.entity)) {
        out.velocity = {velocity->x, velocity->y, 0.0f};
        return out;
    }
    if (b2Body_GetType(body) == b2_staticBody) {
        return out;
    }
    out.velocity = fromB2(b2Body_GetLinearVelocity(body));
    out.angularVelocity = {0.0f, 0.0f, b2Body_GetAngularVelocity(body)};
    if (b2Body_GetType(body) == b2_dynamicBody) {
        const float mass = b2Body_GetMass(body);
        const float inertia = b2Body_GetRotationalInertia(body);
        out.inverseMass = mass > 0.0f ? 1.0f / mass : 0.0f;
        out.inverseInertia[2] = {
            0.0f, 0.0f,
            inertia > 0.0f && !b2Body_GetMotionLocks(body).angularZ ? 1.0f / inertia : 0.0f};
        out.gravityScale = b2Body_GetGravityScale(body);
        out.sleeping = !b2Body_IsAwake(body);
    }
    return out;
}

void Box2DFluidSolids::findContacts(const FluidProbe& probe, std::vector<FluidContact>& contacts,
                                    std::vector<FluidBody>& bodies) {
    if (probe.to.empty()) {
        return;
    }
    const detail::ProbeGroups groups(probe);
    std::unordered_map<std::uint64_t, std::uint32_t> known;
    std::vector<std::uint32_t> near;
    for (const b2ShapeId shape : shapesIn(groups.bounds())) {
        const b2AABB bounds = b2Shape_GetBounds(shape);
        groups.near({{bounds.lowerBound.x, bounds.lowerBound.y, -1.0f},
                     {bounds.upperBound.x, bounds.upperBound.y, 1.0f}},
                    near);
        if (near.empty()) {
            continue;
        }
        const b2BodyId body = b2Shape_GetBody(shape);
        const auto [found, fresh] =
            known.try_emplace(b2StoreBodyId(body), static_cast<std::uint32_t>(bodies.size()));
        if (fresh) {
            bodies.push_back(describe(shape));
        }
        const b2ShapeType type = b2Shape_GetType(shape);
        const b2Circle circle = type == b2_circleShape ? b2Shape_GetCircle(shape) : b2Circle{};
        const b2Capsule capsule = type == b2_capsuleShape ? b2Shape_GetCapsule(shape) : b2Capsule{};
        const b2Polygon polygon = type == b2_polygonShape ? b2Shape_GetPolygon(shape) : b2Polygon{};
        const auto onSurface = [&](b2Vec2 localNormal) {
            return m_hooks.onSurface(shape, b2Body_GetWorldVector(body, localNormal));
        };
        for (const std::uint32_t i : near) {
            FluidContact contact{i, found->second, {}};
            const Vec3 to = probe.to[i];
            const b2Vec2 p = b2Body_GetLocalPoint(body, b2Pos{to.x, to.y});
            Near hit;
            switch (type) {
            case b2_circleShape:
                hit = nearSegment(circle.center, circle.center, circle.radius, p);
                break;
            case b2_capsuleShape:
                hit = nearSegment(capsule.center1, capsule.center2, capsule.radius, p);
                break;
            case b2_polygonShape:
                hit = nearPolygon(polygon, p, onSurface);
                break;
            default:
                break;
            }
            bool touches = false;
            if (hit.found) {
                const b2Pos at = b2Body_GetWorldPoint(body, hit.point);
                contact.surface = Plane::fromPointNormal(
                    {at.x, at.y, 0.0f}, fromB2(b2Body_GetWorldVector(body, hit.normal)));
                touches = contact.surface.distanceTo(to) < probe.reach;
            }
            if (groups.suspicious(i, touches ? &contact.surface : nullptr)) {
                // It may have gone right through, or too far in to tell which way is out.
                const Vec3 from = probe.from[i];
                const b2WorldCastOutput ray =
                    b2Shape_CastRay(shape, b2Pos{from.x, from.y}, toB2(to - from));
                if (ray.hit && ray.fraction > 0.0f && m_hooks.onSurface(shape, ray.normal)) {
                    contact.surface = Plane::fromPointNormal({ray.point.x, ray.point.y, 0.0f},
                                                             fromB2(ray.normal));
                    touches = true;
                }
            }
            if (touches) {
                contacts.push_back(contact);
            }
        }
    }
}

void Box2DFluidSolids::applyImpulses(std::span<const FluidBody> bodies, float dt) {
    for (const FluidBody& body : bodies) {
        if (body.inverseMass > 0.0f &&
            m_sleep.wakes(body.id, body.sleeping, body.impulse * (body.inverseMass / dt))) {
            const b2BodyId id = b2LoadBodyId(body.id);
            b2Body_ApplyLinearImpulseToCenter(id, toB2(body.impulse), true);
            b2Body_ApplyAngularImpulse(id, body.angularImpulse.z, true);
        }
    }
}

std::vector<FloatingBody> Box2DFluidSolids::bodiesIn(const Aabb& box) {
    std::vector<FloatingBody> out;
    for (const b2ShapeId shape : shapesIn(box)) {
        const b2BodyId body = b2Shape_GetBody(shape);
        const std::uint64_t id = b2StoreBodyId(body);
        // What moves by itself and is no character is ground (see groundBelow).
        if ((b2Body_GetType(body) != b2_dynamicBody &&
             !m_hooks.characterVelocity(m_hooks.entityOf(shape))) ||
            std::ranges::any_of(out, [&](const FloatingBody& o) { return o.id == id; })) {
            continue;
        }
        const FluidBody known = describe(shape);
        const b2AABB bounds = b2Body_ComputeBounds(body);
        out.push_back({id, known.entity, Aabb{fromB2(bounds.lowerBound), fromB2(bounds.upperBound)},
                       known.center, known.velocity, b2Body_GetType(body) == b2_dynamicBody});
    }
    return out;
}

float Box2DFluidSolids::applyBuoyancy(std::uint64_t id, const Buoyancy& water, float dt) {
    const b2BodyId body = b2LoadBodyId(id);
    if (!b2Body_IsValid(body)) {
        return 0.0f;
    }
    std::vector<b2ShapeId> shapes(static_cast<std::size_t>(b2Body_GetShapeCount(body)));
    b2Body_GetShapes(body, shapes.data(), static_cast<int>(shapes.size()));
    float area = 0.0f;
    b2Vec2 center{};
    for (const b2ShapeId shape : shapes) {
        if (!b2Shape_IsSensor(shape)) {
            const Cut cut = below(outlineOf(shape), water.surface);
            area += cut.area;
            center = b2MulAdd(center, cut.area, cut.center);
        }
    }
    const float mass = b2Body_GetMass(body);
    if (area <= 0.0f || b2Body_GetType(body) != b2_dynamicBody || mass <= 0.0f) {
        return area;
    }
    center = b2MulSV(1.0f / area, center);
    const b2Vec2 gravity = b2World_GetGravity(b2Body_GetWorld(body));
    const float displaced = water.density * area; // mass of the water it pushed aside
    const b2Vec2 lift = b2MulSV(-displaced * b2Body_GetGravityScale(body), gravity);
    const Vec3 push = fromB2(b2MulSV(1.0f / mass, lift)) + water.flow * 4.0f;
    if (!m_sleep.wakes(id, !b2Body_IsAwake(body), push)) {
        return area;
    }
    const b2Pos at{center.x, center.y};
    b2Body_ApplyLinearImpulse(body, b2MulSV(dt, lift), at, true);
    // Water that a body moves through drags it along, the more of it the faster.
    const b2Vec2 past = b2Sub(toB2(water.flow), b2Body_GetWorldPointVelocity(body, at));
    const float speed = b2Length(past);
    const float hold = 1.0f - std::exp(-water.drag * (1.0f + speed) * dt * displaced / mass);
    b2Body_ApplyLinearImpulse(body, b2MulSV(hold * mass, past), at, true);
    const b2Vec2 up = b2Normalize(toB2(water.surface.normal));
    const float bob = 1.0f - std::exp(-water.bobbing * dt * displaced / mass);
    b2Body_ApplyLinearImpulse(body, b2MulSV(bob * mass * b2Dot(past, up), up), at, true);
    const float turn = b2Body_GetAngularVelocity(body);
    const float slow = 1.0f - std::exp(-4.0f * water.angularDrag * (1.0f + std::abs(turn)) * dt *
                                       displaced / mass);
    b2Body_ApplyAngularImpulse(body, -turn * slow * b2Body_GetRotationalInertia(body), true);
    return area;
}

std::optional<float> Box2DFluidSolids::groundBelow(Vec3 point, float distance) {
    struct Query {
        const Hooks& hooks;
        std::optional<float> height;
    } query{m_hooks, std::nullopt};
    const auto visit = [](b2ShapeId shape, b2Pos at, b2Vec2, float fraction, void* context) {
        auto& q = *static_cast<Query*>(context);
        const b2BodyId body = b2Shape_GetBody(shape);
        if (b2Shape_IsSensor(shape) || b2Body_GetType(body) == b2_dynamicBody ||
            q.hooks.characterVelocity(q.hooks.entityOf(shape))) {
            return -1.0f;
        }
        q.height = at.y;
        return fraction;
    };
    b2World_CastRay(m_hooks.world, b2Pos{point.x, point.y}, {0.0f, -distance}, m_hooks.filter,
                    visit, &query);
    return query.height;
}

void Box2DFluidSolids::endStep() {
    m_sleep.end([](std::uint64_t id) {
        const b2BodyId body = b2LoadBodyId(id);
        if (b2Body_IsValid(body)) {
            b2Body_SetAwake(body, true);
        }
    });
    m_sleep.begin();
}

} // namespace splitter
