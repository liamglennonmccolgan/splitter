// Jolt.h must come first.
#include <Jolt/Jolt.h>

#include "physics/JoltFluidSolids.hpp"

#include "splitter/core/Parallel.hpp"

#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideSoftBodyVertexIterator.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/TransformedShape.h>

#include <algorithm>
#include <bit>
#include <cfloat>

namespace splitter {

namespace {

JPH::Vec3 toJolt(Vec3 v) {
    return {v.x, v.y, v.z};
}
Vec3 fromJolt(JPH::Vec3Arg v) {
    return {v.GetX(), v.GetY(), v.GetZ()};
}
Aabb fromJolt(const JPH::AABox& box) {
    return {fromJolt(box.mMin), fromJolt(box.mMax)};
}
JPH::AABox toJolt(const Aabb& box) {
    return {toJolt(box.min), toJolt(box.max)};
}

/// One solid piece of a body.
struct Leaf {
    JPH::TransformedShape shape;
    std::uint32_t body;
};

/// Finds which particles are near one piece, and its surface next to each.
void touchLeaf(const Leaf& leaf, const FluidProbe& probe, const detail::ProbeGroups& groups,
               std::vector<std::uint32_t>& near, std::vector<FluidContact>& contacts) {
    const JPH::TransformedShape& shape = leaf.shape;
    groups.near(fromJolt(shape.GetWorldSpaceBounds()), near);
    if (near.empty()) {
        return;
    }
    // Jolt can already do this for the corners of its soft bodies.
    struct Corner {
        JPH::Vec3 position;
        JPH::Plane surface;
        float penetration;
        float inverseMass;
        int shape;
    };
    std::vector<Corner> corners;
    corners.reserve(near.size());
    for (const std::uint32_t i : near) {
        corners.push_back(
            {toJolt(probe.to[i]), JPH::Plane(JPH::Vec3::sAxisY(), 0.0f), -FLT_MAX, 1.0f, -1});
    }
    constexpr int kStride = sizeof(Corner);
    shape.mShape->CollideSoftBodyVertices(
        shape.GetCenterOfMassTransform().ToMat44(), shape.GetShapeScale(),
        JPH::CollideSoftBodyVertexIterator(
            JPH::StridedPtr<const JPH::Vec3>(&corners[0].position, kStride),
            JPH::StridedPtr<const float>(&corners[0].inverseMass, kStride),
            JPH::StridedPtr<JPH::Plane>(&corners[0].surface, kStride),
            JPH::StridedPtr<float>(&corners[0].penetration, kStride),
            JPH::StridedPtr<int>(&corners[0].shape, kStride)),
        static_cast<JPH::uint>(corners.size()), 0);
    for (std::size_t n = 0; n < near.size(); ++n) {
        const std::uint32_t i = near[n];
        const Corner& corner = corners[n];
        FluidContact contact{i, leaf.body, {}};
        bool touches = false;
        if (corner.shape >= 0) {
            contact.surface = {fromJolt(corner.surface.GetNormal()), corner.surface.GetConstant()};
            touches = contact.surface.distanceTo(probe.to[i]) < probe.reach;
        }
        if (groups.suspicious(i, touches ? &contact.surface : nullptr)) {
            // It may have gone right through, or too far in to tell which way is out.
            const JPH::Vec3 path = toJolt(probe.to[i] - probe.from[i]);
            const JPH::RRayCast ray{toJolt(probe.from[i]), path};
            JPH::RayCastResult hit;
            if (shape.CastRay(ray, hit) && hit.mFraction > 0.0f) {
                const JPH::RVec3 point = ray.GetPointOnRay(hit.mFraction);
                const JPH::Vec3 normal = shape.GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point);
                if (normal.Dot(path) < 0.0f) {
                    contact.surface =
                        Plane::fromPointNormal(fromJolt(JPH::Vec3(point)), fromJolt(normal));
                    touches = true;
                }
            }
        }
        if (touches) {
            contacts.push_back(contact);
        }
    }
}

} // namespace

