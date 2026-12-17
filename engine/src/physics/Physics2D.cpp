#include "splitter/physics/Physics2D.hpp"

#include "splitter/core/Log.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/render/Components.hpp"

#include <box2d/box2d.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <unordered_map>
#include <utility>

namespace splitter {

void registerPhysics2DComponents(ComponentRegistry& registry) {
    registry.add<Collider2D>("Collider2D")
        .field("shape", &Collider2D::shape)
        .field("size", &Collider2D::size)
        .field("radius", &Collider2D::radius)
        .field("height", &Collider2D::height)
        .field("offset", &Collider2D::offset)
        .field("friction", &Collider2D::friction)
        .field("restitution", &Collider2D::restitution)
        .field("density", &Collider2D::density)
        .field("trigger", &Collider2D::trigger);
    registry.add<RigidBody2D>("RigidBody2D")
        .field("motion", &RigidBody2D::motion)
        .field("mass", &RigidBody2D::mass)
        .field("velocity", &RigidBody2D::velocity)
        .field("linearDamping", &RigidBody2D::linearDamping)
        .field("angularDamping", &RigidBody2D::angularDamping)
        .field("gravityScale", &RigidBody2D::gravityScale)
        .field("lockRotation", &RigidBody2D::lockRotation)
        .field("bullet", &RigidBody2D::bullet);
}

namespace {

constexpr int kSubSteps = 4;

b2Vec2 toB2(Vec2 v) {
    return {v.x, v.y};
}
Vec2 fromB2(b2Vec2 v) {
    return {v.x, v.y};
}

b2BodyType motionOf(const RigidBody2D* body) {
    if (body == nullptr || body->motion == "static") {
        return b2_staticBody;
    }
    if (body->motion == "kinematic") {
        return b2_kinematicBody;
    }
    if (body->motion != "dynamic") {
        log::warn("RigidBody2D motion '{}' is not dynamic, kinematic, or static; using dynamic",
                  body->motion);
    }
    return b2_dynamicBody;
}

/// What a body was built from. When any of it changes, the body is rebuilt.
struct BodyKey {
    Collider2D collider;
    Vec2 scale;
    b2BodyType motion = b2_staticBody;
    float mass = 0.0f;
    float gravityScale = 1.0f;
    float linearDamping = 0.0f;
    float angularDamping = 0.0f;
    bool lockRotation = false;
    bool bullet = false;
    /// For tilemap colliders: the map's solid tiles, so editing the map rebuilds it.
    std::vector<std::string> rows;
    std::string solid;
    float tileSize = 0.0f;

