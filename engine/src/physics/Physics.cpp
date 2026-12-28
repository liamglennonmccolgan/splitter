#include "splitter/physics/Physics.hpp"

#include "splitter/core/Log.hpp"
#include "splitter/core/Profiler.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/render/SplineMesh.hpp"
#include "splitter/terrain/Terrain.hpp"
#include "terrain/TerrainDetail.hpp"

// Jolt.h must come first.
#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/EmptyShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/TriangleShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include "physics/JoltFluidSolids.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>

namespace splitter {

void registerPhysicsComponents(ComponentRegistry& registry) {
    registry.add<Collider>("Collider")
        .field("shape", &Collider::shape)
        .field("size", &Collider::size)
        .field("radius", &Collider::radius)
        .field("height", &Collider::height)
        .field("mesh", &Collider::mesh)
        .field("offset", &Collider::offset)
        .field("friction", &Collider::friction)
        .field("restitution", &Collider::restitution)
        .field("trigger", &Collider::trigger);
    registry.add<RigidBody>("RigidBody")
        .field("motion", &RigidBody::motion)
        .field("mass", &RigidBody::mass)
        .field("velocity", &RigidBody::velocity)
        .field("angularVelocity", &RigidBody::angularVelocity)
        .field("linearDamping", &RigidBody::linearDamping)
        .field("angularDamping", &RigidBody::angularDamping)
        .field("gravityScale", &RigidBody::gravityScale)
        .field("lockRotation", &RigidBody::lockRotation);
    registry.add<CharacterController>("CharacterController")
        .field("radius", &CharacterController::radius)
        .field("height", &CharacterController::height)
        .angle("maxSlope", &CharacterController::maxSlope)
        .field("stepHeight", &CharacterController::stepHeight)
        .field("jumpSpeed", &CharacterController::jumpSpeed)
        .field("gravityScale", &CharacterController::gravityScale)
        .field("move", &CharacterController::move)
        .field("jump", &CharacterController::jump)
        .field("velocity", &CharacterController::velocity)
        .field("onGround", &CharacterController::onGround);
}

namespace {

// ---------------------------------------------------------------------------
// Process-wide Jolt setup (allocator, type registry), shared by all worlds.

void joltTrace(const char* format, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    log::info("jolt: {}", buffer);
}

#ifdef JPH_ENABLE_ASSERTS
bool joltAssert(const char* expression, const char* message, const char* file, JPH::uint line) {
    log::error("jolt assert {}:{}: {} {}", file, line, expression,
               message != nullptr ? message : "");
    return false; // Do not break into the debugger.
}
#endif

std::mutex g_joltMutex;
int g_joltUsers = 0;

void acquireJolt() {
    const std::scoped_lock lock(g_joltMutex);
    if (g_joltUsers++ == 0) {
        JPH::RegisterDefaultAllocator();
        JPH::Trace = joltTrace;
#ifdef JPH_ENABLE_ASSERTS
        JPH::AssertFailed = joltAssert;
#endif
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
    }
}

void releaseJolt() {
    const std::scoped_lock lock(g_joltMutex);
    if (--g_joltUsers == 0) {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Layers: static scenery never tests against other static scenery.

namespace layers {
constexpr JPH::ObjectLayer kStatic = 0;
constexpr JPH::ObjectLayer kMoving = 1;
constexpr JPH::uint kCount = 2;
} // namespace layers

class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface {
public:
    [[nodiscard]] JPH::uint GetNumBroadPhaseLayers() const override { return layers::kCount; }
    [[nodiscard]] JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return JPH::BroadPhaseLayer(static_cast<JPH::BroadPhaseLayer::Type>(layer));
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    [[nodiscard]] const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
        return layer.GetValue() == 0 ? "static" : "moving";
    }
#endif
};

class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer layer,
                                     JPH::BroadPhaseLayer broad) const override {
        return layer == layers::kMoving || broad.GetValue() == layers::kMoving;
    }
};

class ObjectPairs final : public JPH::ObjectLayerPairFilter {
public:
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        return a == layers::kMoving || b == layers::kMoving;
    }
};

/// Skips sensors (triggers) and, optionally, one body.
class SolidBodyFilter final : public JPH::BodyFilter {
public:
    explicit SolidBodyFilter(JPH::BodyID ignore = {}) : m_ignore(ignore) {}
    [[nodiscard]] bool ShouldCollide(const JPH::BodyID& id) const override {
        return id != m_ignore;
    }
    [[nodiscard]] bool ShouldCollideLocked(const JPH::Body& body) const override {
        return !body.IsSensor();
    }

private:
    JPH::BodyID m_ignore;
};

/// Collects contact starts from Jolt's worker threads.
class ContactCollector final : public JPH::ContactListener {
public:
    void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold&,
                        JPH::ContactSettings&) override {
        const std::scoped_lock lock(mutex);
        started.emplace_back(a.GetUserData(), b.GetUserData());
    }

    std::mutex mutex;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> started;
};

JPH::Vec3 toJolt(Vec3 v) {
    return {v.x, v.y, v.z};
}
JPH::Quat toJolt(Quat q) {
    return JPH::Quat(q.x, q.y, q.z, q.w).Normalized();
}
Vec3 fromJolt(JPH::Vec3Arg v) {
    return {v.GetX(), v.GetY(), v.GetZ()};
}
Quat fromJolt(JPH::QuatArg q) {
    return {q.GetX(), q.GetY(), q.GetZ(), q.GetW()};
}

float maxAbs(float a, float b) {
    return std::max(std::abs(a), std::abs(b));
}

/// Hands on results of a test that was made with the two bodies swapped.
class SwappedCollector final : public JPH::CollideShapeCollector {
public:
    explicit SwappedCollector(JPH::CollideShapeCollector& next)
        : JPH::CollideShapeCollector(next), m_next(next) {}

    void AddHit(const JPH::CollideShapeResult& result) override {
        m_next.AddHit(result.Reversed());
        UpdateEarlyOutFraction(m_next.GetEarlyOutFraction());
    }

private:
    JPH::CollideShapeCollector& m_next;
};

