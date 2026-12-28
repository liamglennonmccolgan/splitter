#include "splitter/physics/Physics2D.hpp"

#include "physics/Box2DFluidSolids.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/render/Components.hpp"
#include "splitter/render/SplineMesh.hpp"
#include "splitter/spline/Polygon.hpp"

#include <box2d/box2d.h>

#include <algorithm>
#include <cfloat>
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
        .field("angularVelocity", &RigidBody2D::angularVelocity)
        .field("linearDamping", &RigidBody2D::linearDamping)
        .field("angularDamping", &RigidBody2D::angularDamping)
        .field("gravityScale", &RigidBody2D::gravityScale)
        .field("lockRotation", &RigidBody2D::lockRotation)
        .field("bullet", &RigidBody2D::bullet);
    registry.add<CharacterController2D>("CharacterController2D")
        .field("radius", &CharacterController2D::radius)
        .field("height", &CharacterController2D::height)
        .angle("maxSlope", &CharacterController2D::maxSlope)
        .field("stepHeight", &CharacterController2D::stepHeight)
        .field("jumpSpeed", &CharacterController2D::jumpSpeed)
        .field("gravityScale", &CharacterController2D::gravityScale)
        .field("pushStrength", &CharacterController2D::pushStrength)
        .field("velocity", &CharacterController2D::velocity)
        .field("jump", &CharacterController2D::jump)
        .field("onGround", &CharacterController2D::onGround);
}

namespace {

constexpr int kSubSteps = 4;

// Collision categories. Characters are not simulated bodies: their shapes only
// exist so triggers and queries can find them, so they collide with nothing.
constexpr std::uint64_t kSolidBits = 0x1;
constexpr std::uint64_t kCharacterBits = 0x2;
constexpr std::uint64_t kTriggerBits = 0x4;
constexpr std::uint64_t kQueryBits = 0x8;  // ray casts and overlaps from game code
constexpr std::uint64_t kMoverBits = 0x10; // character movement queries

b2QueryFilter userQuery() {
    return {kQueryBits, ~std::uint64_t{0}};
}
/// What a character's movement collides with: solid shapes only.
b2QueryFilter moverQuery() {
    return {kMoverBits, kSolidBits};
}

/// Every body's user data points at one of these, so queries find entities.
struct Owner {
    Entity entity;
};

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
    /// For spline colliders: changes with the spline's shape.
    std::uint64_t spline = 0;

    [[nodiscard]] bool sameAs(const BodyKey& o) const {
        const Collider2D& a = collider;
        const Collider2D& b = o.collider;
        return a.shape == b.shape && a.size == b.size && a.radius == b.radius &&
               a.height == b.height && a.offset == b.offset && a.friction == b.friction &&
               a.restitution == b.restitution && a.density == b.density && a.trigger == b.trigger &&
               scale == o.scale && motion == o.motion && mass == o.mass &&
               gravityScale == o.gravityScale && linearDamping == o.linearDamping &&
               angularDamping == o.angularDamping && lockRotation == o.lockRotation &&
               bullet == o.bullet && rows == o.rows && solid == o.solid && tileSize == o.tileSize &&
               spline == o.spline;
    }
};

/// One convex piece of a spline's shape.
struct SplinePiece {
    /// Directions its outer surface faces, as {from, extent} in radians,
    /// counter-clockwise: its outer sides, and the fans at their outer corners.
    std::vector<Vec2> facing;

    [[nodiscard]] bool faces(float angle) const {
        constexpr float kSlack = degreesToRadians(2.0f);
        return std::any_of(facing.begin(), facing.end(), [&](Vec2 range) {
            float turn = std::fmod(angle - range.x + kSlack, 2.0f * kPi);
            turn = turn < 0.0f ? turn + 2.0f * kPi : turn;
            return turn <= range.y + 2.0f * kSlack;
        });
    }
};