    [[nodiscard]] bool sameAs(const BodyKey& o) const {
        const Collider2D& a = collider;
        const Collider2D& b = o.collider;
        return a.shape == b.shape && a.size == b.size && a.radius == b.radius &&
               a.height == b.height && a.offset == b.offset && a.friction == b.friction &&
               a.restitution == b.restitution && a.density == b.density && a.trigger == b.trigger &&
               scale == o.scale && motion == o.motion && mass == o.mass &&
               gravityScale == o.gravityScale && linearDamping == o.linearDamping &&
               angularDamping == o.angularDamping && lockRotation == o.lockRotation &&
               bullet == o.bullet && rows == o.rows && solid == o.solid && tileSize == o.tileSize;
    }
};

struct BodyRecord {
    Entity entity;
    b2BodyId id = b2_nullBodyId;
    BodyKey key;
    /// The transform and velocity as last written by physics, to tell when
    /// game code moved the entity itself.
    Vec2 position;
    float rotation = 0.0f;
    Vec2 velocity;
    bool seen = false;
};

/// Solid tiles merged into as few rectangles as a simple greedy pass finds:
/// runs along each row, extended down while the rows below repeat them.
/// Returned as {column, row, width, height} in tiles.
std::vector<Rect> solidRectangles(const Tilemap& map) {
    const auto rowCount = static_cast<int>(map.rows.size());
    auto solidAt = [&](int c, int r) {
        const std::string& line = map.rows[static_cast<std::size_t>(r)];
        return c < static_cast<int>(line.size()) &&
               map.solid.find(line[static_cast<std::size_t>(c)]) != std::string::npos;
    };
    std::vector<std::vector<bool>> used(static_cast<std::size_t>(rowCount));
    for (int r = 0; r < rowCount; ++r) {
        used[static_cast<std::size_t>(r)].assign(map.rows[static_cast<std::size_t>(r)].size(),
                                                 false);
    }
    std::vector<Rect> rects;
    for (int r = 0; r < rowCount; ++r) {
        const auto width = static_cast<int>(map.rows[static_cast<std::size_t>(r)].size());
        for (int c = 0; c < width;) {
            if (!solidAt(c, r) || used[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)]) {
                ++c;
                continue;
            }
            int end = c;
            while (end < width && solidAt(end, r) &&
                   !used[static_cast<std::size_t>(r)][static_cast<std::size_t>(end)]) {
                ++end;
            }
            int bottom = r + 1;
            auto rowRepeats = [&](int rr) {
                for (int x = c; x < end; ++x) {
                    if (!solidAt(x, rr) ||
                        used[static_cast<std::size_t>(rr)][static_cast<std::size_t>(x)]) {
                        return false;
                    }
                }
                // Only extend if the run does not continue past its ends below,
                // so lower rows stay free to form their own wider runs.
                return !(c > 0 && solidAt(c - 1, rr)) && !solidAt(end, rr);
            };
            while (bottom < rowCount && rowRepeats(bottom)) {
                ++bottom;
            }
            for (int rr = r; rr < bottom; ++rr) {
                for (int x = c; x < end; ++x) {
                    used[static_cast<std::size_t>(rr)][static_cast<std::size_t>(x)] = true;
                }
            }
            rects.push_back({static_cast<float>(c), static_cast<float>(r),
                             static_cast<float>(end - c), static_cast<float>(bottom - r)});
            c = end;
        }
    }
    return rects;
}

} // namespace

struct PhysicsWorld2D::Impl {
    Impl() {
        b2WorldDef def = b2DefaultWorldDef();
        def.gravity = {0.0f, -9.81f};
        handle = b2CreateWorld(&def);
    }
    ~Impl() { b2DestroyWorld(handle); }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    void clear() {
        for (auto& [bits, record] : bodies) {
            b2DestroyBody(record.id);
        }
        bodies.clear();
        contacts.clear();
    }

    static Entity entityOf(b2ShapeId shape) {
        const auto* record =
            static_cast<const BodyRecord*>(b2Body_GetUserData(b2Shape_GetBody(shape)));
        return record != nullptr ? record->entity : kNullEntity;
    }

    bool addShapes(World& world, Entity e, BodyRecord& record) {
        const BodyKey& key = record.key;
        const Collider2D& c = key.collider;
        b2ShapeDef def = b2DefaultShapeDef();
        def.material.friction = c.friction;
        def.material.restitution = c.restitution;
        def.density = c.density;
        def.isSensor = c.trigger;
        def.enableSensorEvents = true;
        def.enableContactEvents = true;
        const Vec2 scale{std::abs(key.scale.x), std::abs(key.scale.y)};
        const b2Vec2 offset = toB2(Vec2{c.offset.x * key.scale.x, c.offset.y * key.scale.y});
        if (c.shape == "box") {
            const b2Polygon box = b2MakeOffsetBox(
                c.size.x * scale.x * 0.5f, c.size.y * scale.y * 0.5f, offset, b2Rot_identity);
            b2CreatePolygonShape(record.id, &def, &box);
        } else if (c.shape == "circle") {
            const b2Circle circle{offset, c.radius * std::max(scale.x, scale.y)};
            b2CreateCircleShape(record.id, &def, &circle);
        } else if (c.shape == "capsule") {
            const float r = c.radius * scale.x;
            const float half = std::max(c.height * scale.y * 0.5f - r, 0.001f);
            const b2Capsule capsule{{offset.x, offset.y - half}, {offset.x, offset.y + half}, r};
            b2CreateCapsuleShape(record.id, &def, &capsule);
        } else if (c.shape == "tilemap") {
            const auto* map = world.get<Tilemap>(e);
            if (map == nullptr || map->solid.empty() || map->tileSize <= 0.0f) {
                log::warn("Collider2D tilemap on '{}' needs a Tilemap with solid tiles",
                          world.nameOf(e));
                return false;
            }
            // The body sits at the map's top-left corner; rows run downward.
            const float ts = map->tileSize;
            for (const Rect& r : solidRectangles(*map)) {
                const b2Vec2 center{(r.x + r.w * 0.5f) * ts, -(r.y + r.h * 0.5f) * ts};
                const b2Polygon box =
                    b2MakeOffsetBox(r.w * ts * 0.5f, r.h * ts * 0.5f, center, b2Rot_identity);
                b2CreatePolygonShape(record.id, &def, &box);
            }
        } else {
            log::warn("Collider2D shape '{}' on '{}' is not box, circle, capsule, or tilemap",
                      c.shape, world.nameOf(e));
            return false;
        }
        return true;
    }