/// Tests two bodies against each other. Jolt ignores the seams (internal edges)
/// of the second body only, and puts the body that moves more freely, or was
/// made earlier, first. So a body made of pieces goes second here, or things
/// would catch on its seams when it is dynamic but not when it is static.
void collideBodies(const JPH::Body& body1, const JPH::Body& body2, JPH::Mat44Arg transform1,
                   JPH::Mat44Arg transform2, JPH::CollideShapeSettings& settings,
                   JPH::CollideShapeCollector& collector, const JPH::ShapeFilter& filter) {
    if (body1.GetEnhancedInternalEdgeRemoval() && !body2.GetEnhancedInternalEdgeRemoval()) {
        SwappedCollector swapped(collector);
        JPH::PhysicsSystem::sDefaultSimCollideBodyVsBody(body2, body1, transform2, transform1,
                                                         settings, swapped, filter);
        return;
    }
    JPH::PhysicsSystem::sDefaultSimCollideBodyVsBody(body1, body2, transform1, transform2, settings,
                                                     collector, filter);
}

/// What a body was built from. When any of it changes, the body is rebuilt.
struct BodyKey {
    Collider collider;
    Vec3 scale;
    JPH::EMotionType motion = JPH::EMotionType::Static;
    float mass = 0.0f;
    float gravityScale = 1.0f;
    float linearDamping = 0.0f;
    float angularDamping = 0.0f;
    bool lockRotation = false;
    /// For colliders shaped by a SplineMesh: changes with its geometry.
    std::uint64_t spline = 0;
    /// For terrain and solid foliage: changes with the ground.
    std::uint64_t ground = 0;

    [[nodiscard]] bool sameAs(const BodyKey& o) const {
        return sameButGround(o) && ground == o.ground;
    }
    /// Same but for the ground, whose shape can change under a body.
    [[nodiscard]] bool sameButGround(const BodyKey& o) const {
        const Collider& a = collider;
        const Collider& b = o.collider;
        return a.shape == b.shape && a.size == b.size && a.radius == b.radius &&
               a.height == b.height && a.mesh == b.mesh && a.offset == b.offset &&
               a.friction == b.friction && a.restitution == b.restitution &&
               a.trigger == b.trigger && scale == o.scale && motion == o.motion && mass == o.mass &&
               gravityScale == o.gravityScale && linearDamping == o.linearDamping &&
               angularDamping == o.angularDamping && lockRotation == o.lockRotation &&
               spline == o.spline && (ground == 0) == (o.ground == 0);
    }
};

/// The shape of one terrain tile, or of the plants on it, kept until it changes.
struct TileShape {
    std::uint64_t id = 0;
    JPH::ShapeRefC shape; ///< null if there is nothing solid
    Aabb bounds;          ///< in the terrain's own space
};

struct BodyRecord {
    JPH::BodyID id;
    BodyKey key;
    /// The transform and velocity as last written by physics, to tell when
    /// game code moved the entity itself.
    Vec3 position;
    Quat rotation;
    Vec3 velocity;
    Vec3 angularVelocity;
    std::vector<TileShape> tiles;
    /// The ground a terrain's tiles were made from (sharing its samples), and its hole mask.
    std::optional<TerrainData> ground;
    int holes = -1;
    /// A kinematic body that moves, and so has a velocity to take away when it stops.
    bool moving = false;
    bool seen = false;
};

struct CharacterRecord {
    std::unique_ptr<JPH::CharacterVirtual> character;
    float radius = 0.0f;
    float height = 0.0f;
    Vec3 position;
    bool seen = false;
};

JPH::EMotionType motionOf(const RigidBody* body) {
    if (body == nullptr || body->motion == "static") {
        return JPH::EMotionType::Static;
    }
    if (body->motion == "kinematic") {
        return JPH::EMotionType::Kinematic;
    }
    if (body->motion != "dynamic") {
        log::warn("RigidBody motion '{}' is not dynamic, kinematic, or static; using dynamic",
                  body->motion);
    }
    return JPH::EMotionType::Dynamic;
}

} // namespace

// ---------------------------------------------------------------------------