FluidBody JoltFluidSolids::describe(const JPH::Body& body) const {
    FluidBody out;
    out.id = body.GetID().GetIndexAndSequenceNumber();
    out.entity = Entity::fromBits(body.GetUserData());
    out.center = fromJolt(JPH::Vec3(body.GetCenterOfMassPosition()));
    out.sleeping = !body.IsActive() && body.IsDynamic();
    if (body.IsStatic()) {
        return out;
    }
    if (const auto velocity = m_hooks.characterVelocity(out.entity)) {
        out.velocity = *velocity;
        return out;
    }
    out.velocity = fromJolt(body.GetLinearVelocity());
    out.angularVelocity = fromJolt(body.GetAngularVelocity());
    if (body.IsDynamic()) {
        out.inverseMass = body.GetMotionProperties()->GetInverseMass();
        out.gravityScale = body.GetMotionProperties()->GetGravityFactor();
        const JPH::Mat44 inertia = body.GetInverseInertia();
        for (JPH::uint c = 0; c < 3; ++c) {
            out.inverseInertia[c] = fromJolt(inertia.GetColumn3(c));
        }
    }
    return out;
}

void JoltFluidSolids::findContacts(const FluidProbe& probe, std::vector<FluidContact>& contacts,
                                   std::vector<FluidBody>& bodies) {
    if (probe.to.empty()) {
        return;
    }
    const detail::ProbeGroups groups(probe);
    const JPH::AABox box = toJolt(groups.bounds());
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> found;
    m_system.GetBroadPhaseQuery().CollideAABox(box, found);
    std::sort(found.mHits.begin(), found.mHits.end()); // the same order on every run

    std::vector<Leaf> leaves;
    for (const JPH::BodyID& id : found.mHits) {
        const JPH::BodyLockRead lock(m_system.GetBodyLockInterface(), id);
        if (!lock.Succeeded() || lock.GetBody().IsSensor() || !lock.GetBody().IsRigidBody()) {
            continue;
        }
        const JPH::Body& body = lock.GetBody();
        JPH::AllHitCollisionCollector<JPH::TransformedShapeCollector> pieces;
        body.GetTransformedShape().CollectTransformedShapes(box, pieces);
        for (const JPH::TransformedShape& piece : pieces.mHits) {
            leaves.push_back({piece, static_cast<std::uint32_t>(bodies.size())});
        }
        if (!pieces.mHits.empty()) {
            bodies.push_back(describe(body));
        }
    }
    std::vector<std::vector<FluidContact>> touched(leaves.size());
    parallelFor(leaves.size(), 1, [&](std::size_t begin, std::size_t end) {
        std::vector<std::uint32_t> near;
        for (std::size_t i = begin; i < end; ++i) {
            touchLeaf(leaves[i], probe, groups, near, touched[i]);
        }
    });
    for (const auto& part : touched) {
        contacts.insert(contacts.end(), part.begin(), part.end());
    }
}

void JoltFluidSolids::applyImpulses(std::span<const FluidBody> bodies, float dt) {
    JPH::BodyInterface& bi = m_system.GetBodyInterface();
    for (const FluidBody& body : bodies) {
        if (body.inverseMass > 0.0f &&
            m_sleep.wakes(body.id, body.sleeping, body.impulse * (body.inverseMass / dt))) {
            bi.AddLinearAndAngularVelocity(JPH::BodyID(static_cast<JPH::uint32>(body.id)),
                                           toJolt(body.impulse * body.inverseMass),
                                           toJolt(body.turn(body.angularImpulse)));
        }
    }
}

std::vector<FloatingBody> JoltFluidSolids::bodiesIn(const Aabb& box) {
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> found;
    m_system.GetBroadPhaseQuery().CollideAABox(toJolt(box), found);
    std::sort(found.mHits.begin(), found.mHits.end());
    std::vector<FloatingBody> out;
    for (const JPH::BodyID& id : found.mHits) {
        const JPH::BodyLockRead lock(m_system.GetBodyLockInterface(), id);
        if (!lock.Succeeded() || lock.GetBody().IsSensor() || lock.GetBody().IsStatic() ||
            lock.GetBody().GetShape()->MustBeStatic()) {
            continue;
        }
        const JPH::Body& body = lock.GetBody();
        const FluidBody known = describe(body);
        out.push_back({known.id, known.entity, fromJolt(body.GetWorldSpaceBounds()), known.center,
                       known.velocity, body.IsDynamic()});
    }
    return out;
}