/// Splits a shape's triangles into convex pieces Box2D can use.
std::vector<std::pair<std::vector<b2Vec2>, SplinePiece>> splinePieces(const Shape2D& shape) {
    const auto parts = convexParts(shape.points, shape.indices, B2_MAX_POLYGON_VERTICES);
    using Side = std::pair<std::uint32_t, std::uint32_t>;
    std::set<Side> sides;
    for (const auto& part : parts) {
        for (std::size_t i = 0; i < part.size(); ++i) {
            sides.insert({part[i], part[(i + 1) % part.size()]});
        }
    }
    // Sides that no other piece shares are the surface.
    const auto facingOf = [&](const Side& side) {
        const Vec2 d = shape.points[side.second] - shape.points[side.first];
        return std::atan2(-d.x, d.y); // to the right of a counter-clockwise side
    };
    std::multimap<std::uint32_t, float> arriving; // corner -> facing of the side ending there
    std::multimap<std::uint32_t, float> leaving;
    for (const Side& side : sides) {
        if (!sides.contains({side.second, side.first})) {
            leaving.emplace(side.first, facingOf(side));
            arriving.emplace(side.second, facingOf(side));
        }
    }
    std::vector<std::pair<std::vector<b2Vec2>, SplinePiece>> out;
    for (const auto& part : parts) {
        auto& [corners, piece] = out.emplace_back();
        for (std::size_t i = 0; i < part.size(); ++i) {
            const Side side{part[i], part[(i + 1) % part.size()]};
            corners.push_back(toB2(shape.points[part[i]]));
            if (!sides.contains({side.second, side.first})) {
                piece.facing.push_back({facingOf(side), 0.0f});
            }
            const auto [in, inEnd] = arriving.equal_range(part[i]);
            const auto [first, last] = leaving.equal_range(part[i]);
            for (auto a = in; a != inEnd; ++a) {
                for (auto b = first; b != last; ++b) {
                    const float turn = std::remainder(b->second - a->second, 2.0f * kPi);
                    if (turn > 0.0f) { // sticks out
                        piece.facing.push_back({a->second, turn});
                    }
                }
            }
        }
    }
    return out;
}

struct BodyRecord : Owner {
    b2BodyId id = b2_nullBodyId;
    /// Spline colliders only. Their shapes point here.
    std::vector<std::unique_ptr<SplinePiece>> pieces;
    BodyKey key;
    /// The transform and velocity as last written by physics, to tell when
    /// game code moved the entity itself.
    Vec2 position;
    float rotation = 0.0f;
    Vec2 velocity;
    float angularVelocity = 0.0f;
    /// A kinematic body that moves, and so has a velocity to take away when it stops.
    bool moving = false;
    bool seen = false;
};