struct PhysicsWorld::Impl {
    Impl() {
        acquireJolt();
        temp = std::make_unique<JPH::TempAllocatorImpl>(16 * 1024 * 1024);
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
        // Web builds have no threads unless built with -pthread.
        const unsigned cores = 1;
#else
        const unsigned cores = std::thread::hardware_concurrency();
#endif
        if (cores > 1) {
            const int threads = static_cast<int>(std::min(cores - 1, 4u));
            jobs = std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs,
                                                              JPH::cMaxPhysicsBarriers, threads);
        } else {
            jobs = std::make_unique<JPH::JobSystemSingleThreaded>(JPH::cMaxPhysicsJobs);
        }
        system.Init(65536, 0, 65536, 16384, broadPhaseLayers, objectVsBroadPhase, objectPairs);
        system.SetContactListener(&contactCollector);
        system.SetSimCollideBodyVsBody(collideBodies);
        system.SetGravity(JPH::Vec3(0.0f, -9.81f, 0.0f));
    }

    ~Impl() {
        clear();
        jobs.reset();
        temp.reset();
        releaseJolt();
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    void clear() {
        characters.clear();
        JPH::BodyInterface& bi = system.GetBodyInterface();
        for (auto& [entity, record] : bodies) {
            bi.RemoveBody(record.id);
            bi.DestroyBody(record.id);
        }
        bodies.clear();
        terrains.clear();
        contacts.clear();
    }

    void removeBody(BodyRecord& record) {
        JPH::BodyInterface& bi = system.GetBodyInterface();
        bi.RemoveBody(record.id);
        bi.DestroyBody(record.id);
    }

    /// Whether a collider takes its shape from the entity's SplineMesh.
    static bool usesSplineMesh(World& world, Entity entity, const Collider& c) {
        return c.mesh.empty() && (c.shape == "mesh" || c.shape == "convex") &&
               world.has<SplineMesh>(entity);
    }

    static std::vector<MeshData> loadMeshParts(World& world, Entity entity, const Collider& c,
                                               const MeshSource& meshSource) {
        std::string name = c.mesh;
        if (name.empty()) {
            if (const auto* renderer = world.get<MeshRenderer>(entity)) {
                name = renderer->mesh;
            }
        }
        std::vector<MeshData> parts;
        if (meshSource) {
            parts = meshSource(name);
        }
        if (parts.empty()) {
            if (auto primitive = primitives::byName(name)) {
                parts.push_back(std::move(*primitive));
            }
        }
        std::erase_if(parts, [](const MeshData& m) { return m.triangleCount() == 0; });
        if (parts.empty()) {
            log::warn("Collider mesh '{}' on '{}' could not be loaded", name, world.nameOf(entity));
        }
        return parts;
    }

    static JPH::ShapeSettings::ShapeResult triangleMesh(const std::vector<MeshData>& parts,
                                                        Vec3 scale) {
        JPH::VertexList vertices;
        JPH::IndexedTriangleList triangles;
        for (const MeshData& mesh : parts) {
            const auto base = static_cast<JPH::uint32>(vertices.size());
            for (const Vertex3D& v : mesh.vertices) {
                vertices.push_back(JPH::Float3(v.position.x * scale.x, v.position.y * scale.y,
                                               v.position.z * scale.z));
            }
            for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
                triangles.push_back(JPH::IndexedTriangle(base + mesh.indices[i],
                                                         base + mesh.indices[i + 1],
                                                         base + mesh.indices[i + 2]));
            }
        }
        return JPH::MeshShapeSettings(std::move(vertices), std::move(triangles)).Create();
    }

    static JPH::ShapeSettings::ShapeResult convexHull(const MeshData& mesh, Vec3 scale) {
        JPH::Array<JPH::Vec3> points;
        points.reserve(mesh.vertices.size());
        for (const Vertex3D& v : mesh.vertices) {
            points.push_back(toJolt(mul(v.position, scale)));
        }
        return JPH::ConvexHullShapeSettings(points).Create();
    }

    /// One solid hull per piece.
    static JPH::ShapeSettings::ShapeResult hulls(const std::vector<MeshData>& parts, Vec3 scale,
                                                 std::string_view name) {
        if (parts.size() == 1) {
            return convexHull(parts.front(), scale);
        }
        JPH::StaticCompoundShapeSettings compound;
        for (const MeshData& part : parts) {
            auto hull = convexHull(part, scale);
            if (hull.HasError()) {
                log::warn("Collider mesh part on '{}' skipped: {}", name, hull.GetError().c_str());
                continue;
            }
            compound.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), hull.Get());
        }
        return compound.Create();
    }

    /// Exact triangles, one shape each. Unlike a MeshShape these touch other
    /// triangle meshes, so a simulated body can be made of them too.
    static JPH::ShapeSettings::ShapeResult triangleShapes(const std::vector<MeshData>& parts,
                                                          Vec3 scale) {
        JPH::StaticCompoundShapeSettings compound;
        const bool mirrored = scale.x * scale.y * scale.z < 0.0f;
        for (const MeshData& mesh : parts) {
            const auto corner = [&](std::size_t i) {
                return toJolt(mul(mesh.vertices[mesh.indices[i]].position, scale));
            };
            for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
                const JPH::Vec3 a = corner(i);
                const JPH::Vec3 b = corner(mirrored ? i + 2 : i + 1);
                const JPH::Vec3 d = corner(mirrored ? i + 1 : i + 2);
                if ((b - a).Cross(d - a).LengthSq() > 1e-12f) {
                    compound.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(),
                                      new JPH::TriangleShape(a, b, d));
                }
            }
        }
        return compound.Create();
    }

    /// A shape for a SplineMesh. It never depends on how the body moves.
    static JPH::ShapeSettings::ShapeResult splineShape(const SplineSolid& solid, const Collider& c,
                                                       Vec3 scale, std::string_view name) {
        if (c.shape == "convex") {
            MeshData merged; // one hull around everything
            for (const MeshData& piece : solid.pieces) {
                merged.append(piece);
            }
            return convexHull(merged, scale);
        }
        return solid.convex ? hulls(solid.pieces, scale, name)
                            : triangleShapes(solid.pieces, scale);
    }

    // --- Terrain ---

    /// Whether a collider takes its shape from the entity's Terrain.
    static bool usesTerrain(World& world, Entity entity, const Collider& c) {
        return c.mesh.empty() && c.shape == "mesh" && world.has<Terrain>(entity);
    }

    /// The terrain a collider's shape comes from: its own, or the one its
    /// Foliage grows on. kNullEntity for other colliders.
    static Entity groundOf(World& world, Entity entity, const Collider& c) {
        if (world.has<Foliage>(entity)) {
            const Entity terrain = terrainOf(world, entity);
            return world.has<TerrainGround>(terrain) ? terrain : kNullEntity;
        }
        return usesTerrain(world, entity, c) && world.has<TerrainGround>(entity) ? entity
                                                                                 : kNullEntity;
    }

    /// A tile's surface: exactly the triangles that are drawn up close.
    static JPH::ShapeRefC tileSurface(const TerrainData& data, int holes, int tileX, int tileZ,
                                      Vec3 scale) {
        const TerrainData::Cells cells = data.tileCells(tileX, tileZ);
        // Jolt wants a square, in whole blocks of 2: pad with "nothing here".
        const int side = std::max(cells.x1 - cells.x0, cells.z1 - cells.z0) + 1;
        const int count = std::max(side + side % 2, 4);
        JPH::HeightFieldShapeSettings field;
        field.mSampleCount = static_cast<JPH::uint32>(count);
        const auto total = static_cast<std::size_t>(count) * static_cast<std::size_t>(count);
        field.mHeightSamples.resize(total, JPH::HeightFieldShapeConstants::cNoCollisionValue);
        for (int z = cells.z0; z <= cells.z1; ++z) {
            for (int x = cells.x0; x <= cells.x1; ++x) {
                if (data.mask(holes, x, z) <= 0.5f) {
                    field.mHeightSamples[static_cast<std::size_t>(
                        (z - cells.z0) * count + (x - cells.x0))] = data.height(x, z);
                }
            }
        }
        const Vec3 corner = data.position(cells.x0, cells.z0);
        field.mOffset = JPH::Vec3(corner.x * scale.x, 0.0f, corner.z * scale.z);
        field.mScale = JPH::Vec3(data.cellSize() * scale.x, scale.y, data.cellSize() * scale.z);
        field.mBitsPerSample = std::max(field.CalculateBitsPerSampleForError(0.002f), 4u);
        const auto result = field.Create();
        return result.HasError() ? nullptr : JPH::ShapeRefC(result.Get());
    }

    /// `plant` once for every copy on a tile.
    static JPH::ShapeRefC tilePlants(const TerrainData& data, const Foliage& foliage, int holes,
                                     int tileX, int tileZ, Vec3 scale,
                                     const JPH::ShapeRefC& plant) {
        JPH::StaticCompoundShapeSettings compound;
        for (const FoliageCopy& copy : foliageOn(data, foliage, holes, tileX, tileZ)) {
            if (copy.scale > 0.01f) {
                compound.AddShape(toJolt(mul(copy.position, scale)), toJolt(copy.rotation),
                                  new JPH::ScaledShape(plant, JPH::Vec3::sReplicate(copy.scale)));
            }
        }
        if (compound.mSubShapes.empty()) {
            return nullptr;
        }
        const auto result = compound.Create();
        return result.HasError() ? nullptr : JPH::ShapeRefC(result.Get());
    }

    /// The shape of a terrain or of its solid foliage. Only tiles that changed
    /// are made again; `changed` receives their bounds.
    JPH::ShapeRefC groundShape(World& world, Entity entity, Entity terrain, BodyRecord& record,
                               const MeshSource& meshSource, std::vector<Aabb>& changed) {
        const TerrainData& data = world.get<TerrainGround>(terrain)->data;
        const Vec3 scale = record.key.scale;
        const Foliage* foliage = world.get<Foliage>(entity);
        const int holes = data.maskIndex(world.get<Terrain>(terrain)->holes);
        JPH::ShapeRefC plant;
        if (foliage != nullptr) {
            plant = buildShape(world, entity, record.key.collider, {1.0f, 1.0f, 1.0f},
                               JPH::EMotionType::Static, meshSource);
            if (plant == nullptr) {
                return nullptr;
            }
        }
        if (foliage == nullptr) {
            record.ground = data;
            record.holes = holes;
        }
        const auto count =
            static_cast<std::size_t>(data.tilesX()) * static_cast<std::size_t>(data.tilesZ());
        record.tiles.resize(count);
        JPH::StaticCompoundShapeSettings compound;
        for (int z = 0; z < data.tilesZ(); ++z) {
            for (int x = 0; x < data.tilesX(); ++x) {
                TileShape& tile = record.tiles[static_cast<std::size_t>(z * data.tilesX() + x)];
                const std::uint64_t id = foliage != nullptr ? foliageId(data, *foliage, holes, x, z)
                                                            : detail::IdHash()
                                                                  .add(data.surfaceId(x, z))
                                                                  .add(data.maskId(holes, x, z))
                                                                  .value();
                if (tile.id != id) {
                    if (tile.id != 0) {
                        changed.push_back(tile.bounds);
                    }
                    tile.id = id;
                    tile.shape = foliage != nullptr
                                     ? tilePlants(data, *foliage, holes, x, z, scale, plant)
                                     : tileSurface(data, holes, x, z, scale);
                    tile.bounds = data.tileBounds(x, z);
                    changed.push_back(tile.bounds);
                }
                if (tile.shape != nullptr) {
                    compound.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), tile.shape);
                }
            }
        }
        if (compound.mSubShapes.empty()) {
            return new JPH::EmptyShape(); // all of it cut away, or nothing grows (yet)
        }
        return finishShape(world, entity, foliage != nullptr ? Collider{} : record.key.collider,
                           scale, compound.Create());
    }

    /// Gives a body the ground's new shape in place, and wakes what lies on the
    /// parts that changed.
    void reshapeGround(BodyRecord& record, const JPH::ShapeRefC& shape, const Transform3D& t,
                       const std::vector<Aabb>& changed) {
        JPH::BodyInterface& bi = system.GetBodyInterface();
        bi.SetShape(record.id, shape, false, JPH::EActivation::DontActivate);
        for (Aabb box : changed) {
            box = transformAabb(t.matrix(), box);
            // Reaches up, for things resting on ground that was much higher.
            const JPH::AABox area(toJolt(box.min - Vec3{0.5f, 1.0f, 0.5f}),
                                  toJolt(box.max + Vec3{0.5f, 3.0f, 0.5f}));
            bi.ActivateBodiesInAABox(area, {}, {});
        }
    }

    JPH::ShapeRefC buildShape(World& world, Entity entity, const Collider& c, Vec3 scale,
                              JPH::EMotionType motion, const MeshSource& meshSource) {
        JPH::ShapeSettings::ShapeResult result;
        const float radialScale = maxAbs(scale.x, scale.z);
        if (c.shape == "box") {
            const Vec3 half{std::abs(c.size.x * scale.x) * 0.5f,
                            std::abs(c.size.y * scale.y) * 0.5f,
                            std::abs(c.size.z * scale.z) * 0.5f};
            const float convex = std::min({JPH::cDefaultConvexRadius, half.x, half.y, half.z});
            result = JPH::BoxShapeSettings(toJolt(half), convex).Create();
        } else if (c.shape == "sphere") {
            const float s = std::max({std::abs(scale.x), std::abs(scale.y), std::abs(scale.z)});
            result = JPH::SphereShapeSettings(c.radius * s).Create();
        } else if (c.shape == "capsule") {
            const float r = c.radius * radialScale;
            const float halfCylinder = std::max(c.height * std::abs(scale.y) * 0.5f - r, 0.01f);
            result = JPH::CapsuleShapeSettings(halfCylinder, r).Create();
        } else if (c.shape == "cylinder") {
            const float r = c.radius * radialScale;
            const float half = c.height * std::abs(scale.y) * 0.5f;
            result = JPH::CylinderShapeSettings(half, r, std::min({0.05f, r, half})).Create();
        } else if (usesSplineMesh(world, entity, c)) {
            SplineSolid solid = entitySplineSolid(world, entity, meshSource);
            std::erase_if(solid.pieces, [](const MeshData& m) { return m.triangleCount() == 0; });
            if (solid.pieces.empty()) {
                log::warn("Collider on '{}': its SplineMesh has no spline to follow",
                          world.nameOf(entity));
                return nullptr;
            }
            result = splineShape(solid, c, scale, world.nameOf(entity));
        } else if (c.shape == "mesh" || c.shape == "convex") {
            std::vector<MeshData> parts = loadMeshParts(world, entity, c, meshSource);
            if (parts.empty()) {
                return nullptr;
            }
            if (c.shape == "convex") {
                // One hull around the whole model.
                MeshData merged;
                for (const MeshData& part : parts) {
                    merged.append(part);
                }
                return finishShape(world, entity, c, scale, convexHull(merged, scale));
            }
            if (motion != JPH::EMotionType::Dynamic) {
                // Exact triangles. Static or moved by code (kinematic).
                return finishShape(world, entity, c, scale, triangleMesh(parts, scale));
            }
            // Simulated bodies need convex pieces: one hull per model part.
            result = hulls(parts, scale, world.nameOf(entity));
        } else {
            log::warn("Collider shape '{}' on '{}' is not box, sphere, capsule, cylinder, mesh, "
                      "or convex",
                      c.shape, world.nameOf(entity));
            return nullptr;
        }
        return finishShape(world, entity, c, scale, result);
    }

    static JPH::ShapeRefC finishShape(World& world, Entity entity, const Collider& c, Vec3 scale,
                                      const JPH::ShapeSettings::ShapeResult& result) {
        if (result.HasError()) {
            log::warn("Collider on '{}': {}", world.nameOf(entity), result.GetError().c_str());
            return nullptr;
        }
        JPH::ShapeRefC shape = result.Get();
        if (lengthSquared(c.offset) > 0.0f) {
            const Vec3 offset = mul(c.offset, scale);
            shape =
                JPH::RotatedTranslatedShapeSettings(toJolt(offset), JPH::Quat::sIdentity(), shape)
                    .Create()
                    .Get();
        }
        return shape;
    }

    bool createBody(World& world, Entity entity, const Transform3D& t, BodyRecord& record,
                    const MeshSource& meshSource, const RigidBody* rb) {
        const BodyKey& key = record.key;
        std::vector<Aabb> changed;
        const Entity ground = groundOf(world, entity, key.collider);
        JPH::ShapeRefC shape =
            ground.valid()
                ? groundShape(world, entity, ground, record, meshSource, changed)
                : buildShape(world, entity, key.collider, t.scale, key.motion, meshSource);
        if (shape == nullptr) {
            return false;
        }
        // Triggers that never move are kinematic so they still notice characters,
        // which are kinematic bodies too.
        JPH::EMotionType motion = key.motion;
        if (key.collider.trigger && motion == JPH::EMotionType::Static) {
            motion = JPH::EMotionType::Kinematic;
        }
        const JPH::ObjectLayer layer =
            motion == JPH::EMotionType::Static ? layers::kStatic : layers::kMoving;
        JPH::BodyCreationSettings settings(shape, toJolt(t.position), toJolt(t.rotation), motion,
                                           layer);
        settings.mUserData = entity.toBits();
        settings.mFriction = key.collider.friction;
        settings.mRestitution = key.collider.restitution;
        settings.mIsSensor = key.collider.trigger;
        settings.mCollideKinematicVsNonDynamic = key.collider.trigger;
        settings.mGravityFactor = key.gravityScale;
        settings.mLinearDamping = key.linearDamping;
        settings.mAngularDamping = key.angularDamping;
        if (key.lockRotation) {
            settings.mAllowedDOFs = JPH::EAllowedDOFs::TranslationX |
                                    JPH::EAllowedDOFs::TranslationY |
                                    JPH::EAllowedDOFs::TranslationZ;
        }
        // Pieces meet at seams, which nothing should catch on.
        settings.mEnhancedInternalEdgeRemoval = key.spline != 0 || key.ground != 0;
        const bool noVolume = shape->MustBeStatic() || shape->GetMassProperties().mMass <= 0.0f;
        if (motion != JPH::EMotionType::Static && noVolume) {
            // Triangles have no volume to compute mass from; use their bounds.
            const JPH::AABox bounds = shape->GetLocalBounds();
            JPH::MassProperties mass;
            const JPH::Vec3 size = JPH::Vec3::sMax(bounds.GetSize(), JPH::Vec3::sReplicate(0.1f));
            mass.SetMassAndInertiaOfSolidBox(size, 1000.0f); // density of water
            if (key.mass > 0.0f) {
                mass.ScaleToMass(key.mass);
            }
            settings.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
            settings.mMassPropertiesOverride = mass;
        } else if (motion == JPH::EMotionType::Dynamic && key.mass > 0.0f) {
            settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            settings.mMassPropertiesOverride.mMass = key.mass;
        }
        if (motion != JPH::EMotionType::Static && rb != nullptr) {
            settings.mLinearVelocity = toJolt(rb->velocity);
            settings.mAngularVelocity = toJolt(rb->angularVelocity);
        }
        if (motion == JPH::EMotionType::Dynamic) {
            settings.mMotionQuality = JPH::EMotionQuality::LinearCast; // fast bullets, crates
        }
        if (key.collider.trigger) {
            settings.mAllowSleeping = false;
        }
        JPH::BodyInterface& bi = system.GetBodyInterface();
        record.id = bi.CreateAndAddBody(settings, motion == JPH::EMotionType::Static
                                                      ? JPH::EActivation::DontActivate
                                                      : JPH::EActivation::Activate);
        if (record.id.IsInvalid()) {
            log::warn("Out of physics bodies; '{}' is not solid", world.nameOf(entity));
            return false;
        }
        record.position = t.position;
        record.rotation = t.rotation;
        record.velocity = rb != nullptr ? rb->velocity : Vec3{};
        record.angularVelocity = rb != nullptr ? rb->angularVelocity : Vec3{};
        return true;
    }

    /// Changes with anything the shape of a terrain or its foliage is made from.
    static std::uint64_t groundVersion(World& world, Entity entity, Entity terrain) {
        const TerrainData& data = world.get<TerrainGround>(terrain)->data;
        const int holes = data.maskIndex(world.get<Terrain>(terrain)->holes);
        detail::IdHash id;
        id.add(data.version()).add(holes);
        if (const Foliage* foliage = world.get<Foliage>(entity)) {
            // One tile's id covers the settings; the version covers every tile's ground.
            id.add(foliageId(data, *foliage, holes, 0, 0));
        }
        return id.value();
    }

    void syncBodies(World& world, const MeshSource& meshSource) {
        for (auto& [bits, record] : bodies) {
            record.seen = false;
        }
        JPH::BodyInterface& bi = system.GetBodyInterface();
        // Foliage sits on its terrain, whether or not it has a transform of its own.
        std::vector<std::pair<Entity, Entity>> solids; // collider, and whose transform it has
        world.each<Collider>([&](Entity e, Collider& collider) {
            if (world.has<CharacterController>(e)) {
                return; // The character's own capsule stands in for it.
            }
            const bool onGround = world.has<Foliage>(e) || usesTerrain(world, e, collider);
            const Entity place = onGround ? groundOf(world, e, collider) : e;
            if (world.has<Transform3D>(place)) {
                solids.emplace_back(e, place);
            }
        });
        for (const auto& [e, place] : solids) {
            const Collider& collider = *world.get<Collider>(e);
            const Transform3D& t = *world.get<Transform3D>(place);
            const RigidBody* rb = world.get<RigidBody>(e);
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
            }
            if (usesSplineMesh(world, e, collider)) {
                key.spline = splineMeshVersion(world, e);
            }
            if (place != e || usesTerrain(world, e, collider)) {
                key.ground = groundVersion(world, e, place);
            }
            auto found = bodies.find(e.toBits());
            if (found != bodies.end() && !found->second.key.sameAs(key) && key.ground != 0 &&
                found->second.key.sameButGround(key)) {
                BodyRecord& record = found->second;
                record.key = key;
                std::vector<Aabb> changed;
                if (const auto shape = groundShape(world, e, place, record, meshSource, changed)) {
                    reshapeGround(record, shape, t, changed);
                } else {
                    removeBody(record);
                    bodies.erase(found);
                    continue;
                }
            }
            if (found != bodies.end() && !found->second.key.sameAs(key)) {
                removeBody(found->second);
                bodies.erase(found);
                found = bodies.end();
            }
            if (found == bodies.end()) {
                BodyRecord record;
                record.key = key;
                if (createBody(world, e, t, record, meshSource, rb)) {
                    record.seen = true;
                    bodies.emplace(e.toBits(), std::move(record));
                }
                continue;
            }
            BodyRecord& record = found->second;
            record.seen = true;
            const bool moved = !(t.position == record.position) || !(t.rotation == record.rotation);
            const JPH::EMotionType motion = bi.GetMotionType(record.id);
            if (motion == JPH::EMotionType::Kinematic) {
                if (moved || record.moving) {
                    // Velocity-based move so it pushes what it touches. Set from
                    // the transform written by game code since the last step. One
                    // that has stopped is moved to where it is, or it would coast on.
                    pendingKinematic.emplace_back(record.id, t.position, t.rotation);
                }
                record.moving = moved;
            } else if (moved) {
                bi.SetPositionAndRotation(record.id, toJolt(t.position), toJolt(t.rotation),
                                          motion == JPH::EMotionType::Static
                                              ? JPH::EActivation::DontActivate
                                              : JPH::EActivation::Activate);
            }
            if (motion == JPH::EMotionType::Dynamic && rb != nullptr &&
                !(rb->velocity == record.velocity)) {
                bi.SetLinearVelocity(record.id, toJolt(rb->velocity));
            }
            if (motion == JPH::EMotionType::Dynamic && rb != nullptr &&
                !(rb->angularVelocity == record.angularVelocity)) {
                bi.SetAngularVelocity(record.id, toJolt(rb->angularVelocity));
            }
            record.position = t.position;
            record.rotation = t.rotation;
        }
        terrains.clear();
        for (auto it = bodies.begin(); it != bodies.end();) {
            if (!it->second.seen) {
                removeBody(it->second);
                it = bodies.erase(it);
            } else {
                if (it->second.ground && !it->second.key.collider.trigger) {
                    terrains.push_back(it->first);
                }
                ++it;
            }
        }
    }

    /// The nearest solid terrain along a ray. Jolt's own ray test lets a ray
    /// aimed exactly at the line between two triangles of a height field slip
    /// through; TerrainData's does not.
    [[nodiscard]] std::optional<RayHit> raycastGround(Vec3 origin, Vec3 direction,
                                                      float maxDistance, JPH::BodyID ignore) const {
        std::optional<RayHit> best;
        for (const std::uint64_t bits : terrains) {
            const BodyRecord& record = bodies.at(bits);
            const Vec3 scale = record.key.scale;
            if (record.id == ignore || scale.x == 0.0f || scale.y == 0.0f || scale.z == 0.0f) {
                continue;
            }
            JPH::RVec3 position;
            JPH::Quat rotation;
            system.GetBodyInterface().GetPositionAndRotation(record.id, position, rotation);
            const Mat4 toWorld = Mat4::trs(fromJolt(position), fromJolt(rotation), scale) *
                                 Mat4::translation(record.key.collider.offset);
            const Mat4 toLocal = inverse(toWorld);
            // The local direction is not normalized, so distances stay in world meters.
            const Ray local{transformPoint(toLocal, origin),
                            transformDirection(toLocal, direction)};
            const auto t =
                record.ground->raycast(local, best ? best->distance : maxDistance, record.holes);
            if (t) {
                const Vec3 at = local.at(*t);
                best = RayHit{Entity::fromBits(bits), origin + direction * *t,
                              normalize(transformDirection(transpose(toLocal),
                                                           record.ground->normalAt(at.x, at.z))),
                              *t};
            }
        }
        return best;
    }

    void stepCharacters(World& world, float dt) {
        for (auto& [bits, record] : characters) {
            record.seen = false;
        }
        const JPH::Vec3 gravity = system.GetGravity();
        world.each<CharacterController, Transform3D>([&](Entity e, CharacterController& cc,
                                                         Transform3D& t) {
            auto found = characters.find(e.toBits());
            if (found != characters.end() &&
                (found->second.radius != cc.radius || found->second.height != cc.height)) {
                characters.erase(found);
                found = characters.end();
            }
            if (found == characters.end()) {
                found = characters.emplace(e.toBits(), createCharacter(e, cc, t)).first;
            }
            CharacterRecord& record = found->second;
            record.seen = true;
            JPH::CharacterVirtual& ch = *record.character;
            if (!(t.position == record.position)) {
                ch.SetPosition(toJolt(t.position)); // moved by game code
            }
            ch.SetMaxSlopeAngle(cc.maxSlope);

            ch.UpdateGroundVelocity();
            const JPH::Vec3 up = JPH::Vec3::sAxisY();
            const JPH::Vec3 current = ch.GetLinearVelocity();
            const JPH::Vec3 verticalNow = current.Dot(up) * up;
            const JPH::Vec3 ground = ch.GetGroundVelocity();
            const bool grounded = ch.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
            JPH::Vec3 velocity;
            if (grounded && (verticalNow.GetY() - ground.GetY()) < 0.1f) {
                velocity = ground; // standing (or riding a platform)
                if (cc.jump) {
                    velocity += cc.jumpSpeed * up;
                }
            } else {
                velocity = verticalNow;
            }
            velocity += gravity * cc.gravityScale * dt;
            velocity += JPH::Vec3(cc.move.x, 0.0f, cc.move.z);
            cc.jump = false;
            ch.SetLinearVelocity(velocity);

            JPH::CharacterVirtual::ExtendedUpdateSettings settings;
            settings.mWalkStairsStepUp = JPH::Vec3(0.0f, cc.stepHeight, 0.0f);
            settings.mStickToFloorStepDown = JPH::Vec3(0.0f, -std::max(cc.stepHeight, 0.1f), 0.0f);
            const SolidBodyFilter filter;
            ch.ExtendedUpdate(dt, gravity * cc.gravityScale, settings,
                              system.GetDefaultBroadPhaseLayerFilter(layers::kMoving),
                              system.GetDefaultLayerFilter(layers::kMoving), filter, {}, *temp);

            t.position = fromJolt(ch.GetPosition());
            record.position = t.position;
            cc.velocity = fromJolt(ch.GetLinearVelocity());
            cc.onGround = ch.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
        });
        for (auto it = characters.begin(); it != characters.end();) {
            it = it->second.seen ? std::next(it) : characters.erase(it);
        }
    }

    CharacterRecord createCharacter(Entity e, const CharacterController& cc, const Transform3D& t) {
        const float radius = std::max(cc.radius, 0.05f);
        const float halfCylinder = std::max(cc.height * 0.5f - radius, 0.01f);
        // Capsule shifted up so the character's origin is at its feet.
        const JPH::ShapeRefC capsule =
            JPH::RotatedTranslatedShapeSettings(JPH::Vec3(0.0f, halfCylinder + radius, 0.0f),
                                                JPH::Quat::sIdentity(),
                                                new JPH::CapsuleShape(halfCylinder, radius))
                .Create()
                .Get();
        JPH::CharacterVirtualSettings settings;
        settings.mShape = capsule;
        settings.mInnerBodyShape = capsule;
        settings.mInnerBodyLayer = layers::kMoving;
        settings.mMaxSlopeAngle = cc.maxSlope;
        settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -radius);
        settings.mMass = 70.0f;
        settings.mMaxStrength = 200.0f;
        settings.mEnhancedInternalEdgeRemoval = true;
        CharacterRecord record;
        record.character = std::make_unique<JPH::CharacterVirtual>(
            &settings, toJolt(t.position), JPH::Quat::sIdentity(), e.toBits(), &system);
        // Keep the inner body awake so triggers always see the character.
        {
            const JPH::BodyLockWrite lock(system.GetBodyLockInterface(),
                                          record.character->GetInnerBodyID());
            if (lock.Succeeded()) {
                lock.GetBody().SetAllowSleeping(false);
            }
        }
        record.radius = cc.radius;
        record.height = cc.height;
        record.position = t.position;
        return record;
    }

    void writeBack(World& world) {
        const JPH::BodyInterface& bi = system.GetBodyInterface();
        world.each<RigidBody, Transform3D>([&](Entity e, RigidBody& rb, Transform3D& t) {
            auto found = bodies.find(e.toBits());
            if (found == bodies.end()) {
                return;
            }
            BodyRecord& record = found->second;
            if (bi.GetMotionType(record.id) != JPH::EMotionType::Dynamic) {
                return;
            }
            JPH::RVec3 position;
            JPH::Quat rotation;
            bi.GetPositionAndRotation(record.id, position, rotation);
            t.position = fromJolt(position);
            t.rotation = fromJolt(rotation);
            rb.velocity = fromJolt(bi.GetLinearVelocity(record.id));
            rb.angularVelocity = fromJolt(bi.GetAngularVelocity(record.id));
            record.position = t.position;
            record.rotation = t.rotation;
            record.velocity = rb.velocity;
            record.angularVelocity = rb.angularVelocity;
        });
    }

    void collectContacts(World& world) {
        contacts.clear();
        std::set<std::pair<std::uint64_t, std::uint64_t>> unique;
        {
            const std::scoped_lock lock(contactCollector.mutex);
            for (auto [a, b] : contactCollector.started) {
                if (a > b) {
                    std::swap(a, b);
                }
                unique.emplace(a, b);
            }
            contactCollector.started.clear();
        }
        for (const auto& [a, b] : unique) {
            const Entity ea = Entity::fromBits(a);
            const Entity eb = Entity::fromBits(b);
            if (world.alive(ea) && world.alive(eb)) {
                contacts.push_back({ea, eb});
            }
        }
    }

    JoltFluidSolids::Hooks fluidHooks() {
        return {[this](Entity e) -> std::optional<Vec3> {
                    const auto it = characters.find(e.toBits());
                    return it == characters.end()
                               ? std::nullopt
                               : std::optional(fromJolt(it->second.character->GetLinearVelocity()));
                },
                [this](Vec3 point, float distance) -> std::optional<float> {
                    const auto hit = raycastGround(point, {0.0f, -1.0f, 0.0f}, distance, {});
                    return hit ? std::optional(hit->point.y) : std::nullopt;
                }};
    }

    BroadPhaseLayers broadPhaseLayers;
    ObjectVsBroadPhase objectVsBroadPhase;
    ObjectPairs objectPairs;
    ContactCollector contactCollector;
    std::unique_ptr<JPH::TempAllocator> temp;
    std::unique_ptr<JPH::JobSystem> jobs;
    JPH::PhysicsSystem system;
    std::unordered_map<std::uint64_t, BodyRecord> bodies;
    /// Which of those are terrain that rays can hit.
    std::vector<std::uint64_t> terrains;
    std::unordered_map<std::uint64_t, CharacterRecord> characters;
    std::vector<std::tuple<JPH::BodyID, Vec3, Quat>> pendingKinematic;
    std::vector<ContactEvent> contacts;
    JoltFluidSolids fluidSolids{system, fluidHooks()};
};