    bool createBody(World& world, Entity e, const Transform2D& t, BodyRecord& record,
                    const RigidBody2D* rb) {
        const BodyKey& key = record.key;
        b2BodyDef def = b2DefaultBodyDef();
        def.type = key.motion;
        def.position = toB2(t.position);
        def.rotation = b2MakeRot(t.rotation);
        def.gravityScale = key.gravityScale;
        def.linearDamping = key.linearDamping;
        def.angularDamping = key.angularDamping;
        def.motionLocks.angularZ = key.lockRotation;
        def.isBullet = key.bullet;
        def.userData = &record;
        if (rb != nullptr && key.motion != b2_staticBody) {
            def.linearVelocity = toB2(rb->velocity);
        }
        record.entity = e;
        record.id = b2CreateBody(handle, &def);
        if (!addShapes(world, e, record)) {
            b2DestroyBody(record.id);
            return false;
        }
        if (key.motion == b2_dynamicBody && key.mass > 0.0f) {
            b2MassData mass = b2Body_GetMassData(record.id);
            if (mass.mass > 0.0f) {
                mass.rotationalInertia *= key.mass / mass.mass;
            }
            mass.mass = key.mass;
            b2Body_SetMassData(record.id, mass);
        }
        record.position = t.position;
        record.rotation = t.rotation;
        record.velocity = rb != nullptr ? rb->velocity : Vec2{};
        return true;
    }

    void syncBodies(World& world, float dt) {
        for (auto& [bits, record] : bodies) {
            record.seen = false;
        }
        world.each<Collider2D, Transform2D>([&](Entity e, Collider2D& collider, Transform2D& t) {
            const RigidBody2D* rb = world.get<RigidBody2D>(e);
            BodyKey key;
            key.collider = collider;
            key.scale = t.scale;
            key.motion = motionOf(rb);
            if (rb != nullptr) {
                key.mass = rb->mass;
                key.gravityScale = rb->gravityScale;
                key.linearDamping = rb->linearDamping;
                key.angularDamping = rb->angularDamping;
                key.lockRotation = rb->lockRotation;
                key.bullet = rb->bullet;
            }
            if (collider.shape == "tilemap") {
                if (const auto* map = world.get<Tilemap>(e)) {
                    key.rows = map->rows;
                    key.solid = map->solid;
                    key.tileSize = map->tileSize;
                }
            }
            auto found = bodies.find(e.toBits());
            if (found != bodies.end() && !found->second.key.sameAs(key)) {
                b2DestroyBody(found->second.id);
                bodies.erase(found);
                found = bodies.end();
            }
            if (found == bodies.end()) {
                // Insert first: the body keeps a pointer to its record.
                auto [it, inserted] = bodies.try_emplace(e.toBits());
                it->second.key = std::move(key);
                if (createBody(world, e, t, it->second, rb)) {
                    it->second.seen = true;
                } else {
                    bodies.erase(it);
                }
                return;
            }
            BodyRecord& record = found->second;
            record.seen = true;
            const bool moved = !(t.position == record.position) || t.rotation != record.rotation;
            if (moved) {
                if (record.key.motion == b2_kinematicBody) {
                    // Velocity-based move so it carries and pushes what it touches.
                    b2Body_SetTargetTransform(record.id, {toB2(t.position), b2MakeRot(t.rotation)},
                                              dt, true);
                } else {
                    b2Body_SetTransform(record.id, toB2(t.position), b2MakeRot(t.rotation));
                    if (record.key.motion == b2_dynamicBody) {
                        b2Body_SetAwake(record.id, true);
                    }
                }
            }
            if (record.key.motion == b2_dynamicBody && rb != nullptr &&
                !(rb->velocity == record.velocity)) {
                b2Body_SetLinearVelocity(record.id, toB2(rb->velocity));
            }
            record.position = t.position;
            record.rotation = t.rotation;
        });
        for (auto it = bodies.begin(); it != bodies.end();) {
            if (!it->second.seen) {
                b2DestroyBody(it->second.id);
                it = bodies.erase(it);
            } else {
                ++it;
            }
        }
    }

