#pragma once
// Moves SplineFollowers, and keeps every Spline's curve in world space at hand
// so scripts and followers do not work it out again each time.

#include "splitter/ecs/Entity.hpp"
#include "splitter/spline/Spline.hpp"

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace splitter {

class World;

/// What happened to the followers during a step.
struct SplineEvents {
    /// Followers that reached an end of their path (or closed a lap).
    std::vector<Entity> reachedEnd;
    /// Followers that jumped from the end of an open path back to its start:
    /// draw them where they are, not in between.
    std::vector<Entity> jumped;
};

class SplineSystem {
public:
    /// Advances every playing SplineFollower by `dt` seconds and puts all of
    /// them on their paths. Children of a follower are moved along with it.
    SplineEvents step(World& world, float dt);

    /// For the editor, while the game is paused: puts followers on their paths
    /// without advancing them. One that was dragged somewhere else slides to
    /// the closest place on its path.
    void preview(World& world);

    /// The entity's own Spline as a curve in world space, rebuilt when the
    /// spline or its transform changed. nullptr if it has no points. Valid
    /// until the next call.
    const SplineCurve* curve(World& world, Entity entity);

    /// Forgets everything (call when the world is cleared).
    void reset();

private:
    struct Cached {
        Entity entity;
        Spline spline;
        Mat4 transform;
        SplineCurve curve;
    };
    /// The path a follower rides, or nullptr (logged once).
    const SplineCurve* pathOf(World& world, Entity follower);
    void place(World& world, Entity entity, const SplineFollower& follower,
               const SplineCurve& curve);
    void forgetDead(World& world);

    std::unordered_map<std::uint64_t, Cached> m_curves;
    /// Where preview() last put each follower.
    std::unordered_map<std::uint64_t, Vec3> m_placed;
    std::unordered_set<std::uint64_t> m_warned;
};

} // namespace splitter