PhysicsWorld::PhysicsWorld() : m_impl(std::make_unique<Impl>()) {}
PhysicsWorld::~PhysicsWorld() = default;

void PhysicsWorld::setGravity(Vec3 gravity) {
    m_impl->system.SetGravity(toJolt(gravity));
}

Vec3 PhysicsWorld::gravity() const {
    return fromJolt(m_impl->system.GetGravity());
}

void PhysicsWorld::step(World& world, float dt) {
    if (dt <= 0.0f) {
        return;
    }
    Impl& impl = *m_impl;
    impl.pendingKinematic.clear();
    {
        const ProfileScope scope("Update bodies");
        impl.syncBodies(world, m_meshSource);
    }
    JPH::BodyInterface& bi = impl.system.GetBodyInterface();
    for (const auto& [id, position, rotation] : impl.pendingKinematic) {
        bi.MoveKinematic(id, toJolt(position), toJolt(rotation), dt);
    }
    {
        const ProfileScope scope("Characters");
        impl.stepCharacters(world, dt);
    }
    {
        const ProfileScope scope("Collisions and forces");
        impl.system.Update(dt, 1, impl.temp.get(), impl.jobs.get());
    }
    impl.writeBack(world);
    impl.collectContacts(world);
}

void PhysicsWorld::sync(World& world) {
    Impl& impl = *m_impl;
    impl.pendingKinematic.clear();
    impl.syncBodies(world, m_meshSource);
    for (const auto& [id, position, rotation] : impl.pendingKinematic) {
        impl.system.GetBodyInterface().SetPositionAndRotation(
            id, toJolt(position), toJolt(rotation), JPH::EActivation::DontActivate);
    }
    impl.pendingKinematic.clear();
}