    void writeBack(World& world) {
        world.each<RigidBody2D, Transform2D>([&](Entity e, RigidBody2D& rb, Transform2D& t) {
            auto found = bodies.find(e.toBits());
            if (found == bodies.end() || found->second.key.motion != b2_dynamicBody) {
                return;
            }
            BodyRecord& record = found->second;
            const b2WorldTransform xf = b2Body_GetTransform(record.id);
            t.position = {xf.p.x, xf.p.y};
            if (!record.key.lockRotation) {
                t.rotation = b2Rot_GetAngle(xf.q);
            }
            rb.velocity = fromB2(b2Body_GetLinearVelocity(record.id));
            record.position = t.position;
            record.rotation = t.rotation;
            record.velocity = rb.velocity;
        });
    }

    void collectContacts(World& world) {
        contacts.clear();
        std::set<std::pair<std::uint64_t, std::uint64_t>> unique;
        auto add = [&](b2ShapeId a, b2ShapeId b) {
            if (!b2Shape_IsValid(a) || !b2Shape_IsValid(b)) {
                return;
            }
            std::uint64_t ea = entityOf(a).toBits();
            std::uint64_t eb = entityOf(b).toBits();
            if (ea > eb) {
                std::swap(ea, eb);
            }
            unique.emplace(ea, eb);
        };
        const b2ContactEvents touching = b2World_GetContactEvents(handle);
        for (int i = 0; i < touching.beginCount; ++i) {
            add(touching.beginEvents[i].shapeIdA, touching.beginEvents[i].shapeIdB);
        }
        const b2SensorEvents sensed = b2World_GetSensorEvents(handle);
        for (int i = 0; i < sensed.beginCount; ++i) {
            add(sensed.beginEvents[i].sensorShapeId, sensed.beginEvents[i].visitorShapeId);
        }
        for (const auto& [a, b] : unique) {
            const Entity ea = Entity::fromBits(a);
            const Entity eb = Entity::fromBits(b);
            if (ea != eb && world.alive(ea) && world.alive(eb)) {
                contacts.push_back({ea, eb});
            }
        }
    }

    b2WorldId handle{};
    std::unordered_map<std::uint64_t, BodyRecord> bodies;
    std::vector<ContactEvent> contacts;
};

PhysicsWorld2D::PhysicsWorld2D() : m_impl(std::make_unique<Impl>()) {}
PhysicsWorld2D::~PhysicsWorld2D() = default;

void PhysicsWorld2D::setGravity(Vec2 gravity) {
    b2World_SetGravity(m_impl->handle, toB2(gravity));
}

Vec2 PhysicsWorld2D::gravity() const {
    return fromB2(b2World_GetGravity(m_impl->handle));
}