float JoltFluidSolids::applyBuoyancy(std::uint64_t id, const Buoyancy& water, float dt) {
    const JPH::BodyID bodyId(static_cast<JPH::uint32>(id));
    const JPH::Vec3 up = toJolt(water.surface.normal);
    float submerged = 0.0f;
    bool wake = false;
    {
        const JPH::BodyLockWrite lock(m_system.GetBodyLockInterface(), bodyId);
        if (!lock.Succeeded()) {
            return 0.0f;
        }
        JPH::Body& body = lock.GetBody();
        float total = 0.0f;
        JPH::Vec3 center = JPH::Vec3::sZero(); // from the center of mass
        const JPH::RVec3 surface = toJolt(water.surface.normal * -water.surface.d);
        body.GetSubmergedVolume(surface, up, total, submerged, center);
        if (!body.IsDynamic() || total <= 0.0f || submerged <= 0.0f) {
            return submerged;
        }
        const float inverseMass = body.GetMotionProperties()->GetInverseMass();
        const JPH::Vec3 gravity = m_system.GetGravity();
        // What the water does to a body at rest in it: lift, and the current.
        const Vec3 push =
            fromJolt(gravity) * (-water.density * submerged * inverseMass) + water.flow * 4.0f;
        const bool sleeping = !body.IsActive();
        if (!m_sleep.wakes(id, sleeping, push)) {
            return submerged;
        }
        wake = sleeping;
        body.ApplyBuoyancyImpulse(total, submerged, center, water.density * total * inverseMass,
                                  water.drag, water.angularDrag, toJolt(water.flow), gravity, dt);
        const JPH::RVec3 lifted = body.GetCenterOfMassPosition() + center;
        const JPH::Vec3 past = toJolt(water.flow) - body.GetPointVelocity(lifted);
        const float share = water.density * submerged * inverseMass;
        const float hold = 1.0f - std::exp(-water.bobbing * share * dt);
        body.AddImpulse(up * (past.Dot(up) * hold / inverseMass), lifted);
    }
    if (wake) {
        m_system.GetBodyInterface().ActivateBody(bodyId);
    }
    return submerged;
}

bool JoltFluidSolids::isGround(const JPH::Body& body) const {
    return !body.IsSensor() && !body.IsDynamic() &&
           (body.IsStatic() || !m_hooks.characterVelocity(Entity::fromBits(body.GetUserData())));
}

std::optional<float> JoltFluidSolids::groundBelow(Vec3 point, float distance) {
    class GroundFilter final : public JPH::BodyFilter {
    public:
        explicit GroundFilter(const JoltFluidSolids& solids) : m_solids(solids) {}
        [[nodiscard]] bool ShouldCollideLocked(const JPH::Body& body) const override {
            return m_solids.isGround(body);
        }

    private:
        const JoltFluidSolids& m_solids;
    };
    const JPH::RRayCast ray{toJolt(point), JPH::Vec3(0.0f, -distance, 0.0f)};
    JPH::RayCastResult hit;
    std::optional<float> best;
    if (m_system.GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, GroundFilter(*this))) {
        best = point.y - hit.mFraction * distance;
    }
    if (const auto terrain = m_hooks.terrainBelow(point, distance)) {
        best = best ? std::max(*best, *terrain) : *terrain;
    }
    return best;
}

std::optional<std::uint64_t> JoltFluidSolids::groundState(const Aabb& box) {
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> found;
    m_system.GetBroadPhaseQuery().CollideAABox(toJolt(box), found);
    std::sort(found.mHits.begin(), found.mHits.end());
    std::uint64_t state = 0;
    const auto add = [&](std::uint64_t value) {
        state = (state ^ value) * 0x9E3779B97F4A7C15ull;
        state ^= state >> 32;
    };
    for (const JPH::BodyID& id : found.mHits) {
        const JPH::BodyLockRead lock(m_system.GetBodyLockInterface(), id);
        if (!lock.Succeeded() || !isGround(lock.GetBody())) {
            continue;
        }
        const JPH::Body& body = lock.GetBody();
        add(id.GetIndexAndSequenceNumber());
        // Shapes do not change once made: an edited terrain gets a new one.
        add(reinterpret_cast<std::uintptr_t>(body.GetShape()));
        const JPH::Vec3 position(body.GetPosition());
        const JPH::Vec4 turn = body.GetRotation().GetXYZW();
        for (JPH::uint i = 0; i < 4; ++i) {
            add(std::bit_cast<std::uint32_t>(i < 3 ? position[i] : 0.0f));
            add(std::bit_cast<std::uint32_t>(turn[i]));
        }
    }
    return state;
}

void JoltFluidSolids::endStep() {
    m_sleep.end([&](std::uint64_t id) {
        m_system.GetBodyInterface().ActivateBody(JPH::BodyID(static_cast<JPH::uint32>(id)));
    });
    m_sleep.begin();
}

} // namespace splitter