void PhysicsWorld::clear() {
    m_impl->clear();
}

std::optional<RayHit> PhysicsWorld::raycast(Vec3 origin, Vec3 direction, float maxDistance,
                                            Entity ignore) const {
    const float len = length(direction);
    if (len <= 0.0f || maxDistance <= 0.0f) {
        return std::nullopt;
    }
    const Vec3 dir = direction / len;
    JPH::BodyID ignoreId;
    if (ignore != kNullEntity) {
        if (auto it = m_impl->bodies.find(ignore.toBits()); it != m_impl->bodies.end()) {
            ignoreId = it->second.id;
        } else if (auto ch = m_impl->characters.find(ignore.toBits());
                   ch != m_impl->characters.end()) {
            ignoreId = ch->second.character->GetInnerBodyID();
        }
    }
    const JPH::RRayCast ray{toJolt(origin), toJolt(dir * maxDistance)};
    JPH::RayCastResult result;
    const SolidBodyFilter filter(ignoreId);
    const JPH::PhysicsSystem& system = m_impl->system;
    const bool found = system.GetNarrowPhaseQuery().CastRay(ray, result, {}, {}, filter);
    RayHit hit;
    hit.distance = found ? result.mFraction * maxDistance : maxDistance;
    // Closer by less than this is the same ground, which Jolt rounds to millimeters.
    constexpr float kSame = 0.01f;
    const float reach = found ? hit.distance - kSame : maxDistance;
    if (const auto ground = m_impl->raycastGround(origin, dir, reach, ignoreId)) {
        return ground;
    }
    if (!found) {
        return std::nullopt;
    }
    hit.point = origin + dir * hit.distance;
    const JPH::BodyLockRead lock(system.GetBodyLockInterface(), result.mBodyID);
    if (lock.Succeeded()) {
        const JPH::Body& body = lock.GetBody();
        hit.entity = Entity::fromBits(body.GetUserData());
        hit.normal =
            fromJolt(body.GetWorldSpaceSurfaceNormal(result.mSubShapeID2, toJolt(hit.point)));
    }
    return hit;
}

