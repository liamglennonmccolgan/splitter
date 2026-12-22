#include "splitter/spline/SplineSystem.hpp"

#include "splitter/core/Log.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"

#include <cmath>

namespace splitter {

namespace {

/// Moves `f` by `travel` meters (forward along the path when positive).
/// Returns {reached an end, jumped back to the other one}.
std::pair<bool, bool> advance(SplineFollower& f, float travel, const SplineCurve& curve) {
    const float total = curve.length();
    if (total <= 0.0f) {
        f.distance = 0.0f;
        return {false, false};
    }
    f.distance += travel;
    if (f.distance >= 0.0f && f.distance <= total) {
        // Standing exactly on the end it was heading for counts as reaching it.
        const bool atEnd = travel != 0.0f && f.distance == (travel > 0.0f ? total : 0.0f);
        if (!atEnd || f.mode == "loop") {
            return {false, false};
        }
    }
    if (f.mode == "once") {
        f.distance = clamp(f.distance, 0.0f, total);
        if (travel != 0.0f) {
            f.playing = false;
        }
        return {travel != 0.0f, false};
    }
    if (f.mode == "pingpong") {
        // Fold the distance back and forth between the ends.
        const float lap = 2.0f * total;
        float d = std::fmod(f.distance, lap);
        d = d < 0.0f ? d + lap : d;
        const auto bounces = static_cast<long long>(std::floor(f.distance / total));
        f.distance = d > total ? lap - d : d;
        // An odd number of bounces turns it around.
        if (travel != 0.0f && (bounces % 2 != 0 || (d == 0.0f && travel < 0.0f))) {
            f.reverse = !f.reverse;
        }
        return {travel != 0.0f, false};
    }
    const float d = std::fmod(f.distance, total);
    f.distance = d < 0.0f ? d + total : d;
    return {travel != 0.0f, !curve.closed()};
}

} // namespace

const SplineCurve* SplineSystem::curve(World& world, Entity entity) {
    const Spline* spline = world.get<Spline>(entity);
    if (spline == nullptr || spline->points.empty()) {
        return nullptr;
    }
    const Mat4 transform = worldTransform3D(world, entity).matrix();
    Cached& cached = m_curves[entity.toBits()];
    if (cached.curve.empty() || !(cached.spline == *spline) || cached.transform.m != transform.m) {
        cached.entity = entity;
        cached.spline = *spline;
        cached.transform = transform;
        cached.curve = SplineCurve(*spline, transform);
    }
    return &cached.curve;
}

const SplineCurve* SplineSystem::pathOf(World& world, Entity follower) {
    const std::string& name = world.get<SplineFollower>(follower)->spline;
    // A follower never means a Spline of its own: moving would move the path.
    const Entity from = name.empty() ? world.parentOf(follower) : follower;
    const Entity path = name.empty() && !from.valid() ? kNullEntity : findSpline(world, from, name);
    const bool carried = path == follower || (path.valid() && world.isDescendant(path, follower));
    const SplineCurve* found = carried ? nullptr : curve(world, path);
    if (found == nullptr) {
        if (m_warned.insert(follower.toBits()).second) {
            log::warn("SplineFollower on '{}': {} '{}'", world.nameOf(follower),
                      carried ? "it would carry its own path along; it needs one outside it, not"
                              : "no Spline with points named",
                      name);
        }
        return nullptr;
    }
    m_warned.erase(follower.toBits());
    return found;
}

void SplineSystem::place(World& world, Entity entity, const SplineFollower& f,
                         const SplineCurve& curve) {
    const SplineSample s = curve.at(f.distance);
    const Vec3 forward = f.reverse ? -s.direction : s.direction;
    if (auto* t = world.get<Transform3D>(entity)) {
        const Quat facing = Quat::lookRotation(forward, s.up);
        t->position = s.position + rotate(facing, f.offset);
        if (f.orient) {
            t->rotation = facing;
        }
    } else if (auto* t2 = world.get<Transform2D>(entity)) {
        const Vec2 along{forward.x, forward.y};
        t2->position = {s.position.x + along.x * f.offset.x - along.y * f.offset.y,
                        s.position.y + along.y * f.offset.x + along.x * f.offset.y};
        if (f.orient) {
            t2->rotation = std::atan2(along.y, along.x);
        }
    }
}

SplineEvents SplineSystem::step(World& world, float dt) {
    SplineEvents events;
    m_placed.clear();
    for (const Entity e : world.query<SplineFollower>()) {
        const SplineCurve* path = pathOf(world, e);
        if (path == nullptr) {
            continue;
        }
        auto& follower = *world.get<SplineFollower>(e);
        const float travel =
            follower.playing ? follower.speed * dt * (follower.reverse ? -1.0f : 1.0f) : 0.0f;
        const auto [reachedEnd, jumped] = advance(follower, travel, *path);
        place(world, e, follower, *path);
        updateTransforms(world, e);
        if (reachedEnd) {
            events.reachedEnd.push_back(e);
        }
        if (jumped) {
            events.jumped.push_back(e);
        }
    }
    forgetDead(world);
    return events;
}

void SplineSystem::preview(World& world) {
    for (const Entity e : world.query<SplineFollower>()) {
        const SplineCurve* path = pathOf(world, e);
        if (path == nullptr) {
            continue;
        }
        auto& follower = *world.get<SplineFollower>(e);
        const auto position = [&] { return worldTransform3D(world, e).position; };
        const auto placed = m_placed.find(e.toBits());
        if (placed != m_placed.end()) {
            const Vec3 dragged = position() - placed->second;
            if (lengthSquared(dragged) > 1e-8f) {
                // Without the offset, so it slides from where it was.
                const Vec3 before = path->at(follower.distance).position;
                follower.distance = path->nearest(before + dragged);
            }
        }
        place(world, e, follower, *path);
        updateTransforms(world, e);
        m_placed[e.toBits()] = position();
    }
    forgetDead(world);
}

void SplineSystem::forgetDead(World& world) {
    std::erase_if(m_curves,
                  [&](const auto& item) { return !world.has<Spline>(item.second.entity); });
}

void SplineSystem::reset() {
    m_curves.clear();
    m_placed.clear();
    m_warned.clear();
}

} // namespace splitter