void PhysicsWorld2D::step(World& world, float dt) {
    if (dt <= 0.0f) {
        return;
    }
    m_impl->syncBodies(world, dt);
    b2World_Step(m_impl->handle, dt, kSubSteps);
    m_impl->writeBack(world);
    m_impl->collectContacts(world);
}

void PhysicsWorld2D::clear() {
    m_impl->clear();
}

namespace {

struct RayQuery {
    b2BodyId ignore = b2_nullBodyId;
    bool hit = false;
    b2ShapeId shape = b2_nullShapeId;
    b2Vec2 point{};
    b2Vec2 normal{};
    float fraction = 1.0f;
};

float rayCallback(b2ShapeId shape, b2Pos point, b2Vec2 normal, float fraction, void* context) {
    auto& query = *static_cast<RayQuery*>(context);
    if (b2Shape_IsSensor(shape)) {
        return -1.0f; // skip, keep going
    }
    const b2BodyId body = b2Shape_GetBody(shape);
    if (B2_ID_EQUALS(body, query.ignore)) {
        return -1.0f;
    }
    query.hit = true;
    query.shape = shape;
    query.point = {point.x, point.y};
    query.normal = normal;
    query.fraction = fraction;
    return fraction; // clip the ray to the closest hit so far
}

bool overlapCallback(b2ShapeId shape, void* context) {
    auto& found = *static_cast<std::vector<Entity>*>(context);
    const auto* record = static_cast<const BodyRecord*>(b2Body_GetUserData(b2Shape_GetBody(shape)));
    if (record != nullptr && std::find(found.begin(), found.end(), record->entity) == found.end()) {
        found.push_back(record->entity);
    }
    return true;
}

} // namespace

std::optional<RayHit2D> PhysicsWorld2D::raycast(Vec2 origin, Vec2 direction, float maxDistance,
                                                Entity ignore) const {
    const float len = std::sqrt(direction.x * direction.x + direction.y * direction.y);
    if (len <= 0.0f || maxDistance <= 0.0f) {
        return std::nullopt;
    }
    const Vec2 dir = direction * (1.0f / len);
    RayQuery query;
    if (auto it = m_impl->bodies.find(ignore.toBits());
        ignore != kNullEntity && it != m_impl->bodies.end()) {
        query.ignore = it->second.id;
    }
    b2World_CastRay(m_impl->handle, toB2(origin), toB2(dir * maxDistance), b2DefaultQueryFilter(),
                    rayCallback, &query);
    if (!query.hit) {
        return std::nullopt;
    }
    RayHit2D hit;
    hit.entity = Impl::entityOf(query.shape);
    hit.point = fromB2(query.point);
    hit.normal = fromB2(query.normal);
    hit.distance = query.fraction * maxDistance;
    return hit;
}

std::vector<Entity> PhysicsWorld2D::overlapCircle(Vec2 center, float radius) const {
    std::vector<Entity> found;
    if (radius <= 0.0f) {
        return found;
    }
    const b2Vec2 point = toB2(center);
    const b2ShapeProxy proxy = b2MakeProxy(&point, 1, radius);
    b2World_OverlapShape(m_impl->handle, b2Vec2_zero, &proxy, b2DefaultQueryFilter(),
                         overlapCallback, &found);
    return found;
}

void PhysicsWorld2D::addImpulse(Entity entity, Vec2 impulse, std::optional<Vec2> atPoint) {
    auto it = m_impl->bodies.find(entity.toBits());
    if (it == m_impl->bodies.end() || it->second.key.motion != b2_dynamicBody) {
        return;
    }
    if (atPoint) {
        b2Body_ApplyLinearImpulse(it->second.id, toB2(impulse), toB2(*atPoint), true);
    } else {
        b2Body_ApplyLinearImpulseToCenter(it->second.id, toB2(impulse), true);
    }
}

const std::vector<ContactEvent>& PhysicsWorld2D::contacts() const {
    return m_impl->contacts;
}

std::size_t PhysicsWorld2D::bodyCount() const {
    return m_impl->bodies.size();
}

} // namespace splitter