std::vector<Entity> PhysicsWorld::overlapSphere(Vec3 center, float radius) const {
    std::vector<Entity> result;
    if (radius <= 0.0f) {
        return result;
    }
    const JPH::SphereShape sphere(radius);
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    const JPH::CollideShapeSettings settings;
    const JPH::PhysicsSystem& system = m_impl->system;
    system.GetNarrowPhaseQuery().CollideShape(&sphere, JPH::Vec3::sReplicate(1.0f),
                                              JPH::RMat44::sTranslation(toJolt(center)), settings,
                                              JPH::RVec3::sZero(), collector);
    for (const auto& hit : collector.mHits) {
        const Entity e =
            Entity::fromBits(system.GetBodyInterfaceNoLock().GetUserData(hit.mBodyID2));
        if (std::find(result.begin(), result.end(), e) == result.end()) {
            result.push_back(e);
        }
    }
    return result;
}

void PhysicsWorld::addImpulse(Entity entity, Vec3 impulse, std::optional<Vec3> atPoint) {
    auto it = m_impl->bodies.find(entity.toBits());
    if (it == m_impl->bodies.end()) {
        return;
    }
    JPH::BodyInterface& bi = m_impl->system.GetBodyInterface();
    if (bi.GetMotionType(it->second.id) != JPH::EMotionType::Dynamic) {
        return;
    }
    if (atPoint) {
        bi.AddImpulse(it->second.id, toJolt(impulse), toJolt(*atPoint));
    } else {
        bi.AddImpulse(it->second.id, toJolt(impulse));
    }
}

const std::vector<ContactEvent>& PhysicsWorld::contacts() const {
    return m_impl->contacts;
}

FluidSolids& PhysicsWorld::fluidSolids() {
    return m_impl->fluidSolids;
}

std::size_t PhysicsWorld::bodyCount() const {
    return m_impl->bodies.size() + m_impl->characters.size();
}

} // namespace splitter