struct CharacterRecord : Owner {
    b2BodyId id = b2_nullBodyId;
    float radius = 0.0f;
    float height = 0.0f;
    float stepHeight = 0.0f;
    /// radius, height, and stepHeight as set on the component, to notice edits.
    float source[3] = {};
    Vec2 position;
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
        b2World_SetPreSolveCallback(handle, ignoreSeams, ignoreSeamHits, nullptr);
        fluidSolids = std::make_unique<Box2DFluidSolids>(fluidHooks());
    }
    ~Impl() { b2DestroyWorld(handle); }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    void clear() {
        for (auto& [bits, record] : bodies) {
            b2DestroyBody(record.id);
        }
        bodies.clear();
        for (auto& [bits, record] : characters) {
            b2DestroyBody(record.id);
        }
        characters.clear();
        contacts.clear();
    }

    static Entity entityOf(b2ShapeId shape) {
        const auto* record =
            static_cast<const BodyRecord*>(b2Body_GetUserData(b2Shape_GetBody(shape)));
        return record != nullptr ? record->entity : kNullEntity;
    }

    /// Builds a spline's shape out of solid convex pieces, the same for every
    /// kind of body. Each piece knows which way its outer surface faces, so
    /// ignoreSeams can drop contacts with the sides where pieces meet.
    static bool addSplineShapes(World& world, Entity e, BodyRecord& record, b2ShapeDef def) {
        const Collider2D& c = record.key.collider;
        Shape2D shape = splineColliderShape(world, e, c.radius);
        for (Vec2& p : shape.points) {
            p = {(p.x + c.offset.x) * record.key.scale.x, (p.y + c.offset.y) * record.key.scale.y};
        }
        if (record.key.scale.x * record.key.scale.y < 0.0f) { // mirrored
            for (std::size_t i = 0; i + 2 < shape.indices.size(); i += 3) {
                std::swap(shape.indices[i + 1], shape.indices[i + 2]);
            }
        }
        record.pieces.clear();
        def.enablePreSolveEvents = true;
        for (auto& [corners, piece] : splinePieces(shape)) {
            const b2Hull hull = b2ComputeHull(corners.data(), static_cast<int>(corners.size()));
            if (hull.count < 3) {
                continue; // a sliver
            }
            const b2Polygon polygon = b2MakePolygon(&hull, 0.0f);
            record.pieces.push_back(std::make_unique<SplinePiece>(std::move(piece)));
            def.userData = record.pieces.back().get();
            b2CreatePolygonShape(record.id, &def, &polygon);
        }
        if (record.pieces.empty()) {
            log::warn("Collider2D spline on '{}' needs a spline with a length", world.nameOf(e));
        }
        return !record.pieces.empty();
    }

    /// Whether a contact on `shape` pushing toward `normal` (world space, out of
    /// the shape) is with its outer surface.
    static bool onSurface(b2ShapeId shape, b2Vec2 normal) {
        const auto* piece = static_cast<const SplinePiece*>(b2Shape_GetUserData(shape));
        if (piece == nullptr) {
            return true;
        }
        const b2Vec2 local = b2InvRotateVector(b2Body_GetRotation(b2Shape_GetBody(shape)), normal);
        return piece->faces(std::atan2(local.y, local.x));
    }

    /// Box2D calls these while stepping: they only read.
    static void ignoreSeams(b2ShapeId a, b2ShapeId b, b2Manifold* manifold, void* /*context*/) {
        if (!onSurface(a, manifold->normal) || !onSurface(b, b2Neg(manifold->normal))) {
            manifold->pointCount = 0;
        }
    }
    static bool ignoreSeamHits(b2ShapeId a, b2ShapeId b, b2Pos /*point*/, b2Vec2 normal,
                               void* /*context*/) {
        return onSurface(a, normal) && onSurface(b, b2Neg(normal));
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
        def.filter.categoryBits = c.trigger ? kTriggerBits : kSolidBits;
        def.filter.maskBits = ~std::uint64_t{0};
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
        } else if (c.shape == "spline") {
            return addSplineShapes(world, e, record, def);
        } else {
            log::warn("Collider2D shape '{}' on '{}' is not box, circle, capsule, tilemap, or "
                      "spline",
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
            def.angularVelocity = rb->angularVelocity;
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
        record.angularVelocity = rb != nullptr ? rb->angularVelocity : 0.0f;
        return true;
    }

    /// Without a `dt`, kinematic bodies go straight to where they should be.
    void syncBodies(World& world, float dt) {
        for (auto& [bits, record] : bodies) {
            record.seen = false;
        }
        world.each<Collider2D, Transform2D>([&](Entity e, Collider2D& collider, Transform2D& t) {
            if (world.has<CharacterController2D>(e)) {
                return; // the character's capsule stands in for it
            }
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
            if (collider.shape == "spline") {
                key.spline = splineShapeVersion(world, e);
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
            if (record.key.motion == b2_kinematicBody && dt > 0.0f) {
                if (moved || record.moving) {
                    // Velocity-based move so it carries and pushes what it touches. One
                    // that has stopped is moved to where it is, or it would coast on.
                    b2Body_SetTargetTransform(record.id, {toB2(t.position), b2MakeRot(t.rotation)},
                                              dt, true);
                }
                record.moving = moved;
            } else if (moved) {
                b2Body_SetTransform(record.id, toB2(t.position), b2MakeRot(t.rotation));
                if (record.key.motion == b2_dynamicBody) {
                    b2Body_SetAwake(record.id, true);
                }
            }
            if (record.key.motion == b2_dynamicBody && rb != nullptr &&
                !(rb->velocity == record.velocity)) {
                b2Body_SetLinearVelocity(record.id, toB2(rb->velocity));
            }
            if (record.key.motion == b2_dynamicBody && rb != nullptr &&
                rb->angularVelocity != record.angularVelocity) {
                b2Body_SetAngularVelocity(record.id, rb->angularVelocity);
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

    /// The character's capsule, relative to its Transform2D position. Its
    /// bottom floats `stepHeight` above the feet; a ground probe holds it there,
    /// which is what lets it walk up steps and stick to slopes.
    static b2Capsule capsuleOf(const CharacterRecord& r) {
        const float half = r.height * 0.5f;
        const float low = -half + r.stepHeight + r.radius;
        const float high = std::max(half - r.radius, low + 0.01f);
        return {{0.0f, low}, {0.0f, high}, r.radius};
    }

    void createCharacter(Entity e, const CharacterController2D& cc, const Transform2D& t,
                         CharacterRecord& record) {
        record.entity = e;
        record.source[0] = cc.radius;
        record.source[1] = cc.height;
        record.source[2] = cc.stepHeight;
        record.radius = std::max(cc.radius, 0.01f);
        record.height = std::max(cc.height, 2.0f * record.radius + 0.02f);
        record.stepHeight = std::clamp(cc.stepHeight, 0.0f, record.height - 2.0f * record.radius);
        record.position = t.position;
        b2BodyDef def = b2DefaultBodyDef();
        def.type = b2_kinematicBody;
        def.position = toB2(t.position);
        def.userData = &record;
        def.enableSleep = false;
        record.id = b2CreateBody(handle, &def);
        // The full capsule (feet included) so triggers and ray casts see the
        // whole character; it collides with nothing.
        b2ShapeDef shape = b2DefaultShapeDef();
        shape.filter.categoryBits = kCharacterBits;
        shape.filter.maskBits = kTriggerBits | kQueryBits;
        shape.enableSensorEvents = true;
        const float half = record.height * 0.5f - record.radius;
        const b2Capsule body{{0.0f, -half}, {0.0f, half}, record.radius};
        b2CreateCapsuleShape(record.id, &shape, &body);
    }

    struct MoverPlanes {
        static constexpr int kCapacity = 8;
        b2CollisionPlane planes[kCapacity];
        b2Vec2 points[kCapacity];
        b2ShapeId shapes[kCapacity];
        int count = 0;
    };

    static bool collectPlane(b2ShapeId shape, const b2PlaneResult* result, void* context) {
        auto& out = *static_cast<MoverPlanes*>(context);
        if (out.count < MoverPlanes::kCapacity) {
            out.planes[out.count] = {result->plane, FLT_MAX, 0.0f, true};
            out.points[out.count] = result->point;
            out.shapes[out.count] = shape;
            ++out.count;
        }
        return true;
    }

    struct GroundProbe {
        bool hit = false;
        b2ShapeId shape = b2_nullShapeId;
        b2Vec2 point{};
        b2Vec2 normal{};
        float fraction = 1.0f;
    };

    static float probeCallback(b2ShapeId shape, b2Pos point, b2Vec2 normal, float fraction,
                               void* context) {
        auto& probe = *static_cast<GroundProbe*>(context);
        probe = {true, shape, {point.x, point.y}, normal, fraction};
        return fraction;
    }

    /// Shoves dynamic bodies the character walked into, as a contact would if
    /// the character had infinite mass (scaled by pushStrength).
    static void pushBodies(const MoverPlanes& planes, b2Vec2 origin, b2Vec2 velocity,
                           float strength) {
        if (strength <= 0.0f) {
            return;
        }
        for (int i = 0; i < planes.count; ++i) {
            const b2BodyId body = b2Shape_GetBody(planes.shapes[i]);
            if (b2Body_GetType(body) != b2_dynamicBody) {
                continue;
            }
            const b2Vec2 point = b2Add(origin, planes.points[i]);
            const b2Vec2 normal = b2Neg(planes.planes[i].plane.normal); // planes face the mover
            const float mass = b2Body_GetMass(body);
            const float inertia = b2Body_GetRotationalInertia(body);
            const float invMass = mass > 0.0f ? 1.0f / mass : 0.0f;
            const float invInertia = inertia > 0.0f ? 1.0f / inertia : 0.0f;
            const b2Vec2 r = b2Sub(point, b2Body_GetWorldCenter(body));
            const float rn = b2Cross(r, normal);
            const float k = invMass + invInertia * rn * rn;
            if (k <= 0.0f) {
                continue;
            }
            const b2Vec2 vb = b2Add(b2Body_GetLinearVelocity(body),
                                    b2CrossSV(b2Body_GetAngularVelocity(body), r));
            const float vn = b2Dot(b2Sub(vb, velocity), normal);
            const float impulse = std::max(-vn / k, 0.0f) * std::min(strength, 1.0f);
            if (impulse > 0.0f) {
                b2Body_ApplyLinearImpulse(body, b2MulSV(impulse, normal), point, true);
            }
        }
    }

    void stepCharacters(World& world, float dt) {
        for (auto& [bits, record] : characters) {
            record.seen = false;
        }
        const b2Vec2 gravity = b2World_GetGravity(handle);
        world.each<CharacterController2D, Transform2D>([&](Entity e, CharacterController2D& cc,
                                                           Transform2D& t) {
            auto found = characters.find(e.toBits());
            if (found != characters.end() &&
                (found->second.source[0] != cc.radius || found->second.source[1] != cc.height ||
                 found->second.source[2] != cc.stepHeight)) {
                b2DestroyBody(found->second.id);
                characters.erase(found);
                found = characters.end();
            }
            if (found == characters.end()) {
                found = characters.try_emplace(e.toBits()).first;
                createCharacter(e, cc, t, found->second);
            }
            CharacterRecord& record = found->second;
            record.seen = true;
            b2Vec2 position = toB2(t.position);
            const b2Capsule capsule = capsuleOf(record);

            // Ground probe: from the capsule's lower center down past the feet.
            const float reach = capsule.radius + record.stepHeight;
            const float probeLength = reach + (cc.onGround ? record.stepHeight : 0.0f);
            // Three probes (center and near both sides) so a character can stand
            // on a ledge's edge, like a box would; the highest walkable hit wins.
            const float minGroundNormalY = std::cos(cc.maxSlope);
            GroundProbe probe;
            for (const float side : {0.0f, -0.9f, 0.9f}) {
                GroundProbe p;
                const b2Vec2 from =
                    b2Add(position, b2Add(capsule.center1, {side * capsule.radius, 0.0f}));
                b2World_CastRay(handle, from, {0.0f, -probeLength}, moverQuery(), probeCallback,
                                &p);
                if (p.hit && p.normal.y >= minGroundNormalY &&
                    (!probe.hit || p.fraction < probe.fraction)) {
                    probe = p;
                }
            }
            const bool haveGround = probe.hit;
            b2Vec2 velocity = toB2(cc.velocity);
            cc.onGround = haveGround && (cc.onGround || velocity.y <= 0.01f);

            b2Vec2 groundVelocity{0.0f, 0.0f};
            float snap = 0.0f;
            if (cc.onGround) {
                if (cc.jump) {
                    velocity.y = cc.jumpSpeed;
                    cc.onGround = false;
                } else if (velocity.y > 0.01f) {
                    cc.onGround = false; // launched by game code (e.g. a kit's own jump)
                } else {
                    velocity.y = 0.0f;
                    // Hold the feet on the ground (this climbs steps and follows slopes).
                    snap = reach - probe.fraction * probeLength;
                    groundVelocity =
                        b2Body_GetWorldPointVelocity(b2Shape_GetBody(probe.shape), probe.point);
                }
            }
            cc.jump = false;
            if (!cc.onGround) {
                velocity = b2MulAdd(velocity, dt * cc.gravityScale, gravity);
            }

            const b2Vec2 target =
                b2Add(position, b2Add(b2MulSV(dt, b2Add(velocity, groundVelocity)), {0.0f, snap}));
            MoverPlanes planes;
            for (int iteration = 0; iteration < 5; ++iteration) {
                planes.count = 0;
                b2World_CollideMover(handle, position, &capsule, moverQuery(), collectPlane,
                                     &planes);
                if (cc.onGround) {
                    // Walking into a slope too steep to stand on: treat it as a wall,
                    // so pushing against it cannot slide the character up it.
                    for (int i = 0; i < planes.count; ++i) {
                        b2Vec2& n = planes.planes[i].plane.normal;
                        if (n.y > 0.0f && n.y < minGroundNormalY && n.x != 0.0f) {
                            n = {n.x > 0.0f ? 1.0f : -1.0f, 0.0f};
                        }
                    }
                }
                const b2PlaneSolverResult solved =
                    b2SolvePlanes(b2Sub(target, position), planes.planes, planes.count);
                const float fraction =
                    b2World_CastMover(handle, position, &capsule, solved.delta, moverQuery());
                const b2Vec2 delta = b2MulSV(fraction, solved.delta);
                position = b2Add(position, delta);
                if (b2LengthSquared(delta) < 1e-4f) {
                    break;
                }
            }
            pushBodies(planes, position, velocity, cc.pushStrength);
            velocity = b2ClipVector(velocity, planes.planes, planes.count);

            t.position = fromB2(position);
            cc.velocity = fromB2(velocity);
            record.position = t.position;
            record.velocity = cc.velocity;
            b2Body_SetTransform(record.id, position, b2Rot_identity);
        });
        for (auto it = characters.begin(); it != characters.end();) {
            if (!it->second.seen) {
                b2DestroyBody(it->second.id);
                it = characters.erase(it);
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
            rb.angularVelocity = b2Body_GetAngularVelocity(record.id);
            record.position = t.position;
            record.rotation = t.rotation;
            record.velocity = rb.velocity;
            record.angularVelocity = rb.angularVelocity;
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

    Box2DFluidSolids::Hooks fluidHooks() {
        return {handle,
                {kQueryBits, kSolidBits | kCharacterBits},
                entityOf,
                [this](Entity e) -> std::optional<Vec2> {
                    const auto it = characters.find(e.toBits());
                    return it == characters.end() ? std::nullopt
                                                  : std::optional(it->second.velocity);
                },
                onSurface};
    }

    b2WorldId handle{};
    std::unordered_map<std::uint64_t, BodyRecord> bodies;
    std::unordered_map<std::uint64_t, CharacterRecord> characters;
    std::vector<ContactEvent> contacts;
    std::unique_ptr<Box2DFluidSolids> fluidSolids;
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
    m_impl->stepCharacters(world, dt);
    b2World_Step(m_impl->handle, dt, kSubSteps);
    m_impl->writeBack(world);
    m_impl->collectContacts(world);
}

void PhysicsWorld2D::sync(World& world) {
    m_impl->syncBodies(world, 0.0f);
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
    if (auto ch = m_impl->characters.find(ignore.toBits());
        ignore != kNullEntity && ch != m_impl->characters.end()) {
        query.ignore = ch->second.id;
    }
    b2World_CastRay(m_impl->handle, toB2(origin), toB2(dir * maxDistance), userQuery(), rayCallback,
                    &query);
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
    b2World_OverlapShape(m_impl->handle, b2Vec2_zero, &proxy, userQuery(), overlapCallback, &found);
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

FluidSolids& PhysicsWorld2D::fluidSolids() {
    return *m_impl->fluidSolids;
}

std::size_t PhysicsWorld2D::bodyCount() const {
    return m_impl->bodies.size() + m_impl->characters.size();
}

} // namespace splitter
