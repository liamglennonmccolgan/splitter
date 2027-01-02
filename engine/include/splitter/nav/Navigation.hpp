#pragma once
// 3D navigation on Recast & Detour: a navmesh built from the level, path
// queries, and agents that walk paths while steering around each other.
//
// The navmesh is built from every static Collider (no RigidBody, or a static
// one): boxes, spheres, capsules, cylinders, and meshes. It is split into
// tiles, and when static colliders or NavAreas are added, moved, or removed,
// only the tiles they touch are rebuilt, so doors, bridges, and obstacles can
// change the paths at run time. Nothing is built until an agent or a query
// needs it. Tiles are built on all cores, and kept for a while after they go out
// of use: loading a scene again, or closing a door again, does not build them again.
//
// Add a NavAgent to an entity with a Transform3D and set its destination: it
// walks there on the navmesh. With a CharacterController, the agent drives
// the controller (so physics, slopes, and gravity still apply); without one,
// it moves the transform directly. Recast and Detour never appear in public headers.

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"
#include "splitter/render/Mesh.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class ComponentRegistry;
class World;

/// Optional: how the navmesh is built. Put one on any entity in the scene;
/// without one, the defaults below (a human-sized agent) are used. Changing
/// it rebuilds the whole navmesh.
struct NavMeshSettings {
    /// The size of the agents the navmesh is made for. Walkable areas keep
    /// this far from walls, so an agent's center never brushes against them.
    float agentRadius = 0.4f;
    float agentHeight = 1.8f;
    /// Tallest step an agent can walk up.
    float maxClimb = 0.4f;
    /// Steepest walkable slope. Degrees in data files.
    float maxSlope = degreesToRadians(45.0f);
    /// Size of the voxels the level is sampled with. Smaller is more exact and slower to build.
    float cellSize = 0.2f;
    float cellHeight = 0.1f;
    /// Width of one tile in cells. Smaller tiles rebuild faster after a change.
    int tileSize = 48;
};

/// A box (centered on the Transform3D, rotated and scaled with it) that
/// changes the navmesh inside it: either makes walking there cost more, so
/// paths prefer to go around (mud, water, danger), or blocks it (closed doors,
/// carts, obstacles). Moving it rebuilds the tiles it touches.
struct NavArea {
    Vec3 size{1.0f, 1.0f, 1.0f};
    /// How much walking a meter here costs compared to normal ground (1).
    float cost = 1.0f;
    /// No walking at all. Agents also keep their radius away from it.
    bool blocked = false;
};

/// Walks the entity to `destination` along the navmesh, steering around other
/// agents. Its Transform3D position is at its feet.
///
/// To send it somewhere, set `destination` and `moving` (or call
/// nav.setDestination from a script). The agent clears `moving` when it
/// arrives or gives up; `state` says which.
struct NavAgent {
    float radius = 0.4f;
    float height = 1.8f;
    /// Top speed, meters per second.
    float speed = 3.5f;
    /// How quickly it reaches top speed or stops, meters per second squared.
    float acceleration = 20.0f;
    /// Close enough to the destination to count as there, in meters.
    float stoppingDistance = 0.2f;
    /// Steer to avoid other agents. Turn off for agents that should go straight through.
    bool avoidOthers = true;
    /// Turn the entity to face the way it walks.
    bool faceMovement = true;
    Vec3 destination;
    /// Set to walk to `destination`; cleared on arrival or failure.
    bool moving = false;
    /// "idle", "moving", "arrived", or "unreachable" (no path, or it stopped
    /// as close as it could get). Read only.
    std::string state = "idle";
    /// Current velocity (read only).
    Vec3 velocity;
};

void registerNavComponents(ComponentRegistry& registry);

class NavWorld {
public:
    /// Turns a "mesh" collider's name into triangles, one MeshData per model part.
    using MeshSource = std::function<std::vector<MeshData>(std::string_view name)>;

    NavWorld();
    ~NavWorld();
    NavWorld(const NavWorld&) = delete;
    NavWorld& operator=(const NavWorld&) = delete;

    /// Defaults to built-in primitives only.
    void setMeshSource(MeshSource source);

    /// Brings the navmesh up to date with the world's static colliders and
    /// NavAreas, rebuilding only the tiles that changed. Cheap when nothing did.
    void update(World& world);
    /// Updates the navmesh if the world has agents, then moves the agents
    /// `dt` seconds. Call once per fixed step, before physics.
    void step(World& world, float dt);
    /// Forgets the navmesh and agents (call when the world is cleared). The tiles are kept
    /// aside, and used again where the next world has the same colliders and areas.
    void clear();

    /// A path from `from` to `to` as points on the navmesh (corners only),
    /// starting near `from`. If `to` cannot be reached, the path ends as close
    /// to it as possible. nullopt if either point is far from the navmesh.
    [[nodiscard]] std::optional<std::vector<Vec3>> findPath(Vec3 from, Vec3 to) const;
    /// The closest point on the navmesh within `range` meters (sideways and up or down).
    [[nodiscard]] std::optional<Vec3> nearestPoint(Vec3 point, float range = 2.0f) const;
    /// A random point within `radius` meters of `center` that can be walked to
    /// from there, or anywhere on the navmesh if `radius` is 0 or less.
    [[nodiscard]] std::optional<Vec3> randomPoint(Vec3 center, float radius) const;

    /// True once a navmesh with at least one polygon exists.
    [[nodiscard]] bool ready() const;
    /// Tiles with polygons, and how many times a tile has been built (for tests and stats).
    /// Using an old tile again does not count.
    [[nodiscard]] int tileCount() const;
    [[nodiscard]] int tileBuilds() const;
    /// The navmesh's polygons as triangles, for drawing it while debugging.
    [[nodiscard]] MeshData debugMesh() const;

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace splitter
