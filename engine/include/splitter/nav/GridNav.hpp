#pragma once
// 2D navigation on tilemaps: A* over the map's cells, with paths smoothed so
// agents walk straight lines instead of a staircase. For top-down games
// (tactics, roguelikes, 2D RPGs, 2D strategy).
//
// A cell is blocked when its tile is one of the Tilemap's `solid` characters.
// A tilemap's top-left corner is at its Transform2D position, and rows run
// downwards (the same layout physics and rendering use).

#include "splitter/core/Math.hpp"
#include "splitter/ecs/Entity.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace splitter {

class ComponentRegistry;
class World;
struct Tilemap;

/// Walks the entity to `destination` across the tilemap it stands on,
/// around solid tiles. With a dynamic RigidBody2D it sets the body's
/// velocity (so it still collides); otherwise it moves the Transform2D.
///
/// To send it somewhere, set `destination` and `moving` (or call
/// nav.setDestination from a script). The agent clears `moving` when it
/// arrives or gives up; `state` says which.
struct NavAgent2D {
    /// Units per second.
    float speed = 4.0f;
    /// Allow diagonal steps (never across the corner of a solid tile).
    bool diagonal = true;
    /// Close enough to the destination to count as there.
    float stoppingDistance = 0.05f;
    Vec2 destination;
    /// Set to walk to `destination`; cleared on arrival or failure.
    bool moving = false;
    /// "idle", "moving", "arrived", or "unreachable" (no path; it walks to the
    /// reachable cell nearest the destination instead). Read only.
    std::string state = "idle";
    /// Current velocity (read only).
    Vec2 velocity;
};

void registerGridNavComponents(ComponentRegistry& registry);

/// A path across one tilemap from `from` to `to`, in world units, through
/// cell centers where it turns. Ends at `to` itself when it is reachable,
/// otherwise at the center of the reachable cell nearest it. nullopt if
/// `from` is off the map or on a solid tile with no open neighbor.
/// `reachedGoal`, if given, says whether the path ends at `to`.
std::optional<std::vector<Vec2>> findGridPath(const Tilemap& map, Vec2 mapOrigin, Vec2 from,
                                              Vec2 to, bool diagonal = true,
                                              bool* reachedGoal = nullptr);

/// Moves NavAgent2Ds and answers path queries over a world's tilemaps.
class GridNav {
public:
    /// Moves every NavAgent2D `dt` seconds. Call once per fixed step, before physics.
    void step(World& world, float dt);
    /// Forgets every agent's path (call when the world is cleared).
    void clear() { m_paths.clear(); }

    /// A path over the first tilemap that contains `from` (see findGridPath).
    [[nodiscard]] static std::optional<std::vector<Vec2>>
    findPath(World& world, Vec2 from, Vec2 to, bool diagonal = true, bool* reachedGoal = nullptr);

private:
    struct AgentPath {
        std::vector<Vec2> points;
        std::size_t next = 0;
        Vec2 destination;
        bool reachesGoal = true;
        bool active = false;
    };
    std::unordered_map<std::uint64_t, AgentPath> m_paths;
};

} // namespace splitter
