#pragma once
// The navmesh half of NavWorld (private to engine/src/nav): collects static
// colliders and NavAreas, builds and patches a tiled Detour navmesh from them,
// and answers path queries. Navigation.cpp adds agents and crowds on top.

#include "splitter/nav/Navigation.hpp"

#include <DetourNavMesh.h>
#include <DetourNavMeshQuery.h>

#include <memory>
#include <optional>
#include <vector>

namespace splitter::nav {

/// Longest path, in polygons, that queries return.
inline constexpr int kMaxPath = 512;
/// Search box for snapping a point to the navmesh, sideways.
inline constexpr float kSnapSideways = 2.0f;
/// The same up and down, at least.
inline constexpr float kSnapVertical = 4.0f;

inline Vec3 toVec3(const float* v) {
    return {v[0], v[1], v[2]};
}

inline float flatDistance(Vec3 a, Vec3 b) {
    return std::hypot(a.x - b.x, a.z - b.z);
}

class NavMesh {
public:
    NavMesh();
    ~NavMesh();
    NavMesh(const NavMesh&) = delete;
    NavMesh& operator=(const NavMesh&) = delete;

    void setMeshSource(NavWorld::MeshSource source);
    /// Rebuilds what changed in the world since the last call.
    void update(World& world);
    void clear();

    [[nodiscard]] bool ready() const;
    /// Null until the first build.
    [[nodiscard]] dtNavMesh* detour() const;
    [[nodiscard]] dtNavMeshQuery* query() const;
    /// Walkable polygons, with each NavArea's cost.
    [[nodiscard]] const dtQueryFilter& filter() const;
    /// Changes whenever any tile is rebuilt.
    [[nodiscard]] int version() const;
    /// Changes when the whole navmesh is replaced (a new dtNavMesh object).
    [[nodiscard]] int generation() const;
    [[nodiscard]] int tileBuilds() const;
    [[nodiscard]] int tileCount() const;

    /// The polygon nearest `point` (0 if none within `range`), and the point on it.
    dtPolyRef nearest(Vec3 point, float range, Vec3* snapped) const;
    [[nodiscard]] std::optional<std::vector<Vec3>> findPath(Vec3 from, Vec3 to) const;
    [[nodiscard]] std::optional<Vec3> randomPoint(Vec3 center, float radius) const;
    [[nodiscard]] MeshData debugMesh() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace splitter::nav
